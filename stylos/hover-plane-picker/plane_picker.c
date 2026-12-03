#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define PLANE_SELECTION_SKIP_LEGACY_MATCH
// Win32 extension headers require windows.h first.
// clang-format off
#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>
// clang-format on
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "../../retas-devkit/plugin.h"
#include "../../retas-devkit/retas.h"
#include "./gesture_match.h"
#include "./stroke_match.h"
#include "./trace_rescue.h"

enum {
  HoldMilliseconds = 45,
  TickMilliseconds = 15,
  ClickGraceMilliseconds = 250,
  Poll = 1,
  ReplayMarker = 0x02000000,
  EnableControl = 4500,
  KeyControl,
  BindingHint,
  ActiveToolDocument = 0x84de0,
  SelectedLayer = 0x212af0,
  NativeDynamicCast = 0x35b3fe,
  PlaneSourceType = 0x697e48,
  TracePlaneType = 0x698280,
  NativeColorRef = 0x5d0114,
  FindPalette = 0x20eb0,
  Application = 0x7095c8,
  ToolPaletteVtable = 0x5d9b7c,
  ShadowLayer = 0x10040000,
  VectorDrawingLayer = 0x22100000,
  RasterDrawingLayer = 0x12000200,
  CanvasVtable = 0x5d279c,
  CanvasView = 0x24,
  ViewTool = 0x59af0,
  ToolId = 0x10,
  CurvePending = 0x88,
  LineDragging = 0x8c,
  LineVtable = 0x5dff7c,
  CurveVtable = 0x5dffe4,
  MaximumPixels = 16 * 1024 * 1024,
  PaperRadius = 12
};

static int minimum(int a, int b) {
  return a < b ? a : b;
}

static int maximum(int a, int b) {
  return a > b ? a : b;
}

static const WCHAR registry_path[] = L"Software\\RETAS\\HoverPlanePicker";
static const WCHAR popup_class[] = L"RETAS.HoverPlanePicker";
static const WCHAR page_class[] = L"RETAS.HoverPlanePicker.Settings";
static const POINT paper_offsets[] = {{0, -12}, {8, -8}, {12, 0},  {8, 8},
                                      {0, 12},  {-8, 8}, {-12, 0}, {-8, -8}};

enum PickerMode { PickerOff, PickerTrace, PickerFill };

typedef struct {
  DWORD enabled, hotkey;
  // Keep the v0.1.0 settings layout for existing installs.
  DWORD reserved[1 + PLANE_COUNT];
} Settings;
typedef struct {
  BYTE reserved[12], *bits;
  int width, height, bpp, stride;
} NativeBitmap;
typedef struct {
  HWND canvas;
  BYTE* view;
  DWORD* pixels;
  int width, height;
  DWORD transform[6];
} CanvasPixels;
typedef struct {
  BOOL valid;
  POINT point;
  int candidate, fill_prior;
  BOOL strong;
  DWORD checked_at;
} HoverProbe;

static HINSTANCE module;
static HWND popup, frame, canvas, focus_at_press;
static HWND selected_canvas;
static UINT api_message;
static MSG original;
static DWORD pressed_at, clicked_at;
static BOOL armed, showing, owns_key, button_down;
static int clicked_row = -1, confirmed_row = -1, selected = -1;
static int waiting_plane = -1, painted_hover = -1;
static int inset, row_height, panel_width, panel_height;
static Selection selection;
static enum PickerMode picker_mode;
static Settings settings;
static uint32_t colors[PLANE_COUNT];
static unsigned active_slots;
static CanvasPixels cache;
static HoverProbe probe;
static TracePath path;
static BYTE* host_image;

static BOOL named(HWND w, const WCHAR* name) {
  WCHAR actual[48];
  return w && GetClassNameW(w, actual, ARRAYSIZE(actual)) &&
         !wcscmp(actual, name);
}

static UINT modifiers(void) {
  return ((GetKeyState(VK_SHIFT) < 0) ? HOTKEYF_SHIFT : 0) |
         ((GetKeyState(VK_CONTROL) < 0) ? HOTKEYF_CONTROL : 0) |
         ((GetKeyState(VK_MENU) < 0) ? HOTKEYF_ALT : 0);
}

static BOOL valid_binding(DWORD binding) {
  UINT key = LOBYTE(binding);
  UINT mods = HIBYTE(binding) & ~HOTKEYF_EXT;
  return binding <= 0xffff &&
         !(mods & ~(HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT)) &&
         key >= VK_BACK && key != VK_SHIFT && key != VK_CONTROL &&
         key != VK_MENU && key != VK_LWIN && key != VK_RWIN && key != VK_APPS &&
         !(key >= VK_LSHIFT && key <= VK_RMENU) && key != VK_PROCESSKEY &&
         key != VK_PACKET;
}

static void load_settings(void) {
  Settings value = {0};
  DWORD length = sizeof value;
  settings.enabled = 1;
  settings.hotkey = VK_F8;
  if (RegGetValueW(HKEY_CURRENT_USER, registry_path, L"Settings",
                   RRF_RT_REG_BINARY, NULL, &value, &length) == ERROR_SUCCESS &&
      length == sizeof value && (!value.hotkey || valid_binding(value.hotkey)))
    settings = value;
}

static BYTE* selected_layer(void) {
  typedef BYTE*(__cdecl * GetDocument)(void);
  BYTE* document = ((GetDocument)(host_image + ActiveToolDocument))();
  BYTE* cel = document ? *(BYTE**)(document + 0xac) : NULL;
  typedef BYTE*(__attribute__((thiscall)) * GetLayer)(BYTE*);
  return cel ? ((GetLayer)(host_image + SelectedLayer))(cel + 0x230) : NULL;
}

