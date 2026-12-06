#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
// clang-format off
#include <windows.h>
#include <commctrl.h>
// clang-format on
#include <string.h>

#include "../../retas-devkit/plugin.h"
#include "stylos/three-point-circle/preview.h"

/* Stylos 2.6.0 x86. The Shape tool uses the same native input callbacks for
   WinTab and mouse gestures. Addresses are relative to the host image. */
enum {
  ShapeVtable = 0x5e0494,
  CanvasVtable = 0x5d279c,
  ViewManager = 0x59b00,
  SelectedLayer = 0x212af0,
  ToolPacketToClient = 0x131370,
  ClientToArtwork = 0x56380,
  ArtworkToClient = 0x563e0,
  ClientToShape = 0x54a10,
  ShapeToLayer = 0x56980,
  LayerOrigin = 0x175c10,
  BuildEllipse = 0x1c6c30,
  ScrollView = 0x60d10,
  ShapeDown = 0x165130,
  ShapeMove = 0x162ab0,
  ShapeUp = 0x165510,
  ShapeHover = 0x162d40,
  ShapeCommit = 0x163f10,
  CelUpdateViews = 0x74,
  FindNativePalette = 0x20eb0,
  RefreshNativeOptions = 0x83af0,
  NativeApp = 0x7095c8,
  ShapeOption = 0x14,
  ShapeOutline = 0x1c,
  WidthMillimeters = 0x28,
  WidthPixels = 0x30,
  ShapeFill = 0x34,
  ConstrainRatio = 0x48,
  RatioWidth = 0x50,
  RatioHeight = 0x58,
  ShapeInputMode = 0x48,
  ShapeDragging = 0xb4,
  ShapeRotating = 0xb8,
  ShapeCenter = 0xd0,
  ShapeRadiusX = 0xe0,
  ShapeRadiusY = 0xe8,
  ShapeId = 0x53484150,
  EllipseOption = 1,
  OptionCheck = 0x6e95,
  EllipseButton = 1113,
  PolygonButton = 1114,
  AspectCheck = 1068,
  CenterCheck = 1106
};

typedef struct {
  CirclePoint screen;
  double pressure, azimuth, altitude;
  int kind, reserved;
} Packet;
_Static_assert(sizeof(Packet) == 0x30, "Stylos packet layout");
typedef void(__thiscall* DownProc)(BYTE*, BYTE*, const Packet*, int);
typedef void(__thiscall* PenProc)(BYTE*, BYTE*, const Packet*);
typedef void(__thiscall* PacketMap)(BYTE*, BYTE*, const Packet*, CirclePoint*);
typedef void(__thiscall* Scroll)(BYTE*, int, int, DWORD, void*);
typedef CirclePoint*(__thiscall* PointMap)(BYTE*, CirclePoint*, double, double);
typedef CirclePoint*(__thiscall* LayerPointMap)(BYTE*, CirclePoint*, double,
                                                double, BYTE*);
typedef POINT*(__thiscall* GetLayerOrigin)(BYTE*, POINT*);
typedef BYTE*(__thiscall* GetNativeObject)(BYTE*);
typedef void(__thiscall* Commit)(BYTE*, BYTE*, float, RECT*);
typedef void(__thiscall* UpdateViews)(BYTE*, BYTE*, DWORD, void*);
typedef BYTE*(__thiscall* FindPalette)(BYTE*, DWORD);
typedef void(__thiscall* RefreshOptions)(BYTE*, int);

typedef struct {
  HWND canvas;
  BYTE *view, *tool, *cel, *layer;
} Context;

typedef struct {
  Context context;
  CirclePoint points[2], pointer;
  unsigned count;
  BOOL pointer_valid, bad_point;
} Gesture;

static BYTE* image;
static HINSTANCE module;
static HWND overlay, overlay_owner;
static Gesture gesture;
/* The native drag loop owns pointer capture through the up callback. */
static BYTE* intercepted_tool;
static BOOL panning, point_undo_key_held;
static CirclePoint pan_pointer;
static BOOL enabled;
static const WCHAR overlay_class[] = L"RETAS.ThreePointCircle.Preview";
static DWORD next_options_scan;
static BOOL refresh_wine_options;

