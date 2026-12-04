#define UNICODE
#define _UNICODE
#include <windows.h>  // Common controls require the Win32 types first.

#include <commctrl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include <windowsx.h>

#include "../../better-canvas/CanvasView.h"
#include "../../retas-devkit/line_selection.h"
#include "../../retas-devkit/modifiers.h"
#include "host_snapshot.h"
#include "session.h"

static const RetasHost* runtime;
static HMODULE module;
static HWND frame, canvas, input_pane;
static HANDLE mapping, process, process_job;
static LineDisplay* state;
static BYTE *document, *layer, *history_item;
static int history_cursor;
static const WCHAR prefs[] = L"Software\\RETAS\\Stylos\\LineSelection";
static DWORD opacity = 60, invert, raster = 1, serial;
static BYTE* selection;
static DWORD selected_bytes;
static UINT temporary_mask;
static BYTE* ptr(BYTE* p, int off) {
  return p ? *(BYTE**)(p + off) : NULL;
}
static HWND current_canvas(void) {
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  HWND w = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  WCHAR cls[40];
  return w && GetClassNameW(w, cls, 40) && !wcscmp(cls, L"CCelWindow") ? w
                                                                       : NULL;
}
static BYTE* view_of(HWND w) {
  BYTE* native = w ? (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA) : NULL;
  return native && ptr(native, 0) == host_base + CanvasVtable
             ? ptr(native, CanvasView)
             : NULL;
}
static BYTE* current_layer(BYTE* doc) {
  typedef BYTE*(CELCALL * Current)(BYTE*);
  return doc && *(void***)doc == cel
             ? ((Current)(host_base + 0x212af0))(doc + LayersOffset)
             : NULL;
}
static int history(BYTE* doc, BYTE** last) {
  BYTE* manager = ptr(doc, 0x2a4);
  *last = NULL;
  if (!manager)
    return 0;
  int cursor = *(int*)(manager + 0x28);
  if (cursor > 0 && cursor <= *(int*)(manager + 0x24) && ptr(manager, 0xc))
    *last = ptr(ptr(manager, 0xc), (cursor - 1) * 4);
  return cursor;
}
static BOOL valid_context(BYTE* view) {
  BYTE* item = NULL;
  return view && ptr(view, 0xac) == document &&
         current_layer(document) == layer &&
         history(document, &item) == history_cursor && item == history_item;
}
static BOOL WINAPI active(BYTE* view) {
  return state && canvas && view == view_of(canvas) && valid_context(view);
}
static const void* WINAPI selected(BYTE* view, DWORD* size) {
  if (!size)
    return NULL;
  *size = valid_context(view) ? selected_bytes : 0;
  return *size ? selection : NULL;
}
static const RetasLineTool tool = {active, selected};
static void stop(void) {
  if (frame && GetMenu(frame))
    CheckMenuItem(GetMenu(frame), LINE_TOGGLE, MF_BYCOMMAND | MF_UNCHECKED);
  if (process_job)
    CloseHandle(process_job);
  if (process)
    CloseHandle(process);
  if (state)
    UnmapViewOfFile(state);
  if (mapping)
    CloseHandle(mapping);
  if (input_pane) {
    DestroyWindow(input_pane);
    input_pane = NULL;
  }
  if (canvas && IsWindow(canvas))
    InvalidateRect(canvas, NULL, FALSE);
  process_job = process = mapping = NULL;
  state = NULL;
  canvas = NULL;
  temporary_mask = 0;
}
static UINT keys(void) {
  return (GetKeyState(VK_CONTROL) < 0) | ((GetKeyState(VK_SHIFT) < 0) << 1) |
         ((GetKeyState(VK_MENU) < 0) << 2) | ((GetKeyState(VK_SPACE) < 0) << 3);
}
static LRESULT CALLBACK input_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  HWND child = GetWindow(w, GW_CHILD);
  static UINT32 pen_id;
  switch (msg) {
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP: {
      UINT32 pointer = GET_POINTERID_WPARAM(wp);
      POINTER_INPUT_TYPE type;
      if (!GetPointerType(pointer, &type) || type != PT_PEN)
        return DefWindowProcW(w, msg, wp, lp);
      POINT position = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(w, &position);
      BOOL down = msg == WM_POINTERDOWN, up = msg == WM_POINTERUP;
      if (down) {
        if (pen_id && pen_id != pointer)
          return 0;
        pen_id = pointer;
      }
      if (pen_id && pen_id != pointer)
        return 0;
      if (child)
        PostMessageW(child,
                     down ? WM_LBUTTONDOWN
                     : up ? WM_LBUTTONUP
                          : WM_MOUSEMOVE,
                     down ? MK_LBUTTON : 0, MAKELPARAM(position.x, position.y));
      if (up)
        pen_id = 0;
      return 0;
    }
    case WM_POINTERCAPTURECHANGED:
      pen_id = 0;
      if (child)
        PostMessageW(child, WM_CANCELMODE, 0, 0);
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      BeginPaint(w, &ps);
      EndPaint(w, &ps);
      return 0;
    }
    case WM_SETCURSOR:
      SetCursor(LoadCursorW(NULL, child ? IDC_CROSS : IDC_WAIT));
      return TRUE;
    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, w, 0};
      TrackMouseEvent(&track);
      break;
    }
    case WM_LBUTTONDOWN:
      if (child)
        SetCapture(w);
      break;
    case WM_LBUTTONUP:
      if (child)
        PostMessageW(child, msg, wp, lp);
      if (GetCapture() == w)
        ReleaseCapture();
      return 0;
    case WM_MOUSELEAVE:
    case WM_CAPTURECHANGED:
    case WM_RBUTTONDOWN:
    case WM_CANCELMODE:
      break;
    case WM_MOUSEWHEEL:
      return SendMessageW(GetParent(w), msg, wp, lp);
    default:
      return DefWindowProcW(w, msg, wp, lp);
  }
  if (child)
    PostMessageW(child, msg, wp, lp);
  return 0;
}
static void display(BYTE* view) {
  RECT r;
  double points[3][2] = {{0, 0}, {1, 0}, {0, 1}}, mapped[3][2];
  GetStylosViewport(host_base + OriginalViewport, view, &r);
  for (int i = 0; i < 3; ++i)
    MapStylosPoint(host_base + ArtworkToClient, view, mapped[i], points[i]);
  const RetasModifiers* mods = runtime->service(RETAS_LINE_MODIFIERS);
  UINT mask = mods ? mods->pressed() : keys();
  BOOL toggle = mods ? mods->resolve(view, mask) == ModLineToggle : mask == 2;
  if (input_pane && (r.left != state->left || r.top != state->top ||
                     r.right != state->right || r.bottom != state->bottom))
    SetWindowPos(input_pane, HWND_TOP, r.left, r.top, r.right - r.left,
                 r.bottom - r.top, SWP_NOACTIVATE);
  InterlockedIncrement(&state->generation);
  state->toggle = toggle;
  state->left = r.left;
  state->right = r.right;
  state->top = r.top;
  state->bottom = r.bottom;
  for (int i = 0; i < 2; ++i) {
    state->origin[i] = mapped[0][i] - (i ? r.top : r.left);
    state->axis_x[i] = mapped[1][i] - mapped[0][i];
    state->axis_y[i] = mapped[2][i] - mapped[0][i];
  }
  InterlockedIncrement(&state->generation);
}
static void start(BOOL held) {
  HWND w = current_canvas();
  BYTE* view = view_of(w);
  BYTE* doc = ptr(view, 0xac);
  BYTE* owner = current_layer(doc);
  if (!owner)
    return;
  DWORD kind = *(DWORD*)(owner + 0x24);
  BOOL vector = kind == 0x22100000 || kind == 0x24400000 || kind == 0x20000200;
  WCHAR backend[MAX_PATH] = L"", cache_dir[MAX_PATH] = L"";
  if (!vector) {
    const RetasRasterLines* methods = runtime->service(RETAS_RASTER_LINES);
    if (!(kind & 0x10000000) || !raster || !methods ||
        !methods->chosen(backend, cache_dir)) {
      if (!held)
        MessageBoxW(frame, L"当前图层需要启用位图线条识别和光栅图层选项。",
                    L"线条选中", MB_OK);
      return;
    }
  }
  Job job = {0};
  if (!capture_image(&job, doc) || job.geometry_size > 256u * 1024 * 1024) {
    HeapFree(GetProcessHeap(), 0, job.geometry);
    MessageBoxW(frame, L"无法读取当前胶片快照。", L"线条选中", MB_OK);
    return;
  }
  WCHAR name[96];
  swprintf(name, 96, L"Local\\StylosLines-%lu-%lu-%lu", GetCurrentProcessId(),
           GetTickCount(), ++serial);
  mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                               sizeof(LineDisplay) + job.geometry_size, name);
  state = mapping ? MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0) : NULL;
  if (!state) {
    HeapFree(GetProcessHeap(), 0, job.geometry);
    stop();
    return;
  }
  input_pane = CreateWindowExW(
      WS_EX_TRANSPARENT | WS_EX_NOPARENTNOTIFY, L"StylosLineSelectionInput",
      L"", WS_CHILD | WS_VISIBLE, 0, 0, 1, 1, w, NULL, module, NULL);
  if (!input_pane) {
    HeapFree(GetProcessHeap(), 0, job.geometry);
    stop();
    return;
  }
  state->window = (LONG)(uintptr_t)input_pane;
  state->snapshot_bytes = job.geometry_size;
  state->opacity = opacity;
  state->invert = invert;
  wcscpy(state->method, backend);
  wcscpy(state->cache, cache_dir);
  memcpy(state + 1, job.geometry, job.geometry_size);
  HeapFree(GetProcessHeap(), 0, job.geometry);
  free(selection);
  selection = NULL;
  selected_bytes = 0;
  canvas = w;
  document = doc;
  layer = owner;
  history_cursor = history(doc, &history_item);
  display(view);
  WCHAR exe[MAX_PATH], cmd[512];
  DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
  WCHAR* leaf = wcsrchr(exe, L'\\');
  if (!n || n >= MAX_PATH || !leaf || leaf - exe + 26 >= MAX_PATH) {
    stop();
    return;
  }
  wcscpy(leaf + 1, L"StylosLineSelection64.exe");
  swprintf(cmd, 512, L"\"%ls\" \"%ls\"", exe, name);
  STARTUPINFOW si = {sizeof(si)};
  PROCESS_INFORMATION pi = {0};
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  process_job = CreateJobObjectW(NULL, NULL);
  if (!process_job ||
      !SetInformationJobObject(process_job, JobObjectExtendedLimitInformation,
                               &limits, sizeof(limits)) ||
      !CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL,
                      &si, &pi)) {
    stop();
    MessageBoxW(frame, L"无法启动 StylosLineSelection64.exe。", L"线条选中",
                MB_OK);
    return;
  }
  process = pi.hProcess;
  BOOL ok = AssignProcessToJobObject(process_job, process) &&
            ResumeThread(pi.hThread) != (DWORD)-1;
  if (!ok)
    TerminateProcess(process, 1);
  CloseHandle(pi.hThread);
  if (!ok) {
    stop();
    return;
  }
  temporary_mask = held ? keys() : 0;
  CheckMenuItem(GetMenu(frame), LINE_TOGGLE, MF_BYCOMMAND | MF_CHECKED);
}
static LRESULT CALLBACK frame_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                   UINT_PTR id, DWORD_PTR data) {
  if (m == WM_APP + 0x562 && (HWND)lp == input_pane && state) {
    const RetasModifiers* mods = runtime->service(RETAS_LINE_MODIFIERS);
    return mods ? mods->resolve(view_of(canvas), (UINT)wp) == ModLineToggle
                : wp == 2;
  }
  if (m == WM_KEYDOWN && wp == VK_ESCAPE && state) {
    stop();
    return 0;
  }
  if (m == WM_COMMAND && LOWORD(wp) == LINE_TOGGLE) {
    if (state)
      stop();
    else
      start(FALSE);
    return 0;
  }
  if (m == WM_COMMAND && LOWORD(wp) == LINE_QUIT && state) {
    stop();
    return 0;
  }
  if (m == WM_COPYDATA && state && process && valid_context(view_of(canvas))) {
    COPYDATASTRUCT* packet = (void*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId((HWND)wp, &pid);
    if (packet && pid == GetProcessId(process) &&
        packet->dwData == LINE_COMMIT && packet->cbData >= 8 &&
        packet->cbData <= 32u * 1024 * 1024 &&
        !memcmp(packet->lpData, "LSV1", 4)) {
      BYTE* copy = malloc(packet->cbData);
      if (!copy)
        return FALSE;
      memcpy(copy, packet->lpData, packet->cbData);
      free(selection);
      selection = copy;
      selected_bytes = packet->cbData;
      return TRUE;
    }
  }
  if (m == WM_TIMER && wp == LINE_TOGGLE) {
    BYTE* view = view_of(current_canvas());
    if (state) {
      if (current_canvas() != canvas || !valid_context(view) ||
          WaitForSingleObject(process, 0) == WAIT_OBJECT_0 ||
          (temporary_mask && (keys() & temporary_mask) != temporary_mask))
        stop();
      else
        display(view);
    } else if (view && keys() && GetForegroundWindow() == frame) {
      const RetasModifiers* mods = runtime->service(RETAS_LINE_MODIFIERS);
      if (mods && mods->resolve(view, mods->pressed()) == RETAS_LINE_TOOL_ID)
        start(TRUE);
    }
    return 0;
  }
  if (m == WM_NCDESTROY) {
    stop();
    KillTimer(w, LINE_TOGGLE);
    RemoveWindowSubclass(w, frame_proc, id);
    frame = NULL;
  }
  return DefSubclassProc(w, m, wp, lp);
}
static void WINAPI message(MSG* msg) {
  if (state && msg->message == WM_KEYDOWN && msg->wParam == VK_ESCAPE) {
    stop();
    msg->message = WM_NULL;
    return;
  }
  if (frame || !msg->hwnd)
    return;
  HWND w = GetAncestor(msg->hwnd, GA_ROOTOWNER);
  WCHAR name[40];
  HMENU menu = GetMenu(w);
  if (!menu || !GetClassNameW(w, name, 40) || wcscmp(name, L"DrawFrameWnd"))
    return;
  HMENU edit = GetSubMenu(menu, 1);
  if (!edit || !SetWindowSubclass(w, frame_proc, LINE_TOGGLE, 0))
    return;
  AppendMenuW(edit, MF_STRING, LINE_TOGGLE, L"线条选中");
  frame = w;
  SetTimer(w, LINE_TOGGLE, 32, NULL);
  const RetasShortcuts* shortcuts = runtime->service(RETAS_SHORTCUT_SERVICE);
  if (shortcuts)
    shortcuts->link(LINE_TOGGLE, "LINE_SELECTION");
}
static INT_PTR CALLBACK page_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m != WM_INITDIALOG)
    return FALSE;
  SetDlgItemInt(w, 402, opacity, FALSE);
  CheckDlgButton(w, 403, invert);
  CheckDlgButton(w, 404, raster);
  return TRUE;
}
static HWND WINAPI page(HWND parent, RECT r) {
  HWND p =
      CreateDialogParamW(module, MAKEINTRESOURCEW(401), parent, page_proc, 0);
  if (p)
    SetWindowPos(p, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOZORDER);
  return p;
}
static void WINAPI accept_settings(HWND p) {
  BOOL ok;
  UINT value = GetDlgItemInt(p, 402, &ok, FALSE);
  if (ok)
    opacity = min(value, 100);
  invert = IsDlgButtonChecked(p, 403) == BST_CHECKED;
  raster = IsDlgButtonChecked(p, 404) == BST_CHECKED;
  RegSetKeyValueW(HKEY_CURRENT_USER, prefs, L"Opacity", REG_DWORD, &opacity, 4);
  RegSetKeyValueW(HKEY_CURRENT_USER, prefs, L"Invert", REG_DWORD, &invert, 4);
  RegSetKeyValueW(HKEY_CURRENT_USER, prefs, L"Raster", REG_DWORD, &raster, 4);
  stop();
}
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || plugin->size < sizeof(*plugin) ||
      host->abi != RETAS_PLUGIN_ABI || !bind_archive())
    return FALSE;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     (LPCWSTR)RetasPluginInit, &module);
  WNDCLASSW cls = {0};
  cls.lpfnWndProc = input_proc;
  cls.hInstance = module;
  cls.lpszClassName = L"StylosLineSelectionInput";
  if (!RegisterClassW(&cls))
    return FALSE;
  DWORD n = 4;
  RegGetValueW(HKEY_CURRENT_USER, prefs, L"Opacity", RRF_RT_REG_DWORD, NULL,
               &opacity, &n);
  RegGetValueW(HKEY_CURRENT_USER, prefs, L"Invert", RRF_RT_REG_DWORD, NULL,
               &invert, &n);
  RegGetValueW(HKEY_CURRENT_USER, prefs, L"Raster", RRF_RT_REG_DWORD, NULL,
               &raster, &n);
  opacity = min(100, opacity);
  runtime = host;
  plugin->message = message;
  plugin->create_page = page;
  plugin->accept_page = accept_settings;
  return host->provide(RETAS_LINE_TOOL, (void*)&tool);
}