static unsigned read_fill_palette(uint32_t result[PLANE_COUNT], int* current) {
  typedef BYTE*(__attribute__((thiscall)) * Find)(BYTE*, DWORD);
  BYTE* app = *(BYTE**)(host_image + Application);
  BYTE* owner = app ? ((Find)(host_image + FindPalette))(app, 0x544f4f4c)
                    : NULL; /* TOOL */
  BYTE* tool = owner ? *(BYTE**)(owner + 0x24) : NULL;
  if (!tool || *(BYTE**)tool != host_image + ToolPaletteVtable ||
      *(int*)(tool + 0x19c) < PLANE_COUNT)
    return 0;
  DWORD* swatches = *(DWORD**)(tool + 0x184);
  if (!swatches)
    return 0;
  for (int i = 0; i < PLANE_COUNT; ++i)
    result[i] = swatches[i] & 0xffffff;
  int slot = *(int*)(tool + 0xb0);
  if ((unsigned)slot < PLANE_COUNT)
    *current = slot;
  return (1u << PLANE_COUNT) - 1;
}

/* Drawing swatches mirror the active layer's trace planes last to first.
   Shadow designation uses the native ToolView's separate fill swatches. */
static unsigned read_native_palette(uint32_t result[PLANE_COUNT],
                                    int* current) {
  for (int i = 0; i < PLANE_COUNT; ++i)
    result[i] = RGB(192, 192, 192);
  *current = -1;
  BYTE* layer = selected_layer();
  if (!layer)
    return 0;
  DWORD type = *(DWORD*)(layer + 0x24);
  if (type == ShadowLayer)
    return read_fill_palette(result, current);
  if (type != VectorDrawingLayer && type != RasterDrawingLayer)
    return 0;

  BYTE* planes = layer + 0x9c;
  int count = *(int*)(planes + 0x24);
  BYTE** items = *(BYTE***)(planes + 0x0c);
  if (!items || count < 1 || count > 4096)
    return 0;
  typedef BYTE*(__cdecl * Cast)(BYTE*, LONG, BYTE*, BYTE*, int);
  typedef COLORREF(__cdecl * ToColor)(DWORD, DWORD);
  Cast cast = (Cast)(host_image + NativeDynamicCast);
  ToColor convert = *(ToColor*)(host_image + NativeColorRef);
  if (!convert)
    return 0;

  int selection = count - 1 - *(int*)(planes + 0x28);
  unsigned mask = 0;
  for (int i = 0; i < PLANE_COUNT && i < count; ++i) {
    BYTE* item = items[2 * (count - 1 - i)];
    BYTE* plane = item ? cast(item, 0, host_image + PlaneSourceType,
                              host_image + TracePlaneType, 0)
                       : NULL;
    if (!plane)
      continue;
    result[i] =
        convert(*(DWORD*)(plane + 0x38), *(DWORD*)(plane + 0x3c)) & 0xffffff;
    mask |= 1u << i;
  }
  if (selection >= 0 && selection < PLANE_COUNT && (mask & (1u << selection)))
    *current = selection;
  return mask;
}

static BOOL refresh_palette(int* current) {
  uint32_t next[PLANE_COUNT];
  unsigned mask = read_native_palette(next, current);
  BOOL changed =
      mask != active_slots || memcmp(colors, next, sizeof colors) != 0;
  active_slots = mask;
  memcpy(colors, next, sizeof colors);
  return changed;
}

static HWND active_canvas(HWND owner) {
  HWND foreground = GetForegroundWindow();
  if (!named(owner, L"DrawFrameWnd") || !IsWindowEnabled(owner))
    return NULL;
  if (owner != foreground && !(named(foreground, L"CToolPalette") &&
                               GetWindowThreadProcessId(foreground, NULL) ==
                                   GetWindowThreadProcessId(owner, NULL)))
    return NULL;
  HWND result = (HWND)SendMessageW(owner, api_message, RETAS_ACTIVE_CANVAS, 0);
  if (!result) {
    HWND mdi = FindWindowExW(owner, NULL, L"MDIClient", NULL);
    if (mdi)
      result = (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0);
  }
  return named(result, L"CCelWindow") ? result : NULL;
}

static BYTE* canvas_view(HWND surface) {
  BYTE* object = (BYTE*)GetWindowLongPtrW(surface, GWLP_USERDATA);
  return object && *(BYTE**)object == host_image + CanvasVtable &&
                 *(HWND*)(object + 4) == surface
             ? *(BYTE**)(object + CanvasView)
             : NULL;
}

static void view_transform(const BYTE* view, DWORD values[6]) {
  static const unsigned fields[] = {0x290, 0x2c4, 0x2c8, 0x2d0, 0x308, 0x30c};
  for (unsigned i = 0; i < ARRAYSIZE(fields); ++i)
    values[i] = *(const DWORD*)(view + fields[i]);
}

static enum PickerMode tool_mode(HWND surface) {
  BYTE *view = canvas_view(surface), *layer = selected_layer();
  if (!view || !layer)
    return PickerOff;
  typedef BYTE*(__attribute__((thiscall)) * GetTool)(BYTE*);
  BYTE* tool = ((GetTool)(host_image + ViewTool))(view);
  if (!tool)
    return PickerOff;
  DWORD layer_type = *(DWORD*)(layer + 0x24);
  if (layer_type != ShadowLayer && layer_type != VectorDrawingLayer &&
      layer_type != RasterDrawingLayer)
    return PickerOff;

  /* Other tools are eligible while idle. These two can still have an
     unfinished stroke after the pen has been lifted from the tablet. */
  DWORD id = *(DWORD*)(tool + ToolId);
  BOOL line = id == 0x4c494e45 && *(BYTE**)tool == host_image + LineVtable;
  BOOL curve = id == 0x43555256 && *(BYTE**)tool == host_image + CurveVtable;
  if (((line || curve) && *(DWORD*)(tool + LineDragging)) ||
      (curve && *(DWORD*)(tool + CurvePending)))
    return PickerOff;
  return layer_type == ShadowLayer ? PickerFill : PickerTrace;
}

