#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdint.h>
#include <wchar.h>

#include "../../../retas-devkit/plugin.h"

enum {
  EditorCommand = 0x6eb1,
  DefaultCommand = 0x6eb2,
  ScoreButton = 0x6eb3,
  ChildDpiChanged = 0x02e3
};
static const WCHAR label[] = L"高级摄影表…";
static const WCHAR auto_label[] = L"默认打开高级摄影表";
static const WCHAR settings[] = L"Software\\RETAS\\AdvancedTimeSheet";
static const WCHAR hover_property[] = L"Retas.AdvancedTimeSheet.Button.Hover";
static const WCHAR seen_property[] = L"Retas.AdvancedTimeSheet.Seen.v2";
static HWND frame;
static HWND menu_score;
static BOOL auto_open;

static BOOL class_is(HWND window, LPCWSTR name) {
  WCHAR actual[40];
  return window && GetClassNameW(window, actual, ARRAYSIZE(actual)) &&
         !wcscmp(actual, name);
}

static HWND score_ancestor(HWND window) {
  for (; window && window != frame; window = GetParent(window))
    if (class_is(window, L"CScoreWindow"))
      return window;
  return NULL;
}

static HWND active_score(void) {
  HWND score = score_ancestor(GetFocus());
  if (score)
    return score;
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  return mdi ? score_ancestor((HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0))
             : NULL;
}

static BOOL read_pointer(const void* location, void** result) {
  SIZE_T count = 0;
  return ReadProcessMemory(GetCurrentProcess(), location, result,
                           sizeof(*result), &count) &&
         count == sizeof(*result);
}

