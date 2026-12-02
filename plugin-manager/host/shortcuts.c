#define UNICODE
// clang-format off
#include <windows.h>
#include <commctrl.h>
// clang-format on
#include <wchar.h>

#include "./modules.h"

enum {
  Categories = 0x6d3,
  Commands = 0x6d0,
  Current = 0x6cd,
  NewKey = 0x6cf,
  Assign = 0x6da,
  Clear = 0x6dd,
  ClearAll = 0x6dc,
  Hint = 0x6d5,
  Mirror = 0x6ec1,
  CaptureKey = 0x6ec2,
  Backup = 0x6ec3,
  SpaceNotice = 0x6ec4
};
static const WCHAR space_notice[] = L"空格键已被注册为修饰键";
static RetasToolShortcut tools[64];
typedef BOOL(WINAPI* InvokeControl)(const MSG*);
static InvokeControl controls[64];
static UINT count;
UINT ShortcutCount(void) {
  return count;
}
void DiscardShortcuts(UINT prior) {
  count = prior;
}
static BYTE* image(void) {
  return (BYTE*)GetModuleHandleW(NULL);
}
static BOOL WINAPI link_command(UINT command, const char* name) {
  BYTE* base = image();
  if (!name || *(BYTE**)(base + 0x70836c) != base + 0x5d0c44)
    return FALSE;
  typedef void(__thiscall * Link)(void*, int, const char*);
  ((Link)(base + 0xde60))(base + 0x70836c, command, name);
  return TRUE;
}
static BOOL WINAPI tool_command(const RetasToolShortcut* t) {
  if (!t || !t->command || !t->label || !t->label[0] || !t->read || !t->valid ||
      !t->save || count == ARRAYSIZE(tools))
    return FALSE;
  for (UINT i = 0; i < count; i++)
    if (tools[i].command == t->command)
      return FALSE;
  controls[count] = NULL;
  tools[count++] = *t;
  return TRUE;
}
static BOOL WINAPI register_control(const RetasToolShortcut* t,
                                    InvokeControl invoke) {
  if (!invoke || !tool_command(t))
    return FALSE;
  controls[count - 1] = invoke;
  return TRUE;
}
static RetasKeyStatus WINAPI query_key(RetasShortcutScope, UINT, DWORD,
                                       RetasKeyOwner*);
static BOOL control_surface(HWND frame, HWND target) {
  HWND root = GetAncestor(target, GA_ROOT);
  if (root == frame)
    return TRUE;
  if (GetAncestor(target, GA_ROOTOWNER) != frame)
    return FALSE;
  WCHAR name[48];
  if (!GetClassNameW(root, name, ARRAYSIZE(name)))
    return FALSE;
  static const WCHAR* const palettes[] = {
      L"CToolPalette",       L"CToolOptionPalette",
      L"CLayerPalette",      L"CFilePreviewerPalette",
      L"CLightTablePalette", L"CColorPalette",
      L"CPreviewer"};
  for (UINT i = 0; i < ARRAYSIZE(palettes); ++i)
    if (!lstrcmpW(name, palettes[i]))
      return TRUE;
  return FALSE;
}
BOOL DispatchShortcutControl(HWND frame, const MSG* m) {
  if (!frame || !IsWindowEnabled(frame) || GetCapture() || !m->hwnd ||
      (m->message != WM_KEYDOWN && m->message != WM_SYSKEYDOWN) ||
      !control_surface(frame, m->hwnd))
    return FALSE;
  for (HWND w = m->hwnd; w && w != frame; w = GetParent(w)) {
    WCHAR name[48];
    GetClassNameW(w, name, ARRAYSIZE(name));
    if (!lstrcmpiW(name, L"Edit") || !lstrcmpiW(name, L"ComboBox") ||
        !lstrcmpiW(name, L"#32770"))
      return FALSE;
  }
  DWORD chord = (DWORD)m->wParam | (GetKeyState(VK_CONTROL) < 0 ? 256 : 0) |
                (GetKeyState(VK_SHIFT) < 0 ? 512 : 0) |
                (GetKeyState(VK_MENU) < 0 ? 1024 : 0);
  for (UINT i = 0; i < count; i++)
    if (controls[i] && tools[i].read() == chord &&
        query_key(RETAS_KEYS_LIVE, tools[i].command, chord, NULL) ==
            RETAS_KEY_FREE &&
        controls[i](m))
      return TRUE;
  return FALSE;
}

