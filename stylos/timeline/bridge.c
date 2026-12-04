#define UNICODE
#include <windows.h>

#include <commctrl.h>
#include <stdio.h>
#include <wchar.h>

#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/plugin.h"
#include "../../retas-devkit/timeline_canvas.h"
#include "../light-table-edit/paging.h"
#include "../multi-cel/preferences.h"

enum {
  Menu = 0x73e8,
  Poll = WM_APP + 40,
  Config,
  Chords,
  ColorBefore,
  ColorAfter,
  CanEdit,
  StepLight,
  HandTool,
  ExtraLimit,
  ScopeRevision,
  CachePending,
  CacheFailed
};
static HWND frame, receiver, panel, shell;
static BOOL closing;
static HMODULE module;
static unsigned extra_limit;
static const WCHAR shell_class[] = L"RetasTimelinePalette";
static HANDLE child;
static DWORD pid, session;
static const RetasHost* host;
static const RetasCelCanvas* canvas;
static const RetasTimelineCanvas* timeline;
static RetasTimelineSelect select_timeline_row;

static UINT_PTR playback_timer;
enum { DefaultIn = 0x500 | 'I', DefaultOut = 0x500 | 'O' };
static unsigned flags, alpha, previous_color, next_color;
static DWORD in_key, out_key, window_key;
static BYTE queue[64];
static unsigned head, tail;
#include "exposure.h"
typedef struct {
  WCHAR paths[121][MAX_PATH];
  int offsets[20];
  DWORD selected, hide;
  ExposureSelection exposure;
} Presentation;

static BOOL enqueue(BYTE command) {
  if (!panel || (tail + 1) % sizeof(queue) == head)
    return FALSE;
  queue[tail] = command;
  tail = (tail + 1) % sizeof(queue);
  return TRUE;
}
static BOOL paging(DWORD id) {
  const RetasLightPaging* p = host->service(RETAS_LIGHT_PAGING);
  return p && p->active() == id;
}
static BOOL WINAPI step(DWORD id, int dir) {
  if (id != session || !panel || paging(id))
    return FALSE;
  return enqueue(dir < 0 ? 1 : 2);
}
static DWORD WINAPI read_in(void) {
  return in_key;
}
static DWORD WINAPI read_out(void) {
  return out_key;
}
static BOOL WINAPI valid(DWORD k) {
  return !k || (k <= 0x7ff && LOBYTE(k) >= 8);
}
static BOOL WINAPI save_in(DWORD k) {
  if (!valid(k) || !pref_set(L"TimelineIn", k))
    return FALSE;
  in_key = k;
  return TRUE;
}
static BOOL WINAPI save_out(DWORD k) {
  if (!valid(k) || !pref_set(L"TimelineOut", k))
    return FALSE;
  out_key = k;
  return TRUE;
}
static BOOL WINAPI mark_in(const MSG* m) {
  return canvas->active(NULL) == session && enqueue(3);
}
static BOOL WINAPI mark_out(const MSG* m) {
  return canvas->active(NULL) == session && enqueue(4);
}
static LRESULT CALLBACK shell_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == WM_SIZE && panel && GetParent(panel) == w) {
    SetWindowPos(panel, NULL, 0, 0, LOWORD(lp), HIWORD(lp),
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_ASYNCWINDOWPOS);
    return 0;
  }
  if (m == WM_GETMINMAXINFO) {
    MINMAXINFO* limits = (MINMAXINFO*)lp;
    limits->ptMinTrackSize.x = 200;
    limits->ptMinTrackSize.y = 175;
    return 0;
  }
  if (m == WM_CLOSE) {
    closing=TRUE;
    ShowWindow(w, SW_HIDE);
    if (panel)
      PostMessageW(panel, WM_CLOSE, 0, 0);
    return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}

