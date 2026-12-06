#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
// clang-format off
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
// clang-format on
#include "stylos/three-point-circle/preview.h"

#include <string.h>

enum { SampleScale = 8, TileSize = 48, ArcPieces = 8 };

typedef struct {
  double left, top, right, bottom;
} PathBounds;

static ULONG_PTR gdiplus;
static struct {
  HDC dc;
  HBITMAP bitmap;
  HGDIOBJ previous_bitmap;
  DWORD* pixels;
  SIZE size;
  RECT last_bounds;
  PreviewFrame last_frame;
  BOOL presented;
} surface;

BOOL preview_init(void) {
  const GdiplusStartupInput input = {.GdiplusVersion = 1};
  return GdiplusStartup(&gdiplus, &input, NULL) == 0;
}

void preview_release_surface(void) {
  if (surface.previous_bitmap)
    SelectObject(surface.dc, surface.previous_bitmap);
  if (surface.bitmap)
    DeleteObject(surface.bitmap);
  if (surface.dc)
    DeleteDC(surface.dc);
  memset(&surface, 0, sizeof(surface));
}

void preview_shutdown(void) {
  preview_release_surface();
  GdiplusShutdown(gdiplus);
}

static BOOL resize_surface(SIZE size) {
  if (surface.dc && size.cx == surface.size.cx && size.cy == surface.size.cy)
    return TRUE;
  preview_release_surface();
  BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                                   .biWidth = size.cx,
                                   .biHeight = -size.cy,
                                   .biPlanes = 1,
                                   .biBitCount = 32,
                                   .biCompression = BI_RGB}};
  surface.dc = CreateCompatibleDC(NULL);
  void* pixels = NULL;
  surface.bitmap =
      CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
  if (surface.dc && surface.bitmap)
    surface.previous_bitmap = SelectObject(surface.dc, surface.bitmap);
  if (!surface.previous_bitmap) {
    preview_release_surface();
    return FALSE;
  }
  surface.pixels = pixels;
  surface.size = size;
  return TRUE;
}

static PathBounds curve_bounds(CirclePoint a, CirclePoint c, CirclePoint b,
                               double margin) {
  return (PathBounds){
      fmin(a.x, fmin(b.x, c.x)) - margin, fmin(a.y, fmin(b.y, c.y)) - margin,
      fmax(a.x, fmax(b.x, c.x)) + margin,
      fmax(a.y, fmax(b.y, c.y)) + margin};  // NOLINT(readability/braces)
}

static CirclePoint lerp(CirclePoint a, CirclePoint b, double t) {
  return (CirclePoint){a.x + (b.x - a.x) * t,
                       a.y + (b.y - a.y) * t};  // NOLINT(readability/braces)
}

static BOOL tile_intersects(RECT tile, const PathBounds* pieces) {
  for (unsigned i = 0; i < PreviewVertexCount / 2 * ArcPieces; ++i) {
    const PathBounds b = pieces[i];
    if (b.left < tile.right && b.right > tile.left && b.top < tile.bottom &&
        b.bottom > tile.top)
      return TRUE;
  }
  return FALSE;
}

static void downsample_tile(const DWORD* samples, RECT tile) {
  const LONG stride = (tile.right - tile.left) * SampleScale;
  const unsigned count = SampleScale * SampleScale;
  for (LONG y = tile.top; y < tile.bottom; ++y) {
    DWORD* dest = surface.pixels + (size_t)y * surface.size.cx;
    for (LONG x = tile.left; x < tile.right; ++x) {
      unsigned sum[4] = {0};
      const DWORD* sample = samples + (y - tile.top) * SampleScale * stride +
                            (x - tile.left) * SampleScale;
      for (int dy = 0; dy < SampleScale; ++dy)
        for (int dx = 0; dx < SampleScale; ++dx) {
          const DWORD argb = sample[dy * stride + dx];
          sum[0] += argb & 255;
          sum[1] += (argb >> 8) & 255;
          sum[2] += (argb >> 16) & 255;
          sum[3] += argb >> 24;
        }
      dest[x] = ((sum[3] + count / 2) / count << 24) |
                ((sum[2] + count / 2) / count << 16) |
                ((sum[1] + count / 2) / count << 8) |
                ((sum[0] + count / 2) / count);
    }
  }
}