typedef struct {
  HWND page, list, mirror, input, original, blockedPage;
  BYTE* bindings;
  int selected;
  DWORD draft[64], initial[64], candidate;
  BOOL hadConflict[64], touched[64];
  WCHAR nativeReset[80];
} Editor;

static HWND overlay(HWND parent, HWND original, LPCWSTR type, DWORD style,
                    int id) {
  RECT r;
  GetWindowRect(original, &r);
  MapWindowPoints(NULL, parent, (POINT*)&r, 2);
  HWND w = CreateWindowExW(GetWindowLongW(original, GWL_EXSTYLE), type, L"",
                           WS_CHILD | WS_TABSTOP | style, r.left, r.top,
                           r.right - r.left, r.bottom - r.top, parent,
                           (HMENU)(UINT_PTR)id, GetModuleHandleW(NULL), NULL);
  SendMessageW(w, WM_SETFONT, SendMessageW(original, WM_GETFONT, 0, 0), 0);
  return w;
}
static void key_name(DWORD chord, WCHAR* text) {
  text[0] = 0;
  if (chord & 256)
    wcscat(text, L"Ctrl + ");
  if (chord & 512)
    wcscat(text, L"Shift + ");
  if (chord & 1024)
    wcscat(text, L"Alt + ");
  UINT vk = LOBYTE(chord);
  if (vk) {
    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    if (!GetKeyNameTextW(
            (scan & 255) << 16 | ((scan & 0xff00) == 0xe000 ? 1 << 24 : 0),
            text + wcslen(text), 48))
      wsprintfW(text + wcslen(text), L"VK %02X", vk);
  } else if (text[0]) {
    text[wcslen(text) - 3] = 0;
  }
}
typedef struct {
  int command;
  WORD key, mod;
} Binding;
static Editor* active_editor;
static WORD binding_vk(WORD key) {
  typedef WORD(__cdecl * VirtualKey)(UINT);
  return ((VirtualKey)(image() + 0x18370))(key);
}
static BOOL plugin_owner(Editor* e, UINT exclude, DWORD chord,
                         RetasKeyOwner* owner) {
  if (!chord)
    return FALSE;
  if (LOBYTE(chord) == VK_SPACE && SpaceModifierEnabled()) {
    if (owner) {
      owner->kind = RETAS_KEY_PLUGIN;
      owner->id = 0;
      lstrcpynW(owner->label, space_notice, ARRAYSIZE(owner->label));
    }
    return TRUE;
  }
  for (UINT i = 0; i < count; i++) {
    if (tools[i].command == exclude ||
        (e ? e->draft[i] : tools[i].read()) != chord)
      continue;
    if (owner) {
      owner->kind = RETAS_KEY_PLUGIN;
      owner->id = tools[i].command;
      lstrcpynW(owner->label, tools[i].label, ARRAYSIZE(owner->label));
    }
    return TRUE;
  }
  return FALSE;
}
/* Match the native Tools list: tool vtable[2] supplies the RCString
   resource ID. Its localized strings need the Stylos resource loader. */