static void finish_launch(void);
static LRESULT CALLBACK receive(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == WM_TIMER && playback_timer && wp == playback_timer) {
    if (session && canvas->active(NULL) == session)
      exposure_tick();
    return 0;
  }
  if (m < WM_APP && m != WM_COPYDATA)
    return DefWindowProcW(w, m, wp, lp);
  finish_launch();
  if (!child && m == Poll)
    return -2;
  DWORD sender = 0;
  GetWindowThreadProcessId((HWND)wp, &sender);
  if (!child || sender != pid || !sender)
    return 0;
  if (!shell || GetParent((HWND)wp) != shell)
    return 0;
  if (!panel) {
    RECT area;
    GetClientRect(shell, &area);
    PostMessageW(shell, WM_SIZE, SIZE_RESTORED,
                 MAKELPARAM(area.right, area.bottom));
  }
  panel = (HWND)wp;
  if (closing && m == Poll)
    return -1;
  if (m == ExtraLimit)
    return extra_limit;
  if (m == ScopeRevision) {
    DWORD hash = 2166136261u;
    RetasCanvasRow row;
    for (unsigned i = 0; canvas->row(session, i, &row); ++i)
      if (row.source & (CelManual | CelPreload))
        hash = (hash ^ row.cookie) * 16777619u;
    return hash;
  }
  if (m == CacheFailed)
    return (!editing || preview_state(&viewer) == PreviewError) ? -1
                                                                : failed_frames;
  if (m == CachePending)
    return editing ? max(0, viewer.data->frames - warm_frame) : 0;
  if (m == Config)
    return flags | (alpha << 8);
  if (m == ColorBefore)
    return previous_color;
  if (m == ColorAfter)
    return next_color;
  if (m == CanEdit) {
    HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
    return (flags & 8) && mdi &&
           !FindWindowExW(mdi, NULL, L"CScoreWindow", NULL);
  }
  if (m == Chords)
    return in_key | (out_key << 16);
  RetasCanvasInfo info;
  if (canvas->active(&info) != session)
    return -1;
  if (m == HandTool) {
    // A cel can remain the active MDI document while another top-level window
    // owns the keyboard. The native temporary-tool resolver needs both.
    if (!IsWindowEnabled(frame) || !IsWindowEnabled(info.window))
      return FALSE;
    HWND foreground = GetForegroundWindow();
    if (foreground && foreground != frame) {
      if ((foreground != panel &&
           GetAncestor(foreground, GA_ROOTOWNER) != frame) ||
          !SetForegroundWindow(frame))
        return FALSE;
    }
    if (GetActiveWindow() != frame)
      SetActiveWindow(frame);
    HWND focus = GetFocus();
    if (focus != info.window && !IsChild(info.window, focus))
      SetFocus(info.window);

    // The cel view resolves both the selected tool and temporary overrides,
    // including the modifier manager's replacement of the native resolver.
    BYTE* window = (BYTE*)GetWindowLongPtrW(info.window, GWLP_USERDATA);
    BYTE* view = window ? *(BYTE**)(window + 0x24) : NULL;
    if (!view)
      return FALSE;
    typedef BYTE*(__thiscall * ViewTool)(BYTE*);
    ViewTool resolve = (ViewTool)(*(void***)view)[0x90 / sizeof(void*)];
    BYTE* tool = resolve(view);
    return tool && *(DWORD*)(tool + 0x10) == 0x48414e44;  // HAND
  }
  if (m == StepLight) {
    RetasTimelineStep light = host->service("retas.step-light-page.v1");
    if (light)
      return light(session, lp < 0 ? -1 : 1);
    return paging(session) && canvas->step(session, lp < 0 ? -1 : 1);
  }
  if (m == Poll) {
    if (head == tail)
      return 0;
    BYTE cmd = queue[head];
    head = (head + 1) % sizeof(queue);
    return cmd;
  }
  if (m == WM_COPYDATA) {
    COPYDATASTRUCT* packet = (COPYDATASTRUCT*)lp;
    if (packet && (packet->dwData == 3 || packet->dwData == 4)) {
      const WCHAR* path = packet->lpData;
      if (!path || packet->cbData < 2 || packet->cbData > MAX_PATH * 2 ||
          packet->cbData % 2 || path[packet->cbData / 2 - 1])
        return 0;
      if (packet->dwData == 4) {
        if (!*path) {
          close_exposures();
          return 1;
        }
        return open_exposures(path);
      }
      RetasCanvasRow row;
      size_t len = wcslen(path);
      for (unsigned i = 0; canvas->row(session, i, &row); ++i) {
        WCHAR* slash = wcsrchr(row.path, L'\\');
        if ((row.source & (CelManual | CelPreload)) && slash &&
            (size_t)(slash - row.path) == len &&
            !_wcsnicmp(path, row.path, len))
          return 1;
      }
      return 0;
    }
  }
  if (m != WM_COPYDATA || paging(session) || info.inspecting)
    return 0;
  HWND capture = GetCapture();
  if (capture && capture != panel)
    return 2;  // Retry the latest frame after an editor gesture.
  COPYDATASTRUCT* cd = (COPYDATASTRUCT*)lp;
  if (cd && cd->dwData == 2 && cd->lpData && cd->cbData >= 2 &&
      cd->cbData <= MAX_PATH * 2 && !(cd->cbData % 2) &&
      ((WCHAR*)cd->lpData)[cd->cbData / 2 - 1] == 0)
    return timeline->warm_mask(session, cd->lpData);
  if (!cd || cd->dwData != 1 || cd->cbData != sizeof(Presentation) ||
      !cd->lpData)
    return 0;
  Presentation* data = cd->lpData;
  if (data->selected >= 100)
    return 0;
  for (int i = 0; i < 121; ++i)
    if (!wmemchr(data->paths[i], 0, MAX_PATH))
      return 0;
  if (*data->paths[0] && _wcsicmp(info.active, data->paths[0])) {
    if (!canvas->add(session, data->paths[0], CelManual) ||
        !select_timeline_row(session, data->paths[0], panel))
      return 0;
  }
  candidates.count = 0;
  int n = 0;
  for (int i = 0; i < 20; ++i) {
    if (!*data->paths[1 + i])
      continue;
    wcscpy(candidates.items[n].path, data->paths[1 + i]);
    int offset = data->offsets[i];
    if (!offset || offset == INT_MIN)
      return 0;
    candidates.items[n].color = offset < 0 ? previous_color : next_color;
    candidates.items[n++].opacity =
        (flags & 16) && alpha ? max(1u, alpha >> min(8, abs(offset) - 1))
                              : alpha;
  }
  if (data->exposure.bank < 0 || data->exposure.bank > 1 ||
      data->exposure.split < 0 || data->exposure.split >= 100 ||
      data->exposure.frame < 0 || data->exposure.frame >= 6000)
    return 0;
  select_exposure(&data->exposure);
  candidates.count = n;
  check_table();
  timeline->onions(session, NULL, 0, data->hide != 0);
  return 1;
}
// MDI keeps the most recently used document at the front of its sibling list.
static HWND recent_canvas(void) {
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  return mdi ? FindWindowExW(mdi, NULL, L"CCelWindow", NULL) : NULL;
}
// Process creation can synchronously scan a newly installed executable. Keep
// that work outside the Stylos window thread, including the first launch.
typedef struct {
  WCHAR exe[MAX_PATH], command[3 * MAX_PATH];
  HANDLE child;
  DWORD pid;
} PanelLaunch;
static PanelLaunch launch;
static HANDLE launching;
static DWORD WINAPI start_panel(void* param) {
  PanelLaunch* state = param;
  STARTUPINFOW si = {sizeof(si)};
  PROCESS_INFORMATION pi;
  if (CreateProcessW(state->exe, state->command, NULL, NULL, FALSE, 0, NULL,
                     NULL, &si, &pi)) {
    CloseHandle(pi.hThread);
    state->child = pi.hProcess;
    state->pid = pi.dwProcessId;
  }
  return 0;
}
static void toggle(void) {
  if (child || launching) {
    if (shell)
      SendMessageW(shell, WM_CLOSE, 0, 0);
    return;
  }
  RetasCanvasInfo info;
  if (!canvas->active(&info)) {
    HWND w = recent_canvas();
    if (w)
      SendMessageW(GetParent(w), WM_MDIACTIVATE, (WPARAM)w, 0);
  }
  if (!canvas->active(&info)) {
    MessageBoxW(frame, L"请先打开律表工程中的一张胶片。", L"时间轴", MB_OK);
    return;
  }
  WCHAR exe[MAX_PATH], command[3 * MAX_PATH];
  DWORD length = GetModuleFileNameW(module, exe, MAX_PATH);
  if (!length || length >= MAX_PATH)
    return;
  WCHAR* slash = wcsrchr(exe, L'\\');
  if (!slash || (slash - exe) + 21 >= MAX_PATH)
    return;
  wcscpy(slash + 1, L"timeline-panel.exe");
  RECT area;
  GetClientRect(frame, &area);
  int width = min(area.right, (flags & 1) ? 320 : 820);
  int height = min(area.bottom, (flags & 1) ? 620 : 320);
  closing=FALSE;
  POINT origin = {0, 0};
  ClientToScreen(frame, &origin);
  shell = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT, shell_class,
                          L"时间轴",
                          WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU |
                              WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                          origin.x + max(0, (area.right - width) / 2),
                          origin.y + max(0, area.bottom - height - 30), width,
                          height, frame, NULL, module, NULL);
  if (!shell)
    return;
  SetWindowPos(shell, HWND_TOP, 0, 0, 0, 0,
               SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
  swprintf(command, ARRAYSIZE(command), L"\"%ls\" %u %u \"%ls\" %u", exe,
           (UINT)(UINT_PTR)receiver, (UINT)(UINT_PTR)shell, info.active,
           flags & 1);
  wcscpy(launch.exe, exe);
  wcscpy(launch.command, command);
  launch.child = NULL;
  launch.pid = 0;
  launching = CreateThread(NULL, 0, start_panel, &launch, 0, NULL);
  if (!launching) {
    DestroyWindow(shell);
    shell = NULL;
    return;
  }
  session = info.id;
  playback_timer = SetTimer(receiver, 1, 25, NULL);
  head = tail = 0;
  timeline->cache_limit(session, 0);
}
static DWORD WINAPI read_window(void) {
  return window_key;
}
static BOOL WINAPI save_window(DWORD k) {
  if (!valid(k) || !pref_set(L"TimelineWindowChord", k))
    return FALSE;
  window_key = k;
  return TRUE;
}
static BOOL WINAPI toggle_shortcut(const MSG* msg) {
  if (!frame || !IsWindowEnabled(frame) || (!child && !recent_canvas()))
    return FALSE;
  if (!(msg->lParam & (1u << 30)))
    toggle();
  return TRUE;
}
static void update_window_item(HMENU menu) {
  WCHAR caption[100] = L"时间轴", key_name[48];
  UINT scan = MapVirtualKeyW(LOBYTE(window_key), MAPVK_VK_TO_VSC_EX);
  if (window_key && GetKeyNameTextW(((scan & 255) << 16) |
                                        ((scan >> 8) == 0xe0 ? 1 << 24 : 0),
                                    key_name, 48)) {
    wcscat(caption, L"\t");
    if (window_key & 256)
      wcscat(caption, L"Ctrl+");
    if (window_key & 512)
      wcscat(caption, L"Shift+");
    if (window_key & 1024)
      wcscat(caption, L"Alt+");
    wcscat(caption, key_name);
  }
  UINT style = MF_BYCOMMAND | MF_STRING | (child ? MF_CHECKED : MF_UNCHECKED);
  if (!child && !recent_canvas())
    style |= MF_GRAYED;
  // Stylos disables unknown commands while preparing each popup.
  if (GetMenuState(menu, Menu, MF_BYCOMMAND) == (UINT)-1)
    InsertMenuW(menu, 0x9cf5, style, Menu, caption);
  else
    ModifyMenuW(menu, Menu, style, Menu, caption);
}
static LRESULT CALLBACK frame_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                   UINT_PTR id, DWORD_PTR data) {
  if (m == WM_COMMAND && !lp && LOWORD(wp) == Menu) {
    toggle();
    return 0;
  }
  LRESULT r = DefSubclassProc(w, m, wp, lp);
  if (m == WM_INITMENUPOPUP) {
    HMENU menu = (HMENU)wp;
    if (GetMenuState(menu, 0x9cf5, MF_BYCOMMAND) != (UINT)-1) {
      update_window_item(menu);
    }
  }
  return r;
}
static BOOL CALLBACK find_frame(HWND w, LPARAM unused) {
  WCHAR cls[40];
  GetClassNameW(w, cls, 40);
  if (!wcscmp(cls, L"DrawFrameWnd") &&
      SetWindowSubclass(w, frame_proc, Menu, 0)) {
    frame = w;
    return FALSE;
  }
  return TRUE;
}
static void finish_launch(void) {
  if (!launching || WaitForSingleObject(launching, 0) != WAIT_OBJECT_0)
    return;
  CloseHandle(launching);
  launching = NULL;
  pid = launch.pid;
  child = launch.child;
  if (!child) {
    if (playback_timer)
      KillTimer(receiver, playback_timer);
    playback_timer = session = 0;
    DestroyWindow(shell);
    shell = NULL;
    MessageBoxW(frame, L"无法启动 x64 时间轴面板。", L"时间轴", MB_ICONERROR);
  }
}
static void CALLBACK tick(HWND w, UINT m, UINT_PTR id, DWORD now) {
  if (!frame)
    EnumThreadWindows(GetCurrentThreadId(), find_frame, 0);
  finish_launch();
  if (child && !playback_timer && canvas->active(NULL) == session)
    exposure_tick();
  if (child && WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
    CloseHandle(child);
    child = NULL;
    panel = NULL;
    if (shell)
      DestroyWindow(shell);
    shell = NULL;
    if (playback_timer) {
      KillTimer(receiver, playback_timer);
      playback_timer = 0;
    }
    close_exposures();
    timeline->cache_limit(0, 0);
    timeline->onions(session, NULL, 0, FALSE);
    session = 0;
  }
}
static const WCHAR* labels[] = {L"竖版时间轴", L"竖版快速滑杆居左",
                                L"只显示 1 + 6N 帧号", L"允许修改律表",
                                L"洋葱皮透明度随距离指数衰减"};