static BOOL absolute_sxf(const WCHAR* path) {
  if (!((path[0] && path[1] == L':' && path[2] == L'\\') ||
        (path[0] == L'\\' && path[1] == L'\\')))
    return FALSE;
  const WCHAR* ext = wcsrchr(path, L'.');
  if (!ext || _wcsicmp(ext, L".sxf"))
    return FALSE;
  DWORD attrs = GetFileAttributesW(path);
  return attrs != INVALID_FILE_ATTRIBUTES &&
         !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL score_path(HWND score, WCHAR path[MAX_PATH]) {
  // Stylos 2.6.0 score-window and score-document classes, pinned to the
  // supported image. Verify both vtables before consulting its path adapter.
  BYTE* image = (BYTE*)GetModuleHandleW(NULL);
  BYTE* window = (BYTE*)GetWindowLongPtrW(score, GWLP_USERDATA);
  void* window_type = NULL;
  void* doc = NULL;
  void* doc_type = NULL;
  void* adapter = NULL;
  if (!window || !read_pointer(window, &window_type) ||
      window_type != image + 0x5d287c || !read_pointer(window + 0x98, &doc) ||
      !doc || !read_pointer(doc, &doc_type) || doc_type != image + 0x5dc9cc ||
      !read_pointer(image + 0x5cfe94, &adapter) || !adapter)
    return FALSE;
  MEMORY_BASIC_INFORMATION region;
  if (!VirtualQuery(adapter, &region, sizeof(region)) ||
      region.State != MEM_COMMIT ||
      !(region.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                          PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
    return FALSE;
  typedef void(__thiscall * PathText)(void*, char*);
  char raw[8192] = {0};
  ((PathText)adapter)((BYTE*)doc + 0x10, raw);
  raw[sizeof(raw) - 1] = 0;
  return raw[0] && MultiByteToWideChar(CP_ACP, 0, raw, -1, path, MAX_PATH) &&
         absolute_sxf(path);
}

static void launch(HWND score, BOOL automatic) {
  WCHAR file[MAX_PATH], path[MAX_PATH] = L"", argument[MAX_PATH + 64];
  if (!score_path(score, path)) {
    if (automatic)
      return;
    path[0] = L'\0';
  }
  DWORD length = GetModuleFileNameW(NULL, file, ARRAYSIZE(file));
  if (!length || length >= ARRAYSIZE(file))
    return;
  WCHAR* leaf = wcsrchr(file, L'\\');
  if (!leaf ||
      ARRAYSIZE(file) - (leaf - file) < ARRAYSIZE(L"\\AdvancedTimeSheet.exe"))
    return;
  wcscpy(leaf, L"\\AdvancedTimeSheet.exe");
  int n = swprintf(argument, ARRAYSIZE(argument), L"--host-score %u \"%ls\"",
                   (unsigned int)(UINT_PTR)frame, path);
  if (n < 0 || n >= (int)ARRAYSIZE(argument))
    return;
  if ((INT_PTR)ShellExecuteW(frame, L"open", file, argument, NULL,
                             SW_SHOWNORMAL) <= 32 &&
      !automatic)
    MessageBoxW(frame, L"无法打开高级摄影表。请核对插件管理器中的安装。", label,
                MB_ICONWARNING);
}

static void place_button(HWND score, HWND button) {
  if (!button)
    return;
  RECT client;
  if (!GetClientRect(score, &client))
    return;
  typedef UINT(WINAPI * DpiForWindow)(HWND);
  DpiForWindow query = (DpiForWindow)GetProcAddress(
      GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
  UINT dpi = query ? query(score) : 96;
  if (!dpi)
    dpi = 96;
  int width = MulDiv(107, dpi, 96);
  BOOL fits = client.right >= MulDiv(385, dpi, 96);
  if (fits)
    SetWindowPos(button, HWND_TOP, client.right - width - MulDiv(6, dpi, 96),
                 MulDiv(2, dpi, 96), width, MulDiv(23, dpi, 96),
                 SWP_NOACTIVATE);
  ShowWindow(button, fits ? SW_SHOWNOACTIVATE : SW_HIDE);
}

/* Aqua's five-stop gel, mirrored in GDI for the existing native child button.
 * Only this child is owner-drawn. The parent retains the stock controls. */
static COLORREF blend(COLORREF a, COLORREF b, int weight) {
  return RGB((GetRValue(a) * (256 - weight) + GetRValue(b) * weight) / 256,
             (GetGValue(a) * (256 - weight) + GetGValue(b) * weight) / 256,
             (GetBValue(a) * (256 - weight) + GetBValue(b) * weight) / 256);
}

static LRESULT CALLBACK gel_hover(HWND window, UINT message, WPARAM wp,
                                  LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  (void)data;
  if (message == WM_MOUSEMOVE && !GetPropW(window, hover_property)) {
    TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
    TrackMouseEvent(&track);
    SetPropW(window, hover_property, (HANDLE)(UINT_PTR)1);
    InvalidateRect(window, NULL, FALSE);
  }
  if (message == WM_MOUSELEAVE) {
    RemovePropW(window, hover_property);
    InvalidateRect(window, NULL, FALSE);
  }
  if (message == WM_NCDESTROY) {
    RemovePropW(window, hover_property);
    RemoveWindowSubclass(window, gel_hover, id);
  }
  return DefSubclassProc(window, message, wp, lp);
}

/* A capsule sampled at four-by-four subpixels. Using the same silhouette
 * for the rim, body, highlights and shadow keeps every layer antialiased.
 * The gradient and highlight proportions follow Aqua's button component. */
enum { subpixels = 8, sample_count = 16 };

static int capsule_coverage(int x, int y, RECT box) {
  int left = box.left * subpixels, right = box.right * subpixels;
  int top = box.top * subpixels, bottom = box.bottom * subpixels;
  int radius = (bottom - top) / 2, middle = top + radius;
  if (radius <= 0 || right - left < 2 * radius)
    return 0;
  int count = 0;
  for (int sy = 1; sy < subpixels; sy += 2) {
    int dy = y * subpixels + sy - middle;
    for (int sx = 1; sx < subpixels; sx += 2) {
      int position = x * subpixels + sx, dx = 0;
      if (position < left + radius)
        dx = position - left - radius;
      else if (position > right - radius)
        dx = position - right + radius;
      if (dx * (int64_t)dx + dy * (int64_t)dy < radius * (int64_t)radius)
        ++count;
    }
  }
  return count;
}

static DWORD dib_pixel(COLORREF color) {
  return ((DWORD)GetRValue(color) << 16) | ((DWORD)GetGValue(color) << 8) |
         GetBValue(color);
}

static void paint_gel(DWORD* pixels, int width, int height, BOOL pressed,
                      BOOL enabled, BOOL hover) {
  const int unit = height / 23 > 0 ? height / 23 : 1;
  const int top = (pressed ? 2 : 1) * unit, bottom = height - 2 * unit;
  RECT body = {2 * unit, top, width - 2 * unit, bottom};
  RECT core = body, shadow = body;
  InflateRect(&core, -unit, -unit);
  OffsetRect(&shadow, 0, unit);
  InflateRect(&shadow, unit, unit);
  RECT cap = {width * 7 / 100 + 2 * unit, top + 2 * unit,
              width - width * 7 / 100 - 2 * unit,
              top + (bottom - top) * 48 / 100};
  const int stops[] = {0, 42, 51, 78, 100};
  const COLORREF gel[] = {RGB(197, 251, 254), RGB(90, 217, 233),
                          RGB(26, 151, 180), RGB(75, 199, 219),
                          RGB(177, 246, 248)};
  COLORREF background = GetSysColor(COLOR_BTNFACE);
  COLORREF rim = enabled ? RGB(46, 140, 161) : RGB(143, 156, 158);
  for (int y = 0; y < height; ++y) {
    int relative = 100 * (y - top) / (bottom - top - 1);
    if (relative < 0)
      relative = 0;
    if (relative > 100)
      relative = 100;
    int i = 0;
    while (i < 3 && relative > stops[i + 1])
      ++i;
    COLORREF face =
        blend(gel[i], gel[i + 1],
              256 * (relative - stops[i]) / (stops[i + 1] - stops[i]));
    if (pressed)
      face = blend(face, RGB(17, 103, 125), 41);
    else if (hover)
      face = blend(face, RGB(235, 255, 255), 36);
    if (!enabled)
      face = blend(face, RGB(201, 203, 203), 166);
    int light =
        cap.bottom > cap.top && y >= cap.top && y < cap.bottom
            ? (enabled ? 215 : 130) * (cap.bottom - y) / (cap.bottom - cap.top)
            : 0;
    for (int x = 0; x < width; ++x) {
      COLORREF pixel =
          blend(background, RGB(86, 117, 123),
                capsule_coverage(x, y, shadow) * 56 / sample_count);
      int outer = capsule_coverage(x, y, body);
      if (outer) {
        int inner = capsule_coverage(x, y, core);
        COLORREF color = blend(rim, face, 256 * inner / outer);
        if (light)
          color = blend(color, RGB(255, 255, 255),
                        light * capsule_coverage(x, y, cap) / sample_count);
        pixel = blend(pixel, color, 256 * outer / sample_count);
      }
      pixels[y * width + x] = dib_pixel(pixel);
    }
  }
}

static void native_button(const DRAWITEMSTRUCT* item) {
  const int width = item->rcItem.right - item->rcItem.left,
            height = item->rcItem.bottom - item->rcItem.top;
  if (width < 12 || height < 10)
    return;
  HDC dc = CreateCompatibleDC(item->hDC);
  if (!dc)
    return;
  BITMAPINFO info = {
      {sizeof(info.bmiHeader), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0},
      {{0}}};
  void* pixels = NULL;
  HBITMAP bitmap =
      CreateDIBSection(item->hDC, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
  if (!bitmap) {
    DeleteDC(dc);
    return;
  }
  HGDIOBJ previous = SelectObject(dc, bitmap);
  BOOL pressed = (item->itemState & ODS_SELECTED) != 0;
  BOOL enabled = (item->itemState & ODS_DISABLED) == 0;
  BOOL hover = GetPropW(item->hwndItem, hover_property) != NULL;
  paint_gel(pixels, width, height, pressed, enabled, hover);

  LOGFONTW font = {0};
  GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(font), &font);
  font.lfHeight = -(height * 54 / 100);
  font.lfWeight = FW_BOLD;
  font.lfQuality = CLEARTYPE_QUALITY;
  HFONT face = CreateFontIndirectW(&font);
  HGDIOBJ old_font = face ? SelectObject(dc, face) : NULL;
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, enabled ? RGB(0, 0, 0) : RGB(82, 89, 89));
  RECT area = {2, pressed ? 2 : 1, width - 2, height - 2};
  DrawTextW(dc, L"高级摄影表", -1, &area,
            DT_VCENTER | DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
  if (item->itemState & ODS_FOCUS) {
    InflateRect(&area, -8, -2);
    DrawFocusRect(dc, &area);
  }
  if (face) {
    SelectObject(dc, old_font);
    DeleteObject(face);
  }
  BitBlt(item->hDC, item->rcItem.left, item->rcItem.top, width, height, dc, 0,
         0, SRCCOPY);
  SelectObject(dc, previous);
  DeleteObject(bitmap);
  DeleteDC(dc);
}

static LRESULT CALLBACK score_proc(HWND window, UINT message, WPARAM wp,
                                   LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  HWND button = (HWND)data;
  if (message == WM_DRAWITEM && wp == ScoreButton && lp &&
      ((const DRAWITEMSTRUCT*)lp)->hwndItem == button) {
    native_button((const DRAWITEMSTRUCT*)lp);
    return TRUE;
  }
  if (message == WM_COMMAND && LOWORD(wp) == ScoreButton &&
      (HWND)lp == button) {
    launch(window, FALSE);
    return 0;
  }
  if (message == WM_NCDESTROY) {
    RemovePropW(window, seen_property);
    RemoveWindowSubclass(window, score_proc, id);
  }
  LRESULT result = DefSubclassProc(window, message, wp, lp);
  if (message == WM_SIZE || message == ChildDpiChanged)
    place_button(window, button);
  return result;
}

static void attach_score(HWND score) {
  if (!score || GetDlgItem(score, ScoreButton))
    return;
  HWND button = CreateWindowExW(
      0, L"BUTTON", L"高级摄影表", WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, score,
      (HMENU)(UINT_PTR)ScoreButton, GetModuleHandleW(NULL), NULL);
  if (!button)
    return;
  SendMessageW(button, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT),
               FALSE);
  if (!SetWindowSubclass(score, score_proc, ScoreButton, (DWORD_PTR)button)) {
    DestroyWindow(button);
    return;
  }
  SetWindowSubclass(button, gel_hover, ScoreButton, 0);
  place_button(score, button);
}

static HMENU score_menu(HWND window) {
  HMENU menu = GetMenu(window);
  for (int i = 0; i < GetMenuItemCount(menu); ++i) {
    WCHAR title[96];
    if (!GetMenuStringW(menu, i, title, ARRAYSIZE(title), MF_BYPOSITION))
      continue;
    if (wcsstr(title, L"摄影表") || wcsstr(title, L"攝影表") ||
        wcsstr(title, L"タイムシート") || wcsstr(title, L"Time Sheet"))
      return GetSubMenu(menu, i);
  }
  return NULL;
}

static void update_menu(HWND window) {
  HMENU menu = score_menu(window);
  if (!menu)
    return;
  if (GetMenuState(menu, EditorCommand, MF_BYCOMMAND) == (UINT)-1) {
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, EditorCommand, label);
    AppendMenuW(menu, MF_STRING, DefaultCommand, auto_label);
  }
  EnableMenuItem(menu, EditorCommand,
                 MF_BYCOMMAND | (active_score() ? MF_ENABLED : MF_GRAYED));
  CheckMenuItem(menu, DefaultCommand,
                MF_BYCOMMAND | (auto_open ? MF_CHECKED : MF_UNCHECKED));
}

static LRESULT CALLBACK frame_proc(HWND window, UINT message, WPARAM wp,
                                   LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  (void)data;
  if (message == WM_COMMAND && !lp) {
    if (LOWORD(wp) == EditorCommand) {
      HWND score = active_score();
      if (score)
        launch(score, FALSE);
      return 0;
    }
    if (LOWORD(wp) == DefaultCommand) {
      DWORD enabled = !auto_open;
      if (RegSetKeyValueW(HKEY_CURRENT_USER, settings, L"AutoOpen", REG_DWORD,
                          &enabled, sizeof(enabled)) == ERROR_SUCCESS)
        auto_open = enabled;
      update_menu(window);
      return 0;
    }
  }
  if (message == WM_NCDESTROY) {
    RemoveWindowSubclass(window, frame_proc, id);
    frame = menu_score = NULL;
  }
  LRESULT result = DefSubclassProc(window, message, wp, lp);
  if (message == WM_INITMENU || message == WM_INITMENUPOPUP)
    update_menu(window);
  return result;
}

static void WINAPI observe(MSG* message) {
  if (!frame) {
    HWND root = GetAncestor(message->hwnd, GA_ROOT);
    if (!class_is(root, L"DrawFrameWnd") ||
        !SetWindowSubclass(root, frame_proc, EditorCommand, 0))
      return;
    frame = root;
    update_menu(frame);
  }
  HWND active = active_score();
  if (active == menu_score)
    return;
  menu_score = active;
  update_menu(frame);
  attach_score(active);
  if (active && !GetPropW(active, seen_property) &&
      SetPropW(active, seen_property, (HANDLE)(UINT_PTR)1) && auto_open)
    launch(active, TRUE);
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->size < sizeof(*plugin))
    return FALSE;
  DWORD enabled = 0, size = sizeof(enabled);
  if (RegGetValueW(HKEY_CURRENT_USER, settings, L"AutoOpen", RRF_RT_REG_DWORD,
                   NULL, &enabled, &size) == ERROR_SUCCESS)
    auto_open = enabled != 0;
  plugin->message = observe;
  return TRUE;
}