static BOOL tool_label(BYTE* tool, WCHAR* label, int capacity) {
  typedef UINT(__thiscall * NameId)(BYTE*);
  typedef void(__thiscall * StringMethod)(void*);
  typedef void(__thiscall * LoadStringId)(void*, UINT, UINT, HINSTANCE);
  struct {
    void* vtable;
    BYTE* buffer;
    DWORD length;
  } name;
  BYTE* base = image();
  NameId* vtable = *(NameId**)tool;
  (*(StringMethod*)(base + 0x5d0060))(&name);
  (*(LoadStringId*)(base + 0x5d0110))(&name, vtable[2](tool), 0xffff, NULL);
  BOOL ok = name.buffer && name.buffer[1] &&
            MultiByteToWideChar(CP_ACP, 0, (const char*)(name.buffer + 1), -1,
                                label, capacity) > 0;
  (*(StringMethod*)(base + 0x5d0064))(&name);
  return ok;
}
static void native_owner(RetasKeyOwner* owner, RetasKeyKind kind, UINT id,
                         Editor* e) {
  if (!owner)
    return;
  owner->kind = kind;
  owner->id = id;
  if (kind == RETAS_KEY_COMMAND) {
    HWND root = GetAncestor(GetActiveWindow(), GA_ROOTOWNER);
    if (root && GetMenuStringW(GetMenu(root), id, owner->label,
                               ARRAYSIZE(owner->label), MF_BYCOMMAND) > 0)
      return;
    wsprintfW(owner->label, L"Stylos 命令 #%u", id);
  } else {
    if (e) {
      int rows = (int)SendMessageW(e->list, LB_GETCOUNT, 0, 0);
      for (int row = 0; row < rows; row++)
        if ((UINT)SendMessageW(e->list, LB_GETITEMDATA, row, 0) == id &&
            (UINT)SendMessageW(e->list, LB_GETTEXTLEN, row, 0) <
                ARRAYSIZE(owner->label)) {
          SendMessageW(e->list, LB_GETTEXT, row, (LPARAM)owner->label);
          return;
        }
    }
    BYTE* app = *(BYTE**)(image() + 0x7095c8);
    BYTE* manager = app ? *(BYTE**)(app + 0x98) : NULL;
    if (manager) {
      typedef BYTE*(__thiscall * Lookup)(BYTE*, UINT);
      BYTE* tool = ((Lookup)(image() + 0x131e40))(manager, id);
      if (tool && tool_label(tool, owner->label, ARRAYSIZE(owner->label)))
        return;
    }
    wsprintfW(owner->label, L"Stylos 工具 #%08X", id);
  }
}
static BOOL migrated_row(Editor* e, UINT command) {
  if (!e)
    return FALSE;
  for (UINT i = 0; i < count; i++) {
    if (tools[i].command == command && e->draft[i] != e->initial[i])
      return TRUE;
  }
  return FALSE;
}
static RetasKeyStatus WINAPI query_key(RetasShortcutScope scope, UINT exclude,
                                       DWORD chord, RetasKeyOwner* owner) {
  if (owner)
    ZeroMemory(owner, sizeof(*owner));
  if ((scope != RETAS_KEYS_LIVE && scope != RETAS_KEYS_DRAFT) ||
      (chord & ~0x7ffu))
    return RETAS_KEY_UNAVAILABLE;
  Editor* e = scope == RETAS_KEYS_DRAFT ? active_editor : NULL;
  if (scope == RETAS_KEYS_DRAFT && !e)
    return RETAS_KEY_UNAVAILABLE;
  if (!chord)
    return RETAS_KEY_FREE;
  if (plugin_owner(e, exclude, chord, owner))
    return RETAS_KEY_OCCUPIED;
  BYTE* app = *(BYTE**)(image() + 0x7095c8);
  BYTE* bindings = e ? e->bindings : (app ? *(BYTE**)(app + 0x80) : NULL);
  if (!bindings || *(BYTE**)bindings != image() + 0x5d350c)
    return RETAS_KEY_UNAVAILABLE;
  WORD vk = LOBYTE(chord), mods = (WORD)(chord >> 8);
  if (!vk)
    return RETAS_KEY_FREE; /* modifier-only holds are plugin bindings */
  int n = *(int*)(bindings + 0x7c);
  Binding** commands = *(Binding***)(bindings + 0x64);
  if (n < 0 || n > 65535 || (n && !commands))
    return RETAS_KEY_UNAVAILABLE;
  typedef Binding*(__thiscall * FindCommand)(BYTE*, WORD, WORD);
  const Binding* first = ((FindCommand)(image() + 0x18d20))(bindings, vk, mods);
  if (first && (UINT)first->command != exclude &&
      !migrated_row(e, first->command)) {
    native_owner(owner, RETAS_KEY_COMMAND, first->command, e);
    return RETAS_KEY_OCCUPIED;
  }
  // Imported profiles can have duplicate rows. If Stylos returned the
  // excluded row, continue looking for another owner of that same key.
  for (int i = 0; first && i < n; i++) {
    const Binding* b = commands[i];
    if (!b || (UINT)b->command == exclude || !b->key || b->mod != mods ||
        binding_vk(b->key) != vk || migrated_row(e, b->command))
      continue;
    native_owner(owner, RETAS_KEY_COMMAND, b->command, e);
    return RETAS_KEY_OCCUPIED;
  }
  if (!mods) {
    n = *(int*)(bindings + 0xa0);
    BYTE** items = *(BYTE***)(bindings + 0x88);
    if (n < 0 || n > 65535 || (n && !items))
      return RETAS_KEY_UNAVAILABLE;
    typedef WORD(__cdecl * FromVK)(UINT);
    WORD key = ((FromVK)(image() + 0x18500))(vk);
    typedef BYTE*(__thiscall * FindTool)(BYTE*, BYTE, UINT);
    BYTE* tool = key && key <= 255 ? ((FindTool)(image() + 0x18f90))(
                                         bindings, (BYTE)key, exclude)
                                   : NULL;
    if (tool) {
      native_owner(owner, RETAS_KEY_NATIVE_TOOL, *(UINT*)tool, e);
      return RETAS_KEY_OCCUPIED;
    }
  }
  return RETAS_KEY_FREE;
}
static RetasAssignStatus WINAPI assign_key(RetasShortcutScope scope,
                                           UINT command, DWORD chord,
                                           RetasKeyOwner* owner) {
  if (owner)
    ZeroMemory(owner, sizeof(*owner));
  if (scope == RETAS_KEYS_LIVE && active_editor)
    return RETAS_ASSIGN_UNAVAILABLE;
  for (UINT i = 0; i < count; i++)
    if (tools[i].command == command) {
      if ((chord & ~0x7ffu) || !tools[i].valid(chord))
        return RETAS_ASSIGN_INVALID;
      RetasKeyStatus status = query_key(scope, command, chord, owner);
      if (status == RETAS_KEY_OCCUPIED)
        return RETAS_ASSIGN_CONFLICT;
      if (status != RETAS_KEY_FREE)
        return RETAS_ASSIGN_UNAVAILABLE;
      if (scope == RETAS_KEYS_DRAFT) {
        active_editor->draft[i] = chord;
        active_editor->touched[i] = TRUE;
      } else if (!tools[i].save(chord))
        return RETAS_ASSIGN_SAVE_FAILED;
      return RETAS_ASSIGN_OK;
    }
  return RETAS_ASSIGN_INVALID;
}
RetasShortcutsV2 shortcut_api_v2 = {
    {link_command, tool_command, register_control},
    query_key,
    assign_key};
