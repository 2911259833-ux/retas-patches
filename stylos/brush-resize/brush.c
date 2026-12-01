#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <math.h>
#include <wchar.h>
#include "../../retas-devkit/modifiers.h"
#include "preferences.h"

typedef struct {
  BYTE* layer;
  double* mm;
  int* px;
  BOOL metric;
  double value, minimum, maximum, dpi, zoom;
} Width;
typedef struct {
  HWND canvas;
  BYTE* view;
  RECT area;
  Width width;
  double centerX, centerY;
  double initialDistance, initialValue, value, controlRatio;
  BOOL dragging;
} Gesture;
static Gesture g;
static HWND overlay;
static HINSTANCE module;
static BYTE* image;
static const RetasModifiers* mods;
static RetasSaveBrushOptions saveOptions;
static const WCHAR previewClass[] = L"RETAS.BrushSize.Preview";
static int radius, controlRadius;
static POINT drawCenter;
static BOOL magnified;
static BYTE* ptr(BYTE* p, int off) {
  return p ? *(BYTE**)(p + off) : NULL;
}
static int number(BYTE* p, int off) {
  return *(int*)(p + off);
}
static HWND active_canvas(void) {
  HWND frame = GetForegroundWindow();
  if (!frame)
    frame = GetActiveWindow();
  if (!frame || GetWindowThreadProcessId(frame, NULL) != GetCurrentThreadId() ||
      !IsWindowEnabled(frame))
    return NULL;
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  HWND c = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  WCHAR name[32];
  return c && GetClassNameW(c, name, 32) && !wcscmp(name, L"CCelWindow") ? c
                                                                         : NULL;
}
static BYTE* view_for(HWND c) {
  BYTE* w = (BYTE*)GetWindowLongPtrW(c, GWLP_USERDATA);
  return ptr(w, 0) == image + 0x5d279c && (HWND)ptr(w, 4) == c ? ptr(w, 0x24)
                                                               : NULL;
}
/* Width offsets and bounds are taken from each option handler's call to
   Stylos's common size clamp (0x5311b0). Pen and eraser have preset banks. */