static BOOL drawing_area(HWND surface, POINT point) {
  if (WindowFromPoint(point) != surface)
    return FALSE;
  RECT rect;
  if (!GetClientRect(surface, &rect))
    return FALSE;
  MapWindowPoints(surface, NULL, (POINT*)&rect, 2);
  for (HWND child = GetWindow(surface, GW_CHILD); child;
       child = GetWindow(child, GW_HWNDNEXT)) {
    RECT bounds;
    if (!IsWindowVisible(child) || !named(child, L"ScrollBar") ||
        !GetWindowRect(child, &bounds))
      continue;
    int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    if (w > 2 * h)
      rect.bottom = minimum(rect.bottom, bounds.top);
    if (h > 2 * w) {
      rect.top = maximum(rect.top, bounds.top);
      rect.right = minimum(rect.right, bounds.left);
    }
  }
  return PtInRect(&rect, point);
}

static BOOL valid_context(void) {
  return canvas && active_canvas(frame) == canvas &&
         GetFocus() == focus_at_press;
}

static void WINAPI canvas_tile(BYTE* view, void* bitmap, void* source,
                               RECT* buffer, RECT* updated) {
  (void)source;
  NativeBitmap* tile = bitmap;
  if (!view || !buffer || !updated || !tile || !tile->bits || tile->bpp != 32 ||
      tile->width <= 0 || tile->height <= 0 || tile->width > 16384 ||
      tile->height > 16384 || tile->stride < tile->width * 4)
    return;
  HWND target = *(HWND*)(view + 4);
  RECT client;
  if (!named(target, L"CCelWindow") || !GetClientRect(target, &client) ||
      client.right <= 0 || client.bottom <= 0 ||
      (uint64_t)client.right * client.bottom > MaximumPixels)
    return;
  DWORD transform[6];
  view_transform(view, transform);
  if (target != cache.canvas || view != cache.view ||
      client.right != cache.width || client.bottom != cache.height) {
    probe.valid = FALSE;
    if (cache.pixels)
      HeapFree(GetProcessHeap(), 0, cache.pixels);
    cache = (CanvasPixels){.canvas = target,
                           .view = view,
                           .width = client.right,
                           .height = client.bottom};
    cache.pixels = HeapAlloc(GetProcessHeap(), 0,
                             client.right * client.bottom * sizeof(DWORD));
    if (cache.pixels)
      memset(cache.pixels, 0xff, client.right * client.bottom * sizeof(DWORD));
  }
  if (!cache.pixels)
    return;
  if (memcmp(cache.transform, transform, sizeof transform)) {
    probe.valid = FALSE;
    memset(cache.pixels, 0xff, cache.width * cache.height * sizeof(DWORD));
    memcpy(cache.transform, transform, sizeof transform);
  }
  RECT limit = {0, 0, tile->width, tile->height}, area;
  if (!IntersectRect(&area, updated, &limit))
    return;
  for (int y = area.top; y < area.bottom; ++y) {
    int cy = buffer->top + y;
    if (cy < 0 || cy >= cache.height)
      continue;
    int left = maximum(area.left, -buffer->left);
    int right = minimum(area.right, cache.width - buffer->left);
    if (left >= right)
      continue;
    const BYTE* pixels = tile->bits + (size_t)y * tile->stride + 4 * left;
    DWORD* out = cache.pixels + (size_t)cy * cache.width + buffer->left + left;
    if (probe.valid && cy >= probe.point.y - PaperRadius &&
        cy <= probe.point.y + PaperRadius) {
      int first = maximum(left, probe.point.x - PaperRadius - buffer->left);
      int last = minimum(right, probe.point.x + PaperRadius + 1 - buffer->left);
      for (int x = first - left; x < last - left; ++x) {
        const BYTE* p = pixels + 4 * x;
        if (out[x] != RGB(p[2], p[1], p[0])) {
          probe.valid = FALSE;
          break;
        }
      }
    }
    for (int x = left; x < right; ++x, pixels += 4)
      *out++ = RGB(pixels[2], pixels[1], pixels[0]);
  }
}

enum { DisplayWidth = 2 * PaperRadius + 1 };
typedef struct {
  HDC window;
  POINT origin;
  DWORD pixels[DisplayWidth * DisplayWidth];
  BOOL captured;
} DisplayPatch;

/* A single transfer keeps the tip, line and backing in the same displayed
   frame. Avoid hundreds of synchronous GetPixel calls on stale zoom tiles. */
static void read_display_patch(DisplayPatch* patch, POINT point, RECT client) {
  RECT around = {point.x - PaperRadius, point.y - PaperRadius,
                 point.x + PaperRadius + 1, point.y + PaperRadius + 1},
       area;
  patch->captured = FALSE;
  patch->origin = (POINT){around.left, around.top};
  if (!IntersectRect(&area, &around, &client))
    return;
  HDC memory = CreateCompatibleDC(patch->window);
  if (!memory)
    return;
  BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                                   .biWidth = DisplayWidth,
                                   .biHeight = -DisplayWidth,
                                   .biPlanes = 1,
                                   .biBitCount = 32,
                                   .biCompression = BI_RGB}};
  void* bits = NULL;
  HBITMAP bitmap =
      CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, NULL, 0);
  if (bitmap) {
    HGDIOBJ previous = SelectObject(memory, bitmap);
    if (previous && previous != HGDI_ERROR) {
      if (BitBlt(memory, area.left - around.left, area.top - around.top,
                 area.right - area.left, area.bottom - area.top, patch->window,
                 area.left, area.top, SRCCOPY) &&
          GdiFlush()) {
        memcpy(patch->pixels, bits, sizeof patch->pixels);
        patch->captured = TRUE;
      }
      SelectObject(memory, previous);
    }
    DeleteObject(bitmap);
  }
  DeleteDC(memory);
}