static BOOL conflict(Editor* e, int selected, DWORD chord) {
  return query_key(RETAS_KEYS_DRAFT, tools[selected].command, chord, NULL) !=
         RETAS_KEY_FREE;
}
static void conflict_text(WCHAR* text, RetasKeyStatus status,
                          const RetasKeyOwner* owner) {
  if (status == RETAS_KEY_OCCUPIED && owner->kind == RETAS_KEY_PLUGIN &&
      !owner->id)
    lstrcpyW(text, space_notice);
  else if (status == RETAS_KEY_OCCUPIED)
    wsprintfW(text, L"已分配给「%s」", owner->label);
  else
    lstrcpyW(text, status == RETAS_KEY_FREE ? L"" : L"快捷键设置暂不可用。");
}
static void paint(Editor* e) {
  int i = e->selected;
  if (i < 0)
    return;
  WCHAR name[96];
  key_name(e->draft[i], name);
  SetDlgItemTextW(e->page, Current, name);
  key_name(e->candidate, name);
  SetWindowTextW(e->input, name);
  RetasKeyOwner owner;
  WCHAR hint[160];
  RetasKeyStatus status =
      query_key(RETAS_KEYS_DRAFT, tools[i].command,
                e->candidate ? e->candidate : e->draft[i], &owner);
  BOOL used = status != RETAS_KEY_FREE;
  conflict_text(hint, status, &owner);
  SetDlgItemTextW(e->page, Hint, hint);
  ShowWindow(GetDlgItem(e->page, Hint), used ? SW_SHOWNA : SW_HIDE);
  EnableWindow(GetDlgItem(e->page, Assign),
               e->candidate && tools[i].valid(e->candidate) && !used);
  EnableWindow(GetDlgItem(e->page, Clear), e->draft[i] != 0);
  SetDlgItemTextW(e->page, ClearAll, L"恢复默认");
  EnableWindow(GetDlgItem(e->page, ClearAll),
               e->draft[i] != tools[i].defaultChord &&
                   !conflict(e, i, tools[i].defaultChord));
}
static LRESULT CALLBACK capture(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                UINT_PTR id, DWORD_PTR data) {
  Editor* e = (Editor*)data;
  if (msg == WM_GETDLGCODE) {
    MSG* key = (MSG*)lp;
    if (key && key->wParam != VK_TAB && key->wParam != VK_RETURN &&
        key->wParam != VK_ESCAPE)
      return DLGC_WANTMESSAGE;
    return DLGC_WANTCHARS | DLGC_WANTARROWS;
  }
  if (msg == WM_CONTEXTMENU) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (SpaceModifierEnabled() ? MF_GRAYED : 0), 1,
                L"Ctrl + 空格");
    POINT pt;
    GetCursorPos(&pt);
    if (TrackPopupMenu(menu, TPM_RETURNCMD, pt.x, pt.y, 0, w, NULL)) {
      e->candidate = 256 | VK_SPACE;
      paint(e);
    }
    DestroyMenu(menu);
    return 0;
  }
  if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
    if (wp == VK_TAB || wp == VK_RETURN || wp == VK_ESCAPE)
      return DefSubclassProc(w, msg, wp, lp);
    DWORD mods = ((GetKeyState(VK_CONTROL) < 0 || wp == VK_CONTROL) ? 256 : 0) |
                 ((GetKeyState(VK_SHIFT) < 0 || wp == VK_SHIFT) ? 512 : 0) |
                 ((GetKeyState(VK_MENU) < 0 || wp == VK_MENU) ? 1024 : 0);
    e->candidate =
        mods | ((wp == VK_CONTROL || wp == VK_SHIFT || wp == VK_MENU) ? 0 : wp);
    paint(e);
    return 0;
  }
  if (msg == WM_CHAR || msg == WM_SYSCHAR)
    return 0;
  return DefSubclassProc(w, msg, wp, lp);
}
static void select_row(Editor* e) {
  LRESULT row = SendMessageW(e->mirror, LB_GETCURSEL, 0, 0);
  if (row == LB_ERR)
    return;
  int value = (int)SendMessageW(e->mirror, LB_GETITEMDATA, row, 0);
  e->selected = value < 0 ? -value - 1 : -1;
  e->candidate = 0;
  ShowWindow(e->original, e->selected < 0 ? SW_SHOWNA : SW_HIDE);
  ShowWindow(e->input, e->selected < 0 ? SW_HIDE : SW_SHOWNA);
  if (e->selected >= 0) {
    paint(e);
    return;
  }
  SetDlgItemTextW(e->page, ClearAll, e->nativeReset);
  EnableWindow(GetDlgItem(e->page, ClearAll), TRUE);
  SendMessageW(e->list, LB_SETCURSEL, value, 0);
  SendMessageW(e->page, WM_COMMAND, MAKEWPARAM(Categories, LBN_SELCHANGE),
               (LPARAM)e->list);
}
static LRESULT CALLBACK page_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR data) {
  Editor* e = (Editor*)data;
  if (msg == WM_COMMAND && LOWORD(wp) == Mirror &&
      HIWORD(wp) == LBN_SELCHANGE) {
    select_row(e);
    return 0;
  }
  if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED && e->selected >= 0) {
    int i = e->selected;
    if (LOWORD(wp) == Assign || LOWORD(wp) == Clear || LOWORD(wp) == ClearAll) {
      DWORD chord = LOWORD(wp) == ClearAll
                        ? tools[i].defaultChord
                        : (LOWORD(wp) == Clear ? 0 : e->candidate);
      if (assign_key(RETAS_KEYS_DRAFT, tools[i].command, chord, NULL) ==
          RETAS_ASSIGN_OK) {
        e->candidate = 0;
        paint(e);
      }
      return 0;
    }
  }
  return DefSubclassProc(w, msg, wp, lp);
}
/* Each native page uses the same recorder. Read its accepted binding code
   after Stylos processes input, so layout mapping and reserved keys stay
   native. */
