#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

#include "model.h"

enum { SettingsCommand = 0x6e75 };
static HINSTANCE module;
static BYTE* image;
static HWND frame;
static const WCHAR regpath[] = L"Software\\RETAS\\StylosModifiers";
static Profile live, draft;
static BOOL hasBrush, hasRotate, hasDragZoom, editing, freshProfile;
static DWORD editKey = 0x759;
typedef BYTE*(__thiscall* Method)(BYTE*);
typedef BYTE*(__thiscall* Lookup)(BYTE*, DWORD);
typedef BOOL(__thiscall* Eligible)(BYTE*, BYTE*);
typedef int(__cdecl* KeyQuery)(int);
static KeyQuery originalKey;
static BYTE* ptr(BYTE* p, int off) {
  return p ? *(BYTE**)(p + off) : NULL;
}
static DWORD num(BYTE* p, int off) {
  return p ? *(DWORD*)(p + off) : 0;
}
static BYTE* app(void) {
  return ptr(image, 0x7095c8);
}
static BOOL WINAPI space_enabled(void) {
  return uses_space(&live);
}
static UINT hand_for(const Profile* p) {
  return uses_space(p) && p->version != 1
             ? default_hand(p)
             : (num(ptr(app(), 0x7c), 0xc4) ? 8 : 1);
}
static DWORD active_effect(const Profile* p, DWORD tool, DWORD layer,
                           UINT mask) {
  return effect(p, tool, layer, mask, hand_for(p));
}
static const RetasHost* runtime;
static RetasInspectionModifiers inspection_mask;
static BOOL queried_inspection;
static UINT claimed(BYTE* view) {
  if (!queried_inspection) {
    inspection_mask = runtime->service(RETAS_INSPECTION_MODIFIERS);
    queried_inspection = TRUE;
  }
  return inspection_mask ? inspection_mask(view) : 0;
}
static HHOOK keyboardHook;
static UINT heldSpace;
static void track_space(const MSG* m) {
  if (m->wParam != VK_SPACE)
    return;
  if (m->message == WM_KEYUP || m->message == WM_SYSKEYUP)
    heldSpace = 0;
  if (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN)
    heldSpace = 8;
}
static LRESULT CALLBACK track_input(int code, WPARAM remove, LPARAM lp) {
  if (code == HC_ACTION && (remove & PM_REMOVE))
    track_space((const MSG*)lp);
  return CallNextHookEx(NULL, code, remove, lp);
}
static UINT WINAPI physical(void) {
  return heldSpace | (GetKeyState(VK_CONTROL) < 0) |
         ((GetKeyState(VK_SHIFT) < 0) << 1) |
         ((GetKeyState(VK_MENU) < 0) << 2) | ((GetKeyState(VK_SPACE) < 0) << 3);
}
static BYTE* manager(void) {
  return ptr(app(), 0x98);
}
static BYTE* current_tool(void) {
  BYTE* m = manager();
  if (!m || num(m, 0x28) >= num(m, 0x24))
    return NULL;
  BYTE* g = ptr(ptr(m, 0xc), 4 * num(m, 0x28));
  if (!g || num(g, 0x24) >= num(g, 0x20))
    return NULL;
  return ptr(ptr(g, 8), 4 * num(g, 0x24));
}
static BYTE* view_for(HWND canvas) {
  BYTE* window = (BYTE*)GetWindowLongPtrW(canvas, GWLP_USERDATA);
  WCHAR name[32];
  if (!canvas || !GetClassNameW(canvas, name, 32) ||
      wcscmp(name, L"CCelWindow"))
    return NULL;
  return window && ptr(window, 0) == image + 0x5d279c &&
                 (HWND)ptr(window, 4) == canvas
             ? ptr(window, 0x24)
             : NULL;
}
static BYTE* frame_view(void) {
  if (!frame)
    return NULL;
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  return mdi ? view_for((HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0)) : NULL;
}
static BYTE* active_view(void) {
  HWND foreground = GetForegroundWindow();
  if ((foreground ? foreground : GetActiveWindow()) != frame ||
      !IsWindowEnabled(frame))
    return NULL;
  return frame_view();
}
static BYTE* layer_of(BYTE* view) {
  BYTE* cel = ptr(view, 0xac);
  return cel ? ((Method)(image + 0x212af0))(cel + 0x230) : NULL;
}
static BYTE* WINAPI selected(BYTE* view) {
  return view ? current_tool() : NULL;
}
static const RetasLineTool* line_tool(void) {
  static const RetasLineTool* service;
  if (!service && runtime) service = runtime->service(RETAS_LINE_TOOL);
  return service;
}
static DWORD tool_id(BYTE* view) {
  const RetasLineTool* lines = line_tool();
  return lines && lines->active(view) ? RETAS_LINE_TOOL_ID : num(current_tool(), 0x10);
}
static DWORD WINAPI resolve(BYTE* view, UINT mask) {
  // The digit chord still resolves with its original modifiers. Every tool
  // consumer sees only the modifiers left available for the drawing gesture.
  if (view && !(mask & NumberRow))
    mask &= ~claimed(view);
  if (!view || !mask || mask > 31 || editing)
    return ModNative;
  DWORD a = active_effect(&live, tool_id(view),
                          num(layer_of(view), 0x24), mask);
  return (a == ModBrush && !hasBrush) || (a == ModRotate && !hasRotate) ||
                 (a == ModDragZoom && !hasDragZoom)
             ? ModNative
             : a;
}
static DWORD WINAPI flags(void) {
  return live.flags & BrushFlagMask;
}
static void WINAPI available(DWORD a) {
  if (a == ModBrush)
    hasBrush = TRUE;
  if (a == ModDragZoom)
    hasDragZoom = TRUE;
  if (a != ModRotate)
    return;
  hasRotate = TRUE;
  if (!freshProfile)
    return;
  DWORD old, n = sizeof old;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\StylosHoldRotate", L"Trigger",
                   RRF_RT_REG_DWORD, NULL, &old, &n) != ERROR_SUCCESS)
    return;
  UINT mask = old == 1 ? 1 : old == 2 ? 3 : 0;
  if (old == VK_SPACE)
    mask = 8;
  if ((old & ~0x7ffu) == 0x10000 && (!(old & 255) || (old & 255) == VK_SPACE))
    mask = ((old >> 8) & 7) | ((old & 255) == VK_SPACE ? 8 : 0);
  BOOL spaceHand = live.version == 1 ? num(ptr(app(), 0x7c), 0xc4) != 0
                                     : default_hand(&live) == 8;
  if (mask && !(mask == 8 && spaceHand)) {
    const DWORD priorTools[] = {Pen, 0x4c494e45, 0x43555256};
    for (UINT i = 0; i < ARRAYSIZE(priorTools); i++)
      live.rules[live.count++] = (Rule){priorTools[i], 0, mask, ModRotate};
  }
}
static BOOL line_gesture(DWORD action) {
  return action == ModLineDraw || action == ModLineToggle || action == ModLineDrawToggle;
}
// Existing canvas plugins (including hold-rotate) use a non-native result
// to redraw their native cursor. Only the line service owns these gestures.
static DWORD WINAPI resolve_native_cursor_action(BYTE* view, UINT mask) {
  DWORD action = resolve(view, mask);
  if (line_gesture(action)) {
    const RetasLineTool* owner = line_tool();
    if (owner && owner->active(view)) return ModNative;
  }
  return action;
}
static const RetasModifiers native_service = {resolve_native_cursor_action, flags, selected,
                                              available, physical};