static BOOL width_for(BYTE* v, Width* w) {
  BYTE *tool = mods->selected(v), *param = ptr(tool, 0xc), *cel = ptr(v, 0xac);
  BYTE* prefs = ptr(ptr(image, 0x7095c8), 0x7c);
  if (!tool || !param || !cel || !prefs)
    return FALSE;
  typedef BYTE*(__thiscall * Layer)(BYTE*);
  BYTE* layer = ((Layer)(image + 0x212af0))(cel + 0x230);
  if (!layer)
    return FALSE;
  int id = number(tool, 0x10), off = 0x18, preset;
  w->minimum = 0.1;
  w->maximum = 20;
  switch (id) {
    case 0x50454e20:
      preset = number(param, 0x108);
      if ((unsigned)preset >= 3)
        return FALSE;
      off = 0x20 + preset * 0x50;
      w->minimum = 0.01;
      w->maximum = 10;
      break;
    case 0x45524153:
      preset = number(param, 0x68);
      if ((unsigned)preset >= 2)
        return FALSE;
      off = 0x20 + preset * 0x28;
      break;
    case 0x534c5452:
      off = 0x38;
      break;
    case 0x42525348:
    case 0x41425253:
      break;
    default:
      return FALSE;
  }
  w->mm = (double*)(param + off);
  w->px = (int*)(param + off + 8);
  w->metric = number(prefs, 0x9c) == 1;
  if (!w->metric) {
    w->minimum = 1;
    w->maximum = id == 0x50454e20 ? 100 : 200;
  }
  w->layer = layer;
  w->dpi = *(double*)(layer + 0x50);
  w->zoom = number(v, 0x290) / 4096.0;
  /* Eraser's "synchronize view scale" keeps a constant screen diameter. */
  if (id == 0x45524153 && number(param, off + 0x10))
    w->zoom = 1.0;
  w->value = w->metric ? *w->mm : *w->px;
  return isfinite(w->value) && w->value > 0 && w->dpi > 0 && w->dpi <= 100000 &&
         w->zoom > 0;
}
static double screen_diameter(double value) {
  return value * g.width.zoom * (g.width.metric ? g.width.dpi / 25.4 : 1);
}
static LRESULT CALLBACK paint_preview(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCHITTEST)
    return HTTRANSPARENT;
  if (msg != WM_PAINT)
    return DefWindowProcW(w, msg, wp, lp);
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(w, &ps);
  FillRect(dc, &ps.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH));
  HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
  for (int pass = 0; pass < 2; pass++) {
    HPEN pen = CreatePen(PS_SOLID, pass ? 1 : 3,
                         pass ? RGB(255, 255, 255) : RGB(40, 40, 40));
    HGDIOBJ old = SelectObject(dc, pen);
    int x = drawCenter.x, y = drawCenter.y;
    Ellipse(dc, x - radius, y - radius, x + radius + 1, y + radius + 1);
    if (magnified)
      Rectangle(dc, x - controlRadius, y - controlRadius, x + controlRadius + 1,
                y + controlRadius + 1);
    SelectObject(dc, old);
    DeleteObject(pen);
  }
  SelectObject(dc, oldBrush);
  EndPaint(w, &ps);
  return 0;
}
static void show_preview(void) {
  if (!overlay || !g.canvas)
    return;
  RECT bounds = g.area;
  MapWindowPoints(g.canvas, NULL, (POINT*)&bounds, 2);
  int r = (int)fmin(1000000, fmax(1, round(screen_diameter(g.value) / 2)));
  int outer = (int)fmin(
      1000000, fmax(1, round(screen_diameter(g.value) * g.controlRatio / 2)));
  POINT screen = {(LONG)round(g.centerX), (LONG)round(g.centerY)};
  ClientToScreen(g.canvas, &screen);
  RECT box = {screen.x - outer - 3, screen.y - outer - 3, screen.x + outer + 4,
              screen.y + outer + 4};
  if (!IntersectRect(&box, &box, &bounds)) {
    ShowWindow(overlay, SW_HIDE);
    return;
  }
  POINT center = {screen.x - box.left, screen.y - box.top};
  RECT previous;
  BOOL enlarged = g.controlRatio > 1;
  if (IsWindowVisible(overlay) && GetWindowRect(overlay, &previous) &&
      EqualRect(&box, &previous) && radius == r && controlRadius == outer &&
      magnified == enlarged && center.x == drawCenter.x &&
      center.y == drawCenter.y)
    return;
  drawCenter = center;
  radius = r;
  controlRadius = outer;
  magnified = enlarged;
  SetWindowPos(overlay, HWND_TOP, box.left, box.top, box.right - box.left,
               box.bottom - box.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
  InvalidateRect(overlay, NULL, FALSE);
  UpdateWindow(overlay);
}
static BOOL same_width(const Width* w) {
  return w->mm == g.width.mm && w->metric == g.width.metric &&
         w->layer == g.width.layer && w->zoom == g.width.zoom &&
         w->dpi == g.width.dpi && w->value == g.initialValue;
}
static void refresh_options(void) {
  /* Same option-palette refresh used by the native line-size commands. */
  typedef BYTE*(__thiscall * FindPalette)(BYTE*, DWORD);
  typedef void(__thiscall * Refresh)(BYTE*, int);
  BYTE* app = ptr(image, 0x7095c8);
  BYTE* palette =
      app ? ((FindPalette)(image + 0x20eb0))(app, 0x544c4f50) : NULL;
  if (palette)
    ((Refresh)(image + 0x83af0))(palette, 0);
}
static void finish(BOOL commit) {
  HWND changed = NULL;
  if (g.dragging && commit && active_canvas() == g.canvas &&
      view_for(g.canvas) == g.view) {
    Width w;
    if (width_for(g.view, &w) && same_width(&w)) {
      if (w.metric)
        *w.mm = g.value;
      else
        *w.px = (int)g.value;
      changed = g.canvas;
    }
  }
  BOOL captured = g.dragging && GetCapture() == g.canvas;
  g = (Gesture){0};
  if (captured)
    ReleaseCapture();
  if (overlay)
    ShowWindow(overlay, SW_HIDE);
  if (changed && IsWindow(changed)) {
    refresh_options();
    InvalidateRect(changed, NULL, FALSE);
  }
}
static double distance(POINT p) {
  return hypot(p.x - g.centerX, p.y - g.centerY);
}
static void position(POINT p) {
  DWORD flags = mods->brush_options();
  g.controlRatio = 1;
  double mm =
      g.width.metric ? g.width.value : g.width.value * 25.4 / g.width.dpi;
  if (flags & BrushCenter) {
    g.centerX = (g.area.left + g.area.right) * 0.5;
    g.centerY = (g.area.top + g.area.bottom) * 0.5;
  } else {
    if ((flags & BrushMagnify) && mm < 3)
      g.controlRatio = sqrt(3.0 / mm);
    double r = screen_diameter(g.value) * g.controlRatio / 2;
    g.centerX = p.x + ((flags & BrushLeft) ? -r : r);
    g.centerY = p.y;
  }
}
static void resize_to(POINT p) {
  double d = distance(p);
  if (g.initialDistance == 0) {
    /* At the exact center the ratio has no denominator. Establish it
       at the first nonzero sample without jumping the width. */
    if (d > 0)
      g.initialDistance = d;
    return;
  }
  double value = g.initialValue * d / g.initialDistance;
  g.value = fmax(g.width.minimum,
                 fmin(g.width.maximum, g.width.metric ? value : round(value)));
  show_preview();
}
static LRESULT CALLBACK canvas_proc(HWND c, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
  if (g.canvas == c) {
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (msg == WM_LBUTTONDOWN && !g.dragging && !GetCapture() &&
        PtInRect(&g.area, p) &&
        mods->resolve(g.view, mods->pressed()) == ModBrush) {
      position(p);
      g.initialValue = g.value;
      g.initialDistance = distance(p);
      SetCapture(c);
      g.dragging = GetCapture() == c;
      show_preview();
      return 0;
    }
    if (g.dragging && msg == WM_MOUSEMOVE) {
      resize_to(p);
      return 0;
    }
    if (g.dragging && msg == WM_LBUTTONUP) {
      resize_to(p);
      finish(TRUE);
      return 0;
    }
    if (msg == WM_NCDESTROY || msg == WM_CANCELMODE || msg == WM_KILLFOCUS ||
        (msg == WM_CAPTURECHANGED && g.dragging))
      finish(FALSE);
  }
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(c, canvas_proc, id);
  return DefSubclassProc(c, msg, wp, lp);
}
static void WINAPI observe(MSG* m) {
  if (g.dragging && (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) &&
      m->wParam == VK_ESCAPE) {
    finish(FALSE);
    m->message = WM_NULL;
    return;
  }
  UINT keys = mods->pressed();
  if (!keys && !g.canvas)
    return;
  HWND c = active_canvas();
  BYTE* v = c ? view_for(c) : NULL;
  BOOL armed = v && keys && mods->resolve(v, keys) == ModBrush;
  if (g.dragging) {
    Width w;
    if (!v || c != g.canvas || !width_for(v, &w) || !same_width(&w)) {
      finish(FALSE);
      return;
    }
    if (!armed)
      finish(TRUE);
    return;
  }
  POINT p;
  if (!armed || GetCapture()) {
    if (g.canvas)
      finish(FALSE);
    return;
  }
  if (m->hwnd == c &&
      (m->message == WM_MOUSEMOVE || m->message == WM_LBUTTONDOWN)) {
    p = (POINT){GET_X_LPARAM(m->lParam), GET_Y_LPARAM(m->lParam)};
  } else {
    if (!GetCursorPos(&p)) {
      if (g.canvas)
        finish(FALSE);
      return;
    }
    HWND hit = WindowFromPoint(p);
    if (hit != c && (!overlay || hit != overlay)) {
      if (g.canvas)
        finish(FALSE);
      return;
    }
    ScreenToClient(c, &p);
  }
  RECT area;
  typedef void(__thiscall * Viewport)(BYTE*, RECT*, int, int);
  ((Viewport)(image + 0x59c60))(v, &area, 0, 0);
  if (!PtInRect(&area, p) || !width_for(v, &g.width)) {
    if (g.canvas)
      finish(FALSE);
    return;
  }
  if (!overlay) {
    overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        previewClass, NULL, WS_POPUP, 0, 0, 0, 0, GetAncestor(c, GA_ROOT), NULL,
        module, NULL);
    if (!overlay)
      return;
    SetLayeredWindowAttributes(overlay, RGB(0, 0, 0), 255, LWA_COLORKEY);
  }
  if (g.canvas != c && !SetWindowSubclass(c, canvas_proc, 0x6e76, 0))
    return;
  g.canvas = c;
  g.view = v;
  g.area = area;
  g.value = g.width.value;
  position(p);
  show_preview();
}
static void select_mode(HWND page, BOOL center) {
  CheckDlgButton(page, CenterMode, center ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(page, TipMode, center ? BST_UNCHECKED : BST_CHECKED);
  EnableWindow(GetDlgItem(page, LeftSide), !center);
  EnableWindow(GetDlgItem(page, EnlargeTip), !center);
}
static INT_PTR CALLBACK settings_proc(HWND page, UINT msg, WPARAM wp,
                                      LPARAM lp) {
  if (msg == WM_INITDIALOG) {
    DWORD options = mods->brush_options();
    CheckDlgButton(page, LeftSide, (options & BrushLeft) != 0);
    CheckDlgButton(page, EnlargeTip, (options & BrushMagnify) != 0);
    select_mode(page, (options & BrushCenter) != 0);
    return TRUE;
  }
  if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED &&
      (LOWORD(wp) == TipMode || LOWORD(wp) == CenterMode)) {
    select_mode(page, LOWORD(wp) == CenterMode);
    return TRUE;
  }
  return FALSE;
}
static HWND WINAPI create_settings(HWND parent, RECT area) {
  HWND page = CreateDialogParamW(module, MAKEINTRESOURCEW(BrushSettingsPage),
                                 parent, settings_proc, 0);
  if (page)
    SetWindowPos(page, NULL, area.left, area.top, area.right - area.left,
                 area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
  return page;
}
static void WINAPI accept_settings(HWND page) {
  DWORD options = (IsDlgButtonChecked(page, CenterMode) ? BrushCenter : 0) |
                  (IsDlgButtonChecked(page, LeftSide) ? BrushLeft : 0) |
                  (IsDlgButtonChecked(page, EnlargeTip) ? BrushMagnify : 0);
  if (options != mods->brush_options() && !saveOptions(options))
    MessageBoxW(GetParent(page), L"无法保存笔刷大小设置。", L"拖拽调整笔刷大小",
                MB_ICONWARNING);
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || p->size < sizeof(*p) || !(mods = h->service(RETAS_MODIFIERS)))
    return FALSE;
  saveOptions = (RetasSaveBrushOptions)h->service(RETAS_BRUSH_OPTIONS_SAVE);
  if (!saveOptions)
    return FALSE;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     (LPCWSTR)RetasPluginInit, &module);
  WNDCLASSW wc = {.lpfnWndProc = paint_preview,
                  .hInstance = module,
                  .lpszClassName = previewClass};
  if (!RegisterClassW(&wc))
    return FALSE;
  image = (BYTE*)GetModuleHandleW(NULL);
  p->message = observe;
  p->create_page = create_settings;
  p->accept_page = accept_settings;
  mods->available(ModBrush);
  return TRUE;
}