static BYTE* pointer_at(const BYTE* address, unsigned offset) {
  return address ? *(BYTE* const*)(address + offset) : NULL;
}

static DWORD number_at(const BYTE* address, unsigned offset) {
  return *(const DWORD*)(address + offset);
}

static BOOL class_is(HWND w, const WCHAR* name) {
  WCHAR cls[40];
  return GetClassNameW(w, cls, ARRAYSIZE(cls)) && !lstrcmpW(cls, name);
}

static BYTE* view_of(HWND canvas) {
  BYTE* window = (BYTE*)GetWindowLongPtrW(canvas, GWLP_USERDATA);
  if (pointer_at(window, 0) != image + CanvasVtable ||
      pointer_at(window, 4) != (BYTE*)canvas)
    return NULL;
  BYTE* view = pointer_at(window, 0x24);
  return pointer_at(pointer_at(view, 0), 0x94) == image + ViewManager ? view
                                                                      : NULL;
}

static BYTE* selected_tool(BYTE* view) {
  BYTE* manager = ((GetNativeObject)(image + ViewManager))(view);
  const BYTE* groups = pointer_at(manager, 0x0c);
  if (!groups || number_at(manager, 0x28) >= number_at(manager, 0x24))
    return NULL;
  const BYTE* group = pointer_at(groups, 4 * number_at(manager, 0x28));
  const BYTE* tools = pointer_at(group, 0x08);
  if (!tools || number_at(group, 0x24) >= number_at(group, 0x20))
    return NULL;
  return pointer_at(tools, 4 * number_at(group, 0x24));
}

static BOOL ellipse_settings(BYTE* tool) {
  const BYTE* params = pointer_at(tool, 0x0c);
  return params && pointer_at(tool, 0) == image + ShapeVtable &&
         number_at(tool, 0x10) == ShapeId &&
         number_at(params, ShapeOption) == EllipseOption;
}

static BOOL eligible(BYTE* tool) {
  if (!ellipse_settings(tool))
    return FALSE;
  const BYTE* params = pointer_at(tool, 0x0c);
  return number_at(params, ConstrainRatio) &&
         *(const double*)(params + RatioWidth) == 1.0 &&
         *(const double*)(params + RatioHeight) == 1.0;
}

static BOOL read_context(HWND canvas, Context* out) {
  if (!enabled || !class_is(canvas, L"CCelWindow"))
    return FALSE;
  BYTE* view = view_of(canvas);
  if (!view || !number_at(view, 0x290) ||
      (HWND)SendMessageW(GetParent(canvas), WM_MDIGETACTIVE, 0, 0) != canvas)
    return FALSE;
  BYTE* tool = selected_tool(view);
  if (!eligible(tool))
    return FALSE;
  BYTE* cel = pointer_at(view, 0xac);
  if (!pointer_at(cel, 0x294))
    return FALSE;
  BYTE* layer = ((GetNativeObject)(image + SelectedLayer))(cel + 0x230);
  if (!layer)
    return FALSE;
  *out = (Context){canvas, view, tool, cel, layer};
  return TRUE;
}

/* These two modeless option pages are children of the floating tool palette.
   Wine requires an MDI client parent for WS_EX_MDICHILD. Clear the unused
   style in the loaded resources only, before Stylos builds the pages. */
static void repair_wine_shape_pages(void) {
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  HMODULE resources = GetModuleHandleW(L"rcwRes.dll");
  if (!ntdll || !GetProcAddress(ntdll, "wine_get_version") || !resources)
    return;
  const WORD dialogs[] = {380, 536};
  for (unsigned i = 0; i < ARRAYSIZE(dialogs); ++i) {
    HRSRC info =
        FindResourceW(resources, MAKEINTRESOURCEW(dialogs[i]), RT_DIALOG);
    HGLOBAL loaded = info ? LoadResource(resources, info) : NULL;
    DWORD* data = loaded ? LockResource(loaded) : NULL;
    if (!data || SizeofResource(resources, info) < 26 ||
        data[0] != 0xffff0001 || !(data[2] & WS_EX_MDICHILD) ||
        !(data[3] & WS_CHILD))
      continue;
    DWORD protection;
    if (VirtualProtect(data + 2, sizeof(*data), PAGE_READWRITE, &protection)) {
      data[2] &= ~WS_EX_MDICHILD;
      VirtualProtect(data + 2, sizeof(*data), protection, &protection);
      refresh_wine_options = TRUE;
    }
  }
}