static const RetasModifiers service = {resolve, flags, selected, available,
                                       physical};

/* Only the cel-view resolver is redirected. Its original hand resolver is
   still used for hand cursor bookkeeping and when the host owns the input. */
static BYTE* __fastcall canvas_tool(BYTE* m) {
  BYTE* view = active_view();
  DWORD a = resolve(view, physical());
  if (a > ModLineDrawToggle && a != RETAS_LINE_TOOL_ID && a != Hand && view && layer_of(view)) {
    BYTE* tool = ((Lookup)(image + 0x131e40))(m, a);
    if (tool && ((Eligible)ptr(ptr(tool, 0), 0x18))(tool, view))
      return tool;
  }
  return ((Method)(image + 0x132480))(m);
}
/* Native tool methods share RCKeyDown. Route its tool, hand, and light-table
   callers only. Other app windows and unrelated keyboard queries pass through.
 */
static int __cdecl canvas_key(int key) {
  uintptr_t site = (uintptr_t)__builtin_return_address(0) - (uintptr_t)image;
  BOOL lights = site == 0x6c7c6 || site == 0x6bf27;
  BOOL hand = site == 0x1324cd || site == 0x13161f;
  BOOL tool = site >= 0x134000 && site < 0x18b000;
  if (!(lights || hand || tool || site == 0x13164f) ||
      (key != VK_CONTROL && key != VK_SPACE && key != VK_SHIFT &&
       key != VK_MENU))
    return originalKey(key);
  BYTE* view = active_view();
  if (!view)
    return originalKey(key);
  UINT mask = physical();
  if (site == 0x6bf27) {
    /* The light-table preview can poll here before the thread dequeues
       the key-up. Use the host's own key reader for the release test. */
    mask = !!originalKey(VK_CONTROL) | ((!!originalKey(VK_SHIFT)) << 1) |
           ((!!originalKey(VK_MENU)) << 2) | ((!!originalKey(VK_SPACE)) << 3);
  }
  if (lights)
    return resolve(view, mask | NumberRow) == ModLights;
  unsigned used = claimed(view);
  unsigned bit = key == VK_MENU ? 4 : key == VK_CONTROL ? 1 : key == VK_SHIFT ? 2 : 8;
  if (used & bit) return 0;
  DWORD action = resolve(view, mask);
  if (!space_enabled() && (mask & 8) && !lights)
    return originalKey(key);
  if (hand)
    return action == Hand;
  /* The second native helper asks for whichever key is opposite the hand
     preference. Resolve its logical input using the migrated profile. */
  if (site == 0x13164f && space_enabled())
    key = default_hand(&live) == 8 ? VK_CONTROL : VK_SPACE;
  if (action == ModNative) {
    /* These native hover paths borrow Joint Line irrespective of layer. */
    if ((site == 0x13aa6b || site == 0x136e3e || site == 0x15719b ||
         site == 0x159dd2) &&
        num(layer_of(view), 0x24) != VectorDraw)
      return 0;
    return originalKey(key);
  }
  if (action == ModAuxCtrl)
    return key == VK_CONTROL;
  if (action == ModAuxShift)
    return key == VK_SHIFT;
  if (action == ModAuxAlt)
    return key == VK_MENU;
  if (action == ModAuxSpace)
    return key == VK_SPACE;
  return 0;
}
static BOOL install(void) {
  static const BYTE jump[] = {0xe9, 0x80, 0x89, 0x0d, 0};
  BYTE* site = image + 0x59afb;
  if (image != (BYTE*)0x400000 ||
      ((IMAGE_NT_HEADERS*)(image + ((IMAGE_DOS_HEADER*)image)->e_lfanew))
              ->FileHeader.TimeDateStamp != 0x512adba1 ||
      memcmp(site, jump, sizeof jump))
    return FALSE;
  KeyQuery* slot = (KeyQuery*)(image + 0x5d0260);
  DWORD oldSite, oldSlot, tmp;
  if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &oldSite))
    return FALSE;
  BOOL ok = VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &oldSlot);
  if (ok) {
    originalKey = *slot;
    *slot = canvas_key;
    DWORD relative = (DWORD)((uintptr_t)canvas_tool - (uintptr_t)(site + 5));
    memcpy(site + 1, &relative, 4);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    VirtualProtect(slot, sizeof(*slot), oldSlot, &tmp);
  }
  VirtualProtect(site, 5, oldSite, &tmp);
  return ok;
}
static BOOL save_profile(const Profile* p) {
  return RegSetKeyValueW(HKEY_CURRENT_USER, regpath, L"Profile", REG_BINARY, p,
                         (DWORD)PROFILE_SIZE(p)) == ERROR_SUCCESS;
}
static BOOL save_options(DWORD mask, DWORD value) {
  if (value & ~mask)
    return FALSE;
  DWORD previous = live.flags;
  live.flags = (previous & ~mask) | value;
  if (save_profile(&live))
    return TRUE;
  live.flags = previous;
  return FALSE;
}
static BOOL WINAPI save_brush_options(DWORD value) {
  return save_options(BrushFlagMask, value);
}
#include "editor.inc"

