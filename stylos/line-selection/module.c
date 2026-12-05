#define UNICODE
#define _UNICODE
#include <windows.h>  // Common controls require the Win32 types first.

#include <commctrl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windowsx.h>

#include "../../better-canvas/CanvasView.h"
#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/line_selection.h"
#include "../../retas-devkit/modifiers.h"
#include "host_snapshot.h"
#include "session.h"

static const RetasHost* runtime;
static HMODULE module;
static HWND frame, canvas, input_pane, loading_notice;
static HANDLE mapping, process, process_job;
static LineDisplay* state;
static BOOL standby, standby_dirty;
static DWORD warm_epoch, warm_ticket;
static BOOL promoted_pending;
static const RetasBackgroundTasks* warm_tasks;
static void finish_preparation(TaskState result) {
  if (warm_ticket) {
    warm_tasks->finish(warm_ticket, result);
    warm_tasks->release(warm_ticket);
    warm_ticket = 0;
  }
}
static BYTE *document, *layer, *history_item;
static int history_cursor;
static const WCHAR prefs[] = L"Software\\RETAS\\Stylos\\LineSelection";
static DWORD opacity = 60, invert, raster = 1, serial;
static BYTE* selection;
static DWORD selected_bytes;
static BYTE *selected_doc, *selected_layer, *selected_item;
static int selected_cursor;
static UINT temporary_mask;
static BOOL framing, used_alt;
static BYTE* underlying_tool;
static BYTE* native_tool(void);
static void sync_button(void);
static LRESULT CALLBACK view_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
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
  return state && !standby && canvas && view == view_of(canvas) &&
         valid_context(view);
}
static const void* WINAPI selected(BYTE* view, DWORD* size) {
  if (!size)
    return NULL;
  BYTE* doc = ptr(view, 0xac);
  BYTE* item = NULL;
  *size = selected_bytes && doc && doc == selected_doc &&
          current_layer(doc) == selected_layer && history(doc, &item) == selected_cursor && item == selected_item
              ? selected_bytes : 0;
  return *size ? selection : NULL;
}
static const RetasLineTool tool = {active, selected};
static void stop(void) {
  if (state && !standby) ++warm_epoch;
  promoted_pending = FALSE;
  if (process_job)
    CloseHandle(process_job);
  if (process)
    CloseHandle(process);
  if (state) {
    UnmapViewOfFile(state);
    state = NULL;
  }
  finish_preparation(TaskCancelled);
  standby = FALSE;
  framing = FALSE;
  if (mapping)
    CloseHandle(mapping);
  loading_notice = NULL;
  if (input_pane) {
    DestroyWindow(input_pane);
    input_pane = NULL;
  }
  if (canvas && IsWindow(canvas)) {
    RemoveWindowSubclass(canvas, view_proc, LINE_TOGGLE);
    InvalidateRect(canvas, NULL, FALSE);
  }
  process_job = process = mapping = NULL;
  state = NULL;
  canvas = NULL;
  temporary_mask = 0;
  underlying_tool = NULL;
  sync_button();
}
static UINT keys(void) {
  return (GetKeyState(VK_CONTROL) < 0) | ((GetKeyState(VK_SHIFT) < 0) << 1) |
         ((GetKeyState(VK_MENU) < 0) << 2) | ((GetKeyState(VK_SPACE) < 0) << 3);
}
static UINT sample_modes(BYTE* view, WPARAM mouse) {
  const RetasModifiers* mods = runtime->service(RETAS_LINE_GESTURE_MODIFIERS);
  UINT mask = mods ? mods->pressed() : keys();
  if (mouse & MK_SHIFT) mask |= 2;
  if (mouse & MK_CONTROL) mask |= 1;
  if (mods) {
    DWORD action = mods->resolve(view, mask);
    return (action == ModLineToggle || action == ModLineDrawToggle ? LINE_ENDPOINT_TOGGLE : 0) |
           (action == ModLineDraw || action == ModLineDrawToggle ? LINE_DRAW : 0);
  }
  const RetasModifiers* legacy = runtime->service(RETAS_LINE_MODIFIERS);
  UINT precise = legacy ? legacy->resolve(view, mask & ~4u) == ModLineToggle : (mask & 2);
  return (precise ? LINE_ENDPOINT_TOGGLE : 0) | (mask & 4 ? LINE_DRAW : 0);
}
static BOOL cursor_in_pane(HWND pane, POINT* p) {
  if (!GetCursorPos(p)) return FALSE;
  HWND target = WindowFromPoint(*p);
  RECT client;
  return (target == pane || target == canvas || IsChild(pane, target)) &&
         ScreenToClient(pane, p) && GetClientRect(pane, &client) && PtInRect(&client, *p);
}
static BOOL navigation_owns_pointer(void) {
  const RetasModifiers* mods = runtime->service(RETAS_LINE_MODIFIERS);
  if (!mods || framing || GetCapture() == input_pane) return FALSE;
  DWORD action = mods->resolve(view_of(canvas), mods->pressed());
  return action == 0x48414e44 /* HAND */ || action == ModRotate || action == ModDragZoom;
}
static void set_pane_cursor(HWND surface) {
  HCURSOR cursor = LoadCursorW(NULL, surface ? IDC_CROSS : IDC_WAIT);
  if (GetCursor() != cursor) SetCursor(cursor);
}
static BOOL WINAPI refresh_cursor(BYTE* view) {
  if (!input_pane || !active(view) || GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) != frame ||
      !IsWindowEnabled(frame)) return FALSE;
  HWND capture = GetCapture();
  if (capture != input_pane) {
    POINT p;
    GUITHREADINFO gui = {sizeof(gui)};
    if (capture || !GetGUIThreadInfo(GetCurrentThreadId(), &gui) ||
        (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE | GUI_INMOVESIZE)) ||
        !cursor_in_pane(input_pane, &p) || navigation_owns_pointer()) return FALSE;
  }
  set_pane_cursor(FindWindowExW(input_pane, NULL, L"StylosLineSelectionSurface", NULL));
  return TRUE;
}
static void hover_at_cursor(HWND pane) {
  POINT p;
  if (cursor_in_pane(pane, &p))
    PostMessageW(pane, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
}
#include "region.h"
static LRESULT CALLBACK input_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  HWND child = FindWindowExW(w, NULL, L"StylosLineSelectionSurface", NULL);
  static UINT32 pen_id;
  // Capture suppresses WM_SETCURSOR. Stylos can also replace the cursor on
  // modifier transitions between two mouse or pen packets.
  if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP)
    set_pane_cursor(child);
  if (region_input(w, child, msg, lp))
    return 0;
  if (child && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP)) {
    UINT modes = sample_modes(view_of(canvas), wp);
    if (msg == WM_LBUTTONDOWN && modes && (keys() & 4)) used_alt = TRUE;
    wp |= modes;
  }
  switch (msg) {
    case WM_NCHITTEST: {
      if (navigation_owns_pointer()) return HTTRANSPARENT;
      return DefWindowProcW(w, msg, wp, lp);
    }
    case WM_POINTERLEAVE:
      if (child && !pen_id) PostMessageW(child, WM_MOUSELEAVE, 0, 0);
      return 0;
    case WM_POINTERDOWN:
    case WM_POINTERENTER:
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
      input_proc(w,
                 down ? WM_LBUTTONDOWN
                 : up ? WM_LBUTTONUP
                      : WM_MOUSEMOVE,
                 down ? MK_LBUTTON : 0, MAKELPARAM(position.x, position.y));
      if (up)
        pen_id = 0;
      return 0;
    }
    case WM_POINTERCAPTURECHANGED:
      if (framing)
        region_input(w, child, WM_CANCELMODE, 0);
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
      set_pane_cursor(child);
      return TRUE;
    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, w, 0};
      POINT p;
      if (!pen_id && cursor_in_pane(w, &p)) TrackMouseEvent(&track);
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
      PostMessageW(GetParent(w), msg, wp, lp);
      return 0;
    default:
      return DefWindowProcW(w, msg, wp, lp);
  }
  if (child)
    PostMessageW(child, msg, wp, lp);
  return 0;
}
static void display(BYTE* view) {
  RECT r;
  const double span = 1024.;
  double points[3][2] = {{0, 0}, {span, 0}, {0, span}}, mapped[3][2];
  GetStylosViewport(host_base + OriginalViewport, view, &r);
  for (int i = 0; i < 3; ++i)
    MapStylosPoint(host_base + ArtworkToClient, view, mapped[i], points[i]);
  RECT actual;
  GetWindowRect(input_pane, &actual);
  MapWindowPoints(HWND_DESKTOP, canvas, (POINT*)&actual, 2);
  BOOL shifted = !EqualRect(&r, &actual);
  if (shifted)
    SetWindowPos(input_pane, HWND_TOP, r.left, r.top, r.right - r.left,
                 r.bottom - r.top, SWP_NOACTIVATE);
  UINT modes = sample_modes(view, 0);
  double origin[2] = {mapped[0][0] - r.left, mapped[0][1] - r.top};
  BOOL changed = shifted || modes != (UINT)state->toggle ||
                 r.left != state->left || r.right != state->right ||
                 r.top != state->top || r.bottom != state->bottom;
  for (int i = 0; i < 2; ++i)
    changed |= origin[i] != state->origin[i] ||
        (mapped[1][i] - mapped[0][i]) / span != state->axis_x[i] ||
        (mapped[2][i] - mapped[0][i]) / span != state->axis_y[i];
  if (!changed) return;
  InterlockedIncrement(&state->generation);
  state->toggle = modes;
  state->left = r.left;
  state->right = r.right;
  state->top = r.top;
  state->bottom = r.bottom;
  for (int i = 0; i < 2; ++i) {
    state->origin[i] = origin[i];
    state->axis_x[i] = (mapped[1][i] - mapped[0][i]) / span;
    state->axis_y[i] = (mapped[2][i] - mapped[0][i]) / span;
  }
  InterlockedIncrement(&state->generation);
  HWND surface = FindWindowExW(input_pane, NULL, L"StylosLineSelectionSurface", NULL);
  if (surface) PostMessageW(surface, LINE_VIEW, 0, 0);
}
static LRESULT CALLBACK view_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR data) {
  if (standby && w == canvas &&
      (msg == WM_PAINT || msg == WM_COMMAND || msg == WM_LBUTTONDOWN ||
       msg == WM_POINTERDOWN))
    standby_dirty = TRUE;
  LRESULT result = DefSubclassProc(w, msg, wp, lp);
  if (canvas == w && state && (msg == WM_PAINT || msg == WM_SIZE ||
      msg == WM_HSCROLL || msg == WM_VSCROLL || msg == WM_MOUSEWHEEL ||
      msg == WM_COMMAND)) {
    BYTE* view = view_of(w);
    if (view) display(view);
  }
  return result;
}
static BOOL line_source(BYTE* owner, WCHAR backend[MAX_PATH],
                        WCHAR cache_dir[MAX_PATH]) {
  if (!owner)
    return FALSE;
  DWORD kind = *(DWORD*)(owner + 0x24);
  if (kind == 0x22100000 || kind == 0x24400000 || kind == 0x20000200)
    return TRUE;
  if ((kind >> 28) != 1 || !raster)
    return FALSE;
  const RetasRasterLines* methods = runtime->service(RETAS_RASTER_LINES);
  return methods && methods->chosen(backend, cache_dir);
}
static void promote(BYTE* view, BOOL held) {
  standby = FALSE;
  temporary_mask = held ? keys() : 0;
  underlying_tool = native_tool();
  free(selection);
  selection = NULL;
  selected_bytes = 0;
  if (process) SetPriorityClass(process, NORMAL_PRIORITY_CLASS);
  display(view);
  HWND surface =
      FindWindowExW(input_pane, NULL, L"StylosLineSelectionSurface", NULL);
  promoted_pending = surface == NULL;
  if (warm_ticket)
    finish_preparation(surface && GetPropW(surface, L"StylosLineSelectionReady")
                           ? TaskDone
                           : TaskCancelled);
  if (surface && loading_notice) {
    DestroyWindow(loading_notice);
    loading_notice = NULL;
  }
  ShowWindow(input_pane, SW_SHOWNOACTIVATE);
  hover_at_cursor(input_pane);
  sync_button();
}
static void start_impl(BOOL held, const RECT* region, BOOL warm) {
  HWND w = current_canvas();
  BYTE* view = view_of(w);
  BYTE* doc = ptr(view, 0xac);
  BYTE* owner = current_layer(doc);
  if (!owner)
    return;
  if (!warm && !standby) finish_preparation(TaskCancelled);
  WCHAR backend[MAX_PATH] = L"", cache_dir[MAX_PATH] = L"";
  if (!line_source(owner, backend, cache_dir)) {
    if (!held && !warm)
      MessageBoxW(frame, L"当前图层需要启用位图线条识别和光栅图层选项。",
                  L"线条选中", MB_OK);
    return;
  }
  BOOL reuse = standby && !region && w == canvas && valid_context(view) &&
               !wcscmp(backend, state->method) && !wcscmp(cache_dir, state->cache) &&
               WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
  if (reuse && !standby_dirty) {
    promote(view, held);
    return;
  }
  Job job = {0};
  if (!capture_image(&job, doc) || job.geometry_size > 256u * 1024 * 1024) {
    HeapFree(GetProcessHeap(), 0, job.geometry);
    if (!warm)
      MessageBoxW(frame, L"无法读取当前胶片快照。", L"线条选中", MB_OK);
    return;
  }
  if (standby) {
    BOOL match = reuse && (DWORD)state->snapshot_bytes == job.geometry_size &&
                 !memcmp(state + 1, job.geometry, job.geometry_size);
    if (match) {
      HeapFree(GetProcessHeap(), 0, job.geometry);
      promote(view, held);
      return;
    }
    stop();
  }
  standby = warm;
  standby_dirty = FALSE;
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
  input_pane = CreateWindowExW(WS_EX_TRANSPARENT | WS_EX_NOPARENTNOTIFY,
                               L"StylosLineSelectionInput", L"",
                               WS_CHILD | (warm ? 0 : WS_VISIBLE), 0, 0, 1, 1,
                               w, NULL, module, NULL);
  if (!input_pane) {
    HeapFree(GetProcessHeap(), 0, job.geometry);
    stop();
    return;
  }
  loading_notice = CreateWindowExW(
      WS_EX_NOPARENTNOTIFY, L"STATIC",
      backend[0] ? (region ? L"正在识别框内线条…   Esc 取消"
                           : L"正在识别整层…   可拖框先识别局部，Esc 取消")
                 : L"正在读取矢量线…   Esc 取消",
      WS_CHILD | WS_VISIBLE | WS_DISABLED | SS_CENTER | SS_CENTERIMAGE, 8, 8,
      320, 26, input_pane, NULL, module, NULL);
  if (loading_notice)
    SendMessageW(loading_notice, WM_SETFONT,
                 (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
  if (region)
    state->recognition_region = *region;
  state->window = (LONG)(uintptr_t)input_pane;
  state->snapshot_bytes = job.geometry_size;
  state->opacity = opacity;
  state->invert = invert;
  wcscpy(state->method, backend);
  wcscpy(state->cache, cache_dir);
  memcpy(state + 1, job.geometry, job.geometry_size);
  HeapFree(GetProcessHeap(), 0, job.geometry);
  if (!warm) {
    free(selection);
    selection = NULL;
    selected_bytes = 0;
  }
  canvas = w;
  document = doc;
  layer = owner;
  history_cursor = history(doc, &history_item);
  SetWindowSubclass(canvas, view_proc, LINE_TOGGLE, 0);
  display(view);
  WCHAR exe[MAX_PATH], cmd[512];
  DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
  WCHAR* leaf = wcsrchr(exe, L'\\');
  if (!n || n >= MAX_PATH || !leaf || leaf - exe + 26 >= MAX_PATH) {
    stop();
    return;
  }
  wcscpy(leaf + 1, L"StylosLineSelection64.exe");
  swprintf(cmd, 512, L"\"%ls\" \"%ls\"%ls", exe, name, warm ? L" --warm" : L"");
  STARTUPINFOW si = {sizeof(si)};
  PROCESS_INFORMATION pi = {0};
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  process_job = CreateJobObjectW(NULL, NULL);
  if (!process_job ||
      !SetInformationJobObject(process_job, JobObjectExtendedLimitInformation,
                               &limits, sizeof(limits)) ||
      !CreateProcessW(
          exe, cmd, NULL, NULL, FALSE,
          CREATE_SUSPENDED | (warm ? BELOW_NORMAL_PRIORITY_CLASS : 0), NULL,
          NULL, &si, &pi)) {
    stop();
    if (!warm)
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
  underlying_tool = native_tool();
  sync_button();
}
static void start(BOOL held, const RECT* region) {
  start_impl(held, region, FALSE);
}
#include "palette.h"
#include "trace_command.h"
static void warm_active_canvas(BYTE* view) {
  static DWORD checked, attempt_epoch;
  static BYTE *last_doc, *last_layer, *last_item;
  static int last_cursor;
  static HWND last_window;
  static WCHAR last_method[MAX_PATH], last_cache[MAX_PATH];
  DWORD now = GetTickCount();
  if (now - checked < 250 || GetCapture() || keys() || !IsWindowEnabled(frame))
    return;
  checked = now;
  const RetasCelCanvas* canvases = runtime->service(RETAS_CEL_CANVAS);
  RetasRasterPrepared ready = runtime->service(RETAS_RASTER_PREPARED);
  BOOL(WINAPI * loading)(void) = runtime->service(RETAS_CEL_LOADING);
  RetasCanvasInfo info;
  if (!ready || !canvases || (loading && loading()) ||
      !canvases->active(&info) || info.window != current_canvas() ||
      !ready(info.active)) {
    finish_preparation(TaskCancelled);
    return;
  }
  BYTE *doc = ptr(view, 0xac), *owner = current_layer(doc), *item = NULL;
  WCHAR method[MAX_PATH] = L"", dir[MAX_PATH] = L"";
  if (!owner || !line_source(owner, method, dir) || !method[0]) {
    finish_preparation(TaskCancelled);
    return;
  }
  int cursor = history(doc, &item);
  if (attempt_epoch == warm_epoch && info.window == last_window &&
      last_doc == doc && last_layer == owner && last_item == item &&
      last_cursor == cursor && !wcscmp(last_method, method) && !wcscmp(last_cache, dir)) {
    finish_preparation(TaskCancelled);
    return;
  }
  warm_tasks = runtime->service(RETAS_BACKGROUND_TASKS);
  if (!warm_tasks) return;
  if (!warm_ticket)
    warm_ticket =
        warm_tasks->enqueue(L"raster-lines", L"准备当前胶片选线", -1, 1, 0, 1);
  if (!warm_ticket) return;
  TaskBudget grant;
  TaskState status = warm_tasks->acquire(warm_ticket, &grant);
  if (status == TaskQueued) return;
  if (status != TaskGranted) {
    finish_preparation(TaskCancelled);
    return;
  }
  warm_tasks->progress(warm_ticket, 0, 1, L"准备悬停和点选");
  attempt_epoch = warm_epoch;
  last_window = info.window;
  last_doc = doc;
  last_layer = owner;
  last_item = item;
  last_cursor = cursor;
  wcscpy(last_method, method);
  wcscpy(last_cache, dir);
  start_impl(FALSE, NULL, TRUE);
  if (!state) finish_preparation(TaskFailed);
}
static LRESULT CALLBACK frame_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                   UINT_PTR id, DWORD_PTR data) {
  if (standby && m == WM_COMMAND && LOWORD(wp) != LINE_TOGGLE)
    standby_dirty = TRUE;
  if (m == WM_COMMAND && LOWORD(wp) == LINE_TRACE) {
    begin_trace();
    return 0;
  }
  if (m == WM_INITMENUPOPUP) {
    LRESULT result = DefSubclassProc(w, m, wp, lp);
    trace_menu();
    return result;
  }
  if (m == LINE_REGION && state && !standby && (HWND)wp == input_pane &&
      valid_context(view_of(canvas))) {
    BOOL held = temporary_mask != 0;
    RECT region = requested_region;
    stop();
    start(held, &region);
    return 0;
  }
  if (m == WM_KEYDOWN && wp == VK_ESCAPE && state && !standby) {
    stop();
    return 0;
  }
  if (m == WM_COMMAND && LOWORD(wp) == LINE_TOGGLE) {
    activate_tool();
    return 0;
  }
  if (m == WM_COMMAND && LOWORD(wp) == LINE_QUIT && state) {
    stop();
    return 0;
  }
  if (m == WM_COPYDATA && state && !standby && process &&
      valid_context(view_of(canvas))) {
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
      selected_doc = document;
      selected_layer = layer;
      selected_cursor = history_cursor;
      selected_item = history_item;
      return TRUE;
    }
  }
  if (m == WM_TIMER && wp == LINE_TOGGLE) {
    poll_trace();
    if (!palette)
      EnumThreadWindows(GetCurrentThreadId(), attach_palette, 0);
    BYTE* view = view_of(current_canvas());
    if (standby) {
      BOOL(WINAPI * loading)(void) = runtime->service(RETAS_CEL_LOADING);
      if (loading && loading()) {
        ++warm_epoch;
        stop();
        return 0;
      }
      if (warm_ticket) {
        HWND surface = FindWindowExW(input_pane, NULL,
                                     L"StylosLineSelectionSurface", NULL);
        TaskState job = warm_tasks->acquire(warm_ticket, NULL);
        if (job == TaskStopping || job == TaskCancelled) {
          stop();
          return 0;
        }
        if (surface && GetPropW(surface, L"StylosLineSelectionReady"))
          finish_preparation(TaskDone);
      }
      if (!state || current_canvas() != canvas || !valid_context(view) ||
          WaitForSingleObject(process, 0) != WAIT_TIMEOUT)
        stop();
      else {
        WCHAR method[MAX_PATH] = L"", dir[MAX_PATH] = L"";
        if (!line_source(layer, method, dir) || wcscmp(method, state->method) || wcscmp(dir, state->cache))
          stop();
        else if (keys() && GetForegroundWindow() == frame) {
          const RetasModifiers* mods = runtime->service(RETAS_LINE_MODIFIERS);
          if (mods &&
              mods->resolve(view, mods->pressed()) == RETAS_LINE_TOOL_ID)
            start(TRUE, NULL);
        }
      }
    } else if (state) {
      if (promoted_pending &&
          WaitForSingleObject(process, 0) == WAIT_OBJECT_0 &&
          valid_context(view)) {
        stop();
        start(FALSE, NULL);
        return 0;
      }
      if (loading_notice &&
          FindWindowExW(input_pane, NULL, L"StylosLineSelectionSurface",
                        NULL)) {
        promoted_pending = FALSE;
        DestroyWindow(loading_notice);
        loading_notice = NULL;
        hover_at_cursor(input_pane);
        InvalidateRect(canvas, NULL, FALSE);
      }
      if (native_tool() != underlying_tool ||
          WaitForSingleObject(process, 0) == WAIT_OBJECT_0 ||
          (temporary_mask && (keys() & temporary_mask) != temporary_mask))
        stop();
      else if (current_canvas() != canvas || !valid_context(view)) {
        BOOL persistent = !temporary_mask;
        stop();
        if (persistent && available_view())
          start(FALSE, NULL);
      } else {
        display(view);
        refresh_cursor(view);
      }
    } else if (view && keys() && GetForegroundWindow() == frame) {
      const RetasModifiers* mods = runtime->service(RETAS_LINE_MODIFIERS);
      if (mods && mods->resolve(view, mods->pressed()) == RETAS_LINE_TOOL_ID)
        start(TRUE, NULL);
    }
    if (!state) {
      if (view && !trace_job.process)
        warm_active_canvas(view);
      else
        finish_preparation(TaskCancelled);
    }
    sync_button();
    return 0;
  }
  if (m == WM_ACTIVATEAPP && !wp) used_alt = FALSE;
  if (m == WM_NCDESTROY) {
    stop();
    finish_trace();
    KillTimer(w, LINE_TOGGLE);
    RemoveWindowSubclass(w, frame_proc, id);
    frame = NULL;
  }
  return DefSubclassProc(w, m, wp, lp);
}
static BOOL line_key_target(HWND target) {
  if (target == canvas || target == input_pane || IsChild(input_pane, target))
    return TRUE;
  POINT p;
  return (target == frame || target == palette_button) && cursor_in_pane(input_pane, &p);
}
static void WINAPI message(MSG* msg) {
  if (standby && msg->hwnd != palette_button &&
      (msg->message == WM_LBUTTONDOWN || msg->message == WM_POINTERDOWN ||
       msg->message == WM_RBUTTONDOWN || msg->message == WM_PASTE ||
       msg->message == WM_CUT || msg->message == WM_CLEAR ||
       (msg->message == WM_KEYDOWN && (DWORD)msg->wParam != LOBYTE(chord))))
    standby_dirty = TRUE;
  if (state && !standby && msg->wParam == VK_MENU &&
      (msg->message == WM_SYSKEYDOWN || msg->message == WM_KEYDOWN) &&
      line_key_target(msg->hwnd) && sample_modes(view_of(canvas), 0)) {
    refresh_cursor(view_of(canvas));
    // Preserve the physical Alt state for this gesture, including hover-only
    // use. Dispatching bare Alt to the host can start its modal menu loop.
    used_alt = TRUE;
    msg->message = WM_NULL;
    return;
  }
  if (used_alt && msg->wParam == VK_MENU &&
      (msg->message == WM_SYSKEYUP || msg->message == WM_KEYUP)) {
    // A bare Alt release normally opens the main menu after a pointer gesture.
    used_alt = FALSE;
    if (state) refresh_cursor(view_of(canvas));
    msg->message = WM_NULL;
    return;
  }
  if (state && !standby && msg->message == WM_KEYDOWN &&
      msg->wParam == VK_ESCAPE) {
    stop();
    msg->message = WM_NULL;
    return;
  }
  if (state && !standby && msg->message == WM_KEYDOWN &&
      msg->wParam != VK_ESCAPE &&
      (msg->hwnd == frame || msg->hwnd == canvas || msg->hwnd == palette ||
       IsChild(canvas, msg->hwnd))) {
    const RetasShortcutsV2* shortcuts =
        runtime->service(RETAS_SHORTCUT_SERVICE_V2);
    RetasKeyOwner owner;
    UINT c = (UINT)msg->wParam | ((keys() & 7) << 8);
    if (shortcuts &&
        shortcuts->query(RETAS_KEYS_LIVE, LINE_TOGGLE, c, &owner) ==
            RETAS_KEY_OCCUPIED &&
        owner.kind == RETAS_KEY_NATIVE_TOOL)
      stop();
  }
  if (frame || !msg->hwnd)
    return;
  HWND w = GetAncestor(msg->hwnd, GA_ROOTOWNER);
  WCHAR name[40];
  HMENU menu = GetMenu(w);
  if (!menu || !GetClassNameW(w, name, 40) || wcscmp(name, L"DrawFrameWnd"))
    return;
  if (!SetWindowSubclass(w, frame_proc, LINE_TOGGLE, 0))
    return;
  frame = w;
  trace_menu();
  EnumThreadWindows(GetCurrentThreadId(), attach_palette, 0);
  SetTimer(w, LINE_TOGGLE, 32, NULL);
  migrate_chord();
}
static INT_PTR CALLBACK page_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m != WM_INITDIALOG)
    return FALSE;
  WCHAR width[32];
  swprintf(width, 32, L"%.3f", trace_microns / 1000.);
  SetDlgItemTextW(w, 4060, width);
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
  WCHAR width[48], *end;
  GetDlgItemTextW(p, 4060, width, 48);
  double mm = wcstod(width, &end);
  if (end != width && !*end && mm >= .001 && mm <= 100) {
    trace_microns = (DWORD)(mm * 1000 + .5);
    RegSetKeyValueW(HKEY_CURRENT_USER, prefs, L"TraceWidthMicrons", REG_DWORD,
                    &trace_microns, 4);
  }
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
  RegGetValueW(HKEY_CURRENT_USER, prefs, L"TraceWidthMicrons", RRF_RT_REG_DWORD,
               NULL, &trace_microns, &n);
  if (trace_microns < 1 || trace_microns > 100000) trace_microns = 200;
  runtime = host;
  chord_saved =
      RegGetValueW(HKEY_CURRENT_USER, prefs, L"ToolChord", RRF_RT_REG_DWORD,
                   NULL, &chord, &n) == ERROR_SUCCESS;
  const RetasShortcuts* keys_api = host->service(RETAS_SHORTCUT_SERVICE);
  if (keys_api && !keys_api->link(LINE_TRACE, "AutoTraceVectorLines"))
    return FALSE;
  const RetasToolShortcut shortcut = {LINE_TOGGLE, L"线条选中", read_chord,
                                      valid_chord, save_chord,  0};
  if (keys_api && !keys_api->control(&shortcut, invoke_tool))
    return FALSE;
  plugin->message = message;
  plugin->create_page = page;
  plugin->accept_page = accept_settings;
  return host->provide(RETAS_LINE_TOOL, (void*)&tool) &&
         host->provide(RETAS_LINE_CURSOR, (void*)refresh_cursor);
}