static DWORD native_candidate(HWND page) {
  HWND edit = GetDlgItem(page, NewKey);
  BYTE* rec = (BYTE*)GetWindowLongPtrW(edit, GWLP_USERDATA);
  if (!rec || *(BYTE**)rec != image() + 0x5f308c || *(HWND*)(rec + 4) != edit ||
      !*(DWORD*)(rec + 0xa0))
    return 0;
  WORD vk = binding_vk(*(WORD*)(rec + 0x9c));
  WORD mod = *(WORD*)(rec + 0x9e);
  return vk && mod <= 7 ? vk | ((DWORD)mod << 8) : 0;
}
static UINT selected_command(HWND page) {
  HWND commands = GetDlgItem(page, Commands);
  LRESULT row = commands ? SendMessageW(commands, LB_GETCURSEL, 0, 0) : LB_ERR;
  return row == LB_ERR ? 0
                       : (UINT)SendMessageW(commands, LB_GETITEMDATA, row, 0);
}
static int menu_control(HWND page) {
  UINT command = selected_command(page);
  for (UINT i = 0; command && i < count; ++i)
    if (controls[i] && tools[i].command == command)
      return (int)i;
  return -1;
}
static BOOL native_plugin_conflict(HWND page, Editor* e, RetasKeyOwner* owner) {
  if (page == e->page && e->selected >= 0)
    return FALSE;
  return plugin_owner(e, selected_command(page), native_candidate(page), owner);
}
static void preview_native(HWND page, Editor* e) {
  RetasKeyOwner owner;
  WCHAR hint[160];
  int i = menu_control(page);
  if (i >= 0) {
    // The native menu and the Tools row edit the same DevKit control draft.
    WCHAR name[96], old[96];
    key_name(e->draft[i], name);
    GetDlgItemTextW(page, Current, old, ARRAYSIZE(old));
    if (lstrcmpW(old, name))
      SetDlgItemTextW(page, Current, name);
    EnableWindow(GetDlgItem(page, Clear), e->draft[i] != 0);
    DWORD chord = native_candidate(page);
    RetasKeyStatus status =
        query_key(RETAS_KEYS_DRAFT, tools[i].command, chord, &owner);
    if (e->blockedPage != page && status == RETAS_KEY_FREE) {
      EnableWindow(GetDlgItem(page, Assign), chord && tools[i].valid(chord));
      return;
    }
    if (e->blockedPage == page)
      lstrcpyW(hint, space_notice);
    else
      conflict_text(hint, status, &owner);
  } else if (e->blockedPage == page)
    lstrcpyW(hint, space_notice);
  else if (native_plugin_conflict(page, e, &owner))
    conflict_text(hint, RETAS_KEY_OCCUPIED, &owner);
  else
    return;
  SetDlgItemTextW(page, Hint, hint);
  ShowWindow(GetDlgItem(page, Hint), SW_SHOWNA);
  EnableWindow(GetDlgItem(page, Assign), FALSE);
}
static LRESULT CALLBACK native_recorder(HWND edit, UINT msg, WPARAM wp,
                                        LPARAM lp, UINT_PTR id,
                                        DWORD_PTR data) {
  Editor* e = (Editor*)data;
  if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
    e->blockedPage = NULL;
    if (wp == VK_SPACE && SpaceModifierEnabled()) {
      e->blockedPage = GetParent(edit);
      preview_native(e->blockedPage, e);
      return 0;
    }
  }
  if ((msg == WM_CHAR || msg == WM_SYSCHAR) && wp == L' ' &&
      e->blockedPage == GetParent(edit))
    return 0;
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(edit, native_recorder, id);
  return DefSubclassProc(edit, msg, wp, lp);
}
static LRESULT CALLBACK native_page_proc(HWND page, UINT msg, WPARAM wp,
                                         LPARAM lp, UINT_PTR id,
                                         DWORD_PTR data) {
  Editor* e = (Editor*)data;
  if (msg == WM_COMMAND && HIWORD(wp) == LBN_SELCHANGE &&
      (LOWORD(wp) == Categories || LOWORD(wp) == Commands ||
       LOWORD(wp) == Mirror))
    e->blockedPage = NULL;
  if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED &&
      (LOWORD(wp) == Assign || LOWORD(wp) == Clear)) {
    int i = menu_control(page);
    if (i >= 0) {
      DWORD chord = LOWORD(wp) == Clear ? 0 : native_candidate(page);
      if ((LOWORD(wp) == Clear || (chord && e->blockedPage != page)) &&
          assign_key(RETAS_KEYS_DRAFT, tools[i].command, chord, NULL) ==
              RETAS_ASSIGN_OK)
        DefSubclassProc(page, WM_COMMAND, MAKEWPARAM(Commands, LBN_SELCHANGE),
                        (LPARAM)GetDlgItem(page, Commands));
      preview_native(page, e);
      return 0;
    }
  }
  if (msg == WM_COMMAND && LOWORD(wp) == Assign && HIWORD(wp) == BN_CLICKED &&
      (e->blockedPage == page || native_plugin_conflict(page, e, NULL))) {
    preview_native(page, e);
    return 0;
  }
  LRESULT result = DefSubclassProc(page, msg, wp, lp);
  if (msg == WM_COMMAND && IsWindow(page) &&
      (LOWORD(wp) == Commands || LOWORD(wp) == Categories ||
       LOWORD(wp) == NewKey || LOWORD(wp) == Assign || LOWORD(wp) == Clear ||
       LOWORD(wp) == ClearAll))
    preview_native(page, e);
  if (msg == WM_SHOWWINDOW && wp && page == e->page && e->selected >= 0)
    paint(e);
  if (msg == WM_SHOWWINDOW && wp && (page != e->page || e->selected < 0)) {
    HWND edit = GetDlgItem(page, NewKey);
    SendMessageW(page, WM_COMMAND, MAKEWPARAM(NewKey, 2), (LPARAM)edit);
  }
  return result;
}
static LRESULT CALLBACK dialog_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
  Editor* e = (Editor*)data;
  if (msg == WM_COMMAND && LOWORD(wp) == Backup) {
    WCHAR path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    WCHAR* leaf = (n && n < MAX_PATH) ? wcsrchr(path, L'\\') : NULL;
    if (leaf && (leaf - path) + 24 < MAX_PATH) {
      wcscpy(leaf + 1, L"StylosPluginManager.exe");
      WCHAR args[] = L"StylosPluginManager.exe --shortcut-backups";
      STARTUPINFOW si = {sizeof(si)};
      PROCESS_INFORMATION pi;
      if (CreateProcessW(path, args, NULL, NULL, FALSE, 0, NULL, NULL, &si,
                         &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
      }
    }
    return 0;
  }
  if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
    for (UINT i = 0; i < count; i++)
      if ((e->draft[i] != e->initial[i] || !e->hadConflict[i]) &&
          conflict(e, i, e->draft[i])) {
        MessageBoxW(w, L"此快捷键已分配，请先清除原绑定。", tools[i].label,
                    MB_ICONWARNING);
        return 0;
      }
    for (UINT i = 0; i < count; i++)
      if (e->touched[i]) {
        if (!tools[i].save(e->draft[i])) {
          for (UINT j = 0; j < i; j++)
            if (e->touched[j])
              tools[j].save(e->initial[j]);
          MessageBoxW(w, L"无法保存快捷键，请检查是否与其他分配冲突。",
                      tools[i].label, MB_ICONWARNING);
          return 0;
        }
      }
    for (UINT i = 0; i < count; i++)
      if (e->touched[i]) {
        // Remove a migrated menu command from the draft accelerator list.
        typedef Binding*(__thiscall * Find)(BYTE*, int);
        typedef int(__thiscall * Index)(BYTE*, Binding*);
        typedef void(__thiscall * Remove)(BYTE*, int);
        Binding* b = ((Find)(image() + 0x18cb0))(e->bindings, tools[i].command);
        if (b) {
          int n = ((Index)(image() + 0x18d80))(e->bindings, b);
          if (n >= 0)
            ((Remove)(image() + 0x18c60))(e->bindings, n);
        }
        e->initial[i] = e->draft[i];
        e->touched[i] = FALSE;
      }
  }
  if (msg == WM_NCDESTROY) {
    if (active_editor == e)
      active_editor = NULL;
    RemoveWindowSubclass(w, dialog_proc, id);
    HeapFree(GetProcessHeap(), 0, e);
  }
  return DefSubclassProc(w, msg, wp, lp);
}
void AttachShortcutTools(HWND dialog) {
  DWORD_PTR existing;
  if (GetWindowSubclass(dialog, dialog_proc, Mirror, &existing))
    return;
  HWND tab = FindWindowExW(dialog, NULL, WC_TABCONTROLW, NULL);
  if (!tab || SendMessageW(tab, TCM_GETITEMCOUNT, 0, 0) != 3)
    return;
  HWND native = NULL;
  while ((native = FindWindowExW(dialog, native, L"#32770", NULL)) != NULL) {
    if (GetDlgItem(native, Categories) && GetDlgItem(native, NewKey) &&
        !GetDlgItem(native, Commands))
      break;
  }
  if (!native)
    return;
  BYTE* obj = (BYTE*)GetWindowLongPtrW(dialog, DWLP_USER);
  if (!obj || *(BYTE**)obj != image() + 0x5f322c)
    return;
  HWND page = *(HWND*)(obj + 0x444);
  BYTE* bindings = *(BYTE**)(obj + 0xa0);
  HWND original = GetDlgItem(page, NewKey), list = GetDlgItem(page, Categories);
  if (page != native || !original || !list || !bindings ||
      *(BYTE**)bindings != image() + 0x5d350c)
    return;
  extern BOOL shortcutBackupEnabled;
  BOOL backup = shortcutBackupEnabled;
  if (active_editor)
    return;
  Editor* e = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*e));
  if (!e)
    return;
  GetDlgItemTextW(page, ClearAll, e->nativeReset, ARRAYSIZE(e->nativeReset));
  e->page = page;
  e->bindings = bindings;
  e->list = list;
  e->original = original;
  e->selected = -1;
  if (!SetWindowSubclass(dialog, dialog_proc, Mirror, (DWORD_PTR)e)) {
    HeapFree(GetProcessHeap(), 0, e);
    return;
  }
  active_editor = e;
  if (SpaceModifierEnabled()) {
    RECT ok;
    GetWindowRect(GetDlgItem(dialog, IDOK), &ok);
    MapWindowPoints(NULL, dialog, (POINT*)&ok, 2);
    HWND cancel = GetDlgItem(dialog, IDCANCEL);
    RECT cr;
    GetWindowRect(cancel, &cr);
    MapWindowPoints(NULL, dialog, (POINT*)&cr, 2);
    int left = MulDiv(6, GetDialogBaseUnits() & 0xffff, 4);
    int width = min(ok.left, cr.left) - 2 * left;
    if (width > 0) {
      HWND label = CreateWindowW(
          L"Static", space_notice, WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, left,
          ok.top, width, ok.bottom - ok.top, dialog, (HMENU)SpaceNotice,
          GetModuleHandleW(NULL), NULL);
      SendMessageW(label, WM_SETFONT, SendMessageW(original, WM_GETFONT, 0, 0),
                   TRUE);
    }
  }
  for (UINT i = 0; i < count; i++)
    e->draft[i] = e->initial[i] = tools[i].read();
  for (UINT i = 0; i < count; i++)
    e->hadConflict[i] = conflict(e, i, e->draft[i]);
  if (backup) {
    RECT r;
    SendMessageW(tab, TCM_GETITEMRECT, 2, (LPARAM)&r);
    MapWindowPoints(tab, dialog, (POINT*)&r, 2);
    HWND button = CreateWindowW(
        L"Button", L"快捷键备份…", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        r.right + 4, r.top, (r.right - r.left) * 2, r.bottom - r.top, dialog,
        (HMENU)Backup, GetModuleHandleW(NULL), NULL);
    SetWindowPos(button, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SendMessageW(button, WM_SETFONT, SendMessageW(original, WM_GETFONT, 0, 0),
                 0);
  }
  if (!count)
    return;
  for (HWND child = NULL;
       (child = FindWindowExW(dialog, child, L"#32770", NULL)) != NULL;) {
    if (GetDlgItem(child, NewKey) && GetDlgItem(child, Assign)) {
      SetWindowSubclass(child, native_page_proc, Mirror, (DWORD_PTR)e);
      SetWindowSubclass(GetDlgItem(child, NewKey), native_recorder, SpaceNotice,
                        (DWORD_PTR)e);
    }
  }
  e->mirror = overlay(page, list, L"ListBox",
                      WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, Mirror);
  e->input = overlay(page, original, L"Edit", ES_READONLY, CaptureKey);
  if (!e->mirror || !e->input ||
      !SetWindowSubclass(e->input, capture, Mirror, (DWORD_PTR)e) ||
      !SetWindowSubclass(page, page_proc, Mirror, (DWORD_PTR)e))
    return;
  int rows = (int)SendMessageW(list, LB_GETCOUNT, 0, 0);
  for (int i = 0; i < rows; i++) {
    WCHAR label[256];
    if (SendMessageW(list, LB_GETTEXTLEN, i, 0) >= ARRAYSIZE(label))
      return;
    SendMessageW(list, LB_GETTEXT, i, (LPARAM)label);
    LRESULT row = SendMessageW(e->mirror, LB_ADDSTRING, 0, (LPARAM)label);
    SendMessageW(e->mirror, LB_SETITEMDATA, row, i);
  }
  for (UINT i = 0; i < count; i++) {
    LRESULT row =
        SendMessageW(e->mirror, LB_ADDSTRING, 0, (LPARAM)tools[i].label);
    SendMessageW(e->mirror, LB_SETITEMDATA, row, -1 - (int)i);
  }
  SendMessageW(e->mirror, LB_SETCURSEL, SendMessageW(list, LB_GETCURSEL, 0, 0),
               0);
  ShowWindow(list, SW_HIDE);
  ShowWindow(e->mirror, SW_SHOWNA);
}