static void draw_tile(DWORD* samples, RECT tile, GpPath* path, GpPen* pen,
                      GpSolidFill* fill) {
  const LONG width = (tile.right - tile.left) * SampleScale;
  const LONG height = (tile.bottom - tile.top) * SampleScale;
  memset(samples, 0, (size_t)width * height * sizeof(*samples));
  GpBitmap* bitmap;
  if (GdipCreateBitmapFromScan0(width, height, width * 4, PixelFormat32bppPARGB,
                                (BYTE*)samples, &bitmap))
    return;
  GpGraphics* graphics;
  if (!GdipGetImageGraphicsContext((GpImage*)bitmap, &graphics)) {
    GdipSetSmoothingMode(graphics, SmoothingModeNone);
    GdipSetPixelOffsetMode(graphics, PixelOffsetModeHalf);
    GdipTranslateWorldTransform(graphics, -tile.left * SampleScale,
                                -tile.top * SampleScale, MatrixOrderPrepend);
    if (fill)
      GdipFillPath(graphics, (GpBrush*)fill, path);
    if (pen)
      GdipDrawPath(graphics, pen, path);
    GdipDeleteGraphics(graphics);
  }
  GdipDisposeImage((GpImage*)bitmap);
  downsample_tile(samples, tile);
}

static void draw_path(const PreviewFrame* frame) {
  if (!frame->fill && !(frame->width > 0))
    return;
  GpPath* path;
  if (GdipCreatePath(FillModeAlternate, &path))
    return;

  /* Wine can round a fractional pen up to one device pixel. Rasterize at
     higher resolution in clipped tiles and average premultiplied coverage. */
  const double margin = frame->width / 2 + 1;
  PathBounds pieces[PreviewVertexCount / 2 * ArcPieces];
  PathBounds bounds = {INFINITY, INFINITY, -INFINITY, -INFINITY};
  for (unsigned i = 0; i < PreviewVertexCount; i += 2) {
    const CirclePoint a = frame->path[i], c = frame->path[i + 1],
                      b = frame->path[(i + 2) % PreviewVertexCount];
    const CirclePoint c1 = lerp(a, c, 2.0 / 3.0), c2 = lerp(b, c, 2.0 / 3.0);
    GdipAddPathBezier(path, a.x * SampleScale, a.y * SampleScale,
                      c1.x * SampleScale, c1.y * SampleScale,
                      c2.x * SampleScale, c2.y * SampleScale, b.x * SampleScale,
                      b.y * SampleScale);
    for (unsigned k = 0; k < ArcPieces; ++k) {
      const double t0 = (double)k / ArcPieces, t1 = (double)(k + 1) / ArcPieces;
      const CirclePoint ac0 = lerp(a, c, t0), cb0 = lerp(c, b, t0);
      const CirclePoint ac1 = lerp(a, c, t1), cb1 = lerp(c, b, t1);
      const PathBounds part = curve_bounds(
          lerp(ac0, cb0, t0), lerp(ac0, cb0, t1), lerp(ac1, cb1, t1), margin);
      pieces[i / 2 * ArcPieces + k] = part;
      bounds.left = fmin(bounds.left, part.left);
      bounds.top = fmin(bounds.top, part.top);
      bounds.right = fmax(bounds.right, part.right);
      bounds.bottom = fmax(bounds.bottom, part.bottom);
    }
  }
  GdipClosePathFigure(path);

  GpSolidFill* fill = NULL;
  if (frame->fill)
    GdipCreateSolidFill(0x402565ac, &fill);
  GpPen* pen = NULL;
  if (frame->width > 0) {
    const float width = frame->width * SampleScale;
    const DWORD opacity = (DWORD)lround(255 * fmin(1, width));
    GdipCreatePen1((opacity << 24) | 0x2565ac, fmaxf(1, width), UnitPixel,
                   &pen);
  }
  const RECT clip = {(LONG)fmax(0, floor(bounds.left)),
                     (LONG)fmax(0, floor(bounds.top)),
                     (LONG)fmin(surface.size.cx, ceil(bounds.right)),
                     (LONG)fmin(surface.size.cy, ceil(bounds.bottom))};
  DWORD* samples = HeapAlloc(
      GetProcessHeap(), 0,
      (TileSize * SampleScale) * (TileSize * SampleScale) * sizeof(*samples));
  if (samples) {
    for (LONG y = clip.top; y < clip.bottom; y += TileSize)
      for (LONG x = clip.left; x < clip.right; x += TileSize) {
        RECT tile = {x, y, x + TileSize, y + TileSize};
        if (tile.right > clip.right)
          tile.right = clip.right;
        if (tile.bottom > clip.bottom)
          tile.bottom = clip.bottom;
        if (fill || tile_intersects(tile, pieces))
          draw_tile(samples, tile, path, pen, fill);
      }
    HeapFree(GetProcessHeap(), 0, samples);
  }
  if (pen)
    GdipDeletePen(pen);
  if (fill)
    GdipDeleteBrush((GpBrush*)fill);
  GdipDeletePath(path);
}

