#pragma once

// CToolPalette paints its native tool grid and color swatches in its client.
// Give the selection tool a separate row so its input never covers a native
// cell.
static HWND palette, palette_button, palette_tip;
static int row_height;
static BOOL expanding;
static DWORD chord;
static BOOL chord_saved;

static BYTE* native_tool(void) {
  BYTE* app = ptr(host_base, 0x7095c8);
  BYTE* manager = ptr(app, 0x98);
  if (!manager)
    return NULL;
  DWORD group = *(DWORD*)(manager + 0x28);
  if (group >= *(DWORD*)(manager + 0x24))
    return NULL;
  BYTE* g = ptr(ptr(manager, 0xc), 4 * group);
  if (!g)
    return NULL;
  DWORD index = *(DWORD*)(g + 0x24);
  return index < *(DWORD*)(g + 0x20) ? ptr(ptr(g, 8), 4 * index) : NULL;
}
static BOOL available_view(void) {
  BYTE* view = view_of(current_canvas());
  WCHAR backend[MAX_PATH] = L"", dir[MAX_PATH] = L"";
  return view && line_source(current_layer(ptr(view, 0xac)), backend, dir);
}
static BOOL activate_tool(void) {
  if (state && active(view_of(current_canvas())))
    return TRUE;
  if (state && !standby) stop();
  if (!available_view())
    return FALSE;
  start(FALSE, NULL);
  return state != NULL;
}
static BOOL WINAPI invoke_tool(const MSG* msg) {
  return (msg->lParam & (1UL << 30)) ? state != NULL : activate_tool();
}
static DWORD WINAPI read_chord(void) {
  return chord;
}
static BOOL WINAPI valid_chord(DWORD c) {
  UINT key = LOBYTE(c);
  return !c || (c <= 0x7ff && key >= VK_BACK && key != VK_SHIFT &&
                key != VK_CONTROL && key != VK_MENU);
}
static BOOL WINAPI save_chord(DWORD c) {
  if (!valid_chord(c) ||
      RegSetKeyValueW(HKEY_CURRENT_USER, prefs, L"ToolChord", REG_DWORD, &c,
                      sizeof(c)) != ERROR_SUCCESS)
    return FALSE;
  chord = c;
  chord_saved = TRUE;
  return TRUE;
}
// 0.1.0 used the native menu shortcut profile. The native loader skips
// commands absent from today's menus, so migrate by the stored command name.
static void migrate_chord(void) {
  if (chord_saved)
    return;
  static const WCHAR suffix[] =
      L"\\CELSYS\\RETAS STUDIO\\Stylos\\2.0\\Preference\\shortcut.rac";
  static const char command[] = "LINE_SELECTION";
  WCHAR path[MAX_PATH];
  DWORD n = GetEnvironmentVariableW(L"APPDATA", path, MAX_PATH);
  if (!n || n + ARRAYSIZE(suffix) > MAX_PATH)
    return;
  wcscat(path, suffix);
  HANDLE f = CreateFileW(path, GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE)
    return;
  LARGE_INTEGER size;
  BYTE* bytes = NULL;
  if (GetFileSizeEx(f, &size) && size.QuadPart >= 22 &&
      size.QuadPart <= 1024 * 1024)
    bytes = malloc((size_t)size.QuadPart);
  DWORD got = 0;
  if (bytes && ReadFile(f, bytes, (DWORD)size.QuadPart, &got, NULL) &&
      got == size.QuadPart && !memcmp(bytes, "CARC", 4) &&
      !memcmp(bytes + 10, "SLTS", 4)) {
    DWORD block;
    memcpy(&block, bytes + 14, 4);
    if (block >= 4 && block <= got - 18) {
      DWORD end = 18 + block;
      for (DWORD p = 22; end - p >= 10;) {
        DWORD len;
        WORD name;
        memcpy(&len, bytes + p, 4);
        memcpy(&name, bytes + p + 4, 2);
        if (len < 6u + name || len > end - p - 4)
          break;
        if (name == sizeof(command) - 1 &&
            !memcmp(bytes + p + 6, command, name)) {
          WORD raw, mods;
          memcpy(&raw, bytes + p + 6 + name, 2);
          memcpy(&mods, bytes + p + 8 + name, 2);
          WORD vk = ((WORD(__cdecl*)(UINT))(host_base + 0x18370))(raw);
          if (raw && vk && mods <= 7)
            save_chord(vk | ((DWORD)mods << 8));
          break;
        }
        p += 4 + len;
      }
    }
  }
  free(bytes);
  CloseHandle(f);
}
static void sync_button(void) {
  if (!palette_button)
    return;
  BOOL on = state != NULL && !standby;
  BOOL enabled = on || available_view();
  if (!!IsWindowEnabled(palette_button) != enabled)
    EnableWindow(palette_button, enabled);
  if ((SendMessageW(palette_button, BM_GETCHECK, 0, 0) == BST_CHECKED) != on)
    SendMessageW(palette_button, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED,
                 0);
}
static void layout_button(HWND w) {
  RECT r;
  if (!palette_button || !GetClientRect(w, &r))
    return;
  SetWindowPos(palette_button, NULL, 0, max(0, r.bottom - row_height), r.right,
               row_height, SWP_NOZORDER | SWP_NOACTIVATE);
}
static LRESULT CALLBACK palette_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                     UINT_PTR id, DWORD_PTR data) {
  if (m == WM_COMMAND && (HWND)lp == palette_button &&
      HIWORD(wp) == BN_CLICKED) {
    activate_tool();
    sync_button();
    return 0;
  }
  if (m == WM_LBUTTONDOWN && state && !standby) {
    // The palette itself receives clicks on native tools, including a second
    // click on the brush that was selected before entering line selection.
    stop();
    sync_button();
  }
  if (m == WM_NCDESTROY) {
    if (palette_tip)
      DestroyWindow(palette_tip);
    palette_tip = palette_button = palette = NULL;
    RemoveWindowSubclass(w, palette_proc, id);
  }
  LRESULT r = DefSubclassProc(w, m, wp, lp);
  if (m == WM_WINDOWPOSCHANGING && !expanding) {
    WINDOWPOS* pos = (WINDOWPOS*)lp;
    RECT bounds;
    if (!(pos->flags & SWP_NOSIZE) && GetWindowRect(w, &bounds) &&
        pos->cy != bounds.bottom - bounds.top)
      pos->cy += row_height;
  }
  if (m == WM_SIZE)
    layout_button(w);
  return r;
}
static BOOL CALLBACK attach_palette(HWND w, LPARAM unused) {
  WCHAR name[32];
  if (!GetClassNameW(w, name, 32) || wcscmp(name, L"CToolPalette") ||
      GetAncestor(w, GA_ROOTOWNER) != frame)
    return TRUE;
  RECT r;
  if (!GetWindowRect(w, &r) ||
      !SetWindowSubclass(w, palette_proc, LINE_TOGGLE, 0))
    return TRUE;
  palette_button = CreateWindowExW(
      0, L"BUTTON", L"线条选中",
      WS_CHILD | WS_VISIBLE | BS_CHECKBOX | BS_PUSHLIKE | BS_ICON | BS_NOTIFY,
      0, 0, 1, 1, w, (HMENU)(UINT_PTR)LINE_TOGGLE, module, NULL);
  if (!palette_button) {
    RemoveWindowSubclass(w, palette_proc, LINE_TOGGLE);
    return TRUE;
  }
  palette = w;
  HDC dc = GetDC(w);
  int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
  if (dc)
    ReleaseDC(w, dc);
  int side = MulDiv(20, dpi, 96);
  row_height = side + 4;
  HICON icon = (HICON)LoadImageW(module, MAKEINTRESOURCEW(406), IMAGE_ICON,
                                 side, side, LR_SHARED);
  SendMessageW(palette_button, BM_SETIMAGE, IMAGE_ICON, (LPARAM)icon);
  SendMessageW(palette_button, WM_SETFONT,
               (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
  expanding = TRUE;
  MONITORINFO monitor = {sizeof(monitor)};
  int y = r.top;
  if (GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST),
                      &monitor) &&
      r.bottom + row_height > monitor.rcWork.bottom)
    y = max(monitor.rcWork.top,
            monitor.rcWork.bottom - (r.bottom - r.top + row_height));
  SetWindowPos(w, NULL, r.left, y, r.right - r.left,
               r.bottom - r.top + row_height, SWP_NOZORDER | SWP_NOACTIVATE);
  expanding = FALSE;
  layout_button(w);
  palette_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
                                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                CW_USEDEFAULT, w, NULL, module, NULL);
  if (palette_tip) {
    TOOLINFOW tip = {sizeof(tip)};
    tip.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tip.hwnd = w;
    tip.uId = (UINT_PTR)palette_button;
    tip.lpszText = L"线条选中（点选或沿线拖绘）";
    SendMessageW(palette_tip, TTM_ADDTOOLW, 0, (LPARAM)&tip);
  }
  sync_button();
  return FALSE;
}
