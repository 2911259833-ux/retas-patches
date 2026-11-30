#ifndef STYLOS_HOVER_PLANE_PICKER_NATIVE_SHORTCUT_H_
#define STYLOS_HOVER_PLANE_PICKER_NATIVE_SHORTCUT_H_

/* Stylos 2.6.0 x86's native shortcut dialog, Other page.
   The plugin registry remains the shared storage for both settings entrances.
 */
enum {
  OtherCreateSlot = 0x5f31f8,
  OtherCreate = 0x17d70,
  OtherParent = 0x9c,
  DraftBindings = 0xa0,
  BindingVtable = 0x5d350c,
  CategoryList = 0x6d3,
  CommandList = 0x6d0,
  ClearAllButton = 0x6dc,
  HoverCommand = 0x6e55,
  PluginCategory = 0x6e55
};

typedef struct {
  int command;
  WORD key, modifiers;
} NativeShortcut;

// NOLINTNEXTLINE(readability/casting)
typedef int(__attribute__((thiscall)) * CreateShortcutPage)(BYTE*, HWND,
                                                            LPARAM);

typedef struct {
  BYTE* bindings;
  DWORD initial;
} ShortcutSession;

static BOOL save_settings(Settings draft) {
  if (!memcmp(&settings, &draft, sizeof settings))
    return TRUE;
  if (RegSetKeyValueW(HKEY_CURRENT_USER, registry_path, L"Settings", REG_BINARY,
                      &draft, sizeof draft) != ERROR_SUCCESS)
    return FALSE;
  settings = draft;
  return TRUE;
}

static NativeShortcut* find_shortcut(BYTE* bindings) {
  typedef NativeShortcut*(__attribute__((thiscall)) * Find)(BYTE*, int);
  return ((Find)(host_image + 0x18cb0))(bindings, HoverCommand);
}

static DWORD read_shortcut(BYTE* bindings) {
  const NativeShortcut* entry = find_shortcut(bindings);
  if (!entry)
    return 0;
  WORD vk = ((WORD(__cdecl*)(UINT))(host_image + 0x18370))(entry->key);
  WORD mods = entry->modifiers;
  return MAKEWORD(vk, (mods & 1 ? HOTKEYF_CONTROL : 0) |
                          (mods & 2 ? HOTKEYF_SHIFT : 0) |
                          (mods & 4 ? HOTKEYF_ALT : 0));
}

static void remove_shortcut(BYTE* bindings) {
  NativeShortcut* entry = find_shortcut(bindings);
  if (!entry)
    return;
  // NOLINTNEXTLINE(readability/casting)
  typedef int(__attribute__((thiscall)) * Index)(BYTE*, NativeShortcut*);
  typedef void(__attribute__((thiscall)) * Remove)(BYTE*, int);
  int index = ((Index)(host_image + 0x18d80))(bindings, entry);
  if (index >= 0)
    ((Remove)(host_image + 0x18c60))(bindings, index);
}

static DWORD seed_shortcut(BYTE* bindings) {
  remove_shortcut(bindings);
  DWORD binding = settings.hotkey;
  if (!binding)
    return 0;
  WORD flags = HIBYTE(binding);
  WORD mods = (flags & HOTKEYF_CONTROL ? 1 : 0) |
              (flags & HOTKEYF_SHIFT ? 2 : 0) | (flags & HOTKEYF_ALT ? 4 : 0);
  WORD key = ((WORD(__cdecl*)(UINT))(host_image + 0x18500))(LOBYTE(binding));
  if (!key)
    return 0;
  typedef void(__attribute__((thiscall)) * Add)(BYTE*, int, WORD, WORD);
  ((Add)(host_image + 0x18c10))(bindings, HoverCommand, key, mods);
  return read_shortcut(bindings);
}

static LRESULT CALLBACK shortcut_dialog(HWND dialog, UINT msg, WPARAM wp,
                                        LPARAM lp, UINT_PTR id,
                                        DWORD_PTR data) {
  // NOLINTNEXTLINE(readability/casting)
  ShortcutSession* session = (ShortcutSession*)data;
  if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
    DWORD assigned = read_shortcut(session->bindings);
    DWORD initial = session->initial;
    /* Keep the virtual command out of Stylos' runtime accelerator table.
       The canvas continues to handle the hold and release itself. */
    remove_shortcut(session->bindings);
    LRESULT result = DefSubclassProc(dialog, msg, wp, lp);
    if ((!IsWindow(dialog) || !IsWindowVisible(dialog)) &&
        assigned != initial && (!assigned || valid_binding(assigned))) {
      Settings draft = settings;
      draft.hotkey = assigned;
      save_settings(draft);
    }
    return result;
  }
  if (msg == WM_NCDESTROY) {
    RemoveWindowSubclass(dialog, shortcut_dialog, id);
    HeapFree(GetProcessHeap(), 0, session);
  }
  return DefSubclassProc(dialog, msg, wp, lp);
}