static BOOL same_context(Context a, Context b) {
  return a.canvas == b.canvas && a.view == b.view && a.tool == b.tool &&
         a.cel == b.cel && a.layer == b.layer;
}

static void clear_points(void) {
  gesture = (Gesture){0};
  if (overlay)
    ShowWindow(overlay, SW_HIDE);
}

static CirclePoint map_point(BYTE* view, unsigned offset, CirclePoint point) {
  CirclePoint mapped;
  ((PointMap)(image + offset))(view, &mapped, point.x, point.y);
  return mapped;
}

static CirclePoint packet_client(BYTE* tool, BYTE* view, const Packet* packet) {
  CirclePoint client;
  ((PacketMap)(image + ToolPacketToClient))(tool, view, packet, &client);
  return client;
}

static CirclePoint packet_point(BYTE* tool, BYTE* view, const Packet* packet) {
  return map_point(view, ClientToArtwork, packet_client(tool, view, packet));
}

static BOOL bare_space_down(void) {
  return GetAsyncKeyState(VK_SPACE) < 0 && GetAsyncKeyState(VK_CONTROL) >= 0 &&
         GetAsyncKeyState(VK_SHIFT) >= 0 && GetAsyncKeyState(VK_MENU) >= 0;
}

static void pan_to(BYTE* tool, BYTE* view, const Packet* packet) {
  CirclePoint next = packet_client(tool, view, packet);
  int dx = lround(pan_pointer.x) - lround(next.x);
  int dy = lround(pan_pointer.y) - lround(next.y);
  pan_pointer = next;
  if (dx || dy)
    ((Scroll)(image + ScrollView))(view, dx, dy, 0x30006, NULL);
}

static double one_pixel(BYTE* view) {
  return 4096.0 / number_at(view, 0x290);
}

static BOOL current_circle(CirclePoint p, Circle* c) {
  return circle_through(gesture.points[0], gesture.points[1], p,
                        one_pixel(gesture.context.view), c);
}

typedef struct {
  CirclePoint center;
  double radius;
  float angle;
} NativeCircle;

typedef struct {
  LONG x, y, rx, ry;
  float angle;
} NativeEllipse;

typedef void(__cdecl* EllipsePath)(const NativeEllipse*, POINT*, CirclePoint*);

static NativeCircle native_circle(BYTE* view, Circle circle) {
  const CirclePoint client = map_point(view, ArtworkToClient, circle.center);
  return (NativeCircle){
      map_point(view, ClientToShape, client), circle.radius / one_pixel(view),
      (float)(int)number_at(view, 0x2d0)};  // NOLINT(readability/braces)
}

static float outline_width(Context c, const BYTE* params) {
  if (!number_at(params, ShapeOutline))
    return 0;
  const BYTE* prefs = pointer_at(pointer_at(image, NativeApp), 0x7c);
  double width = (int)number_at(params, WidthPixels);
  if (prefs && number_at(prefs, 0x9c)) {
    const double dpi = *(const double*)(c.cel + 0x88);
    width = *(const double*)(params + WidthMillimeters) * dpi / 25.4;
  }
  /* ShapeDown stores the half width as a float in sixteenths of a pixel. */
  const float half_fixed_width = (float)(width * 8);
  return (float)(half_fixed_width / (8 * one_pixel(c.view)));
}

