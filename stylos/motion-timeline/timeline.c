#define UNICODE
#define _UNICODE
#define PreviewTitle L"更好的动检播放"
enum { PreviewCommand = 41000, Play = 101, First, Cursor, Last, Tracks };
#include <math.h>

#include "../../better-canvas/CanvasView.h"
#include "../exposure-cache/preview_client.h"
#include "../motion-check/src/display_bitmap.h"

static const WCHAR pref[] =
    L"Software\\CELSYS\\RETAS STUDIO\\Stylos\\MotionTimeline";
static PreviewClient client;
static HWND panel, screen, canvas, list, sliders[3], labels[3], button;
static HWND native_screen;
static HHOOK key_hook;
static BOOL launching, attach_pending, added_child_clip;
static HDC back_dc;
static HBITMAP back_bitmap;
static SIZE back_size;
static DWORD* back_pixels;
static BOOL repaint_back;
static BOOL seek_native, filtered;
static BYTE* image_base;
static POINT corners[3];
static RECT artwork_viewport;
static BOOL mapped;
// MotionCheckWnd polls the thread queue for virtual keys instead of
// handling them in its window procedure. Feed palette commands at that poll.
static UINT pending_native_key;
static int(__cdecl* poll_player_key)(void);
static void native_key(UINT vk) {
  if (native_screen && pending_native_key != VK_ESCAPE)
    pending_native_key = vk;
}
static void dispatch_palette(void) {
  MSG msg;
  for (int i = 0; panel && i < 32 && PeekMessageW(&msg, panel, 0, 0, PM_REMOVE);
       ++i) {
    if (msg.message == WM_QUIT) {
      PostQuitMessage((int)msg.wParam);
      break;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  // Stylos polls WM_KEYDOWN..WM_KEYUP in its modal loop. Alt accelerators
  // arrive as WM_SYSKEYDOWN and otherwise survive until the editor resumes.
  for (int i = 0;
       panel && i < 16 &&
       PeekMessageW(&msg, NULL, WM_SYSKEYDOWN, WM_SYSKEYUP, PM_REMOVE);
       ++i) {
    if (msg.message == WM_QUIT) {
      PostQuitMessage((int)msg.wParam);
      break;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
  while (panel &&
         PeekMessageW(&msg, NULL, WM_COMMAND, WM_COMMAND, PM_NOREMOVE) &&
         msg.message == WM_COMMAND && LOWORD(msg.wParam) == PreviewCommand &&
         !msg.lParam)
    PeekMessageW(&msg, NULL, WM_COMMAND, WM_COMMAND, PM_REMOVE);
}
static BOOL timeline_shortcut(const MSG* msg);
static int __cdecl poll_timeline_key(void) {
  if (native_screen && panel)
    dispatch_palette();
  int original = poll_player_key();
  if (native_screen && panel && original && !pending_native_key) {
    MSG msg = {.hwnd = native_screen,
               .message = WM_KEYDOWN,
               .wParam = (WPARAM)original};
    if (timeline_shortcut(&msg))
      original = 0;
  }
  if (!native_screen || !pending_native_key)
    return original;
  UINT vk = pending_native_key;
  pending_native_key = 0;
  return original == VK_ESCAPE ? original : (int)vk;
}
static LRESULT CALLBACK playback_keys(int, WPARAM, LPARAM);
static const RetasShortcutsV2* shortcuts;
static WCHAR opening_sheet[MAX_PATH];
static HBITMAP bitmap;
static HANDLE surface, viewport_map;
static PreviewViewport* viewport;
static SIZE viewport_size, bitmap_size;
static LONG displayed_revision;
static int step_direction, step_candidate;
static LONG step_baseline;
static const BYTE* shared;
static void* bits;
static int first, last, frame, submitted;
static LONG pending;
static BOOL ready, playing, changed, obsolete;
/* Deadlines use milliseconds multiplied by the sheet rate to retain fractional
 * frame periods. */
static ULONGLONG next_frame;
static DWORD on_canvas(void) {
  DWORD value = 0, n = sizeof(value);
  RegGetValueW(HKEY_CURRENT_USER, pref, L"Canvas", RRF_RT_REG_DWORD, NULL,
               &value, &n);
  return value;
}
static INT_PTR CALLBACK preferences(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m != WM_INITDIALOG)
    return FALSE;
  CheckDlgButton(w, 201, on_canvas() ? BST_CHECKED : BST_UNCHECKED);
  return TRUE;
}
static HWND WINAPI create_page(HWND parent, RECT area) {
  return settings_page(parent, area, preferences);
}
static void WINAPI accept_page(HWND w) {
  DWORD value = IsDlgButtonChecked(w, 201) == BST_CHECKED;
  if (RegSetKeyValueW(HKEY_CURRENT_USER, pref, L"Canvas", REG_DWORD, &value,
                      sizeof(value)) != ERROR_SUCCESS)
    MessageBoxW(w, L"无法保存画布播放设置。", PreviewTitle, MB_ICONERROR);
}
static HWND find_canvas(void) {
  HWND mdi = FindWindowExW(main_frame, NULL, L"MDIClient", NULL);
  HWND w = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  WCHAR cls[32];
  if (w && GetClassNameW(w, cls, 32) && !wcscmp(cls, L"CCelWindow"))
    return w;
  w = mdi ? FindWindowExW(mdi, NULL, L"CCelWindow", NULL) : NULL;
  // With only the score open, its MDI client area is the preview canvas.
  return w ? w : (mdi ? FindWindowExW(mdi, NULL, L"CScoreWindow", NULL) : NULL);
}
static BOOL canvas_projection(RECT* clip, POINT points[3]) {
  WCHAR cls[32];
  if (!canvas || !client.data || client.data->width <= 0 ||
      !GetClassNameW(canvas, cls, ARRAYSIZE(cls)) || wcscmp(cls, L"CCelWindow"))
    return FALSE;
  BYTE* object = (BYTE*)GetWindowLongPtrW(canvas, GWLP_USERDATA);
  if (!object || *(BYTE**)object != image_base + CanvasVtable ||
      *(HWND*)(object + 4) != canvas)
    return FALSE;
  BYTE* view = *(BYTE**)(object + CanvasView);
  if (!view)
    return FALSE;
  GetStylosViewport(image_base + OriginalViewport, view, clip);
  double source[3][2] = {{0, 0},
                         {client.data->width, 0},
                         {0, client.data->height}};
  for (int i = 0; i < 3; ++i) {
    double pt[2];
    MapStylosPoint(image_base + ArtworkToClient, view, pt, source[i]);
    points[i] = (POINT){(LONG)lround(pt[0]), (LONG)lround(pt[1])};
  }
  return TRUE;
}
static void update_positions(void) {
  const WCHAR* names[] = {L"起点", L"当前", L"终点"};
  int values[] = {first, frame, last};
  for (int i = 0; i < 3; i++) {
    WCHAR label[40];
    swprintf(label, 40, L"%ls %d", names[i], values[i] + 1);
    SetWindowTextW(labels[i], label);
    SendMessageW(sliders[i], TBM_SETPOS, TRUE, values[i]);
  }
}
static void request_frame(void) {
  PreviewControl* r = client.data;
  if (pending || !ready || !changed)
    return;
  if (viewport) {
    viewport->client_width = mapped ? client.data->width : viewport_size.cx;
    viewport->client_height = mapped ? client.data->height : viewport_size.cy;
  }
  r->frame = submitted = step_direction ? step_candidate : frame;
  for (int i = 0; i < 2 * r->layers; ++i)
    r->selected[i] = ListView_GetCheckState(list, i) != 0;
  pending = InterlockedIncrement(&r->request);
  changed = obsolete = FALSE;
  SetEvent(client.go);
}
static BOOL display_frame(void) {
  PreviewControl* r = client.data;
  LONG revision = InterlockedCompareExchange(&r->progress, 0, 0);
  if (bitmap && revision && revision == displayed_revision)
    return TRUE;
  if (!surface) {
    if (r->width < 1 || r->height < 1 ||
        (ULONGLONG)r->width * r->height > 64ull * 1024 * 1024)
      return FALSE;
    WCHAR name[96];
    preview_object(name, GetCurrentProcessId(), client.serial, 0, L"pixels");
    surface = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (!surface)
      return FALSE;
    shared = MapViewOfFile(surface, FILE_MAP_READ, 0, 0,
                           (SIZE_T)r->width * r->height * 4);
    if (!shared)
      return FALSE;
  }
  LONG width =
      viewport && viewport->image_width ? viewport->image_width : r->width;
  LONG height =
      viewport && viewport->image_height ? viewport->image_height : r->height;
  if (width < 1 || height < 1 || width > r->width || height > r->height)
    return FALSE;
  if (!bitmap || bitmap_size.cx != width || bitmap_size.cy != height) {
    BITMAPINFO info;
    bitmap_info(&info, width, height);
    if (bitmap)
      DeleteObject(bitmap);
    bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bitmap)
      return FALSE;
    bitmap_size = (SIZE){width, height};
  }
  GdiFlush();
  memcpy(bits, shared, (size_t)width * height * 4);
  displayed_revision = revision;
  if (!native_screen) {
    repaint_back = TRUE;
    InvalidateRect(screen, NULL, FALSE);
  }
  return TRUE;
}
static void tick(void) {
  PreviewControl* r = client.data;
  LONG state = preview_state(&client);
  if (state == PreviewError) {
    KillTimer(panel, 1);
    show_preview_error(&client);
    DestroyWindow(panel);
    return;
  }
  if (!native_screen) {
    if (!IsWindow(screen)) {
      DestroyWindow(panel);
      return;
    }
    RECT bounds, shown;
    GetClientRect(GetParent(screen), &bounds);
    GetWindowRect(screen, &shown);
    MapWindowPoints(NULL, canvas, (POINT*)&shown, 2);
    POINT projected[3];
    RECT clip;
    BOOL has_view = canvas_projection(&clip, projected);
    if (has_view)
      bounds = clip;
    if (mapped != has_view ||
        (has_view && (memcmp(projected, corners, sizeof corners) ||
                      !EqualRect(&clip, &artwork_viewport)))) {
      repaint_back = TRUE;
      mapped = has_view;
      if (mapped) {
        memcpy(corners, projected, sizeof corners);
        artwork_viewport = clip;
      }
      InvalidateRect(screen, NULL, FALSE);
    }
    if (!EqualRect(&bounds, &shown))
      SetWindowPos(screen, NULL, bounds.left, bounds.top,
                   bounds.right - bounds.left, bounds.bottom - bounds.top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
  }
  RECT rect;
  if (!native_screen && viewport && GetClientRect(screen, &rect) &&
      (rect.right != viewport_size.cx || rect.bottom != viewport_size.cy)) {
    viewport_size = (SIZE){rect.right, rect.bottom};
    changed = obsolete = TRUE;
  }
  if (!ready && state == PreviewReady) {
    if (r->layers <= 0 || r->layers > PreviewLayers || r->frames <= 0 ||
        r->fps <= 0) {
      DestroyWindow(panel);
      return;
    }
    for (int i = 0; i < 2 * r->layers; ++i) {
      WCHAR text[100];
      swprintf(text, 100, L"%ls  ·  %ls", i < r->layers ? L"原画" : L"动画",
               r->labels[i]);
      LVITEMW item = {.mask = LVIF_TEXT, .iItem = i, .pszText = text};
      ListView_InsertItem(list, &item);
      ListView_SetCheckState(list, i, r->enabled[i]);
    }
    frame = first = 0;
    last = r->frames - 1;
    for (int i = 0; i < 3; i++)
      SendMessageW(sliders[i], TBM_SETRANGEMAX, TRUE, last);
    ready = playing = changed = TRUE;
    EnableWindow(button, TRUE);
    SetWindowTextW(button, L"暂停");
    next_frame = GetTickCount64() * r->fps + 1000;
    update_positions();
  }
  if (!ready || native_screen)
    return;
  if (pending && InterlockedCompareExchange(&r->response, 0, 0) == pending) {
    pending = 0;
    if (step_direction && !obsolete && submitted == step_candidate) {
      LONG revision = InterlockedCompareExchange(&r->progress, 0, 0);
      BOOL starting = step_baseline == 0;
      if (starting)
        step_baseline = revision;
      if (starting || (revision == step_baseline && submitted != frame)) {
        step_candidate += step_direction;
        if (step_candidate < first)
          step_candidate = last;
        if (step_candidate > last)
          step_candidate = first;
        changed = TRUE;
        request_frame();
        return;
      }
      frame = submitted;
      step_direction = 0;
      update_positions();
    }
    if (!obsolete && submitted == frame && !display_frame()) {
      KillTimer(panel, 1);
      MessageBoxW(panel, L"无法显示动检画面。", PreviewTitle, MB_ICONERROR);
      DestroyWindow(panel);
      return;
    }
  }
  ULONGLONG now = GetTickCount64() * r->fps;
  if (playing && !pending && !changed && now >= next_frame) {
    frame = frame >= last ? first : frame + 1;
    changed = TRUE;
    update_positions();
    next_frame = max(next_frame + 1000, now + 1);
  }
  request_frame();
}
static void release_back_buffer(void) {
  if (back_dc)
    DeleteDC(back_dc);
  if (back_bitmap)
    DeleteObject(back_bitmap);
  back_pixels = NULL;
  back_dc = NULL;
  back_bitmap = NULL;
  back_size = (SIZE){0, 0};
}
// Invert the projected image basis once per paint. Intersect each scanline
// with the paper before sampling, including when the canvas is mirrored.
static void draw_rotated(const POINT dest[3]) {
  double ax = (double)dest[1].x - dest[0].x, ay = (double)dest[1].y - dest[0].y;
  double bx = (double)dest[2].x - dest[0].x, by = (double)dest[2].y - dest[0].y;
  double det = ax * by - ay * bx;
  if (!det)
    return;
  GdiFlush();
  double du = by * bitmap_size.cx / det, dv = -ay * bitmap_size.cy / det;
  for (int y = 0; y < back_size.cy; ++y) {
    double dy = y + 0.5 - dest[0].y, dx = 0.5 - dest[0].x;
    double u = dx * du - dy * bx * bitmap_size.cx / det;
    double v = dx * dv + dy * ax * bitmap_size.cy / det;
    double lo = 0, hi = back_size.cx - 1;
    if (du) {
      double a = -u / du, b = (bitmap_size.cx - u) / du;
      lo = fmax(lo, fmin(a, b));
      hi = fmin(hi, fmax(a, b));
    } else if (u < 0 || u >= bitmap_size.cx)
      continue;
    if (dv) {
      double a = -v / dv, b = (bitmap_size.cy - v) / dv;
      lo = fmax(lo, fmin(a, b));
      hi = fmin(hi, fmax(a, b));
    } else if (v < 0 || v >= bitmap_size.cy)
      continue;
    if (lo > hi)
      continue;
    int first_x = (int)ceil(lo), last_x = (int)floor(hi);
    u += first_x * du;
    v += first_x * dv;
    DWORD* row = back_pixels + (size_t)y * back_size.cx;
    for (int x = first_x; x <= last_x; ++x, u += du, v += dv) {
      if (u >= 0 && v >= 0 && u < bitmap_size.cx && v < bitmap_size.cy)
        row[x] = ((DWORD*)bits)[(size_t)(int)v * bitmap_size.cx + (int)u];
    }
  }
}
static BOOL prepare_back_buffer(HDC target, RECT rect) {
  if (rect.right <= 0 || rect.bottom <= 0)
    return FALSE;
  if (rect.right != back_size.cx || rect.bottom != back_size.cy) {
    release_back_buffer();
    back_dc = CreateCompatibleDC(target);
    BITMAPINFO info;
    bitmap_info(&info, rect.right, rect.bottom);
    back_bitmap = CreateDIBSection(target, &info, DIB_RGB_COLORS,
                                   (void**)&back_pixels, NULL, 0);
    if (!back_dc || !back_bitmap || !SelectObject(back_dc, back_bitmap)) {
      release_back_buffer();
      return FALSE;
    }
    back_size = (SIZE){rect.right, rect.bottom};
    repaint_back = TRUE;
  }
  if (!repaint_back)
    return TRUE;
  HDC dc = back_dc;
  FillRect(dc, &rect, (HBRUSH)GetStockObject(DKGRAY_BRUSH));
  if (bitmap && client.data) {
    int width = client.data->width, height = client.data->height;
    int dw = rect.right, dh = MulDiv(dw, height, width);
    if (dh > rect.bottom) {
      dh = rect.bottom;
      dw = MulDiv(dh, width, height);
    }
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, bitmap);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, NULL);
    if (mapped) {
      POINT dest[3];
      for (int i = 0; i < 3; ++i)
        dest[i] = (POINT){corners[i].x - artwork_viewport.left,
                          corners[i].y - artwork_viewport.top};
      if (dest[0].y == dest[1].y && dest[0].x == dest[2].x)
        StretchBlt(dc, dest[0].x, dest[0].y, dest[1].x - dest[0].x,
                   dest[2].y - dest[0].y, mem, 0, 0, bitmap_size.cx,
                   bitmap_size.cy, SRCCOPY);
      else
        draw_rotated(dest);
    } else if (dw == bitmap_size.cx && dh == bitmap_size.cy)
      BitBlt(dc, (rect.right - dw) / 2, (rect.bottom - dh) / 2, dw, dh, mem, 0,
             0, SRCCOPY);
    else
      StretchBlt(dc, (rect.right - dw) / 2, (rect.bottom - dh) / 2, dw, dh, mem,
                 0, 0, bitmap_size.cx, bitmap_size.cy, SRCCOPY);
    SelectObject(mem, old);
    DeleteDC(mem);
  }
  repaint_back = FALSE;
  return TRUE;
}
static LRESULT CALLBACK screen_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == WM_ERASEBKGND)
    return 1;
  if (m == WM_NCHITTEST && !IsWindowEnabled(w))
    return HTTRANSPARENT;
  if (m == WM_CLOSE || (m == WM_KEYDOWN && wp == VK_ESCAPE)) {
    PostMessageW(panel, WM_CLOSE, 0, 0);
    return 0;
  }
  if (m == WM_PAINT || m == WM_PRINTCLIENT) {
    PAINTSTRUCT paint;
    HDC dc = m == WM_PAINT ? BeginPaint(w, &paint) : (HDC)wp;
    RECT rect;
    GetClientRect(w, &rect);
    if (prepare_back_buffer(dc, rect)) {
      RECT area = m == WM_PAINT ? paint.rcPaint : rect;
      BitBlt(dc, area.left, area.top, area.right - area.left,
             area.bottom - area.top, back_dc, area.left, area.top, SRCCOPY);
    }
    if (m == WM_PAINT)
      EndPaint(w, &paint);
    return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}