static HWND WINAPI settings(HWND parent, RECT area) {
  HWND w = page_window(parent, area);
  for (int i = 0; i < 5; ++i) {
    setting_control(w, L"BUTTON", labels[i], BS_AUTOCHECKBOX, 100 + i, 8,
                    6 + 25 * i, 280, 23);
    CheckDlgButton(w, 100 + i, flags & (1 << i) ? BST_CHECKED : BST_UNCHECKED);
  }
  const WCHAR* fields[] = {L"不透明度 (0–255)", L"前张颜色 (RRGGBB)",
                           L"后张颜色 (RRGGBB)"};
  unsigned values[] = {alpha, previous_color, next_color};
  for (int i = 0; i < 3; ++i) {
    WCHAR value[16];
    swprintf(value, 16, i ? L"%06X" : L"%u", values[i]);
    setting_control(w, L"STATIC", fields[i], 0, 0, 8, 138 + i * 26, 155, 22);
    setting_control(w, L"EDIT", value, WS_BORDER | WS_TABSTOP, 110 + i, 165,
                    135 + i * 26, 80, 23);
  }
  setting_control(w, L"STATIC", L"每侧额外洋葱皮上限", 0, 0, 8, 241, 160, 22);
  HWND choices = setting_control(w, L"COMBOBOX", NULL,
                                 CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                 114, 175, 238, 70, 90);
  for (unsigned i = 3; i <= 5; i++) {
    WCHAR n[2] = {(WCHAR)(L'0' + i), 0};
    SendMessageW(choices, CB_ADDSTRING, 0, (LPARAM)n);
  }
  SendMessageW(choices, CB_SETCURSEL, extra_limit - 3, 0);
  setting_control(w, L"BUTTON", L"加载整条时间轴（所有律表轨道）",
                  BS_AUTOCHECKBOX, 115, 8, 269, 300, 23);
  CheckDlgButton(w, 115, (flags & 32) ? BST_CHECKED : BST_UNCHECKED);
  return w;
}
static void WINAPI apply_settings(HWND w) {
  LRESULT choice = SendDlgItemMessageW(w, 114, CB_GETCURSEL, 0, 0);
  if (choice >= 0 && choice <= 2) {
    extra_limit = (unsigned)choice + 3;
    pref_set(L"TimelineExtraLimit", extra_limit);
  }
  flags = IsDlgButtonChecked(w, 115) == BST_CHECKED ? 32 : 0;
  for (int i = 0; i < 5; ++i)
    if (IsDlgButtonChecked(w, 100 + i) == BST_CHECKED)
      flags |= 1 << i;
  pref_set(L"TimelineFlags", flags);
  unsigned* values[] = {&alpha, &previous_color, &next_color};
  const WCHAR* keys[] = {L"TimelineAlpha", L"TimelinePreviousColor",
                         L"TimelineNextColor"};
  for (int i = 0; i < 3; ++i) {
    WCHAR buf[16], *end;
    GetDlgItemTextW(w, 110 + i, buf, 16);
    unsigned long v = wcstoul(buf, &end, i ? 16 : 10);
    if (*buf && !*end && v <= (i ? 0xffffff : 255)) {
      *values[i] = v;
      pref_set(keys[i], v);
    }
  }
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || h->abi != RETAS_PLUGIN_ABI || p->size < sizeof(*p))
    return FALSE;
  host = h;
  canvas = h->service(RETAS_CEL_CANVAS);
  timeline = h->service(RETAS_TIMELINE_CANVAS);
  select_timeline_row = h->service(RETAS_TIMELINE_SELECT);
  registered = h->service(RETAS_TIMELINE_ON_TABLE);
  planes = h->service(RETAS_EXPOSURE_PLANES);
  current_sheet = h->service(RETAS_EXPOSURE_SHEET);
  if (!canvas || !timeline || !select_timeline_row || !planes || !registered ||
      !current_sheet || !h->service(RETAS_CEL_PREVIEW_SOURCE))
    return FALSE;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)toggle, &module))
    return FALSE;
  WNDCLASSW palette = {.lpfnWndProc = shell_proc,
                       .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1),
                       .lpszClassName = shell_class,
                       .hInstance = module,
                       .hCursor = LoadCursorW(NULL, IDC_ARROW)};
  if (!RegisterClassW(&palette))
    return FALSE;
  extra_limit = pref_get(L"TimelineExtraLimit", 3);
  if (extra_limit < 3 || extra_limit > 5)
    extra_limit = 3;
  WNDCLASSW wc = {.lpfnWndProc = receive,
                  .lpszClassName = L"RetasTimelineBridge",
                  .hInstance = GetModuleHandleW(NULL)};
  if (!RegisterClassW(&wc)) {
    UnregisterClassW(shell_class, module);
    return FALSE;
  }
  receiver = CreateWindowExW(0, wc.lpszClassName, NULL, 0, 0, 0, 0, 0,
                             HWND_MESSAGE, NULL, wc.hInstance, NULL);
  if (!receiver || !SetTimer(NULL, 0, 200, tick)) {
    if (receiver)
      DestroyWindow(receiver);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    UnregisterClassW(shell_class, module);
    return FALSE;
  }
  flags = pref_get(L"TimelineFlags", 0);
  alpha = min(255, pref_get(L"TimelineAlpha", 96));
  previous_color = pref_get(L"TimelinePreviousColor", 0x22aa55);
  next_color = pref_get(L"TimelineNextColor", 0x378be6);
  timeline->install_step(step);
  p->create_page = settings;
  p->accept_page = apply_settings;
  in_key = pref_get(L"TimelineIn", DefaultIn);
  out_key = pref_get(L"TimelineOut", DefaultOut);
  const RetasShortcuts* keys = h->service(RETAS_SHORTCUT_SERVICE);
  if (keys) {
    window_key = pref_get(L"TimelineWindowChord", VK_F7);
    RetasToolShortcut window = {Menu,  L"显示／隐藏时间轴", read_window,
                                valid, save_window,         VK_F7};
    if (!keys->control(&window, toggle_shortcut))
      window_key = 0;
    RetasToolShortcut a = {
        Menu + 1, L"时间轴：设为首帧", read_in, valid, save_in, DefaultIn};
    RetasToolShortcut b = {Menu + 2, L"时间轴：设为尾帧", read_out, valid,
                           save_out, DefaultOut};
    keys->control(&a, mark_in);
    keys->control(&b, mark_out);
  }
  return TRUE;
}
