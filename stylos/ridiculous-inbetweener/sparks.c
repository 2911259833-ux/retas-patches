#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
// Win32 extension headers require windows.h first.
// clang-format off
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <imm.h>
// clang-format on
#include <stdlib.h>
#include <string.h>

#include "../../retas-devkit/plugin.h"
#include "../../retas-devkit/retas.h"
#include "stylos/ridiculous-inbetweener/labels.h"
#include "stylos/ridiculous-inbetweener/sprites.h"

enum {
  Side = 448,
  Capacity = 160,
  AnimationCapacity = 32,
  LabelLife = 1050,
  FrameTimer = 1,
  FirstControl = 4601
};
typedef enum {
  Text = 1,
  Drawing = 2,
  Interface = 4,
  Sliding = 8,
  Shortcut = 16
} Effect;
static int minimum(int a, int b) {
  return a < b ? a : b;
}

static int maximum(int a, int b) {
  return a > b ? a : b;
}

static unsigned minimum_unsigned(unsigned a, unsigned b) {
  return a < b ? a : b;
}

static const WCHAR overlay_class[] = L"RETAS.Sparks.Overlay";
static const WCHAR page_class[] = L"RETAS.Sparks.Settings";
static const WCHAR registry_path[] = L"Software\\RETAS\\Sparks";

typedef struct {
  float x, y, vx, vy;
  DWORD start, life, rgb;
  int size;
} Spark;

typedef struct {
  POINT point;
  DWORD start, color;
  SpriteKind kind;
  Effect effect;
  KeyLabel label;
} Animation;

static HINSTANCE module;
static UINT retas_message;
static DWORD effects;
static HHOOK input_hook, sent_hook;
static HWND overlay, anchor, stroke, slider, slider_owner;
static POINT last_slide;
static HWND last_pen_canvas;
static POINT last_pen_client;
static HDC pixels_dc;
static HBITMAP bitmap;
static DWORD* pixels;
static RECT bounds;
static POINT center;
static Spark sparks[Capacity];
static Animation animations[AnimationCapacity];
static unsigned count, animation_count, combo;
static DWORD last_burst[Shortcut + 1], random_state;
static Effect active_effect;

static BOOL named(HWND window, const WCHAR* name) {
  WCHAR actual[48];
  return GetClassNameW(window, actual, ARRAYSIZE(actual)) &&
         !lstrcmpW(actual, name);
}

static BOOL effect_rect(HWND window, Effect effect, RECT* rect) {
  if (!IsWindowVisible(window))
    return FALSE;
  if (effect == Interface || effect == Sliding)
    return GetWindowRect(window, rect) && !IsRectEmpty(rect);
  if (!GetClientRect(window, rect) || IsRectEmpty(rect))
    return FALSE;
  MapWindowPoints(window, NULL, (POINT*)rect, 2);
  return TRUE;
}

static void stop(void) {
  if (overlay) {
    KillTimer(overlay, FrameTimer);
    ShowWindow(overlay, SW_HIDE);
  }
  count = animation_count = combo = 0;
  memset(last_burst, 0, sizeof(last_burst));
  anchor = NULL;
}

static DWORD premultiply(DWORD rgb, unsigned alpha) {
  return (alpha << 24) | ((((rgb >> 16) & 255u) * alpha / 255u) << 16) |
         ((((rgb >> 8) & 255u) * alpha / 255u) << 8) |
         ((rgb & 255u) * alpha / 255u);
}

static void paint_spark(int cx, int cy, int size, DWORD rgb, unsigned alpha,
                        RECT clip) {
  DWORD color = premultiply(rgb, alpha);
  int left = maximum(cx - size, clip.left);
  int top = maximum(cy - size, clip.top);
  int right = minimum(cx + size, clip.right - 1);
  int bottom = minimum(cy + size, clip.bottom - 1);
  for (int y = top; y <= bottom; ++y) {
    for (int x = left; x <= right; ++x) {
      if (abs(x - cx) + abs(y - cy) <= size && color > pixels[y * Side + x])
        pixels[y * Side + x] = color;
    }
  }
}

static void blend_pixel(DWORD* dst, DWORD src) {
  if (!src)
    return;
  DWORD old = *dst;
  unsigned inverse = 255u - (src >> 24);
  DWORD rgb = premultiply(old, inverse) & 0x00ffffff;
  DWORD alpha = ((old >> 24) * inverse / 255u) << 24;
  *dst = src + (alpha | rgb);
}