static HWND control(HWND w, const WCHAR* cls, const WCHAR* text, DWORD style,
                    int id, int x, int y, int width, int height) {
  HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y,
                           width, height, w, (HMENU)(UINT_PTR)id, module, NULL);
  SendMessageW(h, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
  return h;
}
static LRESULT CALLBACK panel_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  switch (m) {
    case WM_CREATE: {
      button = control(w, L"BUTTON", L"正在读取律表…", WS_TABSTOP, Play, 8, 6,
                       135, 25);
      EnableWindow(button, FALSE);
      for (int i = 0; i < 3; i++) {
        labels[i] = control(w, L"STATIC", L"", SS_CENTERIMAGE, 0, 8,
                            38 + 32 * i, 78, 24);
        sliders[i] = control(w, TRACKBAR_CLASSW, L"",
                             TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, First + i, 86,
                             38 + 32 * i, 250, 28);
      }
      list = control(w, WC_LISTVIEWW, L"",
                     LVS_REPORT | LVS_NOCOLUMNHEADER | WS_BORDER | WS_TABSTOP,
                     Tracks, 8, 138, 320, 160);
      ListView_SetExtendedListViewStyle(
          list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
      LVCOLUMNW column = {.mask = LVCF_WIDTH, .cx = 270};
      ListView_InsertColumn(list, 0, &column);
      return 0;
    }
    case WM_SIZE:
      for (int i = 0; i < 3; i++)
        MoveWindow(sliders[i], 86, 38 + 32 * i, max(20, (int)LOWORD(lp) - 94),
                   28, TRUE);
      MoveWindow(list, 8, 138, max(50, (int)LOWORD(lp) - 16),
                 max(45, (int)HIWORD(lp) - 146), TRUE);
      ListView_SetColumnWidth(list, 0, max(50, (int)LOWORD(lp) - 42));
      return 0;
    case WM_GETMINMAXINFO:
      ((MINMAXINFO*)lp)->ptMinTrackSize = (POINT){300, 250};
      return 0;
    case WM_COMMAND:
      if (LOWORD(wp) == Play && ready) {
        step_direction = 0;
        if (native_screen)
          native_key(VK_SPACE);
        playing = !playing;
        SetWindowTextW(button, playing ? L"暂停" : L"播放");
        next_frame = GetTickCount64() * client.data->fps + 1000;
      }
      return 0;
    case WM_HSCROLL:
      if (ready) {
        step_direction = 0;
        int pos = (int)SendMessageW((HWND)lp, TBM_GETPOS, 0, 0);
        if ((HWND)lp == sliders[0])
          first = min(pos, last);
        if ((HWND)lp == sliders[2])
          // Win32 max macro. NOLINTNEXTLINE(build/include_what_you_use)
          last = max(pos, first);
        if ((HWND)lp == sliders[1])
          frame = pos;
        if (frame < first)
          frame = first;
        if (frame > last)
          frame = last;
        changed = obsolete = TRUE;
        update_positions();
        next_frame = GetTickCount64() * client.data->fps + 1000;
        if (native_screen) {
          seek_native = TRUE;
          if (!playing)
            native_key(VK_RIGHT);
        } else
          request_frame();
      }
      return 0;
    case WM_NOTIFY:
      if (ready && ((NMHDR*)lp)->hwndFrom == list &&
          ((NMHDR*)lp)->code == LVN_ITEMCHANGED) {
        NMLISTVIEW* e = (NMLISTVIEW*)lp;
        if ((e->uNewState ^ e->uOldState) & LVIS_STATEIMAGEMASK) {
          step_direction = 0;
          changed = obsolete = TRUE;
          if (native_screen && !playing) {
            seek_native = TRUE;
            native_key(VK_RIGHT);
          }
        }
      }
      break;
    case WM_TIMER:
      tick();
      return 0;
    case WM_DESTROY:
      KillTimer(w, 1);
      if (key_hook)
        UnhookWindowsHookEx(key_hook);
      key_hook = NULL;
      native_key(VK_ESCAPE);
      mapped = filtered = seek_native = FALSE;
      ready = playing = changed = obsolete = FALSE;
      pending = 0;
      step_direction = 0;
      if (screen != native_screen && IsWindow(screen))
        DestroyWindow(screen);
      if (added_child_clip && IsWindow(canvas))
        SetWindowLongPtrW(
            canvas, GWL_STYLE,
            GetWindowLongPtrW(canvas, GWL_STYLE) & ~WS_CLIPCHILDREN);
      added_child_clip = FALSE;
      if (IsWindow(canvas))
        RedrawWindow(canvas, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
      release_back_buffer();
      screen = canvas = panel = NULL;
      if (shared)
        UnmapViewOfFile(shared);
      shared = NULL;
      if (surface)
        CloseHandle(surface);
      surface = NULL;
      if (bitmap)
        DeleteObject(bitmap);
      bitmap = NULL;
      if (viewport)
        UnmapViewOfFile(viewport);
      if (viewport_map)
        CloseHandle(viewport_map);
      viewport = NULL;
      viewport_map = NULL;
      viewport_size = (SIZE){0, 0};
      displayed_revision = 0;
      close_preview(&client);
      return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}
static BOOL start_timeline(HWND native, HWND drawing, const WCHAR* path) {
  if (!open_preview_from(&client, FALSE, path))
    return FALSE;
  canvas = drawing;
  native_screen = native;
  panel =
      CreateWindowExW(WS_EX_TOOLWINDOW, L"StylosMotionTimeline", L"动检时间轴",
                      WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 385,
                      385, native ? native : main_frame, NULL, module, NULL);
  if (!panel) {
    close_preview(&client);
    native_screen = canvas = NULL;
    return FALSE;
  }
  WCHAR mapping_name[96];
  preview_object(mapping_name, GetCurrentProcessId(), client.serial, 0,
                 L"viewport");
  viewport_map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                    0, sizeof(PreviewViewport), mapping_name);
  if (viewport_map && GetLastError() != ERROR_ALREADY_EXISTS)
    viewport = MapViewOfFile(viewport_map, FILE_MAP_ALL_ACCESS, 0, 0,
                             sizeof(PreviewViewport));
  HWND parent = native ? native : canvas;
  if (canvas) {
    if (IsIconic(canvas))
      ShowWindow(canvas, SW_RESTORE);
    SendMessageW(GetParent(canvas), WM_MDIACTIVATE, (WPARAM)canvas, 0);
  }
  RECT bounds;
  GetClientRect(parent, &bounds);
  WCHAR cls[32];
  BOOL pass_input = canvas && GetClassNameW(canvas, cls, ARRAYSIZE(cls)) &&
                    !wcscmp(cls, L"CCelWindow");
  if (canvas) {
    LONG_PTR style = GetWindowLongPtrW(canvas, GWL_STYLE);
    added_child_clip = !(style & WS_CLIPCHILDREN);
    if (added_child_clip)
      SetWindowLongPtrW(canvas, GWL_STYLE, style | WS_CLIPCHILDREN);
  }
  screen = native ? native
                  : CreateWindowExW(0, L"StylosMotionScreen", NULL,
                                    WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS |
                                        (pass_input ? WS_DISABLED : 0),
                                    0, 0, bounds.right, bounds.bottom, parent,
                                    NULL, module, NULL);
  if (!screen || !SetTimer(panel, 1, 10, NULL)) {
    DestroyWindow(panel);
    native_screen = NULL;
    return FALSE;
  }
  if (!native)
    SetWindowPos(screen, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  key_hook = SetWindowsHookExW(WH_GETMESSAGE, playback_keys, NULL,
                               GetCurrentThreadId());
  SetFocus(pass_input ? canvas : screen);
  ShowWindow(panel, SW_SHOWNOACTIVATE);
  return TRUE;
}

// The native player has its own modal pump. Canvas playback uses the host
// pump. Both dispatch the same shortcut only inside the playback session.
enum { ToggleTimeline = 0x73d3 };
static DWORD timeline_key = VK_RETURN;
static DWORD WINAPI read_timeline_key(void) {
  return timeline_key;
}
static BOOL WINAPI valid_timeline_key(DWORD key) {
  UINT vk = LOBYTE(key);
  return !key || (key <= 0x7ff && vk >= 8 && vk != VK_SHIFT &&
                  vk != VK_CONTROL && vk != VK_MENU && key != VK_ESCAPE);
}
static BOOL WINAPI save_timeline_key(DWORD key) {
  if (!valid_timeline_key(key) ||
      RegSetKeyValueW(HKEY_CURRENT_USER, pref, L"ToggleShortcut", REG_DWORD,
                      &key, sizeof(key)))
    return FALSE;
  timeline_key = key;
  return TRUE;
}
static BOOL timeline_shortcut(const MSG* msg) {
  if (!panel || !screen || !msg->hwnd ||
      (msg->message != WM_KEYDOWN && msg->message != WM_SYSKEYDOWN))
    return FALSE;
  DWORD chord = (DWORD)msg->wParam | (GetKeyState(VK_CONTROL) < 0 ? 256 : 0) |
                (GetKeyState(VK_SHIFT) < 0 ? 512 : 0) |
                (GetKeyState(VK_MENU) < 0 ? 1024 : 0);
  RetasKeyOwner owner;
  if (shortcuts &&
      shortcuts->query(RETAS_KEYS_LIVE, 0, chord, &owner) ==
          RETAS_KEY_OCCUPIED &&
      owner.kind == RETAS_KEY_COMMAND && owner.id == PreviewCommand)
    return TRUE;
  if (chord != timeline_key && chord != VK_ESCAPE && chord != VK_SPACE &&
      chord != VK_LEFT && chord != VK_RIGHT)
    return FALSE;
  HWND target = msg->hwnd;
  if (canvas && target != canvas && IsChild(canvas, target)) {
    WCHAR cls[32];
    GetClassNameW(target, cls, ARRAYSIZE(cls));
    if (!lstrcmpiW(cls, L"Edit") || !lstrcmpiW(cls, L"ComboBox"))
      return FALSE;
  }
  BOOL on_panel = target == panel || IsChild(panel, target);
  BOOL on_screen = target == screen || IsChild(screen, target);
  if (!on_panel && !on_screen && target != native_screen) {
    if (!canvas || (target != canvas && !IsChild(canvas, target) &&
                    target != main_frame && target != GetParent(canvas)))
      return FALSE;
    if ((HWND)SendMessageW(GetParent(canvas), WM_MDIGETACTIVE, 0, 0) != canvas)
      return FALSE;
  }
  if (chord == VK_SPACE || chord == VK_LEFT || chord == VK_RIGHT) {
    if (ready && (chord != VK_SPACE || !(msg->lParam & (1UL << 30)))) {
      if (chord == VK_SPACE)
        SendMessageW(panel, WM_COMMAND, Play, 0);
      else if (native_screen) {
        playing = FALSE;
        SetWindowTextW(button, L"播放");
        native_key(chord);
      } else {
        playing = FALSE;
        SetWindowTextW(button, L"播放");
        step_direction = chord == VK_LEFT ? -1 : 1;
        step_candidate = frame;
        step_baseline = 0;
        changed = obsolete = TRUE;
        request_frame();
      }
    }
    return TRUE;
  }
  if (chord == VK_ESCAPE) {
    if (native_screen)
      native_key(VK_ESCAPE);
    else
      PostMessageW(panel, WM_CLOSE, 0, 0);
    return TRUE;
  }
  if (!(msg->lParam & (1UL << 30))) {
    BOOL hide = IsWindowVisible(panel);
    ShowWindow(panel, hide ? SW_HIDE : SW_SHOWNOACTIVATE);
    if (hide && on_panel)
      SetFocus(IsWindowEnabled(screen) ? screen : canvas);
  }
  return TRUE;
}
static LRESULT CALLBACK playback_keys(int code, WPARAM remove, LPARAM param) {
  MSG* msg = (MSG*)param;
  if (code == HC_ACTION && remove == PM_REMOVE && timeline_shortcut(msg))
    msg->message = WM_NULL;
  return CallNextHookEx(key_hook, code, remove, param);
}
static LRESULT CALLBACK player_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR ref) {
  if (m == WM_NCDESTROY && w == native_screen) {
    native_screen = NULL;
    pending_native_key = 0;
    screen = NULL;
    if (panel)
      DestroyWindow(panel);
  }
  return DefSubclassProc(w, m, wp, lp);
}
static void play_on_canvas(void) {
  HWND drawing = find_canvas();
  if (drawing)
    start_timeline(NULL, drawing, NULL);
  else
    MessageBoxW(main_frame, L"请先打开摄影表或胶片画布。", PreviewTitle,
                MB_ICONINFORMATION);
}
typedef void(__attribute__((thiscall)) * RunPlayer)(void*, void*, int, int);
static RunPlayer original_player;
// Execute passes (0,0). The native selection command passes two distinct
// bounds. Both arrive here regardless of how the host dispatched the command.
static void __attribute__((thiscall)) run_player(void* player, void* doc,
                                                 int begin, int end) {
  if (panel || launching)
    return;
  if (begin || end) {
    original_player(player, doc, begin, end);
    return;
  }
  launching = TRUE;
  if (on_canvas()) {
    play_on_canvas();
  } else if (current_sheet(opening_sheet)) {
    attach_pending = TRUE;
    original_player(player, doc, begin, end);
    attach_pending = FALSE;
    if (native_screen) {
      RemoveWindowSubclass(native_screen, player_proc, PreviewCommand);
      screen = native_screen = NULL;
      if (panel)
        DestroyWindow(panel);
    }
    pending_native_key = 0;
  } else {
    MessageBoxW(main_frame, L"请先保存要播放的摄影表。", PreviewTitle,
                MB_ICONINFORMATION);
  }
  launching = FALSE;
}
static LRESULT CALLBACK menu_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR ref) {
  if (m != WM_COMMAND || lp || LOWORD(wp) != PreviewCommand)
    return DefSubclassProc(w, m, wp, lp);
  if (panel || launching)
    return 0;
  if (on_canvas()) {
    launching = TRUE;
    play_on_canvas();
    launching = FALSE;
    return 0;
  }
  // After canvas playback the cel remains active. Route Execute to its score.
  HWND mdi = FindWindowExW(main_frame, NULL, L"MDIClient", NULL);
  HWND active = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  WCHAR cls[32];
  if (w == main_frame && active && GetClassNameW(active, cls, ARRAYSIZE(cls)) &&
      !wcscmp(cls, L"CCelWindow")) {
    HWND score = FindWindowExW(mdi, NULL, L"CScoreWindow", NULL);
    if (score)
      SendMessageW(mdi, WM_MDIACTIVATE, (WPARAM)score, 0);
  }
  return DefSubclassProc(w, m, wp, lp);
}
static void WINAPI observe_score(MSG* msg) {
  find_menu(msg);

  if (!main_frame || !msg->hwnd || panel || launching)
    return;
  WCHAR name[40];
  if (GetClassNameW(msg->hwnd, name, ARRAYSIZE(name)) &&
      !wcscmp(name, L"CScoreWindow"))
    SetWindowSubclass(msg->hwnd, menu_proc, PreviewCommand, 0);
  if (!shortcuts ||
      (msg->message != WM_KEYDOWN && msg->message != WM_SYSKEYDOWN) ||
      !IsWindowEnabled(main_frame) || GetCapture() ||
      GetAncestor(msg->hwnd, GA_ROOT) != main_frame)
    return;
  HWND mdi = FindWindowExW(main_frame, NULL, L"MDIClient", NULL);
  HWND score = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  if (!score || !GetClassNameW(score, name, ARRAYSIZE(name)) ||
      (wcscmp(name, L"CScoreWindow") && wcscmp(name, L"CCelWindow")))
    return;
  for (HWND target = msg->hwnd; target && target != main_frame;
       target = GetParent(target)) {
    GetClassNameW(target, name, ARRAYSIZE(name));
    if (!lstrcmpiW(name, L"Edit") || !lstrcmpiW(name, L"ComboBox") ||
        !wcscmp(name, L"#32770"))
      return;
  }
  DWORD chord = (DWORD)msg->wParam | (GetKeyState(VK_CONTROL) < 0 ? 256 : 0) |
                (GetKeyState(VK_SHIFT) < 0 ? 512 : 0) |
                (GetKeyState(VK_MENU) < 0 ? 1024 : 0);
  RetasKeyOwner owner;
  if (shortcuts->query(RETAS_KEYS_LIVE, 0, chord, &owner) ==
          RETAS_KEY_OCCUPIED &&
      owner.kind == RETAS_KEY_COMMAND && owner.id == PreviewCommand) {
    if (!(msg->lParam & (1UL << 30)))
      PostMessageW(main_frame, WM_COMMAND, MAKEWPARAM(PreviewCommand, 1), 0);
    msg->message = WM_NULL;
  }
}
// Stylos 2.6 foreground loop: just before resolving the exposure's bitmap
// slot. Unmodified tracks continue down the original resolver and blitter.
void timeline_frame_dispatch(void);
void *timeline_resolve_slot, *timeline_presented;
typedef void(__attribute__((thiscall)) * BitmapMethod)(void*);
typedef void(__attribute__((thiscall)) * AttachBitmap)(void*, HBITMAP, int);
typedef void(__attribute__((thiscall)) * PresentBitmap)(void*, void*, void*,
                                                        void*, int, int);