static COLORREF pixel_at(POINT point, RECT client, const DisplayPatch* screen) {
  if (!PtInRect(&client, point))
    return CLR_INVALID;
  if (screen) {
    if (!screen->captured)
      return GetPixel(screen->window, point.x, point.y);
    int x = point.x - screen->origin.x, y = point.y - screen->origin.y;
    if ((unsigned)x >= DisplayWidth || (unsigned)y >= DisplayWidth)
      return CLR_INVALID;
    DWORD rgb = screen->pixels[y * DisplayWidth + x];
    return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
  }
  if (point.x >= cache.width || point.y >= cache.height)
    return CLR_INVALID;
  return cache.pixels[(size_t)point.y * cache.width + point.x];
}

static COLORREF paper_near(POINT point, RECT client, const DisplayPatch* screen,
                           BOOL* varied) {
  COLORREF border[ARRAYSIZE(paper_offsets)];
  for (unsigned i = 0; i < ARRAYSIZE(border); ++i) {
    POINT p = {point.x + paper_offsets[i].x, point.y + paper_offsets[i].y};
    border[i] = pixel_at(p, client, screen);
  }
  COLORREF paper = RGB(255, 255, 255);
  int votes_best = 0, light_best = 0;
  for (unsigned i = 0; i < ARRAYSIZE(border); ++i) {
    if (border[i] == CLR_INVALID)
      continue;
    int votes = 0;
    for (unsigned j = 0; j < ARRAYSIZE(border); ++j)
      if (border[i] == border[j])
        ++votes;
    int light =
        GetRValue(border[i]) + GetGValue(border[i]) + GetBValue(border[i]);
    if (votes > votes_best || (votes == votes_best && light > light_best)) {
      votes_best = votes;
      light_best = light;
      paper = border[i];
    }
  }
  if (varied) {
    unsigned distinct = 0;
    for (unsigned i = 0; i < ARRAYSIZE(border); ++i)
      if (border[i] != CLR_INVALID &&
          color_distance(border[i], paper) > 20 * 20)
        ++distinct;
    *varied = distinct >= 2;
  }
  return paper;
}

static int collect_trace(POINT point, RECT client, const DisplayPatch* screen,
                         int radius, Sample* samples) {
  int count = 0;
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      int distance = dx * dx + dy * dy;
      if (distance > radius * radius)
        continue;
      POINT p = {point.x + dx, point.y + dy};
      COLORREF pixel = pixel_at(p, client, screen);
      if (pixel != CLR_INVALID)
        samples[count++] = (Sample){pixel, dx, dy};
    }
  }
  return count;
}

static int rendered_trace_color(POINT point, RECT client,
                                const DisplayPatch* screen,
                                const Sample* samples, int count, int move_x,
                                int move_y) {
  BOOL varied;
  COLORREF paper = paper_near(point, client, screen, &varied);
  int tip = tip_ink(colors, active_slots, paper, samples, count);
  if (!screen && tip >= 0)
    return tip;
  int stroke = crossing_stroke(colors, active_slots, samples, count, tip,
                               move_x, move_y);
  probe.strong = stroke >= 0;
  if (stroke >= 0)
    return stroke;
  if (tip >= 0)
    return tip;
  TraceEvidence evidence;
  int nearby_faint = trace_segments(colors, active_slots, paper, samples, count,
                                    varied, &evidence);
  int line = choose_trace_segment(&evidence);
  if (varied && line < 0) {
    int uniform_faint = trace_segments(colors, active_slots, paper, samples,
                                       count, FALSE, &evidence);
    if (nearby_faint < 0)
      nearby_faint = uniform_faint;
    line = choose_trace_segment(&evidence);
  }
  if (line < 0)
    line = match_rendered_trace(colors, active_slots, paper, samples, count);
  if (line >= 0)
    return line;
  if (nearby_faint >= 0)
    return nearby_faint;

  Sample circle[RescueCapacity];
  int size = collect_trace(point, client, screen, RescueRadius, circle);
  return match_trace_rescue(colors, active_slots, circle, size);
}

static int hover_plane(POINT point) {
  if (!active_slots || !drawing_area(canvas, point)) {
    path.count = path.next = 0;
    return -1;
  }
  int move_x = 0, move_y = 0;
  if (picker_mode == PickerTrace)
    sweep_direction(&path, point.x, point.y, GetTickCount(), &move_x, &move_y);
  ScreenToClient(canvas, &point);
  RECT client;
  if (!GetClientRect(canvas, &client))
    return -1;
  BYTE* view = canvas_view(canvas);
  BOOL use_cache = cache.canvas == canvas && cache.view == view && view &&
                   cache.pixels && client.right == cache.width &&
                   client.bottom == cache.height;
  if (use_cache) {
    DWORD transform[6];
    view_transform(view, transform);
    use_cache = memcmp(cache.transform, transform, sizeof transform) == 0;
  }
  Sample samples[TraceCapacity];
  int prior =
      picker_mode == PickerFill && selection.hits >= 2 ? selection.line : -1;
  int radius = picker_mode == PickerFill ? 2 : TraceRadius;
  DWORD now = GetTickCount();
  BOOL trace = picker_mode == PickerTrace;
  if (use_cache && probe.valid && probe.point.x == point.x &&
      probe.point.y == point.y && probe.fill_prior == prior &&
      (!trace || now - probe.checked_at < 64))
    return probe.candidate;

  /* A matching transformation alone does not prove that a tile has been
     repainted. Compare the stroke vicinity outside the cursor decoration. */
  DisplayPatch patch = {0};
  if (trace || !use_cache || pixel_at(point, client, NULL) == CLR_INVALID) {
    patch.window = GetDC(canvas);
    if (patch.window)
      read_display_patch(&patch, point, client);
  }
  if (use_cache && trace && patch.window) {
    int differences = 0;
    for (int y = -6; y <= 6 && differences < 2; y += 3) {
      for (int x = -6; x <= 6 && differences < 2; x += 3) {
        if (x * x + y * y < 16)
          continue;
        POINT p = {point.x + x, point.y + y};
        COLORREF shown = pixel_at(p, client, &patch);
        if (shown == CLR_INVALID)
          continue;
        COLORREF stored = pixel_at(p, client, NULL);
        if (stored == CLR_INVALID || color_distance(shown, stored) > 24 * 24)
          ++differences;
      }
    }
    if (differences >= 2)
      use_cache = FALSE;
  }
  if (use_cache && pixel_at(point, client, NULL) == CLR_INVALID)
    use_cache = FALSE;
  const DisplayPatch* source = use_cache ? NULL : &patch;
  probe.strong = FALSE;
  int candidate = -1;
  if (use_cache || patch.window) {
    int count = collect_trace(point, client, source, radius, samples);
    candidate =
        trace ? rendered_trace_color(point, client, source, samples, count,
                                     move_x, move_y)
              : match_fill_area(colors, active_slots, samples, count, prior);
  }
  if (patch.window)
    ReleaseDC(canvas, patch.window);
  probe.point = point;
  probe.fill_prior = prior;
  probe.candidate = candidate;
  probe.checked_at = now;
  probe.valid = use_cache;
  return candidate;
}