static void paint_label(const Animation* animation, DWORD age, int cx, int cy,
                        RECT clip) {
  const KeyLabel* label = &animation->label;
  if (!label->width)
    return;
  int scale =
      age < 260 || (int)label->width * 3 > clip.right - clip.left - 4 ? 2 : 3;
  int width = label->width * scale, height = label->height * scale;
  int left = maximum(clip.left, minimum(cx, clip.right - width - scale));
  int top = maximum(clip.top, cy - height - 12 - (int)age * 66 / LabelLife);
  unsigned alpha =
      age < 760 ? 255 : 255u * (LabelLife - age) / (LabelLife - 760);
  const DWORD colors[] = {0x101020, animation->color};
  for (int pass = 0; pass < 2; ++pass) {
    int offset = pass ? 0 : scale;
    int x0 = left + offset, y0 = top + offset;
    DWORD color = premultiply(colors[pass], alpha);
    for (int y = maximum(y0, clip.top); y < minimum(y0 + height, clip.bottom);
         ++y) {
      const BYTE* row = label->rows[(y - y0) / scale];
      for (int x = maximum(x0, clip.left); x < minimum(x0 + width, clip.right);
           ++x) {
        unsigned column = (unsigned)(x - x0) / scale;
        if (row[column / 8] & (1u << (column % 8)))
          blend_pixel(&pixels[y * Side + x], color);
      }
    }
  }
}

static void paint_sprite(const Animation* animation, DWORD age, POINT origin,
                         RECT clip) {
  SpriteKind kind = animation->kind;
  int cx = animation->point.x - origin.x;
  int cy = animation->point.y - origin.y;
  paint_label(animation, age, cx, cy, clip);
  if (kind == SpriteCount)
    return;
  SpriteFrame frame = sprite_frame(kind, age);
  if (age < (kind == Boom ? 200u : 50u)) {
    int range = kind == Boom ? 21 : 11;
    cx += (int)((age / 16 * 13 + 3) % range) - range / 2;
    cy += (int)((age / 16 * 7 + 1) % range) - range / 2;
  }
  if (frame.pixels) {
    int side = 64;
    if (kind == Blip) {
      float t = age * 0.002f;
      float ease =
          t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * (1.0f - t) * (1.0f - t);
      side = 32 + (int)(128.0f * ease);
    } else if (kind == Newline) {
      side = 128;
      float slide = 1.0f - minimum_unsigned(age, 100u) * 0.01f;
      cx -= 50 + (int)(150.0f * slide * slide);
    }
    int left = cx - side / 2, top = cy - side / 2;
    for (int y = maximum(top, clip.top); y < minimum(top + side, clip.bottom);
         ++y) {
      for (int x = maximum(left, clip.left);
           x < minimum(left + side, clip.right); ++x) {
        int sx = (x - left) * frame.size / side;
        int sy = (y - top) * frame.size / side;
        if (kind == Newline) {
          int original_x = sx;
          sx = frame.size - 1 - sy;
          sy = original_x;
        }
        blend_pixel(&pixels[y * Side + x],
                    frame.pixels[sy * frame.stride + sx]);
      }
    }
  }
}

static void render(DWORD now) {
  RECT current;
  HWND foreground = GetForegroundWindow(), root = GetAncestor(anchor, GA_ROOT);
  BOOL active =
      root && (root == foreground ||
               ((active_effect == Interface || active_effect == Sliding) &&
                (GetWindow(root, GW_OWNER) == foreground ||
                 GetAncestor(root, GA_ROOTOWNER) == foreground)));
  if (!active || !effect_rect(anchor, active_effect, &current) ||
      !EqualRect(&bounds, &current)) {
    stop();
    return;
  }

  POINT origin = {center.x - Side / 2 - (active_effect == Text ? 40 : 0),
                  center.y - Side / 2};
  RECT clip = {0, 0, Side, Side}, local = bounds;
  OffsetRect(&local, -origin.x, -origin.y);
  if (!IntersectRect(&clip, &clip, &local)) {
    stop();
    return;
  }
  memset(pixels, 0, Side * Side * sizeof(*pixels));
  if (active_effect == Shortcut && !(effects & Drawing))
    count = 0;
  for (unsigned i = 0; i < count;) {
    Spark* p = &sparks[i];
    DWORD age = now - p->start;
    if (age >= p->life) {
      *p = sparks[--count];
      continue;
    }
    float t = age * 0.001f;
    int x = (int)(p->x + p->vx * t) - origin.x;
    int y = (int)(p->y + p->vy * t + 310.0f * t * t) - origin.y;
    unsigned alpha = minimum_unsigned(255u, 380u * (p->life - age) / p->life);
    paint_spark(x, y, p->size, p->rgb, alpha, clip);
    ++i;
  }
  unsigned alive = 0;
  for (unsigned i = 0; i < animation_count; ++i) {
    Animation* animation = &animations[i];
    DWORD age = now - animation->start;
    if (!(effects & animation->effect))
      continue;
    if (age >= (animation->label.width || animation->kind == Newline ? LabelLife
                                                                     : 350u))
      continue;
    paint_sprite(animation, age, origin, clip);
    if (alive != i)
      animations[alive] = *animation;
    ++alive;
  }
  animation_count = alive;
  if (!count && !animation_count) {
    stop();
    return;
  }

  SIZE size = {Side, Side};
  POINT source = {0, 0};
  BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  if (!UpdateLayeredWindow(overlay, NULL, &origin, &size, pixels_dc, &source, 0,
                           &blend, ULW_ALPHA)) {
    stop();
    return;
  }
  if (!IsWindowVisible(overlay))
    ShowWindow(overlay, SW_SHOWNOACTIVATE);
}