static INT_PTR CALLBACK space_page(HWND page, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_INITDIALOG) {
    CheckDlgButton(page, 150, space_enabled() ? BST_CHECKED : BST_UNCHECKED);
    return TRUE;
  }
  if (msg == WM_COMMAND && LOWORD(wp) == 150 && HIWORD(wp) == BN_CLICKED &&
      !IsDlgButtonChecked(page, 150)) {
    MessageBoxW(
        GetParent(page),
        L"建议先备份修饰键配置。关闭后，已有空格组合会保留，重新开启即可使用。",
        L"备份修饰键配置", MB_OK | MB_ICONINFORMATION);
    return TRUE;
  }
  return FALSE;
}
static void mark_hand_preference(HWND dialog);
static LRESULT CALLBACK preference_navigation(HWND w, UINT msg, WPARAM wp,
                                              LPARAM lp, UINT_PTR id,
                                              DWORD_PTR data) {
  BOOL selection = msg == WM_NOTIFY && lp &&
                   (((NMHDR*)lp)->code == TVN_SELCHANGEDW ||
                    ((NMHDR*)lp)->code == TVN_SELCHANGEDA);
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(w, preference_navigation, id);
  LRESULT result = DefSubclassProc(w, msg, wp, lp);
  if (selection)
    mark_hand_preference(w);
  return result;
}
static HWND WINAPI create_space_page(HWND parent, RECT area) {
  if (space_enabled()) {
    SetWindowSubclass(parent, preference_navigation, SettingsCommand, 0);
    mark_hand_preference(parent);
  }
  HWND page =
      CreateDialogParamW(module, MAKEINTRESOURCEW(103), parent, space_page, 0);
  if (page)
    SetWindowPos(page, NULL, area.left, area.top, area.right - area.left,
                 area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
  return page;
}
static void WINAPI accept_space_page(HWND page) {
  BOOL enabled = IsDlgButtonChecked(page, 150) == BST_CHECKED;
  if (enabled == space_enabled())
    return;
  if (!save_options(SpaceModifier, enabled ? SpaceModifier : 0))
    MessageBoxW(GetParent(page), L"无法保存空格键设置。", L"修饰键管理器",
                MB_ICONWARNING);
  heldSpace = 0;
}

/* The native Cel page inserts string 2369 at index 16 in list 1494. Keep
   the row and its state for the native OK handler and for later uninstall. */
enum { CelOptions = 1494, SpaceHandRow = 16 };
static LRESULT CALLBACK managed_hand_row(HWND page, UINT msg, WPARAM wp,
                                         LPARAM lp, UINT_PTR id,
                                         DWORD_PTR list) {
  if (msg == WM_NOTIFY && lp && ((NMHDR*)lp)->hwndFrom == (HWND)list) {
    NMLISTVIEW* n = (NMLISTVIEW*)lp;
    if (n->hdr.code == LVN_ITEMCHANGING && n->iItem == SpaceHandRow &&
        ((n->uOldState ^ n->uNewState) & LVIS_STATEIMAGEMASK))
      return TRUE;
    if (n->hdr.code == NM_CUSTOMDRAW) {
      NMLVCUSTOMDRAW* draw = (NMLVCUSTOMDRAW*)lp;
      LRESULT result = DefSubclassProc(page, msg, wp, lp);
      if (draw->nmcd.dwDrawStage == CDDS_PREPAINT)
        return result | CDRF_NOTIFYITEMDRAW;
      if (draw->nmcd.dwDrawStage == CDDS_ITEMPREPAINT &&
          draw->nmcd.dwItemSpec == SpaceHandRow)
        draw->clrText = GetSysColor(COLOR_GRAYTEXT);
      return result;
    }
  }
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(page, managed_hand_row, id);
  return DefSubclassProc(page, msg, wp, lp);
}
static void mark_hand_preference(HWND dialog) {
  if (!space_enabled() || !GetDlgItem(dialog, 1762) ||
      !GetDlgItem(dialog, 1763))
    return;
  HWND page = NULL;
  while ((page = FindWindowExW(dialog, page, L"#32770", NULL)) != NULL) {
    HWND list = GetDlgItem(page, CelOptions);
    if (!list)
      continue;
    WCHAR cls[32];
    if (GetClassNameW(list, cls, 32) && !wcscmp(cls, WC_LISTVIEWW) &&
        ListView_GetItemCount(list) == 17 &&
        SetWindowSubclass(page, managed_hand_row, CelOptions, (DWORD_PTR)list)) {
      WCHAR text[64];
      static WCHAR label[] = L"画布拖拽键已由“修饰键”设置接管";
      ListView_GetItemText(list, SpaceHandRow, 0, text, ARRAYSIZE(text));
      if (wcscmp(text, label))
        ListView_SetItemText(list, SpaceHandRow, 0, label);
    }
    return;
  }
}
static int find_menu(HMENU menu, HMENU* owner) {
  for (int i = 0; i < GetMenuItemCount(menu); i++) {
    if (GetMenuItemID(menu, i) == 40049) {
      *owner = menu;
      return i;
    }
    HMENU sub = GetSubMenu(menu, i);
    if (sub) {
      int n = find_menu(sub, owner);
      if (n >= 0)
        return n;
    }
  }
  return -1;
}
static void menu_entry(HWND w) {
  HMENU parent = NULL;
  int pos = find_menu(GetMenu(w), &parent);
  if (pos >= 0 &&
      GetMenuState(parent, SettingsCommand, MF_BYCOMMAND) == (UINT)-1)
    InsertMenuW(parent, pos + 1, MF_BYPOSITION | MF_STRING, SettingsCommand,
                L"修饰键…");
}
static LRESULT CALLBACK frame_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                   UINT_PTR id, DWORD_PTR data) {
  if ((msg == WM_ACTIVATEAPP && !wp) || msg == WM_NCDESTROY)
    heldSpace = 0;
  if (msg == WM_ENTERIDLE && wp == MSGF_DIALOGBOX)
    mark_hand_preference((HWND)lp);
  if (msg == WM_INITMENU)
    menu_entry(w);
  if (msg == WM_COMMAND && LOWORD(wp) == SettingsCommand && !lp) {
    if (!editing)
      open_editor(w);
    return 0;
  }
  if (msg == WM_NCDESTROY) {
    frame = NULL;
    RemoveWindowSubclass(w, frame_proc, id);
  }
  LRESULT r = DefSubclassProc(w, msg, wp, lp);
  if (msg == WM_INITMENUPOPUP)
    EnableMenuItem((HMENU)wp, SettingsCommand, MF_BYCOMMAND | MF_ENABLED);
  return r;
}
// The host can move the pen and dispatch strokes without repainting the
// transient tool cursor. Use the same native packet and cursor renderer as
// hold-rotate. Never enter a tool's drag or hover action to refresh an icon.
static HWND cursor_canvas, watched_canvas;
static BYTE* cursor_tool;
static void hide_tool_cursor(BYTE* tool) {
  BYTE* cursor = ptr(tool, 0x58);
  if (cursor)
    ((void(__thiscall*)(BYTE*))(image + 0x719b0))(cursor);
}
static BOOL refresh_managed_cursor(HWND w, BOOL force) {
  UINT mask = physical();
  if ((!mask && w != cursor_canvas) || GetCapture())
    return FALSE;
  BYTE* view = view_for(w);
  if (!view || view != active_view())
    return FALSE;
  POINT pt;
  if (!GetCursorPos(&pt))
    return FALSE;
  HWND hit = WindowFromPoint(pt);
  if (hit != w && !IsChild(w, hit))
    return FALSE;
  DWORD action = resolve(view, mask);
  RetasLineCursor line_cursor = (RetasLineCursor)runtime->service(RETAS_LINE_CURSOR);
  if (line_cursor && line_cursor(view)) {
    if (force || cursor_canvas == w) {
      // Stylos can leave its software brush outline at the last canvas packet.
      BYTE* selected_tool = current_tool();
      if (num(selected_tool, 0x10) == Pen) {
        HCURSOR pane_cursor = GetCursor();
        hide_tool_cursor(selected_tool);
        SetCursor(pane_cursor);
      }
    }
    cursor_canvas = NULL;
    cursor_tool = NULL;
    return TRUE;
  }
  if (action == ModRotate) {
    // Hold-rotate also knows about pending shapes and the eraser end of the
    // pen.
    cursor_canvas = NULL;
    cursor_tool = NULL;
    return FALSE;
  }
  if (action == ModNative && w != cursor_canvas)
    return FALSE;
  BYTE* tool = ((Method)(image + 0x59af0))(view);
  if (!tool)
    return FALSE;
  typedef struct {
    double axes[5];
    DWORD kind, reserved;
  } Packet;
  typedef Packet*(__cdecl * ReadMouse)(Packet*, BYTE*);
  typedef void(__thiscall * Cursor)(BYTE*, BYTE*, const Packet*);
  Packet packet;
  ((ReadMouse)(image + 0x1312e0))(&packet, view);
  if (force || w != cursor_canvas || tool != cursor_tool)
    *(DWORD*)(tool + 0x48) = UINT32_MAX;
  BYTE* selected_tool = current_tool();
  if (tool != selected_tool)
    hide_tool_cursor(selected_tool);
  ((Cursor)(image + 0x131920))(tool, view, &packet);
  cursor_canvas = action == ModNative ? NULL : w;
  cursor_tool = cursor_canvas ? tool : NULL;
  return TRUE;
}
static LRESULT CALLBACK cursor_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
  LRESULT result = DefSubclassProc(w, m, wp, lp);
  if (m == WM_SETCURSOR && LOWORD(lp) == HTCLIENT &&
      refresh_managed_cursor(w, TRUE))
    return TRUE;
  if (m == WM_MOUSEMOVE || m == WM_POINTERUPDATE || m == WM_CAPTURECHANGED)
    refresh_managed_cursor(w, FALSE);
  if (m == WM_NCDESTROY && watched_canvas == w) watched_canvas = NULL;
  if ((m == WM_NCDESTROY || m == WM_KILLFOCUS) && cursor_canvas == w) {
    cursor_canvas = NULL;
    cursor_tool = NULL;
  }
  return result;
}
static void WINAPI observe(MSG* msg) {
  if (live.version == 1) {
    BYTE* prefs = ptr(app(), 0x7c);
    if (prefs) {
      migrate_hand(&live, num(prefs, 0xc4) != 0);
      save_profile(&live);
    }
  }
  if (!keyboardHook)
    track_space(msg);
  BOOL key_change =
      (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN ||
       msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP) &&
      (msg->wParam == VK_CONTROL || msg->wParam == VK_SHIFT ||
       msg->wParam == VK_MENU || msg->wParam == VK_SPACE);
  if (key_change ||
      ((msg->message == WM_MOUSEMOVE || msg->message == WM_POINTERUPDATE) &&
       physical())) {
    HWND w = key_change ? GetFocus() : msg->hwnd;
    if (view_for(w)) {
      if (watched_canvas != w &&
          SetWindowSubclass(w, cursor_proc, (UINT_PTR)cursor_proc, 0))
        watched_canvas = w;
      if (key_change)
        refresh_managed_cursor(w, TRUE);
    }
  }
  if (!editing && space_enabled() && msg->wParam == VK_SPACE &&
      (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN ||
       msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP) &&
      (view_for(msg->hwnd) || (msg->hwnd == frame && view_for(GetFocus()))) &&
      active_view())
    msg->message = WM_NULL;
  if (!frame && msg->hwnd) {
    WCHAR name[32];
    HWND w = GetAncestor(msg->hwnd, GA_ROOTOWNER);
    if (GetClassNameW(w, name, 32) && !wcscmp(name, L"DrawFrameWnd") &&
        GetMenu(w) && SetWindowSubclass(w, frame_proc, SettingsCommand, 0)) {
      frame = w;
      menu_entry(w);
    }
  }
  /* Modified digits can be intercepted as accelerators before the native
     canvas key handler. Enter the same native hold/release session directly. */
  if (!editing &&
      (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN)) {
    UINT vk = (UINT)msg->wParam;
    if (vk >= '1' && vk <= '9' && physical() &&
        (view_for(msg->hwnd) || (msg->hwnd == frame && view_for(GetFocus())))) {
      BYTE* view = active_view();
      if (view && resolve(view, NumberRow | physical()) == ModLights) {
        msg->message = WM_NULL;
        if (!(msg->lParam & (1u << 30)) && !GetCapture())
          ((void(__thiscall*)(BYTE*, UINT))(image + 0x6bb00))(view, vk);
      }
    }
  }
}
static DWORD WINAPI read_key(void) {
  return editKey;
}
static BOOL WINAPI valid_key(DWORD k) {
  return !k || (k <= 0x7ff && LOBYTE(k) >= 8 && LOBYTE(k) != VK_SHIFT &&
                LOBYTE(k) != VK_CONTROL && LOBYTE(k) != VK_MENU);
}
static BOOL WINAPI save_key(DWORD k) {
  if (!valid_key(k) ||
      RegSetKeyValueW(HKEY_CURRENT_USER, regpath, L"EditorKey", REG_DWORD, &k,
                      sizeof k) != ERROR_SUCCESS)
    return FALSE;
  editKey = k;
  return TRUE;
}
static BOOL WINAPI open_command(const MSG* m) {
  if (!frame || editing)
    return FALSE;
  if (!(m->lParam & (1u << 30)))
    PostMessageW(frame, WM_COMMAND, SettingsCommand, 0);
  return TRUE;
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || h->abi != 1 || p->size < sizeof(*p))
    return FALSE;
  image = (BYTE*)GetModuleHandleW(NULL);
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)RetasPluginInit, &module))
    return FALSE;
  DWORD bytes = sizeof(live);
  if (RegGetValueW(HKEY_CURRENT_USER, regpath, L"Profile", RRF_RT_REG_BINARY,
                   NULL, &live, &bytes) != ERROR_SUCCESS ||
      !valid_profile(&live, bytes)) {
    reset(&live);
    live.flags &= BrushFlagMask;
    live.version =
        1; /* Import the host preference once its settings are ready. */
    freshProfile = TRUE;
  }
  DWORD key;
  bytes = sizeof key;
  if (RegGetValueW(HKEY_CURRENT_USER, regpath, L"EditorKey", RRF_RT_REG_DWORD,
                   NULL, &key, &bytes) == ERROR_SUCCESS &&
      valid_key(key))
    editKey = key;
  runtime = h;
  const RetasShortcuts* keys = h->service(RETAS_SHORTCUT_SERVICE);
  RetasToolShortcut shortcut = {SettingsCommand, L"修饰键设置", read_key,
                                valid_key,       save_key,      0x759};
  if (!keys || !keys->control(&shortcut, open_command) ||
      !h->provide(RETAS_MODIFIERS, (void*)&native_service) ||
      !h->provide(RETAS_LINE_MODIFIERS, (void*)&service) ||
      !h->provide(RETAS_LINE_GESTURE_MODIFIERS, (void*)&service) ||
      !h->provide(RETAS_SPACE_MODIFIER, (void*)space_enabled) ||
      !h->provide(RETAS_BRUSH_OPTIONS_SAVE, (void*)save_brush_options) ||
      !install())
    return FALSE;
  p->message = observe;
  p->create_page = create_space_page;
  p->accept_page = accept_space_page;
  keyboardHook =
      SetWindowsHookExW(WH_GETMESSAGE, track_input, NULL, GetCurrentThreadId());
  return TRUE;
}