static int swatch_at_client(POINT point) {
  RECT client;
  if (!showing || !GetClientRect(popup, &client) || !PtInRect(&client, point))
    return -1;
  int y = point.y - inset;
  return y >= 0 && y < PLANE_COUNT * row_height ? y / row_height : -1;
}

static int swatch_at(POINT point) {
  return ScreenToClient(popup, &point) ? swatch_at_client(point) : -1;
}

static void show_picker(POINT point) {
  MONITORINFO monitor = {0};
  monitor.cbSize = sizeof monitor;
  if (!GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST),
                       &monitor))
    return;
  int current;
  refresh_palette(&current);
  if (current < 0 && selected_canvas == canvas)
    current = selected;
  path = (TracePath){0};
  open_selection(&selection, current);
  confirmed_row = -1;
  probe.valid = FALSE;
  painted_hover = -1;
  UINT dpi = GetDpiForWindow(canvas);
  if (!dpi)
    dpi = 96;
  int gap = MulDiv(30, dpi, 96), rise = MulDiv(26, dpi, 96);
  int x = point.x + gap, y = point.y - panel_height / 2 - rise;
  if (x + panel_width > monitor.rcWork.right)
    x = point.x - panel_width - gap;
  x = maximum(monitor.rcWork.left, x);
  y = maximum(monitor.rcWork.top,
              minimum(y, monitor.rcWork.bottom - panel_height));
  showing = TRUE;
  SetWindowPos(popup, HWND_TOPMOST, x, y, panel_width, panel_height,
               SWP_NOACTIVATE | SWP_SHOWWINDOW);
  InvalidateRect(popup, NULL, FALSE);
}

static void hide_picker(int index) {
  if (showing)
    ShowWindow(popup, SW_HIDE);
  showing = armed = button_down = FALSE;
  clicked_row = -1;
  waiting_plane = index;
  if (index < 0)
    KillTimer(popup, Poll);
}

static void commit_plane(void) {
  if (waiting_plane < 0)
    return;
  if (valid_context() && tool_mode(canvas) == picker_mode) {
    // The canvas dispatches unmodified swatch indices through this method.
    // It applies both trace-plane and shadow-fill selection and notifies views.
    typedef int(__thiscall * SelectSwatch)(BYTE*, UINT);
    BYTE* view = canvas_view(canvas);
    if (view &&
        ((SelectSwatch)(host_image + 0x65580))(view, '1' + waiting_plane)) {
      selected_canvas = canvas;
      selected = waiting_plane;
    }
  }
  waiting_plane = -1;
  KillTimer(popup, Poll);
}

static int automatic_row(void) {
  if (picker_mode == PickerTrace)
    return selection.candidate == selection.locked_line ? selection.locked_line
                                                        : -1;
  return selection.hits >= 2 ? selection.candidate : -1;
}

static void tick(void) {
  if (!valid_context() || tool_mode(canvas) != picker_mode) {
    hide_picker(-1);
    return;
  }
  if (waiting_plane >= 0) {
    commit_plane();
    return;
  }
  POINT point;
  if (!GetCursorPos(&point))
    return;
  if (armed && !showing && GetTickCount() - pressed_at >= HoldMilliseconds) {
    if (!drawing_area(canvas, point) || GetCapture() ||
        GetKeyState(VK_LBUTTON) < 0) {
      hide_picker(-1);
      return;
    }
    show_picker(point);
  }
  if (!showing || button_down)
    return;
  int current;
  BOOL palette_changed = refresh_palette(&current);
  if (palette_changed) {
    probe.valid = FALSE;
    if (picker_mode == PickerTrace)
      painted_hover = -1;
    path = (TracePath){0};
    open_selection(&selection, confirmed_row >= 0 ? confirmed_row : current);
    InvalidateRect(popup, NULL, FALSE);
  }
  if (confirmed_row >= 0 || !allows_hover(&selection, point.x, point.y))
    return;
  int before = selection.candidate, row = swatch_at(point);
  int previous_automatic = automatic_row();
  if (row >= 0) {
    path = (TracePath){0};
    clear_line(&selection);
    selection.candidate = row;
    if (picker_mode == PickerFill)
      selection.manual_candidate = row;
  } else {
    int seen = hover_plane(point);
    if (picker_mode == PickerTrace)
      follow_trace(&selection, &path, seen, probe.strong, point.x, point.y,
                   GetTickCount());
    else
      observe_line(&selection, seen);
  }
  if (selection.candidate != before || automatic_row() != previous_automatic)
    InvalidateRect(popup, NULL, FALSE);
}