static LRESULT CALLBACK overlay_proc(HWND window, UINT message, WPARAM wparam,
                                     LPARAM lparam) {
  if (message == WM_NCHITTEST)
    return HTTRANSPARENT;
  if (message == WM_MOUSEACTIVATE)
    return MA_NOACTIVATE;
  if (message == WM_TIMER && wparam == FrameTimer) {
    render(GetTickCount());
    return 0;
  }
  if (message == WM_NCDESTROY) {
    if (pixels_dc)
      DeleteDC(pixels_dc);
    if (bitmap)
      DeleteObject(bitmap);
    pixels_dc = NULL;
    bitmap = NULL;
    pixels = NULL;
    overlay = NULL;
    count = animation_count = combo = 0;
    anchor = NULL;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

static BOOL prepare_overlay(HWND owner) {
  if (overlay && GetWindow(overlay, GW_OWNER) == owner)
    return TRUE;
  if (overlay)
    DestroyWindow(overlay);

  overlay = CreateWindowExW(
      WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
      overlay_class, L"", WS_POPUP, 0, 0, 0, 0, owner, NULL, module, NULL);
  if (!overlay)
    return FALSE;

  BITMAPINFO info = {0};
  info.bmiHeader = (BITMAPINFOHEADER){.biSize = sizeof(info.bmiHeader),
                                      .biWidth = Side,
                                      .biHeight = -Side,
                                      .biPlanes = 1,
                                      .biBitCount = 32,
                                      .biCompression = BI_RGB};
  void* bits = NULL;
  pixels_dc = CreateCompatibleDC(NULL);
  bitmap = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0);
  if (!pixels_dc || !bitmap || !bits || !SelectObject(pixels_dc, bitmap)) {
    DestroyWindow(overlay);
    return FALSE;
  }
  pixels = bits;
  return TRUE;
}

static unsigned next_random(void) {
  random_state = 1664525u * random_state + 1013904223u;
  return random_state >> 16;
}

static const DWORD warm_colors[] = {0xffd052, 0xff822a, 0xff4f4f, 0x91eaff,
                                    0xfff3c4};

static void add_particles(POINT point, DWORD now, Effect effect, POINT motion) {
  unsigned amount = effect == Text                    ? 22
                    : combo == 5 && effect == Drawing ? 23
                                                      : 8;
  if (count + amount > Capacity) {
    unsigned drop = count + amount - Capacity;
    count -= drop;
    memmove(sparks, sparks + drop, count * sizeof(*sparks));
  }
  for (unsigned i = 0; i < amount; ++i) {
    int vx = (int)(next_random() % 441) - 220;
    int vy = (int)(next_random() % 251) - 220;
    DWORD rgb = warm_colors[next_random() % ARRAYSIZE(warm_colors)];
    if (effect == Text) {
      vx /= 3;
      vy /= 3;
      rgb = (i % 3) ? 0x29c8ff : 0xffffff;
    } else if (effect == Sliding) {
      vx = vx / 4 - motion.x * 8;
      vy = vy / 3 - motion.y * 8;
    }
    Spark particle = {
        .x = (float)point.x,
        .y = (float)point.y,
        .vx = (float)vx,
        .vy = (float)vy,
        .start = now,
        .life = 220u + next_random() % 220u,
        .rgb = rgb,
        .size = 1 + (int)(next_random() % (effect == Text ? 2 : 3))};
    sparks[count++] = particle;
  }
}

static void burst(HWND target, POINT point, Effect effect, SpriteKind sprite,
                  const WCHAR* key, POINT motion) {
  RECT clip;
  if (!effect_rect(target, effect, &clip) || !PtInRect(&clip, point) ||
      !prepare_overlay(GetAncestor(target, GA_ROOT)))
    return;

  BOOL has_sprite = sprite != SpriteCount && load_sprites();
  DWORD now = GetTickCount();
  BOOL canvas_effects = ((active_effect | effect) & ~(Drawing | Shortcut)) == 0;
  if (anchor != target || (active_effect != effect && !canvas_effects) ||
      !EqualRect(&bounds, &clip))
    stop();
  DWORD previous = last_burst[effect];
  if (effect != Text && previous && now - previous < 40)
    return;
  if (anchor && (abs(center.x - point.x) > Side / 2 ||
                 abs(center.y - point.y) > Side / 2))
    count = animation_count = 0;
  combo =
      previous && now - previous <= 220 ? minimum_unsigned(combo + 1, 8u) : 1;
  anchor = target;
  active_effect = effect;
  bounds = clip;
  center = point;
  last_burst[effect] = now;

  if (effect != Shortcut && (!has_sprite ? !key : sprite == Blip))
    add_particles(point, now, effect, motion);
  if (has_sprite || (key && *key)) {
    static const DWORD label_colors[] = {0x62b9ff, 0x80ef6f, 0xff8dd9, 0xffdf69,
                                         0x9c9eff};
    if (animation_count == AnimationCapacity) {
      --animation_count;
      memmove(animations, animations + 1,
              animation_count * sizeof(*animations));
    }
    Animation* animation = &animations[animation_count++];
    *animation = (Animation){
        .point = point,
        .start = now,
        .kind = has_sprite ? sprite : SpriteCount,
        .effect = effect,
        .color = label_colors[next_random() % ARRAYSIZE(label_colors)]};
    if (key && *key)
      make_label(&animation->label, key);
  }
  if (SetTimer(overlay, FrameTimer, 16, NULL))
    render(now);
  else
    stop();
}

static HWND drawing_frame(HWND window) {
  if (!window || GetWindowThreadProcessId(window, NULL) != GetCurrentThreadId())
    return NULL;
  HWND owner = GetAncestor(window, GA_ROOTOWNER);
  if (named(owner, L"DrawFrameWnd"))
    return owner;
  HWND foreground = GetForegroundWindow();
  if (named(foreground, L"DrawFrameWnd") &&
      GetWindowThreadProcessId(foreground, NULL) == GetCurrentThreadId())
    return foreground;
  return NULL;
}

static HWND last_ime_window;
static DWORD last_ime_at;
static HWND last_special_window;
static UINT last_special_key;
static DWORD last_special_at;

static HWND text_point(HWND window, POINT* point) {
  HWND root = GetAncestor(window, GA_ROOT);
  if (!root || root != GetForegroundWindow() || !drawing_frame(root))
    return NULL;
  GUITHREADINFO info = {.cbSize = sizeof(info)};
  if (!GetGUIThreadInfo(GetCurrentThreadId(), &info) || !info.hwndCaret ||
      GetAncestor(info.hwndCaret, GA_ROOT) != root)
    return NULL;
  if (named(info.hwndCaret, L"Edit") &&
      (GetWindowLongW(info.hwndCaret, GWL_STYLE) & (ES_PASSWORD | ES_READONLY)))
    return NULL;
  point->x = info.rcCaret.left;
  point->y = (info.rcCaret.top + info.rcCaret.bottom) / 2;
  return ClientToScreen(info.hwndCaret, point) ? root : NULL;
}

static BOOL editing_ime(HWND window) {
  HIMC context = ImmGetContext(window);
  if (!context)
    return FALSE;
  BOOL composing = ImmGetCompositionStringW(context, GCS_COMPSTR, NULL, 0) > 0;
  ImmReleaseContext(window, context);
  return composing;
}

static void on_ime_commit(HWND window) {
  POINT point;
  HWND target = text_point(window, &point);
  if (!target)
    return;
  HIMC context = ImmGetContext(window);
  if (!context)
    return;
  WCHAR label[KeyLabelLength] = {0};
  LONG bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, label,
                                        sizeof(label) - sizeof(WCHAR));
  ImmReleaseContext(window, context);
  if (bytes <= 0)
    return;
  label[minimum_unsigned((unsigned)bytes / sizeof(WCHAR),
                         ARRAYSIZE(label) - 1)] = L'\0';
  last_ime_window = window;
  last_ime_at = GetTickCount();
  burst(target, point, Text, Blip, label, (POINT){0});
}