static void draw_markers(GpGraphics* graphics, const PreviewFrame* frame,
                         UINT32 color, float radius) {
  GpSolidFill* fill;
  if (GdipCreateSolidFill(color, &fill))
    return;
  for (unsigned i = 0; i < frame->count; ++i) {
    const CirclePoint p = frame->markers[i];
    if (p.x >= -radius && p.x <= surface.size.cx + radius && p.y >= -radius &&
        p.y <= surface.size.cy + radius)
      GdipFillEllipse(graphics, (GpBrush*)fill, p.x - radius, p.y - radius,
                      radius * 2, radius * 2);
  }
  GdipDeleteBrush((GpBrush*)fill);
}

static void draw_tip(const WCHAR* tip) {
  RECT box = {8, 8, surface.size.cx, surface.size.cy};
  HGDIOBJ font = SelectObject(surface.dc, GetStockObject(DEFAULT_GUI_FONT));
  DrawTextW(surface.dc, tip, -1, &box,
            DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
  box.right += 8;
  box.bottom += 4;
  if (box.right > surface.size.cx)
    box.right = surface.size.cx;
  if (box.bottom > surface.size.cy)
    box.bottom = surface.size.cy;
  HBRUSH background = CreateSolidBrush(RGB(33, 52, 77));
  if (background) {
    FillRect(surface.dc, &box, background);
    DeleteObject(background);
  }
  RECT text = box;
  text.left += 4;
  text.top += 2;
  SetBkMode(surface.dc, TRANSPARENT);
  SetTextColor(surface.dc, RGB(255, 255, 255));
  DrawTextW(surface.dc, tip, -1, &text, DT_SINGLELINE | DT_NOPREFIX);
  SelectObject(surface.dc, font);
  GdiFlush();
  /* GDI writes RGB only. Mark the hint background and lettering opaque. */
  for (LONG y = box.top; y < box.bottom; ++y)
    for (LONG x = box.left; x < box.right; ++x)
      surface.pixels[(size_t)y * surface.size.cx + x] |= 0xff000000;
}

static BOOL draw_frame(const PreviewFrame* frame) {
  memset(surface.pixels, 0, (size_t)surface.size.cx * surface.size.cy * 4);
  draw_path(frame);
  GpBitmap* bitmap;
  if (GdipCreateBitmapFromScan0(surface.size.cx, surface.size.cy,
                                surface.size.cx * 4, PixelFormat32bppPARGB,
                                (BYTE*)surface.pixels, &bitmap))
    return FALSE;
  GpGraphics* graphics;
  const int status = GdipGetImageGraphicsContext((GpImage*)bitmap, &graphics);
  if (!status) {
    GdipSetSmoothingMode(graphics, SmoothingModeAntiAlias);
    GdipSetPixelOffsetMode(graphics, PixelOffsetModeHalf);
    draw_markers(graphics, frame, 0xff21344d, 4.5f);
    draw_markers(graphics, frame, 0xffa1deff, 2.5f);
    GdipDeleteGraphics(graphics);
  }
  GdipDisposeImage((GpImage*)bitmap);
  if (frame->tip)
    draw_tip(frame->tip);
  return status == 0;
}

BOOL preview_present(HWND window, const RECT* bounds,
                     const PreviewFrame* frame) {
  SIZE size = {bounds->right - bounds->left, bounds->bottom - bounds->top};
  if (size.cx <= 0 || size.cy <= 0 || !resize_surface(size))
    return FALSE;
  if (surface.presented && EqualRect(bounds, &surface.last_bounds) &&
      !memcmp(frame, &surface.last_frame, sizeof(*frame)))
    return TRUE;
  POINT destination = {bounds->left, bounds->top}, origin = {0};
  BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  surface.presented =
      draw_frame(frame) &&
      UpdateLayeredWindow(window, NULL, &destination, &size, surface.dc,
                          &origin, 0, &blend, ULW_ALPHA);
  if (surface.presented) {
    surface.last_bounds = *bounds;
    memcpy(&surface.last_frame, frame, sizeof(*frame));
  }
  return surface.presented;
}