static void preview_circle(Context c, Circle circle, PreviewFrame* frame) {
  const NativeCircle shape = native_circle(c.view, circle);
  CirclePoint center;
  ((LayerPointMap)(image + ShapeToLayer))(c.view, &center, shape.center.x,
                                          shape.center.y, c.layer);
  POINT origin;
  ((GetLayerOrigin)(image + LayerOrigin))(c.layer, &origin);

  /* ShapeCommit truncates the layer-space center and radii to sixteenths
     before passing them to the native eight-segment ellipse builder. */
  const LONG radius =
      (LONG)(shape.radius * (65536.0 / number_at(c.view, 0x290)));
  const NativeEllipse ellipse = {
      (LONG)(center.x * 16), (LONG)(center.y * 16), radius, radius,
      (float)((double)shape.angle - (int)number_at(c.view, 0x2d0))};
  POINT vertices[PreviewVertexCount];
  ((EllipsePath)(image + BuildEllipse))(&ellipse, vertices, NULL);

  for (unsigned i = 0; i < ARRAYSIZE(vertices); ++i) {
    const CirclePoint p = {vertices[i].x / 16.0 + origin.x,
                           vertices[i].y / 16.0 + origin.y};
    frame->path[i] = map_point(c.view, ArtworkToClient, p);
  }

  const BYTE* params = pointer_at(c.tool, 0x0c);
  frame->width = outline_width(c, params);
  frame->fill = number_at(params, ShapeFill) != 0;
}

static LRESULT CALLBACK overlay_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCHITTEST)
    return HTTRANSPARENT;
  if (msg == WM_NCDESTROY) {
    preview_release_surface();
    if (overlay == w)
      overlay = NULL;
  }
  return DefWindowProcW(w, msg, wp, lp);
}

static void refresh_overlay(void) {
  HWND canvas = gesture.context.canvas;
  HWND owner = GetAncestor(canvas, GA_ROOT);
  HWND foreground = GetAncestor(GetForegroundWindow(), GA_ROOTOWNER);
  if (!gesture.count || !IsWindowVisible(canvas) || !IsWindowEnabled(owner) ||
      IsIconic(owner) || foreground != owner) {
    if (overlay)
      ShowWindow(overlay, SW_HIDE);
    return;
  }
  if (!overlay || overlay_owner != owner) {
    if (overlay)
      DestroyWindow(overlay);
    overlay = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        overlay_class, NULL, WS_POPUP, 0, 0, 0, 0, owner, NULL, module, NULL);
    overlay_owner = owner;
    if (!overlay)
      return;
  }
  RECT r;
  if (!GetClientRect(canvas, &r))
    return;
  MapWindowPoints(canvas, NULL, (POINT*)&r, 2);
  PreviewFrame frame;
  memset(&frame, 0, sizeof(frame));
  frame.count = gesture.count;
  for (unsigned i = 0; i < frame.count; ++i)
    frame.markers[i] =
        map_point(gesture.context.view, ArtworkToClient, gesture.points[i]);

  Circle circle;
  if (frame.count == 2 && gesture.pointer_valid &&
      current_circle(gesture.pointer, &circle))
    preview_circle(gesture.context, circle, &frame);
  if (gesture.bad_point)
    frame.tip = frame.count == 1 ? L"请换一个第二点" : L"请换一个第三点";

  if (!preview_present(overlay, &r, &frame)) {
    ShowWindow(overlay, SW_HIDE);
    return;
  }
  if (!IsWindowVisible(overlay))
    SetWindowPos(overlay, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
}

static void show_pointer(CirclePoint point) {
  if (!gesture.count)
    return;
  gesture.pointer = point;
  gesture.pointer_valid = TRUE;
  refresh_overlay();
}

/* Start the native ellipse exactly once, after the third point. Its start
   prepares the current layer, outline/fill and the native undo scope.
   Feed the solved center and radii to the same renderer the ellipse uses.
   Its up routine closes that scope and releases the native preview region. */
static void commit_circle(Context c, const Packet* packet, Circle circle) {
  const NativeCircle shape = native_circle(c.view, circle);
  RECT dirty = {0};
  ((DownProc)(image + ShapeDown))(c.tool, c.view, packet, 0);
  if (number_at(c.tool, ShapeDragging)) {
    *(DWORD*)(c.tool + ShapeDragging) = 0;
    *(CirclePoint*)(c.tool + ShapeCenter) = shape.center;
    *(double*)(c.tool + ShapeRadiusX) = shape.radius;
    *(double*)(c.tool + ShapeRadiusY) = shape.radius;
    ((Commit)(image + ShapeCommit))(c.tool, c.view, shape.angle, &dirty);
  }
  ((PenProc)(image + ShapeUp))(c.tool, c.view, packet);
  if (!IsRectEmpty(&dirty)) {
    /* The native drag refresh excludes the originating view from the cel
       notification. Our preview is independent of its cached image, so
       notify every view, including the canvas where the circle was drawn. */
    const BYTE* table = pointer_at(c.cel, 0);
    UpdateViews update = (UpdateViews)pointer_at(table, CelUpdateViews);
    update(c.cel, NULL, 0, NULL);
  }
}