static void on_character(HWND window, UINT message, WPARAM value) {
  POINT point;
  HWND target = text_point(window, &point);
  if (!target)
    return;
  if (value == VK_BACK || value == VK_RETURN) {
    if (window == last_special_window && value == last_special_key &&
        GetTickCount() - last_special_at < 100)
      return;
    burst(target, point, Text, value == VK_BACK ? Boom : Newline,
          value == VK_BACK ? L"BACKSPACE" : L"ENTER", (POINT){0});
    return;
  }
  if (value < 32 ||
      (window == last_ime_window && GetTickCount() - last_ime_at < 35))
    return;

  WCHAR label[3] = {0};
  if (message == WM_IME_CHAR && !IsWindowUnicode(window)) {
    char bytes[2] = {(char)HIBYTE(value), (char)LOBYTE(value)};
    int skip = bytes[0] == 0;
    MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, bytes + skip, 2 - skip,
                        label, 2);
  } else {
    static WCHAR high_surrogate;
    static HWND surrogate_window;
    WCHAR ch = (WCHAR)value;
    if (IS_HIGH_SURROGATE(ch)) {
      high_surrogate = ch;
      surrogate_window = window;
      return;
    }
    if (IS_LOW_SURROGATE(ch)) {
      if (window != surrogate_window || !high_surrogate)
        return;
      label[0] = high_surrogate;
      label[1] = ch;
    } else {
      label[0] = ch;
    }
    high_surrogate = 0;
  }
  CharUpperBuffW(label, (DWORD)lstrlenW(label));
  burst(target, point, Text, Blip, label, (POINT){0});
}