static BOOL plugin_category_selected(HWND page) {
  HWND list = GetDlgItem(page, CategoryList);
  LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
  return index != LB_ERR &&
         SendMessageW(list, LB_GETITEMDATA, index, 0) == PluginCategory;
}

static void show_hover_command(HWND page) {
  HWND list = GetDlgItem(page, CommandList);
  SendMessageW(list, LB_RESETCONTENT, 0, 0);
  LRESULT index = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"悬停选色");
  if (index < 0)
    return;
  SendMessageW(list, LB_SETITEMDATA, index, HoverCommand);
  SendMessageW(list, LB_SETCURSEL, index, 0);
  SendMessageW(page, WM_COMMAND, MAKEWPARAM(CommandList, LBN_SELCHANGE),
               (LPARAM)list);
}

static LRESULT CALLBACK shortcut_other(HWND page, UINT msg, WPARAM wp,
                                       LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  (void)data;
  if (msg == WM_COMMAND && LOWORD(wp) == CategoryList &&
      HIWORD(wp) == LBN_SELCHANGE && plugin_category_selected(page)) {
    show_hover_command(page);
    return TRUE;
  }
  if (msg == WM_COMMAND && LOWORD(wp) == ClearAllButton &&
      plugin_category_selected(page)) {
    LRESULT result = DefSubclassProc(page, msg, wp, lp);
    if (IsWindow(page))
      show_hover_command(page);
    return result;
  }
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(page, shortcut_other, id);
  return DefSubclassProc(page, msg, wp, lp);
}

static int __attribute__((thiscall)) create_shortcut_other(BYTE* other,
                                                           HWND parent,
                                                           LPARAM parameter) {
  int result = ((CreateShortcutPage)(host_image + OtherCreate))(other, parent,
                                                                parameter);
  // NOLINTNEXTLINE(readability/casting)
  HWND page = *(HWND*)(other + 4);
  // NOLINTNEXTLINE(readability/casting)
  BYTE* owner = *(BYTE**)(other + OtherParent);
  // NOLINTNEXTLINE(readability/casting)
  BYTE* bindings = owner ? *(BYTE**)(owner + DraftBindings) : NULL;
  // NOLINTNEXTLINE(readability/casting)
  if (!result || !bindings || *(BYTE**)bindings != host_image + BindingVtable ||
      !GetDlgItem(page, CategoryList) || !GetDlgItem(page, CommandList))
    return result;
  ShortcutSession* session = HeapAlloc(GetProcessHeap(), 0, sizeof *session);
  if (!session)
    return result;
  if (!SetWindowSubclass(page, shortcut_other, HoverCommand, 0) ||
      !SetWindowSubclass(parent, shortcut_dialog, HoverCommand,
                         (DWORD_PTR)session)) {
    RemoveWindowSubclass(page, shortcut_other, HoverCommand);
    HeapFree(GetProcessHeap(), 0, session);
    return result;
  }
  *session = (ShortcutSession){bindings, seed_shortcut(bindings)};
  HWND list = GetDlgItem(page, CategoryList);
  LRESULT index = SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"插件快捷键");
  if (index >= 0)
    SendMessageW(list, LB_SETITEMDATA, index, PluginCategory);
  return result;
}

static void install_native_shortcut(void) {
  BYTE* address = host_image + OtherCreateSlot;
  // NOLINTNEXTLINE(readability/casting)
  CreateShortcutPage* slot = (CreateShortcutPage*)address;
  if (*slot != (CreateShortcutPage)(host_image + OtherCreate))
    return;
  DWORD protection, ignored;
  if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &protection))
    return;
  *slot = create_shortcut_other;
  VirtualProtect(slot, sizeof *slot, protection, &ignored);
}

#endif  // STYLOS_HOVER_PLANE_PICKER_NATIVE_SHORTCUT_H_
