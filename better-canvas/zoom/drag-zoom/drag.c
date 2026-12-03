#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <math.h>
#include "../../CanvasView.h"
#include "../../../retas-devkit/modifiers.h"
#include "better-canvas/zoom/drag-zoom/preferences.h"

static const RetasModifiers* mods;
static struct {
  HWND canvas;
  BYTE* view;
  POINT origin;
  int initial;
  BOOL stopped;
} drag;

static LRESULT CALLBACK drag_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR,
                                  DWORD_PTR);

static void finish(HWND canvas) {
  drag.canvas = NULL;
  RemoveWindowSubclass(canvas, drag_proc, 1);
  if (GetCapture() == canvas)
    ReleaseCapture();
}

static BOOL still_armed(void) {
  return canvas_view(drag.canvas) == drag.view &&
         canvas_is_active(drag.canvas) &&
         mods->resolve(drag.view, mods->pressed()) == ModDragZoom;
}

static int scale_at(int initial, double factor, int dx) {
  double scale = initial * pow(factor, zoom_reversed() ? -dx : dx);
  return (int)lround(fmax(MinimumScale, fmin(MaximumScale, scale)));
}

static LRESULT CALLBACK drag_proc(HWND canvas, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR data) {
  if (msg == WM_NCDESTROY || msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE ||
      msg == WM_KILLFOCUS) {
    finish(canvas);
  } else if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) {
    if (!drag.stopped && still_armed()) {
      int scale = scale_at(drag.initial, zoom_factor(),
                           GET_X_LPARAM(lp) - drag.origin.x);
      if (scale != *(int*)(drag.view + ZoomScale))
        zoom_at(drag.view, drag.origin, scale);
    } else {
      drag.stopped = TRUE;
    }
    if (msg == WM_LBUTTONUP && drag.canvas == canvas)
      finish(canvas);
    return 0;
  }
  return DefSubclassProc(canvas, msg, wp, lp);
}

static void WINAPI observe(MSG* m) {
  if (drag.canvas) {
    // The manager may have consumed the Space key-up before this observer.
    // Keep ownership of the button-up even if the chord ends first.
    if (!drag.stopped && !still_armed())
      drag.stopped = TRUE;
    return;
  }
  if ((m->message != WM_LBUTTONDOWN && m->message != WM_LBUTTONDBLCLK) ||
      GetCapture() || !mods->pressed())
    return;
  HWND canvas = m->hwnd;
  BYTE* view = canvas_view(canvas);
  if (!view || !canvas_is_active(canvas) ||
      mods->resolve(view, mods->pressed()) != ModDragZoom)
    return;
  POINT p = {GET_X_LPARAM(m->lParam), GET_Y_LPARAM(m->lParam)};
  RECT area;
  GetStylosViewport(canvas_image + OriginalViewport, view, &area);
  int scale = *(int*)(view + ZoomScale);
  if (!PtInRect(&area, p) || scale <= 0 ||
      !SetWindowSubclass(canvas, drag_proc, 1, 0))
    return;
  drag.canvas = canvas;
  drag.view = view;
  drag.origin = p;
  drag.initial = scale;
  drag.stopped = FALSE;
  SetCapture(canvas);
  if (GetCapture() == canvas)
    m->message = WM_NULL;
  else
    finish(canvas);
}

BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || h->abi != RETAS_PLUGIN_ABI || !p || p->size < sizeof(*p) ||
      !(mods = h->service(RETAS_MODIFIERS)))
    return FALSE;
  canvas_image = (BYTE*)GetModuleHandleW(NULL);
  HINSTANCE module;
  if (!matches_stylos(canvas_image) ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)RetasPluginInit, &module) ||
      !init_preferences(module))
    return FALSE;
  p->message = observe;
  p->create_page = create_settings;
  p->accept_page = accept_settings;
  mods->available(ModDragZoom);
  return TRUE;
}