static void on_key(const MSG* msg) {
  UINT key = (UINT)msg->wParam;
  BOOL ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
  if (GetKeyState(VK_MENU) < 0)
    return;
  BOOL shortcut = ctrl && key == 'Z';
  POINT point;
  HWND target = text_point(msg->hwnd, &point);
  if (!target) {
    if (!(effects & Shortcut) || !shortcut)
      return;
    HWND frame = drawing_frame(msg->hwnd);
    if (!frame || frame != GetForegroundWindow())
      return;
    HWND focus = GetFocus();
    if (named(focus, L"Edit") || named(focus, L"ComboBox") ||
        named(focus, L"ComboBoxEx32"))
      return;
    HWND canvas =
        (HWND)SendMessageW(frame, retas_message, RETAS_ACTIVE_CANVAS, 0);
    RECT clip;
    if (!canvas || !effect_rect(canvas, Shortcut, &clip))
      return;
    if (!GetCursorPos(&point) || !PtInRect(&clip, point) ||
        WindowFromPoint(point) != canvas) {
      point = last_pen_client;
      if (last_pen_canvas != canvas || !ClientToScreen(canvas, &point) ||
          !PtInRect(&clip, point)) {
        point.x = (clip.left + clip.right) / 2;
        point.y = (clip.top + clip.bottom) / 2;
      }
    }
    burst(canvas, point, Shortcut, SpriteCount,
          shift ? L"CTRL+SHIFT+Z" : L"CTRL+Z", (POINT){0});
    return;
  }
  if (!(effects & Text))
    return;

  const WCHAR* name = NULL;
  SpriteKind sprite = SpriteCount;
  switch (key) {
    case VK_BACK:
      name = L"BACKSPACE";
      sprite = Boom;
      break;
    case VK_DELETE:
      name = L"DELETE";
      sprite = Boom;
      break;
    case VK_RETURN:
      name = L"ENTER";
      sprite = Newline;
      break;
    case VK_TAB:
      name = L"TAB";
      break;
    case VK_ESCAPE:
      name = L"ESC";
      break;
  }
  WCHAR key_name[12] = {0}, label[KeyLabelLength] = {0};
  if (!name && (ctrl || (key >= VK_F1 && key <= VK_F12))) {
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
      key_name[0] = (WCHAR)key;
    } else if (key != VK_CONTROL && key != VK_SHIFT && key != VK_MENU) {
      GetKeyNameTextW((LONG)msg->lParam, key_name, ARRAYSIZE(key_name));
    }
    if (*key_name)
      name = key_name;
  }
  if (!name || ((key == VK_BACK || key == VK_RETURN || key == VK_DELETE) &&
                editing_ime(msg->hwnd)))
    return;
  lstrcpynW(label, ctrl ? (shift ? L"CTRL+SHIFT+" : L"CTRL+") : L"",
            ARRAYSIZE(label));
  unsigned length = (unsigned)lstrlenW(label);
  lstrcpynW(label + length, name, ARRAYSIZE(label) - length);
  CharUpperBuffW(label, (DWORD)lstrlenW(label));
  if (key == VK_BACK || key == VK_RETURN) {
    last_special_window = msg->hwnd;
    last_special_key = key;
    last_special_at = GetTickCount();
  }
  burst(target, point, Text, sprite, label, (POINT){0});
}

static HWND file_preview(HWND window) {
  for (; window; window = GetParent(window)) {
    if (named(window, L"CFilePreviewerPalette") ||
        named(window, L"CPreviewer") || named(window, L"CBrowseWindow"))
      return GetAncestor(window, GA_ROOT);
  }
  return NULL;
}