static void __thiscall on_down(BYTE* tool, BYTE* view, const Packet* packet,
                               int flags) {
  intercepted_tool = NULL;
  panning = FALSE;
  Context c;
  if (!number_at(tool, ShapeDragging) && !number_at(tool, ShapeRotating) &&
      read_context((HWND)pointer_at(view, 4), &c) && c.view == view &&
      c.tool == tool) {
    if (bare_space_down()) {
      /* Normally Stylos has already routed Space to its hand tool. If the
         host still routes a bare-Space drag here, scroll with the same native
         view operation used for canvas navigation. */
      intercepted_tool = tool;
      panning = TRUE;
      pan_pointer = packet_client(tool, view, packet);
      gesture.pointer_valid = FALSE;
      refresh_overlay();
      return;
    }
    if (number_at(tool, ShapeInputMode) == 2) {
      if (!same_context(gesture.context, c))
        clear_points();
      gesture.context = c;
      intercepted_tool = tool;
      show_pointer(packet_point(tool, view, packet));
      return;
    }
  }
  ((DownProc)(image + ShapeDown))(tool, view, packet, flags);
}

static void __thiscall on_move(BYTE* tool, BYTE* view, const Packet* packet) {
  if (intercepted_tool == tool) {
    if (panning) {
      pan_to(tool, view, packet);
      refresh_overlay();
    } else if (gesture.context.view == view && !bare_space_down()) {
      show_pointer(packet_point(tool, view, packet));
    }
    return;
  }
  ((PenProc)(image + ShapeMove))(tool, view, packet);
}

static void __thiscall on_up(BYTE* tool, BYTE* view, const Packet* packet) {
  if (intercepted_tool != tool) {
    ((PenProc)(image + ShapeUp))(tool, view, packet);
    return;
  }
  intercepted_tool = NULL;
  if (panning) {
    panning = FALSE;
    pan_to(tool, view, packet);
    return;
  }
  Context c;
  if (!read_context((HWND)pointer_at(view, 4), &c) || c.view != view ||
      c.tool != tool || !same_context(gesture.context, c)) {
    clear_points();
    return;
  }
  if (bare_space_down() || number_at(tool, ShapeInputMode) != 2)
    return;

  CirclePoint p = packet_point(tool, view, packet);
  if (gesture.count == 2) {
    Circle circle;
    if (current_circle(p, &circle)) {
      clear_points();
      commit_circle(c, packet, circle);
      return;
    }
    gesture.bad_point = TRUE;
  } else if (gesture.count == 1 &&
             point_distance(gesture.points[0], p) < one_pixel(view)) {
    gesture.bad_point = TRUE;
  } else {
    gesture.points[gesture.count++] = p;
    gesture.bad_point = FALSE;
  }
  show_pointer(p);
}

static void __thiscall on_hover(BYTE* tool, BYTE* view, const Packet* packet) {
  ((PenProc)(image + ShapeHover))(tool, view, packet);
  if (gesture.count != 2 || gesture.context.view != view ||
      gesture.context.tool != tool || packet->kind == 3 || bare_space_down())
    return;
  show_pointer(packet_point(tool, view, packet));
}

static LRESULT CALLBACK option_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR ref) {
  if (msg == WM_COMMAND && LOWORD(wp) == OptionCheck &&
      HIWORD(wp) == BN_CLICKED && (HWND)lp == GetDlgItem(w, OptionCheck)) {
    enabled = SendMessageW((HWND)lp, BM_GETCHECK, 0, 0) == BST_CHECKED;
    clear_points();
    return 0;
  }
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(w, option_proc, id);
  return DefSubclassProc(w, msg, wp, lp);
}