static int protected_click(void) {
  return button_down && GetTickCount() - clicked_at <= ClickGraceMilliseconds
             ? clicked_row
             : -1;
}

static void release_picker(void) {
  POINT point;
  int index = -1;
  if (showing && valid_context()) {
    index = protected_click();
    if (index < 0)
      index = confirmed_row;
    if (index < 0 && !button_down && !selection.keyboard &&
        painted_hover >= 0 && GetCursorPos(&point) &&
        drawing_area(canvas, point))
      index = painted_hover;
  }
  hide_picker(index);
  commit_plane();
}

static void confirm_row(int row) {
  if (row < 0)
    return;
  confirmed_row = row;
  path = (TracePath){0};
  open_selection(&selection, row);
  InvalidateRect(popup, NULL, FALSE);
}

static void finish_click(int row) {
  if (!button_down)
    return;
  int index = row == clicked_row ? row : protected_click();
  button_down = FALSE;
  clicked_row = -1;
  if (index >= 0) {
    confirm_row(index);
  } else {
    selection.candidate = confirmed_row >= 0
                              ? confirmed_row
                              : trace_display_candidate(&selection);
    InvalidateRect(popup, NULL, FALSE);
  }
}

static void pop_click(UINT message, LPARAM position) {
  POINT point = {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
  int row = swatch_at_client(point);
  if (message == WM_LBUTTONUP) {
    finish_click(row);
    return;
  }
  clicked_row = row;
  clicked_at = GetTickCount();
  button_down = TRUE;
  if (row >= 0) {
    painted_hover = -1;
    clear_line(&selection);
    selection.candidate = row;
    InvalidateRect(popup, NULL, FALSE);
  }
}

static void paint_picker(HWND window) {
  PAINTSTRUCT paint;
  HDC dc = BeginPaint(window, &paint);
  RECT bounds;
  GetClientRect(window, &bounds);
  HBRUSH fill = CreateSolidBrush(RGB(39, 40, 45));
  FillRect(dc, &bounds, fill);
  DeleteObject(fill);
  for (int i = 0; i < PLANE_COUNT; ++i) {
    int top = inset + i * row_height;
    RECT swatch = {inset + 3, top + 3, panel_width - inset - 3,
                   top + row_height - 3};
    fill = CreateSolidBrush(colors[i]);
    FillRect(dc, &swatch, fill);
    DeleteObject(fill);
    if (selection.candidate == i) {
      InflateRect(&swatch, 2, 2);
      fill = CreateSolidBrush(RGB(157, 159, 168));
      FrameRect(dc, &swatch, fill);
      DeleteObject(fill);
    }
  }
  EndPaint(window, &paint);
  painted_hover = showing ? automatic_row() : -1;
}

static LRESULT CALLBACK popup_proc(HWND window, UINT message, WPARAM w,
                                   LPARAM l) {
  switch (message) {
    case WM_PAINT:
      paint_picker(window);
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_TIMER:
      tick();
      return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
      if (showing)
        pop_click(message, l);
      return 0;
  }
  return DefWindowProcW(window, message, w, l);
}

static void replay_tap(const MSG* release) {
  if (!valid_context() ||
      modifiers() != (HIBYTE(settings.hotkey) & ~HOTKEYF_EXT))
    return;
  PostMessageW(original.hwnd, original.message, original.wParam,
               original.lParam | ReplayMarker);
  PostMessageW(original.hwnd, release->message, release->wParam,
               release->lParam | ReplayMarker);
}

static void WINAPI on_message(MSG* msg) {
  if (msg->message == WM_LBUTTONUP && showing && button_down &&
      msg->hwnd != popup) {
    /* A quick stylus click can finish back on the canvas. */
    finish_click(-1);
    msg->message = WM_NULL;
    return;
  }
  if (msg->message == WM_LBUTTONDOWN && showing && msg->hwnd != popup) {
    POINT point;
    if (GetCursorPos(&point) && drawing_area(canvas, point))
      msg->message = WM_NULL;
    else
      hide_picker(-1);
    return;
  }
  BOOL down = msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN;
  BOOL up = msg->message == WM_KEYUP || msg->message == WM_SYSKEYUP;
  if (!down && !up)
    return;
  if (msg->lParam & ReplayMarker) {
    msg->lParam &= ~ReplayMarker;
    return;
  }
  UINT key = (UINT)msg->wParam;
  if (owns_key && key == original.wParam && down && !armed && !showing &&
      !(msg->lParam & 0x40000000))
    owns_key = FALSE;
  if (owns_key && key == original.wParam) {
    if (up) {
      BOOL tap =
          armed && !showing && GetTickCount() - pressed_at < HoldMilliseconds;
      owns_key = FALSE;
      if (tap)
        replay_tap(msg);
      if (armed || showing)
        release_picker();
    }
    msg->message = WM_NULL;
    return;
  }
  if (showing && down &&
      (key == VK_UP || key == VK_DOWN || key == VK_RETURN ||
       key == VK_ESCAPE)) {
    if (key == VK_ESCAPE) {
      hide_picker(-1);
    } else if (key == VK_RETURN) {
      confirm_row(selection.candidate);
    } else {
      POINT point;
      if (GetCursorPos(&point)) {
        confirmed_row = -1;
        path = (TracePath){0};
        step_selection(&selection, key == VK_UP ? -1 : 1, point.x, point.y);
        InvalidateRect(popup, NULL, FALSE);
      }
    }
    msg->message = WM_NULL;
    return;
  }
  if (up && (armed || showing) &&
      (modifiers() & (HIBYTE(settings.hotkey) & ~HOTKEYF_EXT)) !=
          (HIBYTE(settings.hotkey) & ~HOTKEYF_EXT)) {
    release_picker();
    return;
  }
  if (!down || !settings.enabled || !settings.hotkey || owns_key ||
      waiting_plane >= 0 || (msg->lParam & 0x40000000))
    return;
  HWND owner = GetAncestor(msg->hwnd, GA_ROOTOWNER);
  if (!named(owner, L"DrawFrameWnd") &&
      named(GetAncestor(msg->hwnd, GA_ROOT), L"CToolPalette")) {
    POINT hover;
    if (!GetCursorPos(&hover))
      return;
    owner = GetAncestor(WindowFromPoint(hover), GA_ROOT);
  }
  if (!named(owner, L"DrawFrameWnd"))
    return;
  HWND surface = active_canvas(owner);
  if (key >= '1' && key <= '8' && surface && !modifiers()) {
    selected_canvas = surface;
    selected = key - '1';
  }
  if (key != LOBYTE(settings.hotkey) ||
      modifiers() != (HIBYTE(settings.hotkey) & ~HOTKEYF_EXT) || !surface ||
      GetCapture() || GetKeyState(VK_LBUTTON) < 0)
    return;
  enum PickerMode mode = tool_mode(surface);
  if (mode == PickerOff)
    return;
  HWND focus = GetFocus();
  POINT point;
  if (named(focus, L"Edit") || named(focus, L"ComboBox") ||
      !GetCursorPos(&point) || !drawing_area(surface, point))
    return;
  /* The floating tool palette can keep keyboard activation after a swatch
     click. Restore drawing focus without sending a mouse or pen event. */
  if (!focus || named(GetAncestor(focus, GA_ROOT), L"CToolPalette") ||
      named(GetForegroundWindow(), L"CToolPalette")) {
    SetActiveWindow(owner);
    SetFocus(surface);
    focus = GetFocus();
    if (focus != surface)
      return;
  }
  if (!SetTimer(popup, Poll, TickMilliseconds, NULL))
    return;
  frame = owner;
  canvas = surface;
  picker_mode = mode;
  focus_at_press = focus;
  original = *msg;
  pressed_at = GetTickCount();
  owns_key = armed = TRUE;
  msg->message = WM_NULL;
}

static HWND control(HWND page, HFONT font, const WCHAR* type,
                    const WCHAR* title, DWORD style, int id, int x, int y,
                    int width, int height) {
  HWND child =
      CreateWindowW(type, title, WS_CHILD | WS_VISIBLE | style, x, y, width,
                    height, page, (HMENU)(INT_PTR)id, module, NULL);
  if (child && font)
    SendMessageW(child, WM_SETFONT, (WPARAM)font, FALSE);
  return child;
}

#include "./native_shortcut.h"

static const RetasShortcutsV2* shortcut_service;
static const WCHAR shortcut_help[] =
    L"点击输入框后直接按键。支持单键及 Ctrl、Shift、Alt 组合。";

static DWORD shortcut_chord(DWORD hotkey) {
  DWORD mods = HIBYTE(hotkey);
  return LOBYTE(hotkey) | ((mods & HOTKEYF_CONTROL) ? 256 : 0) |
         ((mods & HOTKEYF_SHIFT) ? 512 : 0) | ((mods & HOTKEYF_ALT) ? 1024 : 0);
}

static BOOL check_preference_key(HWND page) {
  DWORD key = SendDlgItemMessageW(page, KeyControl, HKM_GETHOTKEY, 0, 0);
  WCHAR hint[192];
  const WCHAR* message = shortcut_help;
  if (key && !valid_binding(key)) {
    message = L"请选择一个主键，或清空此绑定。";
  } else if (shortcut_service && key) {
    RetasKeyOwner owner;
    RetasKeyStatus result = shortcut_service->query(
        RETAS_KEYS_LIVE, HoverCommand, shortcut_chord(key), &owner);
    if (result == RETAS_KEY_OCCUPIED) {
      wsprintfW(hint, L"已分配给「%s」，请更换快捷键或先清除原绑定。",
                owner.label);
      message = hint;
    } else if (result != RETAS_KEY_FREE) {
      message = L"暂时无法读取 Stylos 快捷键，请稍后重试。";
    }
  }
  SetDlgItemTextW(page, BindingHint, message);
  return message == shortcut_help;
}

static LRESULT CALLBACK preference_page(HWND page, UINT msg, WPARAM wp,
                                        LPARAM lp) {
  if (msg == WM_COMMAND && LOWORD(wp) == KeyControl &&
      HIWORD(wp) == EN_CHANGE) {
    check_preference_key(page);
    return 0;
  }
  return DefWindowProcW(page, msg, wp, lp);
}

static LRESULT CALLBACK preference_dialog(HWND dialog, UINT msg, WPARAM wp,
                                          LPARAM lp, UINT_PTR id,
                                          DWORD_PTR data) {
  HWND page = (HWND)data;
  if (msg == WM_COMMAND && LOWORD(wp) == IDOK && IsWindow(page)) {
    DWORD key = SendDlgItemMessageW(page, KeyControl, HKM_GETHOTKEY, 0, 0);
    if ((shortcut_chord(key) != shortcut_chord(settings.hotkey) ||
         (!settings.enabled &&
          IsDlgButtonChecked(page, EnableControl) == BST_CHECKED)) &&
        !check_preference_key(page)) {
      WCHAR hint[192];
      GetDlgItemTextW(page, BindingHint, hint, ARRAYSIZE(hint));
      MessageBoxW(dialog, hint, L"悬停选色", MB_OK | MB_ICONWARNING);
      if (IsWindowVisible(page))
        SetFocus(GetDlgItem(page, KeyControl));
      return 0;
    }
  }
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(dialog, preference_dialog, id);
  return DefSubclassProc(dialog, msg, wp, lp);
}

static HWND WINAPI create_page(HWND dialog, RECT area) {
  HWND page =
      CreateWindowExW(WS_EX_CONTROLPARENT, page_class, L"", WS_CHILD, area.left,
                      area.top, area.right - area.left, area.bottom - area.top,
                      dialog, NULL, module, NULL);
  if (!page)
    return NULL;
  HFONT font = (HFONT)SendDlgItemMessageW(dialog, IDOK, WM_GETFONT, 0, 0);
  int width = area.right - area.left;
  HWND enabled = control(page, font, L"Button", L"启用悬停选色平面",
                         WS_TABSTOP | BS_AUTOCHECKBOX, EnableControl, 12, 12,
                         width - 24, 22);
  SendMessageW(enabled, BM_SETCHECK,
               settings.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  control(page, font, L"Static", L"长按快捷键", 0, 0, 12, 49, 96, 20);
  int key_width = width > 236 ? width - 126 : 110;
  HWND key = control(page, font, HOTKEY_CLASSW, L"", WS_TABSTOP | WS_BORDER,
                     KeyControl, 112, 44, key_width, 25);
  SendMessageW(key, HKM_SETHOTKEY, settings.hotkey, 0);
  control(page, font, L"Static", shortcut_help, 0, BindingHint, 12, 79,
          width - 24, 34);
  control(page, font, L"Static", L"色块自动跟随当前画稿工具调板中的 1–8 槽位。",
          0, 0, 12, 120, width - 24, 34);
  if (!SetWindowSubclass(dialog, preference_dialog, HoverCommand,
                         (DWORD_PTR)page)) {
    DestroyWindow(page);
    return NULL;
  }
  check_preference_key(page);
  return page;
}

static DWORD WINAPI read_tool_key(void) {
  return shortcut_chord(settings.hotkey);
}
static DWORD picker_key(DWORD chord) {
  return MAKEWORD(LOBYTE(chord), ((chord & 256) ? HOTKEYF_CONTROL : 0) |
                                     ((chord & 512) ? HOTKEYF_SHIFT : 0) |
                                     ((chord & 1024) ? HOTKEYF_ALT : 0));
}
static BOOL WINAPI valid_tool_key(DWORD chord) {
  return !chord || valid_binding(picker_key(chord));
}
static BOOL WINAPI save_tool_key(DWORD chord) {
  Settings draft = settings;
  draft.hotkey = picker_key(chord);
  return save_settings(draft);
}
static void WINAPI accept_page(HWND page) {
  DWORD key = SendDlgItemMessageW(page, KeyControl, HKM_GETHOTKEY, 0, 0);
  if (shortcut_service && shortcut_chord(key) != read_tool_key() &&
      shortcut_service->assign(RETAS_KEYS_LIVE, HoverCommand,
                               shortcut_chord(key), NULL) != RETAS_ASSIGN_OK) {
    MessageBoxW(GetParent(page), L"未能保存悬停选色快捷键。", L"悬停选色",
                MB_ICONWARNING);
    return;
  }
  Settings draft = settings;
  if (!key || valid_binding(key))
    draft.hotkey = key;
  draft.enabled = IsDlgButtonChecked(page, EnableControl) == BST_CHECKED;
  save_settings(draft);
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->abi != RETAS_PLUGIN_ABI || plugin->size < sizeof(*plugin))
    return FALSE;
  host_image = (BYTE*)GetModuleHandleW(NULL);
  HMODULE library;
  if (!host_image ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          popup_class, &library))
    return FALSE;
  module = library;
  api_message = RegisterWindowMessageW(RETAS_MESSAGE_V1);
  INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_HOTKEY_CLASS};
  InitCommonControlsEx(&controls);
  WNDCLASSW settings_window = {0}, popup_window = {0};
  settings_window.lpfnWndProc = preference_page;
  settings_window.hInstance = module;
  settings_window.hbrBackground = GetSysColorBrush(COLOR_3DFACE);
  settings_window.lpszClassName = page_class;
  popup_window.lpfnWndProc = popup_proc;
  popup_window.hInstance = module;
  popup_window.hCursor = LoadCursorW(NULL, IDC_ARROW);
  popup_window.lpszClassName = popup_class;
  if (!RegisterClassW(&settings_window))
    return FALSE;
  if (!RegisterClassW(&popup_window)) {
    UnregisterClassW(page_class, module);
    return FALSE;
  }
  UINT dpi = GetDpiForSystem();
  if (!dpi)
    dpi = 96;
  inset = MulDiv(4, dpi, 96);
  row_height = MulDiv(27, dpi, 96);
  panel_width = MulDiv(44, dpi, 96);
  panel_height = row_height * PLANE_COUNT + inset * 2;
  popup = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                          popup_class, L"", WS_POPUP, 0, 0, panel_width,
                          panel_height, NULL, NULL, module, NULL);
  if (!popup) {
    UnregisterClassW(popup_class, module);
    UnregisterClassW(page_class, module);
    return FALSE;
  }
  int rounded = MulDiv(8, dpi, 96);
  HRGN corners = CreateRoundRectRgn(0, 0, panel_width + 1, panel_height + 1,
                                    rounded, rounded);
  if (corners && !SetWindowRgn(popup, corners, FALSE))
    DeleteObject(corners);
  load_settings();
  shortcut_service = host->service(RETAS_SHORTCUT_SERVICE_V2);
  const RetasShortcuts* keys = shortcut_service
                                   ? &shortcut_service->registration
                                   : host->service(RETAS_SHORTCUT_SERVICE);
  const RetasToolShortcut tool = {HoverCommand,   L"悬停选色",   read_tool_key,
                                  valid_tool_key, save_tool_key, VK_F8};
  if (!keys || !keys->tool(&tool))
    install_native_shortcut();
  plugin->message = on_message;
  plugin->canvas_tile = canvas_tile;
  plugin->create_page = create_page;
  plugin->accept_page = accept_page;
  return TRUE;
}