static BOOL slider_thumb(HWND window, UINT hit, POINT point, BOOL preview) {
  if (named(window, TRACKBAR_CLASSW)) {
    RECT thumb;
    SendMessageW(window, TBM_GETTHUMBRECT, 0, (LPARAM)&thumb);
    MapWindowPoints(window, NULL, (POINT*)&thumb, 2);
    return PtInRect(&thumb, point);
  }

  BOOL control = named(window, L"ScrollBar");
  BOOL custom = !control && preview && hit == HTCLIENT;
  if (!control && !custom && hit != HTHSCROLL && hit != HTVSCROLL)
    return FALSE;
  BOOL vertical = control ? (GetWindowLongW(window, GWL_STYLE) & SBS_VERT) != 0
                          : hit == HTVSCROLL;
  SCROLLBARINFO info = {.cbSize = sizeof(info)};
  LONG id = (control || custom) ? OBJID_CLIENT
            : hit == HTHSCROLL  ? OBJID_HSCROLL
                                : OBJID_VSCROLL;
  BOOL has_bounds = GetScrollBarInfo(window, id, &info);
  if (has_bounds &&
      (info.rgstate[3] & (STATE_SYSTEM_UNAVAILABLE | STATE_SYSTEM_INVISIBLE)))
    return FALSE;
  RECT thumb = info.rcScrollBar;
  if (custom)
    vertical = thumb.bottom - thumb.top > thumb.right - thumb.left;
  int start = info.xyThumbTop, end = info.xyThumbBottom;
  if (!has_bounds || IsRectEmpty(&thumb) || end <= start) {
    // Some Win32 implementations omit the accessible thumb bounds.
    SCROLLINFO scroll = {.cbSize = sizeof(scroll),
                         .fMask = SIF_RANGE | SIF_PAGE | SIF_POS};
    int bar = control ? SB_CTL : vertical ? SB_VERT : SB_HORZ;
    if ((!control && IsRectEmpty(&thumb)) ||
        (control && !GetWindowRect(window, &thumb)) ||
        !IsWindowEnabled(window) || !GetScrollInfo(window, bar, &scroll))
      return FALSE;
    int range = scroll.nMax - scroll.nMin + 1;
    int steps = range - (int)(scroll.nPage ? scroll.nPage : 1u);
    if (steps <= 0)
      return FALSE;

    UINT dpi = GetDpiForWindow(window);
    int arrow = GetSystemMetricsForDpi(vertical ? SM_CYVSCROLL : SM_CXHSCROLL,
                                       dpi ? dpi : 96);
    int length = vertical ? thumb.bottom - thumb.top : thumb.right - thumb.left;
    int track = length - 2 * arrow;
    if (track <= 0)
      return FALSE;
    int size = scroll.nPage
                   ? maximum(MulDiv(track, (int)scroll.nPage, range), 8)
                   : arrow;
    size = minimum(size, track);
    start = arrow + MulDiv(track - size, scroll.nPos - scroll.nMin, steps);
    end = start + size;
  }
  if (vertical) {
    thumb.bottom = thumb.top + end;
    thumb.top += start;
  } else {
    thumb.right = thumb.left + end;
    thumb.left += start;
  }
  return PtInRect(&thumb, point);
}

static HWND preview_press;
static POINT preview_point, preview_mouse;

static void slide_to(HWND owner, POINT point, POINT* previous) {
  LONG dx = point.x - previous->x, dy = point.y - previous->y;
  if (abs(dx) + abs(dy) < 4 ||
      (active_effect == Sliding && GetTickCount() - last_burst[Sliding] < 40))
    return;
  *previous = point;
  POINT motion = {maximum(-32, minimum(dx, 32)), maximum(-32, minimum(dy, 32))};
  burst(owner, point, Sliding, SpriteCount, NULL, motion);
}

static void on_scroll_notification(HWND target, LPARAM control) {
  HWND preview = file_preview(target);
  if (!preview && control)
    preview = file_preview((HWND)control);
  if (!preview || preview != preview_press || slider)
    return;
  POINT point = preview_mouse;
  if (point.x == preview_point.x && point.y == preview_point.y)
    GetCursorPos(&point);
  slide_to(preview, point, &preview_point);
}