static BOOL CALLBACK find_shape_panel(HWND w, LPARAM context) {
  HWND ellipse = GetDlgItem(w, EllipseButton);
  HWND aspect = GetDlgItem(w, AspectCheck);
  HWND center = GetDlgItem(w, CenterCheck);
  if (!IsWindowVisible(w) || !ellipse || !aspect || !center ||
      !GetDlgItem(w, PolygonButton) || !class_is(ellipse, L"Button") ||
      !class_is(aspect, L"Button"))
    return TRUE;

  BYTE* tool = (BYTE*)context;
  BOOL show = ellipse_settings(tool);
  HWND checkbox = GetDlgItem(w, OptionCheck);
  if (show && !checkbox) {
    RECT center_box, client;
    GetWindowRect(center, &center_box);
    MapWindowPoints(NULL, w, (POINT*)&center_box, 2);
    GetClientRect(w, &client);
    const int left = center_box.right + 3;
    if (client.right - left < 60)
      return TRUE;
    checkbox = CreateWindowW(L"Button", L"三点画圆",
                             WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, left,
                             center_box.top, client.right - left - 2,
                             center_box.bottom - center_box.top, w,
                             (HMENU)OptionCheck, module, NULL);
    if (checkbox && SetWindowSubclass(w, option_proc, OptionCheck, 0)) {
      SendMessageW(checkbox, WM_SETFONT, SendMessageW(aspect, WM_GETFONT, 0, 0),
                   0);
    } else if (checkbox) {
      DestroyWindow(checkbox);
      checkbox = NULL;
    }
  }
  if (checkbox) {
    const BOOL ready = eligible(tool);
    EnableWindow(checkbox, ready);
    SendMessageW(checkbox, BM_SETCHECK,
                 ready && enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    ShowWindow(checkbox, show ? SW_SHOWNA : SW_HIDE);
  }
  return TRUE;
}

static BOOL CALLBACK find_options(HWND root, LPARAM tool) {
  if (IsWindowVisible(root)) {
    if (refresh_wine_options && class_is(root, L"CToolOptionPalette") &&
        ellipse_settings((BYTE*)tool)) {
      refresh_wine_options = FALSE;
      if (!GetWindow(root, GW_CHILD)) {
        BYTE* app = pointer_at(image, NativeApp);
        BYTE* palette =
            app ? ((FindPalette)(image + FindNativePalette))(app, 0x544c4f50)
                : NULL;
        if (pointer_at(palette, 4) == (BYTE*)root)
          ((RefreshOptions)(image + RefreshNativeOptions))(palette, 1);
      }
    }
    find_shape_panel(root, tool);
    EnumChildWindows(root, find_shape_panel, tool);
  }
  return TRUE;
}

static void CALLBACK tick(HWND unused, UINT msg, UINT_PTR timer, DWORD time) {
  HWND frame = GetAncestor(GetForegroundWindow(), GA_ROOTOWNER);
  BYTE* tool = NULL;
  BYTE* view = NULL;
  if (class_is(frame, L"DrawFrameWnd") &&
      GetWindowThreadProcessId(frame, NULL) == GetCurrentThreadId()) {
    HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
    HWND canvas = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
    if (class_is(canvas, L"CCelWindow"))
      view = view_of(canvas);
    if (view)
      tool = selected_tool(view);
    if ((LONG)(time - next_options_scan) >= 0 || !next_options_scan) {
      EnumThreadWindows(GetCurrentThreadId(), find_options, (LPARAM)tool);
      next_options_scan = time + 80;
    }
  }
  if (!gesture.context.view)
    return;
  Context c;
  if (!read_context(gesture.context.canvas, &c) ||
      !same_context(gesture.context, c)) {
    clear_points();
    return;
  }
  if (panning || bare_space_down() || !view) {
    gesture.pointer_valid = FALSE;
  } else if (gesture.count == 2 && !intercepted_tool) {
    POINT cursor;
    HWND at = NULL;
    if (GetCursorPos(&cursor) && (at = WindowFromPoint(cursor)) == c.canvas &&
        ScreenToClient(c.canvas, &cursor)) {
      CirclePoint p = {(double)cursor.x, (double)cursor.y};
      gesture.pointer = map_point(view, ClientToArtwork, p);
      gesture.pointer_valid = TRUE;
    } else if (at != overlay) {
      gesture.pointer_valid = FALSE;
    }
  }
  refresh_overlay();
}

static void WINAPI message(MSG* msg) {
  if (msg->wParam == 'Z' && point_undo_key_held) {
    if (msg->message == WM_KEYDOWN && (msg->lParam & (1L << 30))) {
      msg->message = WM_NULL;
      return;
    }
    if (msg->message == WM_KEYDOWN || msg->message == WM_KEYUP)
      point_undo_key_held = FALSE;
  }
  if (!gesture.context.view)
    return;
  HWND canvas = gesture.context.canvas;
  BOOL canvas_key =
      msg->hwnd == canvas ||
      (msg->hwnd == GetAncestor(canvas, GA_ROOT) && GetFocus() == canvas);
  if ((canvas_key && msg->message == WM_KEYDOWN && msg->wParam == VK_ESCAPE) ||
      (msg->message == WM_RBUTTONDOWN && msg->hwnd == canvas)) {
    clear_points();
    msg->message = WM_NULL;
  } else if (gesture.count && canvas_key && msg->message == WM_KEYDOWN &&
             msg->wParam == 'Z' && GetKeyState(VK_CONTROL) < 0 &&
             GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_MENU) >= 0) {
    Context c;
    if (!read_context(canvas, &c) || !same_context(gesture.context, c))
      return;
    point_undo_key_held = TRUE;
    gesture.pointer_valid = FALSE;
    gesture.bad_point = FALSE;
    if (!--gesture.count)
      clear_points();
    else
      refresh_overlay();
    msg->message = WM_NULL;
  }
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->size != sizeof(*plugin))
    return FALSE;
  image = (BYTE*)GetModuleHandleW(NULL);
  const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)image;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
      dos->e_lfanew > 4096)
    return FALSE;
  const IMAGE_NT_HEADERS32* pe =
      (const IMAGE_NT_HEADERS32*)(image + dos->e_lfanew);
  if (pe->Signature != IMAGE_NT_SIGNATURE ||
      pe->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
      pe->OptionalHeader.SizeOfImage < ShapeVtable + 0x3c ||
      memcmp(image + ShapeCommit, "\x55\x8b\xec\x6a\xff", 5) ||
      memcmp(image + BuildEllipse, "\x55\x8b\xec\x83\xe4\xf8", 6) ||
      memcmp(image + ShapeToLayer, "\x8b\x54\x24\x08\x83\xec\x10", 7) ||
      memcmp(image + LayerOrigin, "\x51\x8b\x51\x58\x8b\x44\x24\x08", 8))
    return FALSE;
  void** vtable = (void**)(image + ShapeVtable);
  if (vtable[0x1c / 4] != image + ShapeDown ||
      vtable[0x20 / 4] != image + ShapeMove ||
      vtable[0x24 / 4] != image + ShapeUp ||
      vtable[0x38 / 4] != image + ShapeHover)
    return FALSE;

  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)RetasPluginInit, &module))
    return FALSE;
  WNDCLASSW wc = {.lpfnWndProc = overlay_proc,
                  .hInstance = module,
                  .lpszClassName = overlay_class};
  if (!preview_init())
    return FALSE;
  if (!RegisterClassW(&wc)) {
    preview_shutdown();
    return FALSE;
  }
  UINT_PTR timer = SetTimer(NULL, 0, 25, tick);
  DWORD old;
  if (!timer ||
      !VirtualProtect(vtable + 0x1c / 4, 0x20, PAGE_READWRITE, &old)) {
    if (timer)
      KillTimer(NULL, timer);
    UnregisterClassW(overlay_class, module);
    preview_shutdown();
    return FALSE;
  }
  vtable[0x1c / 4] = on_down;
  vtable[0x20 / 4] = on_move;
  vtable[0x24 / 4] = on_up;
  vtable[0x38 / 4] = on_hover;
  VirtualProtect(vtable + 0x1c / 4, 0x20, old, &old);
  repair_wine_shape_pages();
  plugin->message = message;
  return TRUE;
}
