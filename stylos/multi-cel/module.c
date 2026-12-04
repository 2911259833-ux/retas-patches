#define UNICODE
#ifndef _WINDOWS_
#include <windows.h>
#endif
#include <commctrl.h>
#include <stdint.h>

#include "../../retas-devkit/plugin.h"
#include "../canvas-light-table/light_table.h"
#include "browser.h"
#include "display.h"
#include "host_calls.h"
#include "panel.h"
#include "preferences.h"
#include "session.h"

static Paths pending_open;
static BOOL opening_new, busy;
enum { FilmWindowCommand = 0x73f0, NativeLightWindowCommand = 0x9cf5 };
static DWORD window_chord;
static const RetasShortcutsV2* shortcuts;
static BOOL shortcut_ready;
static LRESULT CALLBACK canvas_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
  Canvas* c = (Canvas*)data;
  if (m == repaint_message && wp == c->info.id) {
    c->repaint_pending = FALSE;
    if (!c->switching) {
      refresh_canvas(c);
    }
    return 0;
  }
  if ((m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) || m == WM_POINTERUPDATE) {
    c->last_input = GetTickCount();
  }
  if (m == WM_NCDESTROY) {
    RemoveWindowSubclass(w, canvas_proc, id);
    if (exposure.owner == c->info.id) set_exposure(0,0,0,NULL,NULL,NULL);
    if (onion_owner == c->info.id) set_onions(0, NULL, 0, FALSE);
    Canvas** link = &canvases;
    while (*link && *link != c) {
      link = &(*link)->next;
    }
    if (*link) {
      *link = c->next;
    }
    if (shown == c->info.id) {
      cancel_drag(panel);
      shown = 0;
    }
    for (CelRow* r = c->rows; r;) {
      CelRow* next = r->next;
      discard(c, r);
      free(r);
      r = next;
    }
    while (c->retired) release_retired(c);
    dispose(c->last_reference);
    free(c);
  }
  return DefSubclassProc(w, m, wp, lp);
}
static Canvas* attach(HWND w) {
  Canvas* c = by_window(w);
  if (c) {
    return c;
  }
  BYTE* window = cel_window(w);
  WCHAR path[MAX_PATH];
  if (!cel_path(window, path) || !canvas_file(path)) {
    return NULL;
  }
  c = calloc(1, sizeof(*c));
  if (!c) {
    return NULL;
  }
  c->info.id = ++next_id;
  c->info.window = w;
  if (!SetWindowSubclass(w, canvas_proc, (UINT_PTR)canvas_proc, (DWORD_PTR)c)) {
    free(c);
    return NULL;
  }
  c->next = canvases;
  canvases = c;
  if (opening_new && pending_open.count) {
    c->info.fixed = pending_open.count > 1;
    append_selection(c, &pending_open);
  }
  add_row(c->info.id, path, CelManual);
  CelRow* r = find_row(c, path);
  if (r) {
    primary(c, r);
  }
  return c;
}
static void sync_canvas(void);
static LRESULT CALLBACK mdi_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                 UINT_PTR id, DWORD_PTR data) {
  LRESULT result = DefSubclassProc(w, msg, wp, lp);
  if (msg == WM_MDICREATE && result) {
    attach((HWND)result);
  } else if (msg == WM_MDIACTIVATE && panel && !busy) {
    busy = TRUE;
    sync_canvas();
    busy = FALSE;
  }
  return result;
}
static void connect_mdi(void) {
  if (mdi || !frame) {
    return;
  }
  mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  if (!mdi) {
    return;
  }
  SetWindowSubclass(mdi, mdi_proc, (UINT_PTR)mdi_proc, 0);
  HWND first = GetWindow(mdi, GW_CHILD);
  for (HWND w = first ? GetWindow(first, GW_HWNDLAST) : NULL; w;
       w = GetWindow(w, GW_HWNDPREV)) {
    attach(w);
  }
}
static BOOL CALLBACK discover_frame(HWND w, LPARAM ptr) {
  WCHAR cls[32];
  GetClassNameW(w, cls, 32);
  if (wcscmp(cls, L"DrawFrameWnd")) {
    return TRUE;
  }
  *(HWND*)ptr = w;
  return FALSE;
}
static void sync_canvas(void) {
  if (!mdi) {
    return;
  }
  HWND w = (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0);
  Canvas* c = attach(w);
  if (!c) {
    if (shown) {
      cancel_drag(panel);
      shown = 0;
      InvalidateRect(panel, NULL, FALSE);
    }
    return;
  }
  if (!panel) {
    create_panel();
  }
  if (shown != c->info.id) {
    cancel_drag(panel);
    shown = c->info.id;
    if (film) {
      *(int*)(film + 0x130) = 0;
    }
    reveal_primary(c);
    InvalidateRect(panel, NULL, FALSE);
  }
  if (c->switching) {
    return;
  }
  refresh_panel();
  update_registered(c);
  WCHAR current[MAX_PATH];
  if (cel_path(cel_window(w), current) && _wcsicmp(c->info.active, current)) {
    add_row(c->info.id, current, CelManual);
    CelRow* r = find_row(c, current);
    if (r) {
      primary(c, r);
    }
  }
  if (c->pending[0] && !GetCapture()) {
    WCHAR path[MAX_PATH];
    wcscpy(path, c->pending);
    c->pending[0] = 0;
    BOOL single = c->pending_single;
    c->pending_single = FALSE;
    if (select_row(c->info.id, path) && single) {
      single_selection(c, c->primary);
    }
  }
}
static BOOL toggle_panel(void) {
  if (!frame) {
    return FALSE;
  }
  if (!panel) {
    create_panel();
  } else {
    ShowWindow(panel, IsWindowVisible(panel) ? SW_HIDE : SW_SHOWNOACTIVATE);
  }
  if (panel && IsWindowVisible(panel)) {
    refresh_panel();
    InvalidateRect(panel, NULL, FALSE);
  }
  return panel != NULL;
}
static BOOL WINAPI invoke_window_key(const MSG* msg) {
  return (msg->lParam & (1UL << 30)) || toggle_panel();
}
static DWORD WINAPI read_window_key(void) { return window_chord; }
static BOOL WINAPI valid_window_key(DWORD chord) {
  return !chord || (chord <= 0x7ff && LOBYTE(chord) >= 8 &&
                    LOBYTE(chord) != VK_CONTROL && LOBYTE(chord) != VK_MENU &&
                    LOBYTE(chord) != VK_SHIFT);
}
static BOOL WINAPI save_window_key(DWORD chord) {
  if (!valid_window_key(chord) || !pref_set(L"WindowChord", chord)) {
    return FALSE;
  }
  window_chord = chord;
  return TRUE;
}
static void transfer_default_window_key(void) {
  if (shortcut_ready || !shortcuts || window_chord != VK_F6) {
    return;
  }
  RetasKeyOwner owner;
  RetasKeyStatus status = shortcuts->query(RETAS_KEYS_LIVE, FilmWindowCommand,
                                          VK_F6, &owner);
  if (status == RETAS_KEY_UNAVAILABLE) {
    return;
  }
  shortcut_ready = TRUE;
  if (status != RETAS_KEY_OCCUPIED) {
    return;
  }
  if (owner.kind != RETAS_KEY_COMMAND || owner.id != NativeLightWindowCommand) {
    // A custom F6 belongs to its existing owner. Keep the film command
    // available as an unassigned control in the editor.
    window_chord = 0;
    return;
  }
  BYTE* app = *(BYTE**)(image + 0x7095c8);
  BYTE* bindings = *(BYTE**)(app + 0x80);
  // Release only the original palette's unmodified factory F6. The control
  // service handles dispatch and the shortcut editor handles later assignments.
  BYTE* binding = ((BYTE* (CELCALL*)(void*, WORD, WORD))(image + 0x18d20))(
      bindings, VK_F6, 0);
  if (binding && *(UINT*)binding == NativeLightWindowCommand) {
    *(WORD*)(binding + 4) = 0;
    ((void(CELCALL*)(void*))(image + 0x19d50))(bindings);
  }
}
static void update_window_menu(HMENU menu) {
  if (!menu || GetMenuState(menu, NativeLightWindowCommand, MF_BYCOMMAND) == (UINT)-1) {
    return;
  }
  WCHAR caption[100] = L"胶片图层";
  if (window_chord) {
    WCHAR key[48];
    UINT scan = MapVirtualKeyW(LOBYTE(window_chord), MAPVK_VK_TO_VSC_EX);
    if (GetKeyNameTextW(((scan & 255) << 16) | ((scan >> 8) == 0xe0 ? 1 << 24 : 0), key, ARRAYSIZE(key))) {
      wcscat(caption, L"\t");
      if (window_chord & 256) wcscat(caption, L"Ctrl+");
      if (window_chord & 512) wcscat(caption, L"Shift+");
      if (window_chord & 1024) wcscat(caption, L"Alt+");
      wcscat(caption, key);
    }
  }
  UINT flags = MF_STRING | (panel && IsWindowVisible(panel) ? MF_CHECKED : 0);
  if (GetMenuState(menu, FilmWindowCommand, MF_BYCOMMAND) == (UINT)-1) {
    InsertMenuW(menu, NativeLightWindowCommand, MF_BYCOMMAND | flags,
                FilmWindowCommand, caption);
  } else {
    ModifyMenuW(menu, FilmWindowCommand, MF_BYCOMMAND | flags, FilmWindowCommand, caption);
  }
}
static LRESULT CALLBACK frame_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                   UINT_PTR id, DWORD_PTR data) {
  if (m == WM_COMMAND && !lp && LOWORD(wp) == FilmWindowCommand) {
    toggle_panel();
    return 0;
  }
  LRESULT result = DefSubclassProc(w, m, wp, lp);
  if (m == WM_INITMENUPOPUP && !HIWORD(lp)) {
    update_window_menu((HMENU)wp);
  }
  return result;
}
static LRESULT CALLBACK browser_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR,
                                     DWORD_PTR);