static void on_pointer(const MSG* msg) {
  UINT kind = msg->message;
  if (kind == WM_LBUTTONUP || kind == WM_NCLBUTTONUP || kind == WM_CANCELMODE ||
      kind == WM_CAPTURECHANGED) {
    slider = preview_press = NULL;
    return;
  }
  if (kind == WM_MOUSEMOVE || kind == WM_NCMOUSEMOVE) {
    if (!slider && !preview_press)
      return;
    if (!GetCapture() && GetKeyState(VK_LBUTTON) >= 0 &&
        !(kind == WM_MOUSEMOVE && (msg->wParam & MK_LBUTTON))) {
      slider = preview_press = NULL;
      return;
    }
    POINT point = {GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
    if (kind == WM_MOUSEMOVE && !ClientToScreen(msg->hwnd, &point))
      return;
    if (preview_press)
      preview_mouse = point;
    if (slider && IsWindow(slider))
      slide_to(slider_owner, point, &last_slide);
    return;
  }
  if (kind != WM_LBUTTONDOWN && kind != WM_NCLBUTTONDOWN &&
      kind != WM_LBUTTONDBLCLK && kind != WM_NCLBUTTONDBLCLK)
    return;
  slider = preview_press = NULL;
  HWND preview = (effects & Sliding) ? file_preview(msg->hwnd) : NULL;
  HWND frame = drawing_frame(msg->hwnd);
  if (!frame && !preview)
    return;
  BOOL nonclient = kind == WM_NCLBUTTONDOWN || kind == WM_NCLBUTTONDBLCLK;
  UINT hit = nonclient ? (UINT)msg->wParam : HTCLIENT;
  POINT point = {GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
  if (!nonclient && !ClientToScreen(msg->hwnd, &point))
    return;
  HWND root = GetAncestor(msg->hwnd, GA_ROOT);
  if (preview) {
    preview_press = preview;
    preview_point = preview_mouse = point;
  }
  if ((effects & Sliding) &&
      slider_thumb(msg->hwnd, hit, point, preview != NULL)) {
    slider = msg->hwnd;
    slider_owner = root;
    last_slide = point;
    return;
  }
  if (!(effects & Interface))
    return;
  BOOL menu = msg->hwnd == frame && hit == HTMENU;
  BOOL palette = FALSE;
  if (!nonclient) {
    for (HWND window = msg->hwnd; window && window != frame;
         window = GetAncestor(window, GA_PARENT)) {
      if (named(window, L"CToolPalette")) {
        palette = TRUE;
        break;
      }
    }
  }
  if (menu || palette)
    burst(root, point, Interface, Boom, NULL, (POINT){0});
}

static LRESULT CALLBACK observe_input(int code, WPARAM action, LPARAM data) {
  // Native dialogs, menus and scrollbars can run their own loop on this UI
  // thread.
  if (code == HC_ACTION && action == PM_REMOVE) {
    const MSG* msg = (const MSG*)data;
    if ((effects & Text) &&
        (msg->message == WM_CHAR || msg->message == WM_IME_CHAR))
      on_character(msg->hwnd, msg->message, msg->wParam);
    if ((effects & (Text | Shortcut)) && msg->message == WM_KEYDOWN)
      on_key(msg);
    if (effects & (Interface | Sliding))
      on_pointer(msg);
    if ((effects & Sliding) &&
        (msg->message == WM_HSCROLL || msg->message == WM_VSCROLL) &&
        LOWORD(msg->wParam) == SB_THUMBTRACK)
      on_scroll_notification(msg->hwnd, msg->lParam);
  }
  return CallNextHookEx(NULL, code, action, data);
}

static LRESULT CALLBACK observe_sent(int code, WPARAM action, LPARAM data) {
  if (code == HC_ACTION) {
    const CWPSTRUCT* msg = (const CWPSTRUCT*)data;
    if ((effects & Text) && msg->message == WM_IME_COMPOSITION &&
        (msg->lParam & GCS_RESULTSTR))
      on_ime_commit(msg->hwnd);
    if ((effects & Text) && msg->message == WM_IME_CHAR)
      on_character(msg->hwnd, msg->message, msg->wParam);
    if ((effects & Sliding) &&
        (msg->message == WM_HSCROLL || msg->message == WM_VSCROLL) &&
        LOWORD(msg->wParam) == SB_THUMBTRACK)
      on_scroll_notification(msg->hwnd, msg->lParam);
  }
  return CallNextHookEx(NULL, code, action, data);
}

static void WINAPI on_message(MSG* msg) {
  if (!msg->hwnd)
    return;
  UINT kind = msg->message;
  if ((effects & Shortcut) &&
      (kind == WM_MOUSEMOVE || kind == WM_LBUTTONDOWN) &&
      (msg->hwnd == last_pen_canvas || named(msg->hwnd, L"CCelWindow"))) {
    last_pen_canvas = msg->hwnd;
    last_pen_client.x = GET_X_LPARAM(msg->lParam);
    last_pen_client.y = GET_Y_LPARAM(msg->lParam);
  }
  if (!(effects & Drawing))
    return;
  if (kind == WM_LBUTTONUP || kind == WM_CANCELMODE ||
      kind == WM_CAPTURECHANGED) {
    stroke = NULL;
    return;
  }
  if (kind != WM_LBUTTONDOWN && (kind != WM_MOUSEMOVE || msg->hwnd != stroke ||
                                 !(msg->wParam & MK_LBUTTON)))
    return;

  HWND frame = drawing_frame(msg->hwnd);
  if (!frame || frame != GetForegroundWindow())
    return;
  if (kind == WM_LBUTTONDOWN) {
    stroke = NULL;
    if (!named(msg->hwnd, L"CCelWindow") ||
        (HWND)SendMessageW(frame, retas_message, RETAS_ACTIVE_CANVAS, 0) !=
            msg->hwnd)
      return;
    stroke = msg->hwnd;
  }
  POINT point = {GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
  if (ClientToScreen(stroke, &point) && WindowFromPoint(point) == stroke)
    burst(stroke, point, Drawing, SpriteCount, NULL, (POINT){0});
}

static const WCHAR* const labels[] = {
    L"打字与功能键文字", L"作画笔尖火花", L"菜单栏和工具调板点击特效",
    L"滑条拖动火花", L"作画撤销／重做文字（Ctrl+Z / Ctrl+Shift+Z）"};

static HWND WINAPI create_page(HWND dialog, RECT area) {
  int width = area.right - area.left;
  HWND page = CreateWindowExW(
      WS_EX_CONTROLPARENT, page_class, L"", WS_CHILD, area.left, area.top,
      width, area.bottom - area.top, dialog, NULL, module, NULL);
  if (!page)
    return NULL;
  HFONT font = (HFONT)SendDlgItemMessageW(dialog, IDOK, WM_GETFONT, 0, 0);
  for (unsigned i = 0; i < ARRAYSIZE(labels); ++i) {
    HWND checkbox =
        CreateWindowW(L"Button", labels[i],
                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 12,
                      12 + 28 * (int)i, width - 24, 24, page,
                      (HMENU)(INT_PTR)(FirstControl + i), module, NULL);
    if (!checkbox) {
      DestroyWindow(page);
      return NULL;
    }
    if (font)
      SendMessageW(checkbox, WM_SETFONT, (WPARAM)font, FALSE);
    CheckDlgButton(page, FirstControl + i,
                   effects & (1u << i) ? BST_CHECKED : BST_UNCHECKED);
  }
  return page;
}

static BOOL hook_input(void) {
  if (!input_hook)
    input_hook = SetWindowsHookExW(WH_GETMESSAGE, observe_input, NULL,
                                   GetCurrentThreadId());
  if (!sent_hook)
    sent_hook = SetWindowsHookExW(WH_CALLWNDPROC, observe_sent, NULL,
                                  GetCurrentThreadId());
  if (input_hook && sent_hook)
    return TRUE;
  if (input_hook && UnhookWindowsHookEx(input_hook))
    input_hook = NULL;
  if (sent_hook && UnhookWindowsHookEx(sent_hook))
    sent_hook = NULL;
  return FALSE;
}

static const DWORD hook_effects = Text | Interface | Sliding | Shortcut;
static const DWORD all_effects =
    Text | Drawing | Interface | Sliding | Shortcut;
static const DWORD settings_marker = 0x100;

static void WINAPI accept_page(HWND page) {
  DWORD value = 0;
  for (unsigned i = 0; i < ARRAYSIZE(labels); ++i)
    if (IsDlgButtonChecked(page, FirstControl + i) == BST_CHECKED)
      value |= 1u << i;
  if (value == effects)
    return;
  if ((value & hook_effects) && !hook_input())
    return;
  DWORD stored = value | settings_marker;
  if (RegSetKeyValueW(HKEY_CURRENT_USER, registry_path, L"Effects", REG_DWORD,
                      &stored, sizeof(stored)) == ERROR_SUCCESS) {
    effects = value;
    if (!(effects & active_effect))
      stop();
    if (!(effects & Drawing))
      stroke = NULL;
    if (!(effects & Sliding))
      slider = preview_press = NULL;
  }
  if (!(effects & hook_effects)) {
    if (input_hook && UnhookWindowsHookEx(input_hook))
      input_hook = NULL;
    if (sent_hook && UnhookWindowsHookEx(sent_hook))
      sent_hook = NULL;
  }
}

static DWORD load_settings(void) {
  DWORD value, size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, registry_path, L"Effects",
                   RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS)
    return (value & all_effects) | ((value & settings_marker) ? 0 : Shortcut);
  size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, registry_path, L"Enabled",
                   RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS)
    return Shortcut | (value ? Text : 0);
  return Text | Shortcut;
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->abi != RETAS_PLUGIN_ABI || plugin->size < sizeof(*plugin))
    return FALSE;

  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          overlay_class, &module))
    return FALSE;
  retas_message = RegisterWindowMessageW(RETAS_MESSAGE_V1);
  if (!retas_message)
    return FALSE;

  WNDCLASSW effect = {.lpfnWndProc = overlay_proc,
                      .hInstance = module,
                      .lpszClassName = overlay_class};
  WNDCLASSW settings = {.lpfnWndProc = DefWindowProcW,
                        .hInstance = module,
                        .lpszClassName = page_class,
                        .hbrBackground = GetSysColorBrush(COLOR_3DFACE)};
  if (!RegisterClassW(&effect))
    return FALSE;
  if (!RegisterClassW(&settings)) {
    UnregisterClassW(overlay_class, module);
    return FALSE;
  }

  effects = load_settings();
  if ((effects & hook_effects) && !hook_input())
    effects &= ~hook_effects;
  random_state = GetTickCount();
  plugin->message = on_message;
  plugin->create_page = create_page;
  plugin->accept_page = accept_page;
  return TRUE;
}