static BitmapMethod bitmap_ctor, bitmap_detach, bitmap_dtor;
static AttachBitmap bitmap_attach;
static PresentBitmap native_present;

int timeline_native_frame(BYTE* playback) {
  if (attach_pending) {
    attach_pending = FALSE;
    BYTE* player = *(BYTE**)(playback - 0x1c);
    HWND window = *(HWND*)(player + 8);
    if (!SetWindowSubclass(window, player_proc, PreviewCommand, 0) ||
        !start_timeline(window, NULL, opening_sheet)) {
      native_screen = window;
      native_key(VK_ESCAPE);
      return FALSE;
    }
  }
  if (!native_screen || !panel)
    return FALSE;
  if (!ready) {
    tick();
    if (!ready)
      return FALSE;
  }
  BYTE* player = *(BYTE**)(playback - 0x1c);
  if (*(HWND*)(player + 8) != native_screen)
    return FALSE;
  int begin = *(int*)(playback + 12), end = *(int*)(playback + 16);
  int *cursor = (int*)(playback - 0x14), *slot = (int*)(playback - 0x18);
  if (begin < 0 || end >= client.data->frames || begin > end)
    return FALSE;
  // Let native input (including pause/step) run during the first cache pass.
  *(int*)(playback - 0x88) = 1;
  int next = seek_native ? frame : *cursor;
  if (next < first || next > last)
    next = first;
  next = max(begin, min(end, next));
  seek_native = FALSE;
  *cursor = next;
  *slot = next - begin;
  if (frame != next) {
    frame = next;
    update_positions();
  }
  BOOL custom = FALSE;
  for (int i = 0; i < 2 * client.data->layers; ++i)
    if (!!ListView_GetCheckState(list, i) != !!client.data->enabled[i]) {
      custom = TRUE;
      break;
    }
  if (!custom) {
    if (filtered)
      *(int*)(playback - 0x30) = INT_MIN;
    filtered = FALSE;
    return FALSE;
  }
  filtered = TRUE;
  viewport_size = (SIZE){*(int*)(playback - 0x2c), *(int*)(playback - 0x28)};
  changed = TRUE;
  request_frame();
  // A filtered frame supplies pixels to the native presentation call, at
  // its native scale, with its existing destination and clip rectangles.
  while (panel && pending &&
         InterlockedCompareExchange(&client.data->response, 0, 0) != pending) {
    dispatch_palette();
    if (GetAsyncKeyState(VK_ESCAPE) < 0)
      native_key(VK_ESCAPE);
    if (!panel || pending_native_key == VK_ESCAPE)
      return FALSE;
    if (preview_state(&client) == PreviewError) {
      PostMessageW(panel, WM_CLOSE, 0, 0);
      return FALSE;
    }
    WaitForSingleObject(client.process, 2);
  }
  if (!panel)
    return FALSE;
  pending = 0;
  if (!display_frame()) {
    PostMessageW(panel, WM_CLOSE, 0, 0);
    return FALSE;
  }
  DWORD wrapper[10];
  bitmap_ctor(wrapper);
  bitmap_attach(wrapper, bitmap, FALSE);
  native_present(player, wrapper, playback - 0x100, playback - 0x98, 0, 0);
  bitmap_detach(wrapper);
  bitmap_dtor(wrapper);
  return TRUE;
}
static BOOL install_native_frames(void) {
  image_base = (BYTE*)GetModuleHandleW(NULL);
  BYTE* site = image_base + 0x27ef60;
  const BYTE original[] = {0x8b, 0x55, 0xdc, 0x8b, 0x45, 0xe8};
  if (memcmp(site, original, sizeof original))
    return FALSE;
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
  bitmap_ctor = (BitmapMethod)GetProcAddress(common, "??0RCBitmap@@QAE@XZ");
  bitmap_dtor = (BitmapMethod)GetProcAddress(common, "??1RCBitmap@@UAE@XZ");
  bitmap_attach = (AttachBitmap)GetProcAddress(
      common, "?Attach@RCBitmap@@QAEXPAUHBITMAP__@@H@Z");
  bitmap_detach =
      (BitmapMethod)GetProcAddress(common, "?Detach@RCBitmap@@QAEXXZ");
  if (!bitmap_ctor || !bitmap_dtor || !bitmap_attach || !bitmap_detach)
    return FALSE;
  native_present = (PresentBitmap)(image_base + 0x27aa00);
  timeline_resolve_slot = site + sizeof original;
  timeline_presented = image_base + 0x27f0af;
  BYTE* poll = image_base + 0x27baf0;
  const BYTE original_poll[] = {0xe8, 0x9b, 0xfa, 0xff, 0xff};
  if (memcmp(poll, original_poll, sizeof original_poll))
    return FALSE;
  poll_player_key = (void*)(image_base + 0x27b590);
  BYTE* execute = image_base + 0x121188;
  const BYTE original_execute[] = {0xe8, 0x73, 0xd7, 0x15, 0x00};
  if (memcmp(execute, original_execute, sizeof original_execute))
    return FALSE;
  original_player = (RunPlayer)(image_base + 0x27e900);
  DWORD execute_protection, poll_protection, protection;
  if (!VirtualProtect(poll, sizeof original_poll, PAGE_EXECUTE_READWRITE,
                      &poll_protection))
    return FALSE;
  if (!VirtualProtect(site, sizeof original, PAGE_EXECUTE_READWRITE,
                      &protection)) {
    VirtualProtect(poll, sizeof original_poll, poll_protection, &protection);
    return FALSE;
  }
  if (!VirtualProtect(execute, sizeof original_execute, PAGE_EXECUTE_READWRITE,
                      &execute_protection)) {
    DWORD ignored;
    VirtualProtect(site, sizeof original, protection, &ignored);
    VirtualProtect(poll, sizeof original_poll, poll_protection, &ignored);
    return FALSE;
  }
  DWORD exec_offset =
      (DWORD)(UINT_PTR)run_player - (DWORD)(UINT_PTR)(execute + 5);
  memcpy(execute + 1, &exec_offset, sizeof exec_offset);
  FlushInstructionCache(GetCurrentProcess(), execute, sizeof original_execute);
  VirtualProtect(execute, sizeof original_execute, execute_protection,
                 &execute_protection);
  DWORD poll_offset =
      (DWORD)(UINT_PTR)poll_timeline_key - (DWORD)(UINT_PTR)(poll + 5);
  memcpy(poll + 1, &poll_offset, sizeof poll_offset);
  FlushInstructionCache(GetCurrentProcess(), poll, sizeof original_poll);
  VirtualProtect(poll, sizeof original_poll, poll_protection, &poll_protection);
  BYTE redirect[sizeof original] = {0xe9, 0, 0, 0, 0, 0x90};
  DWORD offset =
      (DWORD)(UINT_PTR)timeline_frame_dispatch - (DWORD)(UINT_PTR)(site + 5);
  memcpy(redirect + 1, &offset, sizeof offset);
  memcpy(site, redirect, sizeof redirect);
  FlushInstructionCache(GetCurrentProcess(), site, sizeof redirect);
  VirtualProtect(site, sizeof redirect, protection, &protection);
  return TRUE;
}
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* p) {
  if (!preview_init(host, p))
    return FALSE;
  INITCOMMONCONTROLSEX init = {sizeof(init),
                               ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES};
  if (!InitCommonControlsEx(&init))
    return FALSE;
  WNDCLASSW cls = {.hInstance = module,
                   .hCursor = LoadCursor(NULL, IDC_ARROW),
                   .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
                   .lpfnWndProc = panel_proc,
                   .lpszClassName = L"StylosMotionTimeline"};
  if (!RegisterClassW(&cls))
    return FALSE;
  cls.hbrBackground = NULL;
  cls.lpfnWndProc = screen_proc;
  cls.lpszClassName = L"StylosMotionScreen";
  if (!RegisterClassW(&cls))
    return FALSE;
  shortcuts = host->service(RETAS_SHORTCUT_SERVICE_V2);
  DWORD size = sizeof(timeline_key);
  if (RegGetValueW(HKEY_CURRENT_USER, pref, L"ToggleShortcut", RRF_RT_REG_DWORD,
                   NULL, &timeline_key, &size) ||
      !valid_timeline_key(timeline_key))
    timeline_key = VK_RETURN;
  const RetasToolShortcut toggle = {
      ToggleTimeline,     L"动检：显示或隐藏时间轴", read_timeline_key,
      valid_timeline_key, save_timeline_key,         VK_RETURN};
  if (shortcuts)
    shortcuts->registration.tool(&toggle);
  if (!install_native_frames())
    return FALSE;
  p->message = observe_score;
  p->create_page = create_page;
  p->accept_page = accept_page;
  return TRUE;
}