static void CALLBACK tick(HWND unused, UINT msg, UINT_PTR id, DWORD time) {
  if (busy) {
    return;
  }
  busy = TRUE;
  if (!frame) {
    EnumThreadWindows(GetCurrentThreadId(), discover_frame, (LPARAM)&frame);
    if (frame) {
      connect_mdi();
      SetWindowSubclass(frame, frame_proc, (UINT_PTR)frame_proc, 0);
      HMENU menu = GetMenu(frame);
      for (int i = 0; menu && i < GetMenuItemCount(menu); ++i) {
        update_window_menu(GetSubMenu(menu, i));
      }
    }
  }
  transfer_default_window_key();
  connect_mdi();
  HWND browser = browser_window(preview_control());
  if (browser) {
    SetWindowSubclass(browser, browser_proc, (UINT_PTR)browser_proc, 0);
  }
  sync_canvas();
  finish_reference_drop(displayed());
  refresh_displays();
  busy = FALSE;
}
static int(CELCALL* dispatch_preview)(BYTE*, int);
static int CELCALL preview_command(BYTE* ctrl, int command) {
  enum { PreviewOpen = 0x2aff, PreviewNewWindow = 0x2b00 };
  if ((command != PreviewOpen && command != PreviewNewWindow) || opening_new) {
    return dispatch_preview(ctrl, command);
  }
  Paths paths = {0};
  if (!browser_selection(ctrl, &paths)) {
    free(paths.path);
    return dispatch_preview(ctrl, command);
  }
  unsigned focus = 0;
  int group = *(int*)(ctrl + 0xb0), index = *(int*)(ctrl + 0xb4);
  if (group >= 0 && group < *(int*)(ctrl + 0x1b8) && index >= 0) {
    BYTE* folder = *(BYTE**)((*(BYTE***)(ctrl + 0x1a0))[group] + 4);
    typedef BYTE*(CELCALL * Entry)(BYTE*, int);
    BYTE* item = folder ? ((Entry)(image + 0x9c150))(folder, index) : NULL;
    WCHAR path[MAX_PATH];
    if (item && browser_path(folder, item, path)) {
      for (unsigned i = 0; i < paths.count; ++i) {
        if (!_wcsicmp(path, paths.path[i])) {
          focus = i;
        }
      }
    }
  }
  Paths single = {0};
  if (!append_path(&single, paths.path[focus])) {
    free(paths.path);
    return 0;
  }
  // Native Open iterates every selected cell. Open the focus item once and
  // attach the stable copy of the entire selection to that one MDI child.
  if (paths.count > 1 && !choose_browser_rows(ctrl, &single)) {
    free(paths.path);
    free(single.path);
    return 0;
  }
  pending_open = paths;
  opening_new = TRUE;
  HWND existing = NULL;
  for (Canvas* e = canvases; e; e = e->next) {
    if (!_wcsicmp(e->info.active, paths.path[focus])) {
      existing = e->info.window;
      break;
    }
  }
  int result =
      dispatch_preview(ctrl, paths.count > 1 ? PreviewNewWindow : command);
  HWND opened = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  if (existing && by_window(opened) &&
      (command == PreviewNewWindow || paths.count > 1)) {
    WCHAR current[MAX_PATH];
    if (cel_path(cel_window(opened), current) &&
        !_wcsicmp(current, paths.path[focus])) {
      SendMessageW(frame, WM_COMMAND, 0x9ce8, 0);  // Window > New Cel Window
    }
  }
  sync_canvas();
  Canvas* c = find_canvas(active_info(NULL));
  if (c && !_wcsicmp(c->info.active, paths.path[focus])) {
    append_selection(c, &paths);
    if (paths.count > 1) {
      c->info.fixed = TRUE;
    }
  }
  opening_new = FALSE;
  pending_open = (Paths){0};
  if (paths.count > 1) {
    choose_browser_rows(ctrl, &paths);
  }
  free(single.path);
  free(paths.path);
  return result;
}
static LRESULT CALLBACK browser_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR data) {
  static Paths before_click;
  static HWND click_owner;
  static LPARAM click_point;
  static DWORD click_time;
  if (msg == WM_NCDESTROY && click_owner == w) {
    free(before_click.path);
    before_click = (Paths){0};
    click_owner = NULL;
  }
  if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && mdi) {
    BYTE* palette = (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA);
    BYTE* ctrl = palette ? *(BYTE**)(palette + 0xdc) : NULL;
    if (msg == WM_LBUTTONDOWN) {
      free(before_click.path);
      before_click = (Paths){0};
      click_owner = NULL;
    }
    if (ctrl && *(BYTE**)ctrl == image + 0x5da25c) {
      DWORD hit[9] = {0};
      ((void(CELCALL*)(BYTE*, int, int, DWORD*))(image + 0x937c0))(
          ctrl, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), hit);
      if ((hit[0] & 0x10) && hit[1] < *(DWORD*)(ctrl + 0x1b8)) {
        if (msg == WM_LBUTTONDOWN && !(wp & (MK_CONTROL | MK_SHIFT))) {
          BYTE* group = *(BYTE**)((*(BYTE***)(ctrl + 0x1a0))[hit[1]] + 4);
          BYTE* entry =
              group ? ((BYTE * (CELCALL*)(BYTE*, int))(image + 0x9c150))(group,
                                                                         hit[3])
                    : NULL;
          WCHAR path[MAX_PATH];
          if (entry && browser_path(group, entry, path) &&
              browser_selection(ctrl, &before_click) &&
              before_click.count > 1) {
            for (unsigned k = 0; k < before_click.count; ++k) {
              if (!_wcsicmp(before_click.path[k], path)) {
                click_owner = w;
                click_point = lp;
                click_time = GetMessageTime();
                break;
              }
            }
          }
        } else if (msg == WM_LBUTTONDBLCLK) {
          BOOL preserved =
              click_owner == w &&
              (DWORD)(GetMessageTime() - click_time) <= GetDoubleClickTime() &&
              abs(GET_X_LPARAM(lp) - GET_X_LPARAM(click_point)) <=
                  GetSystemMetrics(SM_CXDOUBLECLK) &&
              abs(GET_Y_LPARAM(lp) - GET_Y_LPARAM(click_point)) <=
                  GetSystemMetrics(SM_CYDOUBLECLK);
          Paths current = {0};
          Paths* selected = preserved ? &before_click : &current;
          BOOL ok = preserved || browser_selection(ctrl, &current);
          if (ok) {
            if (canvases) {
              append_selection(canvases, selected);
              if (preserved) {
                choose_browser_rows(ctrl, selected);
              }
            } else if (!preserved || choose_browser_rows(ctrl, selected)) {
              preview_command(ctrl, 0x2aff);
            }
          }
          free(current.path);
          free(before_click.path);
          before_click = (Paths){0};
          click_owner = NULL;
          if (ok) {
            return 0;
          }
        }
      }
    }
  }
  return DefSubclassProc(w, msg, wp, lp);
}
// The host translates Delete as a drawing accelerator before DispatchMessage.
static void WINAPI panel_keys(MSG* msg) {
  if (drag.canvas && msg->message == WM_KEYDOWN &&
      (msg->wParam == VK_ESCAPE || msg->wParam == VK_DELETE)) {
    cancel_drag(panel);
    msg->message = WM_NULL;
    return;
  }
  if (panel && msg->hwnd != GetDlgItem(panel, 104) &&
      GetFocus() != GetDlgItem(panel, 104) &&
      (msg->hwnd == panel || IsChild(panel, msg->hwnd)) &&
      (GetFocus() == panel || IsChild(panel, GetFocus())) &&
      msg->message == WM_KEYDOWN && msg->wParam == VK_DELETE) {
    if (!(msg->lParam & (1UL << 30))) {
      remove_selection(displayed());
    }
    msg->message = WM_NULL;
  }
}
static BOOL WINAPI select_ordinal(DWORD id, unsigned index) {
  Canvas* c = find_canvas(id);
  if (!c || c->info.inspecting) {
    return FALSE;
  }
  for (CelRow* r = c->rows; r; r = r->next) {
    if (ordinary(r) && index-- == 0) {
      if (select_row(id, r->path)) {
        single_selection(c, r);
        return TRUE;
      }
      if (c->pending[0] && !_wcsicmp(c->pending, r->path)) {
        c->pending_single = TRUE;
        return TRUE;
      }
      return FALSE;
    }
  }
  return FALSE;
}
static HWND WINAPI settings(HWND parent, RECT area) {
  HWND page = page_window(parent, area);
  const WCHAR* names[] = {L"显示多张胶片（眼睛列）",
                          L"登记到透光台后临时隐藏同张胶片",
                          L"切换编辑胶片前自动保存"};
  BOOL flags[] = {overlay, hide_registered, autosave};
  for (int i = 0; i < 3; ++i) {
    setting_control(page, L"BUTTON", names[i], BS_AUTOCHECKBOX | WS_TABSTOP,
                    101 + i, 8, 8 + 27 * i, 265, 23);
    CheckDlgButton(page, 101 + i, flags[i] ? BST_CHECKED : BST_UNCHECKED);
  }
  return page;
}
static void WINAPI accept_settings(HWND page) {
  overlay = IsDlgButtonChecked(page, 101) == BST_CHECKED;
  hide_registered = IsDlgButtonChecked(page, 102) == BST_CHECKED;
  autosave = IsDlgButtonChecked(page, 103) == BST_CHECKED;
  pref_set(L"Overlay", overlay);
  pref_set(L"HideRegistered", hide_registered);
  pref_set(L"AutoSave", autosave);
  for (Canvas* c = canvases; c; c = c->next) {
    changed(c);
    refresh_canvas(c);
  }
}
static BOOL exchange(void** slot, void* original, void* next) {
  DWORD old;
  if (*slot != original ||
      !VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) {
    return FALSE;
  }
  void* prior = InterlockedCompareExchangePointer(slot, next, original);
  VirtualProtect(slot, sizeof(*slot), old, &old);
  return prior == original;
}
// CCelDocument broadcasts layer/display edits to its native views here.
// A visible source may belong to a different canvas from its reference.
typedef void(CELCALL* UpdateViews)(BYTE*, void*, DWORD, void*);
static UpdateViews original_update;
static void CELCALL document_changed(BYTE* doc, void* sender, DWORD flags,
                                     void* detail) {
  for (Canvas* c = canvases; c; c = c->next) {
    if (cel_doc(cel_window(c->info.window)) == doc) {
      ++c->stroke_revision;
    }
  }
  original_update(doc, sender, flags, detail);
}
static BOOL WINAPI select_timeline_cel(DWORD id, const WCHAR* path,
                                       HWND palette) {
  BOOL ok = select_from_palette(id, path, palette);
  Canvas* c = find_canvas(id);
  if (c && ok) {
    single_selection(c, c->primary);
  } else if (c && *c->pending && !_wcsicmp(c->pending, path)) {
    c->pending_single = TRUE;
  }
  return ok;
}
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->size < sizeof(*plugin) || !native_init()) {
    return FALSE;
  }
  panel_host = host;
  step_services = host;
  repaint_message = RegisterWindowMessageW(L"Retas.MultiCel.Refresh");
  if (!repaint_message) {
    return FALSE;
  }
  original_track = (TrackRCMenu)GetProcAddress(
      GetModuleHandleW(L"rcwCmn.dll"),
      "?TrackPopupMenu@RCMenu@@QAEHUtagPOINT@@PAUHWND__@@HHH@Z");
  dispatch_preview = (void*)(image + 0x98cf0);
  void** track = (void**)(image + 0x5cfa04);
  void** dispatch = (void**)(image + 0x5da2b8);
  if (!original_track || !exchange(track, original_track, track_menu)) {
    return FALSE;
  }
  if (!exchange(dispatch, dispatch_preview, preview_command)) {
    exchange(track, track_menu, original_track);
    return FALSE;
  }
  const CelCall unit[] = {{0x678bb, 0x62200, unscaled_tile},
                          {0x68324, 0x62200, unscaled_tile},
                          {0xdea8e, 0x1fece0, load_palette_reference},
                          {0xdd58f, 0x1fece0, prepare_registered_row}};
  if (!register_calls(image, unit, ARRAYSIZE(unit))) {
    exchange(dispatch, preview_command, dispatch_preview);
    exchange(track, track_menu, original_track);
    return FALSE;
  }
  original_update = (UpdateViews)(image + 0x30ef0);
  void** update_slot = (void**)(image + 0x5d85f4 + 0x74);
  if (!exchange(update_slot, original_update, document_changed)) {
    for (size_t i = 0; i < ARRAYSIZE(unit); ++i) {
      replace_call(image, unit + i, FALSE);
    }
    exchange(dispatch, preview_command, dispatch_preview);
    exchange(track, track_menu, original_track);
    return FALSE;
  }
  UINT_PTR timer = SetTimer(NULL, 0, 150, tick);
  if (!timer || !host->provide(RETAS_CEL_CANVAS, (void*)&canvas_api)) {
    if (timer) {
      KillTimer(NULL, timer);
    }
    exchange(update_slot, document_changed, original_update);
    for (size_t i = 0; i < ARRAYSIZE(unit); ++i) {
      replace_call(image, unit + i, FALSE);
    }
    exchange(dispatch, preview_command, dispatch_preview);
    exchange(track, track_menu, original_track);
    return FALSE;
  }
  palette_thread = GetCurrentThreadId();
  void** open_slot = (void**)(image + 0x5d85f4 + 0x4c);
  native_open = (OpenCel)(image + 0x47c50);
  if (!exchange(open_slot, native_open, open_reference_document))
    native_open = NULL;
  const CelCall render_call = {0x1fee48, 0x40a10, render_native_row};
  if (host->service(RETAS_REFERENCE_RENDER) &&
      register_calls(image, &render_call, 1))
    renderer = host->service(RETAS_REFERENCE_RENDER);
  shortcuts = host->service(RETAS_SHORTCUT_SERVICE_V2);
  window_chord = pref_get(L"WindowChord", VK_F6);
  const RetasToolShortcut key = {FilmWindowCommand, L"显示／隐藏胶片图层窗口",
                                 read_window_key, valid_window_key, save_window_key, VK_F6};
  if (shortcuts && !shortcuts->registration.control(&key, invoke_window_key)) {
    shortcuts = NULL;
    window_chord = 0;
  }
  autosave = pref_get(L"AutoSave", 1) != 0;
  overlay = pref_get(L"Overlay", 0) != 0;
  hide_registered = pref_get(L"HideRegistered", 0) != 0;
  host->provide(RETAS_CEL_REFERENCE_STATE, (void*)reference_state);
  host->provide(RETAS_CEL_SELECT_ORDINAL, (void*)select_ordinal);
  host->provide(RETAS_PRELOAD_REFERENCE, (void*)preload_reference);
  host->provide(RETAS_CEL_SURFACE, (void*)render_with_dpi);
  host->provide(RETAS_TIMELINE_ON_TABLE,(void*)timeline_on_table);
  host->provide(RETAS_EXPOSURE_PLANES, (void*)set_exposure);
  host->provide(RETAS_TIMELINE_SELECT, (void*)select_timeline_cel);
  host->provide(RETAS_TIMELINE_CANVAS, (void*)&timeline_canvas);
  plugin->create_page = settings;
  plugin->accept_page = accept_settings;
  plugin->message = panel_keys;
  plugin->canvas_tile = display_tile;
  return TRUE;
}
