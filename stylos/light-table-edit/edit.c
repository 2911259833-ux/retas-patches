#define UNICODE
#ifndef _WINDOWS_
#include <windows.h>
#endif
#include <commctrl.h>
#include <math.h>

#include "../../better-canvas/CanvasView.h"
#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/modifiers.h"
#include "../../retas-devkit/plugin.h"
#include "../canvas-light-table/light_table.h"
#include "../multi-cel/host_calls.h"
#include "paging.h"

typedef struct {
  double x, y;
} XY;
typedef double(CELCALL* Length)(void*, int);
static const RetasCelCanvas* api;
static const RetasCanvasLightTable* light;
static Length length_cm;
typedef struct {
  RetasCanvasInfo owner;
  int zoom, angle, flip_x, flip_y, key;
  unsigned modifiers;
  XY center, axis_x, axis_y;
  RetasLightCel* rows;
  int count;
  BOOL restoring, restore_failed;
} Inspection;
static Inspection peek;
static const RetasHost* runtime;
static BOOL release_requested, message_session;
static unsigned held_digits;
static DWORD page_canvas;
static int page_key = '1', temporary_key;
static BOOL queued_page, selecting_page;
static BOOL WINAPI toggle_pages(DWORD canvas);
static DWORD WINAPI active_pages(void) {
  return page_canvas;
}
static const RetasLightPaging paging = {toggle_pages, active_pages};
static void clear_peek(void) {
  free(peek.rows);
  peek = (Inspection){0};
}
static int(__cdecl* prior_key)(int);
static unsigned claimed_modifiers;
static HWND chord_window;
static int queued_key;
static UINT inspect_message;
static BOOL dispatching;
static void activate_queued(void);
static DWORD queued_canvas;
static DWORD ui_thread;
static unsigned modifier_bit(int key) {
  switch (key) {
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
      return 1;
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
      return 2;
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
      return 4;
    default:
      return 0;
  }
}
static UINT WINAPI tool_mask(BYTE* view) {
  if (!claimed_modifiers || !view || GetCurrentThreadId() != ui_thread) {
    return 0;
  }
  BYTE* w = cel_window(chord_window);
  if (!w || *(BYTE**)(w + 0xa0) != view) {
    return 0;
  }
  return ((claimed_modifiers & 1) ? 4 : 0) | ((claimed_modifiers & 2) ? 1 : 0) |
         ((claimed_modifiers & 4) ? 2 : 0);
}
static int __cdecl drawing_key(int key) {
  if ((claimed_modifiers & modifier_bit(key)) &&
      GetCurrentThreadId() == ui_thread) {
    uintptr_t site = (uintptr_t)__builtin_return_address(0) - (uintptr_t)image;
    if ((site >= 0x134000 && site < 0x18b000) || site == 0x1324cd ||
        site == 0x13161f || site == 0x13164f) {
      return 0;
    }
  }
  // The modifier manager identifies tool queries by their native return
  // address.
  __attribute__((musttail)) return prior_key(key);
}
static void claim_modifiers(HWND w, unsigned mask) {
  chord_window = w;
  claimed_modifiers |= mask;
  if (prior_key) {
    return;
  }
  void** slot = (void**)(image + 0x5d0260);
  DWORD protection;
  if (VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection)) {
    prior_key = *slot;
    InterlockedExchangePointer(slot, drawing_key);
    VirtualProtect(slot, sizeof(*slot), protection, &protection);
  }
}
static LRESULT CALLBACK drawing_input(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                      UINT_PTR id, DWORD_PTR data) {
  if (m == inspect_message && queued_key == (int)wp &&
      queued_canvas == (DWORD)lp) {
    activate_queued();
    return 0;
  }
  if (w == chord_window &&
      ((m == WM_ACTIVATEAPP && !wp) || m == WM_NCDESTROY)) {
    queued_key = 0;
    claimed_modifiers = held_digits = 0;
    release_requested = TRUE;
    chord_window = NULL;
  }
  if (m == WM_NCDESTROY) {
    RemoveWindowSubclass(w, drawing_input, id);
  }
  if (chord_window != w || !claimed_modifiers || m < WM_MOUSEFIRST ||
      m > WM_MOUSELAST) {
    return DefSubclassProc(w, m, wp, lp);
  }
  BYTE before[256], drawing[256];
  if (!GetKeyboardState(before)) {
    return DefSubclassProc(w, m, wp, lp);
  }
  memcpy(drawing, before, sizeof(drawing));
  const int keys[3][3] = {{VK_MENU, VK_LMENU, VK_RMENU},
                          {VK_CONTROL, VK_LCONTROL, VK_RCONTROL},
                          {VK_SHIFT, VK_LSHIFT, VK_RSHIFT}};
  for (int i = 0; i < 3; ++i) {
    if (claimed_modifiers & (1u << i)) {
      for (int j = 0; j < 3; ++j) {
        drawing[keys[i][j]] &= 0x7f;
      }
    }
  }
  SetKeyboardState(drawing);
  LRESULT value = DefSubclassProc(w, m, wp, lp);
  SetKeyboardState(before);
  return value;
}
static HWND blocked_window;
static int blocked_key;
static void unavailable(HWND window, int key, const WCHAR* reason) {
  MessageBoxW(window, reason, L"透光台翻页编辑", MB_ICONINFORMATION);
  if (GetKeyState(key) < 0 && IsWindowEnabled(window)) {
    blocked_window = window;
    blocked_key = key;
    EnableWindow(window, FALSE);
  }
}
static XY project(BYTE* view, double x, double y) {
  double from[] = {x, y}, to[2];
  MapStylosPoint(image + ArtworkToClient, view, to, from);
  return (XY){to[0], to[1]};
}
static XY paper_center(BYTE* doc) {
  double dpi = *(double*)(doc + 0x88);
  return (XY){length_cm(doc + 0xc8, 1) * dpi / 2.54,
              length_cm(doc + 0xe0, 1) * dpi / 2.54};
}
static void pose(BYTE* v, int zoom, int angle, int flip_x, int flip_y) {
  typedef void(CELCALL * Rotate)(void*, int, int, int, int);
  Rotate rotate = (Rotate)(image + SetRotation);
  if (*(int*)(v + RotationAngle) != angle) {
    rotate(v, 1, angle, 0, 0);
  }
  if (*(int*)(v + 0x2d4) != flip_x) {
    rotate(v, 2, 0, flip_x, 0);
  }
  if (*(int*)(v + 0x2d8) != flip_y) {
    rotate(v, 4, 0, 0, flip_y);
  }
  if (*(int*)(v + ZoomScale) != zoom) {
    ApplyStylosZoom(image + SetZoom, v, (double)zoom / ScaleUnits);
  }
}
static void anchor(BYTE* v, XY paper, XY screen) {
  XY now = project(v, paper.x, paper.y);
  ScrollStylosView(image + ScrollView, v, (int)lround(now.x - screen.x),
                   (int)lround(now.y - screen.y));
}
static void bind_group(BYTE* v, BYTE* set) {
  ((void(CELCALL*)(void*, void*))(image + 0x56f10))(v, set);
  ((void(CELCALL*)(void*, int, int))(*(void***)v)[0x1c / 4])(v, 0, 0);
}
static BOOL restore(void) {
  RetasCanvasInfo info;
  if (!peek.owner.id || peek.restoring) {
    return FALSE;
  }
  if (!api->info(peek.owner.id, &info)) {
    clear_peek();
    return FALSE;
  }
  if (GetCapture()) {
    return FALSE;
  }
  peek.restoring = TRUE;
  if (!api->select(info.id, peek.owner.active)) {
    peek.restoring = FALSE;
    peek.restore_failed = TRUE;
    return FALSE;
  }
  BYTE *win = cel_window(info.window), *doc = cel_doc(win);
  if (win && doc) {
    BYTE* v = *(BYTE**)(win + 0xa0);
    pose(v, peek.zoom, peek.angle, peek.flip_x, peek.flip_y);
    anchor(v, paper_center(doc), peek.center);
    bind_group(v, current_set(info.window));
  }
  api->inspect(info.id, FALSE);
  clear_peek();
  message_session = FALSE;
  release_requested = FALSE;
  return TRUE;
}
static BOOL apply_alignment(BYTE* v, BYTE* target, const RetasLightCel* row) {
  if (row->scale <= 0) {
    return FALSE;
  }
  double rad = row->angle * (3.14159265358979323846 / 180.0);
  double sx = (row->flags & 1) ? -1.0 : 1.0, sy = (row->flags & 2) ? -1.0 : 1.0;
  double dpi = *(double*)(target + 0x88);
  if (!(dpi > 0)) {
    return FALSE;
  }
  double unit = (row->scale / 100.0) * 2.54 / dpi;
  XY desired = {
      peek.center.x + peek.axis_x.x * row->x + peek.axis_y.x * row->y,
      peek.center.y + peek.axis_x.y * row->x + peek.axis_y.y * row->y};
  XY ex = {unit * sx * (cos(rad) * peek.axis_x.x + sin(rad) * peek.axis_y.x),
           unit * sx * (cos(rad) * peek.axis_x.y + sin(rad) * peek.axis_y.y)};
  XY ey = {unit * sy * (-sin(rad) * peek.axis_x.x + cos(rad) * peek.axis_y.x),
           unit * sy * (-sin(rad) * peek.axis_x.y + cos(rad) * peek.axis_y.y)};
  int z = (int)lround(hypot(ex.x, ex.y) * ScaleUnits);
  if (z < MinimumScale || z > MaximumScale) {
    return FALSE;
  }
  XY center = paper_center(target);
  for (int sign = 1; sign >= -1; sign -= 2) {
    int angle = (peek.angle + sign * row->angle) % 360;
    if (angle > 180) {
      angle -= 360;
    }
    if (angle < -180) {
      angle += 360;
    }
    pose(v, z, angle, peek.flip_x ^ (sx < 0), peek.flip_y ^ (sy < 0));
    XY origin = project(v, center.x, center.y),
       x = project(v, center.x + 128, center.y),
       y = project(v, center.x, center.y + 128);
    if (hypot(x.x - origin.x - ex.x * 128, x.y - origin.y - ex.y * 128) > 0.6 ||
        hypot(y.x - origin.x - ey.x * 128, y.y - origin.y - ey.y * 128) > 0.6) {
      continue;
    }
    anchor(v, center, desired);
    XY check = project(v, center.x, center.y);
    return hypot(check.x - desired.x, check.y - desired.y) < 1.5;
  }
  return FALSE;
}
static void CELCALL inspect(BYTE* v, int key) {
  typedef void(CELCALL * Stock)(BYTE*, int);
  RetasCanvasInfo active;
  if (!api->active(&active) || key < '1' || (!selecting_page && key > '9')) {
    if (!peek.owner.id) {
      ((Stock)(image + 0x6bb00))(v, key);
    }
    return;
  }
  if (GetCapture() || peek.restoring) {
    return;
  }
  if (peek.owner.id && peek.owner.id != active.id && !restore()) {
    return;
  }
  if (key == '1') {
    if (peek.owner.id) {
      restore();
    }
    return;
  }
  if (!peek.owner.id) {
    BYTE *window = cel_window(active.window), *doc = cel_doc(window);
    if (!doc || *(BYTE**)(window + 0xa0) != v) {
      return;
    }
    Inspection next = {.owner = active,
                       .zoom = *(int*)(v + ZoomScale),
                       .angle = *(int*)(v + RotationAngle),
                       .flip_x = *(int*)(v + 0x2d4),
                       .flip_y = *(int*)(v + 0x2d8)};
    XY center = paper_center(doc);
    double cm = *(double*)(doc + 0x88) / 2.54;
    next.center = project(v, center.x, center.y);
    XY x = project(v, center.x + cm, center.y),
       y = project(v, center.x, center.y + cm);
    next.axis_x = (XY){x.x - next.center.x, x.y - next.center.y};
    next.axis_y = (XY){y.x - next.center.x, y.y - next.center.y};
    BYTE* set = current_set(active.window);
    int count = set ? *(int*)(set + 0x34) : 0;
    if (count > 0 && count <= 100000) {
      next.rows = calloc(count, sizeof(*next.rows));
      if (!next.rows) {
        return;
      }
      while (next.count < count &&
             light->row(active.id, next.count, next.rows + next.count)) {
        ++next.count;
      }
    }
    if (key - '2' >= next.count) {
      free(next.rows);
      unavailable(active.window, key, L"当前透光台组没有这张参考稿。");
      return;
    }
    next.modifiers = ((GetKeyState(VK_MENU) < 0) ? 1u : 0) |
                     ((GetKeyState(VK_CONTROL) < 0) ? 2u : 0) |
                     ((GetKeyState(VK_SHIFT) < 0) ? 4u : 0);
    peek = next;
    peek.key = key;
    claim_modifiers(active.window, peek.modifiers);
    SetWindowSubclass(active.window, drawing_input, (UINT_PTR)drawing_input, 0);
    api->inspect(active.id, TRUE);
  }
  release_requested = FALSE;
  int index = key - '2';
  if (index >= peek.count) {
    return;
  }
  RetasLightCel* row = peek.rows + index;
  DWORD attr = GetFileAttributesW(row->path);
  if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_READONLY)) {
    restore();
    unavailable(active.window, key,
                L"这张透光台胶片缺失或只读。松开检视键即可返回。");
    return;
  }
  api->add(active.id, row->path, CelLightTable);
  if (api->select(active.id, row->path)) {
    BYTE* doc = cel_doc(cel_window(active.window));
    if (doc && !((int(CELCALL*)(void*))(*(void***)doc)[0x20 / 4])(doc) &&
        apply_alignment(v, doc, row)) {
      bind_group(v, NULL);
      peek.key = key;
      return;
    }
  }
  restore();
  unavailable(active.window, key,
              L"无法在当前位置编辑这张透光台胶片。松开检视键即可返回。");
}
static BOOL WINAPI toggle_pages(DWORD canvas) {
  if (page_canvas) {
    page_canvas = 0;
    queued_page = FALSE;
    queued_key = 0;
    page_key = '1';
    temporary_key = 0;
    release_requested = TRUE;
    return TRUE;
  }
  if (!canvas || canvas != api->active(NULL) || peek.owner.id) {
    return FALSE;
  }
  page_canvas = canvas;
  page_key = '1';
  return TRUE;
}
static void activate_queued(void) {
  if (dispatching) {
    return;
  }
  dispatching = TRUE;
  if (queued_key && !GetCapture()) {
    int key = queued_key;
    queued_key = 0;
    RetasCanvasInfo info;
    BOOL plain = queued_page;
    queued_page = FALSE;
    if ((plain || (key <= '9' && (held_digits & (1u << (key - '1'))))) &&
        api->active(&info) == queued_canvas) {
      BYTE* w = cel_window(info.window);
      if (w) {
        selecting_page = plain;
        inspect(*(BYTE**)(w + 0xa0), key);
        selecting_page = FALSE;
        if (plain && (!peek.owner.id || peek.key == key)) {
          page_key = peek.owner.id ? key : '1';
        }
        if (peek.owner.id) {
          peek.modifiers |= claimed_modifiers;
          message_session = TRUE;
        }
      }
    }
  }
  dispatching = FALSE;
}
static void CALLBACK release_key(HWND w, UINT msg, UINT_PTR timer, DWORD time) {
  if (dispatching) {
    return;
  }
  if (page_canvas && api->active(NULL) != page_canvas) {
    toggle_pages(0);
  }
  if (page_canvas && release_requested && !GetCapture()) {
    release_requested = FALSE;
    queued_canvas = page_canvas;
    queued_key = page_key;
    queued_page = TRUE;
  }
  activate_queued();
  if (blocked_window &&
      (GetKeyState(blocked_key) >= 0 || !IsWindow(blocked_window))) {
    if (IsWindow(blocked_window)) {
      EnableWindow(blocked_window, TRUE);
    }
    blocked_window = NULL;
  }
  if (!peek.owner.id || GetCapture() || peek.restoring || peek.restore_failed) {
    return;
  }
  if (release_requested || !IsWindow(peek.owner.window) ||
      (!page_canvas && !message_session &&
       (!(GetKeyState(peek.key) & 0x8000) ||
        ((peek.modifiers & 1) && GetKeyState(VK_MENU) >= 0) ||
        ((peek.modifiers & 2) && GetKeyState(VK_CONTROL) >= 0) ||
        ((peek.modifiers & 4) && GetKeyState(VK_SHIFT) >= 0))) ||
      api->active(NULL) != peek.owner.id) {
    restore();
  }
}
static BOOL WINAPI select_page(DWORD id, int ordinal) {
  RetasCanvasInfo active;
  if (!page_canvas || page_canvas != id || api->active(&active) != id ||
      ordinal < 0)
    return FALSE;
  BYTE* set = current_set(active.window);
  int count = peek.owner.id ? peek.count : (set ? *(int*)(set + 0x34) : 0);
  if (ordinal <= count) {
    queued_canvas = id;
    queued_key = '1' + ordinal;
    queued_page = TRUE;
    release_requested = FALSE;
    activate_queued();
  }
  return TRUE;
}
static BOOL WINAPI step_light_page(DWORD id, int direction) {
  if (!id || page_canvas != id)
    return FALSE;
  select_page(id, max(0, page_key - '1' + (direction < 0 ? -1 : 1)));
  return TRUE;
}
// Stylos accelerators and the optional modifier manager can consume Alt+digits
// before the view sees WM_KEYDOWN. Take ownership of the whole held chord.
static LRESULT CALLBACK inspection_keys(int code, WPARAM remove, LPARAM lp) {
  if (code == HC_ACTION && (remove & PM_REMOVE)) {
    MSG* msg = (MSG*)lp;
    int key = (int)msg->wParam;
    BOOL down = msg->message == WM_SYSKEYDOWN || msg->message == WM_KEYDOWN;
    BOOL up = msg->message == WM_SYSKEYUP || msg->message == WM_KEYUP;
    BOOL unmodified = !(GetKeyState(VK_MENU) & 0x8000) &&
                      !(GetKeyState(VK_CONTROL) & 0x8000) &&
                      !(GetKeyState(VK_SHIFT) & 0x8000) &&
                      !(msg->lParam & (1UL << 29));
    RetasCanvasInfo active;
    BOOL page_input =
        page_canvas && (down || up) && unmodified &&
        api->active(&active) == page_canvas &&
        (msg->hwnd == active.window || IsChild(active.window, msg->hwnd) ||
         (GetFocus() == active.window &&
          msg->hwnd == GetAncestor(active.window, GA_ROOT)));
    if (page_input &&
        (key == VK_ESCAPE || (key >= '0' && key <= '9') || key == VK_NEXT ||
         key == VK_PRIOR) &&
        !(key >= '1' && key <= '9' && (held_digits & (1u << (key - '1'))))) {
      msg->message = WM_NULL;
      if (down && !(msg->lParam & (1UL << 30))) {
        if (key == VK_ESCAPE) {
          toggle_pages(0);
        } else {
          int next = key == VK_NEXT    ? page_key + 1
                     : key == VK_PRIOR ? page_key - 1
                     : key == '0'      ? '1' + 9
                                       : key;
          BYTE* set = current_set(active.window);
          int n = peek.owner.id ? peek.count : (set ? *(int*)(set + 0x34) : 0);
          if (next >= '1' && next - '1' <= n) {
            queued_canvas = page_canvas;
            queued_key = next;
            queued_page = TRUE;
            release_requested = FALSE;
            SetWindowSubclass(active.window, drawing_input,
                              (UINT_PTR)drawing_input, 0);
            msg->hwnd = active.window;
            msg->message = inspect_message;
            msg->wParam = next;
            msg->lParam = page_canvas;
          }
        }
      }
      return CallNextHookEx(NULL, code, remove, lp);
    }
    if (key >= '1' && key <= '9' && (down || up)) {
      unsigned bit = 1u << (key - '1');
      if (held_digits & bit) {
        if (up) {
          held_digits &= ~bit;
          if (temporary_key == key) {
            temporary_key = 0;
            release_requested = TRUE;
          }
        }
        msg->message = WM_NULL;
      } else if (down && !(msg->lParam & (1UL << 30))) {
        RetasCanvasInfo info;
        if (api->active(&info) &&
            (msg->hwnd == info.window || IsChild(info.window, msg->hwnd) ||
             (GetFocus() == info.window &&
              msg->hwnd == GetAncestor(info.window, GA_ROOT)))) {
          BYTE* object = cel_window(info.window);
          BYTE* view = object ? *(BYTE**)(object + 0xa0) : NULL;
          const RetasModifiers* mods = runtime->service(RETAS_MODIFIERS);
          UINT mask =
              mods ? mods->pressed() : ((GetKeyState(VK_MENU) < 0) ? 4 : 0);
          if (msg->lParam & (1UL << 29)) {
            mask |= 4;
          }
          BOOL match =
              view &&
              (mods ? mods->resolve(view, 16 | mask) == ModLights : (mask & 4));
          if (view && match) {
            temporary_key = key;
            queued_page = FALSE;
            held_digits |= bit;
            msg->message = WM_NULL;
            unsigned chord = ((mask & 4) ? 1 : 0) | ((mask & 1) ? 2 : 0) |
                             ((mask & 2) ? 4 : 0);
            claim_modifiers(info.window, chord);
            SetWindowSubclass(info.window, drawing_input,
                              (UINT_PTR)drawing_input, 0);
            queued_canvas = info.id;
            queued_key = key;
            // Keep input ordering while allowing native save and tool dispatch
            // to run outside the GetMessage hook.
            msg->hwnd = info.window;
            msg->message = inspect_message;
            msg->wParam = key;
            msg->lParam = info.id;
          }
        }
      }
    }
    if (up && peek.owner.id &&
        ((key == VK_MENU && (peek.modifiers & 1)) ||
         (key == VK_CONTROL && (peek.modifiers & 2)) ||
         (key == VK_SHIFT && (peek.modifiers & 4)))) {
      release_requested = TRUE;
      msg->message = WM_NULL;
    }
    if (up && (claimed_modifiers & modifier_bit(key))) {
      msg->message = WM_NULL;
      claimed_modifiers &= ~modifier_bit(key);
      queued_key = 0;
    }
    if (msg->message == WM_ACTIVATEAPP && !msg->wParam) {
      held_digits = 0;
      claimed_modifiers = 0;
      release_requested = TRUE;
    }
  }
  return CallNextHookEx(NULL, code, remove, lp);
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || h->abi != RETAS_PLUGIN_ABI || p->size < sizeof(*p) ||
      !native_init()) {
    return FALSE;
  }
  api = h->service(RETAS_CEL_CANVAS);
  light = h->service(RETAS_CANVAS_LIGHT_TABLE);
  length_cm = (Length)GetProcAddress(GetModuleHandleW(L"rcwCmn.dll"),
                                     "?GetAs@RCLength@@QBENH@Z");
  if (!api || !light || !length_cm) {
    return FALSE;
  }
  runtime = h;
  inspect_message =
      RegisterWindowMessageW(L"Retas.LightTableEdit.SelectHeldCel");
  if (!inspect_message) {
    return FALSE;
  }
  const CelCall call = {0x6c7d5, 0x6bb00, inspect};
  UINT_PTR timer = SetTimer(NULL, 0, 30, release_key);
  if (timer && register_calls(image, &call, 1)) {
    if (SetWindowsHookExW(WH_GETMESSAGE, inspection_keys, NULL,
                          GetCurrentThreadId())) {
      ui_thread = GetCurrentThreadId();
      h->provide(RETAS_LIGHT_PAGING, (void*)&paging);
      h->provide("retas.step-light-page.v1", (void*)step_light_page);
      h->provide(RETAS_SELECT_LIGHT_PAGE, (void*)select_page);
      h->provide(RETAS_INSPECTION_MODIFIERS, (void*)tool_mask);
      return TRUE;
    }
    replace_call(image, &call, FALSE);
  }
  if (timer) {
    KillTimer(NULL, timer);
  }
  return FALSE;
}
