#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>  // Base Win32 types used by the COM and GDI+ headers.
#include <objidl.h>

#include <gdiplus.h>
#include <shellapi.h>

#include <windowsx.h>

#include <climits>
#include <cstring>
#include <memory>
#include <sstream>

#include "../raster-lines/cache.hpp"
#include "gesture.hpp"
#include "scene.hpp"
#include "retas/cel_preview_decode.hpp"
#include "session.h"

using namespace inbetween;
namespace fs = std::filesystem;
static_assert(sizeof(void*) == 8 && sizeof(LineDisplay) == 1144);
namespace {
HWND parent_window, frame, window;
const LineDisplay* shared;
LineDisplay display{};
std::unique_ptr<Graph> graph;
std::unique_ptr<Selection> selection;
std::unique_ptr<Frame> background, foreground;
std::vector<uint32_t> preview;
struct Ink {
  int pixel;
  Hit hit;
};
int dim_opacity;
Hit hover;
bool pen = false, drawing = false, inside = false;
LPARAM cursor_position;
double scale() {
  return std::max(.01, std::hypot(display.axis_x[0], display.axis_x[1]));
}
Point to_doc(LPARAM pos) {
  double x = GET_X_LPARAM(pos) - display.origin[0],
         y = GET_Y_LPARAM(pos) - display.origin[1];
  double a = display.axis_x[0], b = display.axis_y[0], c = display.axis_x[1],
         d = display.axis_y[1], det = a * d - b * c;
  return std::abs(det) < 1e-9
             ? Point{-1e7, -1e7}
             : Point{(x * d - b * y) / det, (a * y - x * c) / det};
}
uint32_t mix(uint32_t a, uint32_t b, int pct) {
  uint32_t result = 0xff000000;
  for (int k : {0, 8, 16})
    result |= uint32_t((((a >> k) & 255) * (100 - pct) +
                        ((b >> k) & 255) * pct + 50) /
                       100)
              << k;
  return result;
}
std::vector<std::vector<Ink>> groups;
std::vector<DWORD> region_data;
void shape_window() {
  if (!window || region_data.empty())
    return;
  auto* region = reinterpret_cast<RGNDATA*>(region_data.data());
  XFORM transform{float(display.axis_x[0]), float(display.axis_x[1]),
                  float(display.axis_y[0]), float(display.axis_y[1]),
                  float(display.origin[0]), float(display.origin[1])};
  HRGN shape =
      ExtCreateRegion(&transform, DWORD(region_data.size() * 4), region);
  if (!shape)
    shape = CreateRectRgn(0, 0, 0, 0);
  if (selection && selection->endpoint().line >= 0) {
    auto h = selection->endpoint();
    auto p = graph->lines[h.line].at(h.position);
    int x = int(std::round(p.x * transform.eM11 + p.y * transform.eM21 +
                           transform.eDx));
    int y = int(std::round(p.x * transform.eM12 + p.y * transform.eM22 +
                           transform.eDy));
    HRGN marker = CreateEllipticRgn(x - 6, y - 6, x + 7, y + 7);
    CombineRgn(shape, shape, marker, RGN_OR);
    DeleteObject(marker);
  }
  if (!SetWindowRgn(window, shape, TRUE))
    DeleteObject(shape);
}
void repaint() {
  if (!window)
    return;
  std::map<int, std::vector<std::pair<double, double>>> marked;
  for (auto r : selection->visible())
    marked[r.line].push_back(std::minmax(r.first, r.last));
  static std::set<int> previous;
  std::set<int> current;
  if (hover.line >= 0)
    current.insert(hover.line);
  for (auto& [id, ranges] : marked) {
    current.insert(id);
    std::sort(ranges.begin(), ranges.end());
    size_t n = 0;
    for (auto range : ranges) {
      if (n && range.first <= ranges[n - 1].second)
        ranges[n - 1].second = std::max(ranges[n - 1].second, range.second);
      else
        ranges[n++] = range;
    }
    ranges.resize(n);
  }
  auto dirty = previous;
  dirty.insert(current.begin(), current.end());
  for (int id : dirty) {
    auto& ranges = marked[id];
    for (auto& e : groups[id]) {
      auto it =
          std::upper_bound(ranges.begin(), ranges.end(),
                           std::make_pair(e.hit.position, INFINITY * 1.0));
      bool on = it != ranges.begin() && std::prev(it)->second >= e.hit.position;
      int pct = on ? 100 : hover.line == id ? 80 : dim_opacity;
      preview[e.pixel] =
          mix(background->pixels[e.pixel], foreground->pixels[e.pixel], pct);
    }
  }
  previous = std::move(current);
  InvalidateRect(window, NULL, FALSE);
}
void publish() {
  std::ostringstream out(std::ios::binary);
  write_paths(out, selection->paths());
  auto s = out.str();
  if (s.size() > 32 * 1024 * 1024)
    throw std::runtime_error("Selection exceeds transfer limit");
  COPYDATASTRUCT data{LINE_COMMIT, DWORD(s.size()), s.data()};
  DWORD_PTR reply = 0;
  if (!SendMessageTimeoutW(frame, WM_COPYDATA, (WPARAM)window, (LPARAM)&data,
                           SMTO_ABORTIFHUNG, 2000, &reply) ||
      !reply)
    throw std::runtime_error("Selection could not be delivered to the drawing");
}
void update_hover(UINT modes) {
  Hit next;
  if (inside && !drawing && !(modes & LINE_DRAW))
    next = graph->hit(to_doc(cursor_position), 6 / scale(), hover.line);
  bool changed = next.line != hover.line;
  hover = next;
  if (changed) repaint();
}
void sync() {
  LineDisplay next;
  for (;;) {
    LONG before = shared->generation;
    MemoryBarrier();
    if (before & 1)
      continue;
    memcpy(&next, shared, sizeof(next));
    MemoryBarrier();
    if (shared->generation == before)
      break;
  }
  bool moved =
      memcmp(&next.left, &display.left,
             offsetof(LineDisplay, method) - offsetof(LineDisplay, left)) != 0;
  bool mode_changed = next.toggle != display.toggle;
  display = next;
  if (window && (moved || mode_changed)) update_hover(display.toggle);
  if (window && moved) {
    SetWindowPos(window, HWND_TOP, 0, 0,
                 std::max(1L, display.right - display.left),
                 std::max(1L, display.bottom - display.top), SWP_NOACTIVATE);
    shape_window();
    InvalidateRect(window, NULL, FALSE);
  }
}
void paint(HDC dc) {
  Gdiplus::Graphics g(dc);
  g.SetPageUnit(Gdiplus::UnitPixel);
  g.SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
  g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
  Gdiplus::Matrix m(float(display.axis_x[0]), float(display.axis_x[1]),
                    float(display.axis_y[0]), float(display.axis_y[1]),
                    float(display.origin[0]), float(display.origin[1]));
  g.SetTransform(&m);
  Gdiplus::Bitmap bmp(background->w, background->h, background->w * 4,
                      PixelFormat32bppRGB, (BYTE*)preview.data());
  g.DrawImage(&bmp, Gdiplus::Rect(0, 0, background->w, background->h), 0, 0,
              background->w, background->h, Gdiplus::UnitPixel);
  auto point = selection->endpoint();
  if (point.line >= 0) {
    auto p = graph->lines[point.line].at(point.position);
    float r = float(4 / scale());
    Gdiplus::Pen border(Gdiplus::Color(255, 22, 150, 210), float(2 / scale()));
    g.DrawEllipse(&border, float(p.x) - r, float(p.y) - r, r * 2, r * 2);
  }
}
void dismiss() {
  PostMessageW(frame, WM_COMMAND, LINE_QUIT, 0);
}
LRESULT CALLBACK proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  try {
    switch (m) {
      case LINE_VIEW:
      case WM_TIMER:
        sync();
        return 0;
      case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        paint(dc);
        EndPaint(w, &ps);
        return 0;
      }
      case WM_PRINTCLIENT:
        paint((HDC)wp);
        return 0;
      case WM_ERASEBKGND:
        return 1;
      case WM_SETCURSOR:
        SetCursor(LoadCursor(NULL, IDC_CROSS));
        return TRUE;
      case WM_LBUTTONDOWN:
        sync();
        pen = true;
        drawing = (wp & LINE_DRAW) != 0;
        cursor_position = lp;
        inside = true;
        update_hover(wp);
        selection->begin(to_doc(lp), 6 / scale(), wp & LINE_ENDPOINT_TOGGLE, drawing);
        return 0;
      case WM_MOUSEMOVE: {
        sync();
        cursor_position = lp;
        inside = true;
        update_hover(wp);
        if (pen && drawing) {
          selection->motion(to_doc(lp), 6 / scale(), wp & LINE_ENDPOINT_TOGGLE, 3 / scale());
          repaint();
        }
        return 0;
      }
      case WM_MOUSELEAVE:
        inside = false;
        hover = {};
        repaint();
        return 0;
      case WM_LBUTTONUP:
        if (pen) {
          sync();
          pen = drawing = false;
          cursor_position = lp;
          update_hover(wp);
          bool commit =
              selection->finish(to_doc(lp), 6 / scale(), wp & LINE_ENDPOINT_TOGGLE, 3 / scale());
          if (commit)
            publish();
          shape_window();
          repaint();
        }
        return 0;
      case WM_CAPTURECHANGED:
        if (pen) {
          pen = drawing = false;
          selection->cancel();
          repaint();
        }
        return 0;
      case WM_RBUTTONDOWN:
      case WM_CANCELMODE:
        selection->cancel();
        pen = drawing = false;
        shape_window();
        repaint();
        return 0;
      case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
          dismiss();
          return 0;
        }
        break;
      case WM_MOUSEWHEEL:
        PostMessageW(parent_window, m, wp, lp);
        return 0;
      case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
  } catch (const std::exception& e) {
    MessageBoxA(w, e.what(), "Stylos Line Selection", MB_ICONERROR);
    dismiss();
  }
  return DefWindowProcW(w, m, wp, lp);
}
void open_scene() {
  auto doc = retas::decode_cel_for_preview(
      {(const uint8_t*)(shared + 1), size_t(display.snapshot_bytes)});
  auto& layer = doc.layers.at(doc.current_layer);
  int original = layer.common.opacity;
  layer.common.flags[1] = 0;
  background = std::make_unique<Frame>(doc);
  layer.common.flags[1] = 1;
  layer.common.opacity = 100;
  foreground = std::make_unique<Frame>(doc);
  std::vector<Path> paths;
  if (display.method[0]) {
    for (auto& other : doc.layers)
      other.common.flags[1] = (&other == &layer);
    Frame ink(doc);
    RECT region = display.recognition_region;
    LONG left = 0, top = 0;
    if (!IsRectEmpty(&region)) {
      RECT page = {0, 0, ink.w, ink.h}, crop;
      if (!IntersectRect(&crop, &page, &region))
        throw std::runtime_error("Selection region is outside the drawing");
      left = crop.left;
      top = crop.top;
      int w = crop.right - left, h = crop.bottom - top;
      // Move rows forward in-place; destination never starts after the source.
      for (int y = 0; y < h; ++y)
        std::memmove(ink.pixels.data() + size_t(y) * w,
                     ink.pixels.data() + size_t(y + top) * ink.w + left,
                     size_t(w) * sizeof(uint32_t));
      ink.w = w;
      ink.h = h;
      ink.pixels.resize(size_t(w) * h);
    }
    std::istringstream stream(cached_lines(ink, display.method, display.cache),
                              std::ios::binary);
    paths = read_paths(stream);
    for (auto& path : paths)
      for (auto& p : path) {
        p.x += left;
        p.y += top;
      }
  } else
    paths = vector_paths(layer);
  graph = std::make_unique<Graph>(paths, !display.method[0]);
  selection = std::make_unique<Selection>(*graph);
  selection->inverted = display.invert != 0;
  groups.resize(graph->lines.size());
  preview = background->pixels;
  // Associate only pixels affected by this layer with the closest centerline.
  // Shading is composited against the rest of the cel, including upper layers.
  std::vector<RECT> runs;
  for (int y = 0; y < background->h; ++y) {
    int x = 0;
    size_t base = size_t(y) * background->w;
    while (x < background->w) {
      while (x < background->w &&
             background->pixels[base + x] == foreground->pixels[base + x])
        ++x;
      int start = x;
      while (x < background->w &&
             background->pixels[base + x] != foreground->pixels[base + x])
        ++x;
      if (x > start)
        runs.push_back({start, y, x, y + 1});
    }
  }
  region_data.resize((sizeof(RGNDATAHEADER) + runs.size() * sizeof(RECT)) / 4);
  auto* region = reinterpret_cast<RGNDATA*>(region_data.data());
  region->rdh = {sizeof(RGNDATAHEADER),
                 RDH_RECTANGLES,
                 DWORD(runs.size()),
                 DWORD(runs.size() * sizeof(RECT)),
                 {0, 0, background->w, background->h}};
  if (!runs.empty())
    memcpy(region->Buffer, runs.data(), region->rdh.nRgnSize);
  int dim = (original * display.opacity + 50) / 100;
  for (int y = 0; y < background->h; ++y)
    for (int x = 0; x < background->w; ++x) {
      int i = y * background->w + x;
      auto a = background->pixels[i], b = foreground->pixels[i];
      if (a == b)
        continue;
      preview[i] = mix(a, b, dim);
      if (!IsRectEmpty(&display.recognition_region) &&
          !PtInRect(&display.recognition_region, POINT{x, y}))
        continue;
      auto h = graph->hit({x + .5, y + .5}, 8);
      if (h.line < 0)
        h = graph->hit({x + .5, y + .5}, 32);
      if (h.line >= 0)
        groups[h.line].push_back({i, h});
    }
  // Preserve the document opacity multiplier when releasing a hover.
  dim_opacity = dim;
}
}  // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  int count = 0;
  auto args = CommandLineToArgvW(GetCommandLineW(), &count);
  if (!args || count != 2)
    return 2;
  HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, args[1]);
  LocalFree(args);
  if (!mapping)
    return 2;
  shared = (LineDisplay*)MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
  if (!shared)
    return 2;
  sync();
  parent_window = (HWND)(uintptr_t)(DWORD)display.window;
  // The bridge reports native client pixels. Match its DPI context before
  // creating the cross-process child or acquiring any display DC.
  if (parent_window) {
    auto user = GetModuleHandleW(L"user32.dll");
    auto get = reinterpret_cast<DPI_AWARENESS_CONTEXT(WINAPI*)(HWND)>(
        GetProcAddress(user, "GetWindowDpiAwarenessContext"));
    auto set = reinterpret_cast<DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT)>(
        GetProcAddress(user, "SetThreadDpiAwarenessContext"));
    if (get && set) set(get(parent_window));
  }
  frame = GetAncestor(parent_window, GA_ROOT);
  if (!IsWindow(parent_window) || !frame)
    return 2;
  ULONG_PTR gdip;
  Gdiplus::GdiplusStartupInput startup;
  if (Gdiplus::GdiplusStartup(&gdip, &startup, NULL) != Gdiplus::Ok)
    return 2;
  int code = 0;
  try {
    open_scene();
    WNDCLASSW cls{};
    cls.lpfnWndProc = proc;
    cls.hInstance = instance;
    cls.lpszClassName = L"StylosLineSelectionSurface";
    if (!RegisterClassW(&cls))
      throw std::runtime_error("Cannot register line tool");
    window = CreateWindowExW(
        WS_EX_NOPARENTNOTIFY, cls.lpszClassName, L"", WS_CHILD | WS_DISABLED, 0,
        0, display.right - display.left, display.bottom - display.top,
        parent_window, NULL, instance, NULL);
    if (!window)
      throw std::runtime_error("Cannot attach the x64 tool to the canvas");
    shape_window();
    ShowWindow(window, SW_SHOWNOACTIVATE);
    SetTimer(window, 1, 30, NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  } catch (const std::exception& e) {
    MessageBoxA(parent_window, e.what(), "Stylos Line Selection", MB_ICONERROR);
    code = 1;
  }
  Gdiplus::GdiplusShutdown(gdip);
  UnmapViewOfFile(shared);
  CloseHandle(mapping);
  return code;
}
