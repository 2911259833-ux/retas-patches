#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <stdint.h>
#include <windows.h>

#include "../../retas-devkit/plugin.h"
#include "./path.h"
#include "./preferences.h"

typedef unsigned char Object;
typedef struct {
  FillPoint screen;
  DWORD rest[8];
} Packet;
typedef struct {
  Object *tool, *view, *document, *layer, *plane;
  Object *history, *undo_group;
  BOOL capturing;
  Packet previous;
  DWORD flags;
  POINT last;
  BOOL sampled;
  BOOL clearing;
  uint64_t clear_color;
} Stroke;

static Stroke stroke;
static Object* image;
static HINSTANCE module;
static DWORD ui_thread;
static BOOL overwrite;
static const WCHAR settings_key[] = L"Software\\RETAS\\Stylos\\SlideFill";

#define FIELD(type, obj, off) (*(type*)((Object*)(obj) + (off)))
#define PTR(obj, off) FIELD(Object*, obj, off)
#define FN(type, rva) ((type)(image + (rva)))
#define IMPORT(type, rva) (*(type*)(image + (rva)))
#define METHOD(type, obj, slot) ((type)PTR(PTR(obj, 0), slot))

typedef void(__thiscall* Down)(Object*, Object*, const Packet*, DWORD);
typedef void(__thiscall* Motion)(Object*, Object*, const Packet*);
typedef Object*(__thiscall* Getter)(Object*);
typedef int(__thiscall* Eligible)(Object*, Object*);
typedef void(__thiscall* Normalize)(Object*, Object*, const Packet*,
                                    FillPoint*);
typedef FillPoint*(__thiscall* ViewPoint)(Object*, FillPoint*, FillPoint);
typedef FillPoint*(__thiscall* RelativePoint)(Object*, FillPoint*, FillPoint,
                                              Object*);
typedef void(__thiscall* ReadLock)(void*, Object*, int, int, int);
typedef void(__thiscall* Unlock)(void*);
typedef int(__thiscall* Transparent)(Object*, int);
typedef uint64_t(__thiscall* Color64)(Object*);
typedef DWORD(__thiscall* Color32)(Object*);
typedef BYTE(__thiscall* Coverage)(Object*);
typedef DWORD(__cdecl* NarrowColor)(uint64_t);
typedef BOOL(__cdecl* LightColor)(Object*, FillPoint*, uint64_t*);
typedef void(__thiscall* Companion)(void*, Object*, Object*);
typedef void(__thiscall* Settle)(Object*, Object*, void*, int, int);

enum {
  BucketTable = 0x5df34c,
  BucketDown = 0x146150,
  BaseDown = 0x131710,
  BaseMove = 0x1317a0,
  BaseUp = 0x131270
};

static Object* current_layer(Object* document) {
  return FN(Getter, 0x212af0)(document + 0x230);
}
static Object* current_plane(Object* layer) {
  return layer ? FN(Getter, 0x229cb0)(layer + 0x9c) : NULL;
}

static BOOL inside(Object* bitmap, double x, double y) {
  return bitmap && x >= 0 && y >= 0 && x < FIELD(int, bitmap, 0xc) &&
         y < FIELD(int, bitmap, 0x10);
}

// Same affine transforms and truncation as CBucketTool::down. viewport is
// also the input used by Stylos when taking the fill colour from a light cel.
static FillPoint locate(const Packet* p, FillPoint* viewport) {
  FillPoint client, owner, plane;
  FN(Normalize, 0x131370)(stroke.tool, stroke.view, p, &client);
  FN(ViewPoint, 0x54a10)(stroke.view, viewport, client);
  FN(RelativePoint, 0x56980)(stroke.view, &owner, *viewport, stroke.layer);
  FN(RelativePoint, 0x20d840)(stroke.layer, &plane, owner, stroke.plane);
  return plane;
}

static BOOL is_line(Object* bitmap, double x, double y, BOOL white_key) {
  if (!inside(bitmap, x, y))
    return FALSE;
  DWORD lock[6];
  IMPORT(ReadLock, 0x5cf88c)(lock, bitmap, (int)x, (int)y, 0);
  BOOL ink = !METHOD(Transparent, bitmap, 0x90)(bitmap, white_key);
  IMPORT(Unlock, 0x5cf880)(lock);
  return ink;
}

static uint64_t fill_color(Object* options, FillPoint viewport) {
  uint64_t color;
  if (FIELD(int, options, 0x5c) &&
      FN(LightColor, 0x170cb0)(stroke.view, &viewport, &color))
    return color;
  return FIELD(uint64_t, PTR(PTR(image, 0x7095c8), 0x74), 0);
}

typedef struct {
  BOOL blank, same;
} SeedColor;

static SeedColor sample_color(Object* bitmap, POINT seed, uint64_t color) {
  int depth = FIELD(int, bitmap, 0x14);
  int mode = FIELD(int, stroke.plane, 0x94);
  DWORD lock[6];
  IMPORT(ReadLock, 0x5cf88c)(lock, bitmap, seed.x, seed.y, 0);
  BOOL blank = METHOD(Transparent, bitmap, 0x90)(bitmap, mode == 5);
  BOOL same;
  if (depth == 1 || depth == 8) {
    BYTE current = METHOD(Coverage, bitmap, depth == 1 ? 0x40 : 0x50)(bitmap);
    DWORD rgb = IMPORT(NarrowColor, 0x5d0114)(color);
    BYTE target = depth == 8 ? 255 - (BYTE)rgb
                             : *PTR(image, (rgb >> 24) ? 0x5cf8b0 : 0x5cf8b4);
    same = current == target;
    blank = current == 0;
  } else if (mode == 4) {
    typedef int(__cdecl * Luminance)(const uint64_t*);
    unsigned alpha = FN(Luminance, 0x26290)(&color);
    if (depth == 32)
      same = (METHOD(Color32, bitmap, 0x68)(bitmap) >> 24) == alpha / 257;
    else
      same = (METHOD(Color64, bitmap, 0x9c)(bitmap) >> 48) == alpha;
  } else if (depth == 32) {
    same = METHOD(Color32, bitmap, 0x68)(bitmap) ==
           IMPORT(NarrowColor, 0x5d0114)(color);
  } else {
    same = METHOD(Color64, bitmap, 0x9c)(bitmap) == color;
  }
  IMPORT(Unlock, 0x5cf880)(lock);
  SeedColor result = {.blank = blank, .same = same};
  return result;
}

// These are the two solver calls inside CBucketTool's down handler. For a
// clear stroke use its connected solver with an exact seed match, including
// when the fill preset normally paints disconnected areas of the same colour.
// Only the worker's arguments change. The palette and saved preset stay live.
typedef BOOL(__thiscall* Connected)(Object*, Object*, const uint64_t*, POINT,
                                    int, int, int, int, int, const void*,
                                    const void*, Object*, Object*, RECT*);
typedef BOOL(__thiscall* Separated)(Object*, Object*, const uint64_t*, POINT,
                                    int, Object*, RECT*);

static BOOL clearing_plane(Object* plane) {
  return GetCurrentThreadId() == ui_thread && stroke.capturing &&
         stroke.clearing && stroke.plane == plane;
}

static BOOL __thiscall connected(Object* worker, Object* plane,
                                 const uint64_t* color, POINT seed, int gap,
                                 int margin, int stop_leak, int include,
                                 int whole, const void* enabled,
                                 const void* keys, Object* selection,
                                 Object* light, RECT* dirty) {
  uint64_t transparent;
  if (clearing_plane(plane)) {
    // Coverage planes store luminance. 8-bit planes store inverse red.
    transparent =
        FIELD(int, plane, 0x94) == 4 && FIELD(int, PTR(plane, 0xa0), 0x14) >= 32
            ? 0
            : UINT64_C(0x0000ffffffffffff);
    color = &transparent;
    margin = 0;
    include = 0;
  }
  return FN(Connected, 0x1ea380)(worker, plane, color, seed, gap, margin,
                                 stop_leak, include, whole, enabled, keys,
                                 selection, light, dirty);
}

static BOOL __thiscall separated(Object* worker, Object* plane,
                                 const uint64_t* color, POINT seed, int margin,
                                 Object* selection, RECT* dirty) {
  if (clearing_plane(plane))
    return connected(worker, plane, color, seed, 0, 0, 0, 0, 0, NULL, NULL,
                     selection, NULL, dirty);
  return FN(Separated, 0x1ea640)(worker, plane, color, seed, margin, selection,
                                 dirty);
}

// The raster writer backs up just its dirty rectangle before writing. Keep
// those native records in the same compound action Stylos uses for layer
// edits. The history manager owns the group as soon as it is published.
typedef void(__thiscall* Append)(Object*, Object*);
static Object* latest_undo(Object* history) {
  int cursor = FIELD(int, history, 0x28);
  return cursor > 0 && cursor == FIELD(int, history, 0x24)
             ? FIELD(Object**, history, 0xc)[cursor - 1]
             : NULL;
}
static void __thiscall record_undo(Object* history, Object* item) {
  Append publish = FN(Append, 0x4f410);
  if (GetCurrentThreadId() != ui_thread || !stroke.view || !stroke.capturing ||
      history != stroke.history || FIELD(int, history, 0x2c) <= 0 ||
      FIELD(int, item, 0x24) != 1 ||
      FIELD(Object**, item, 0xc)[0] != stroke.plane) {
    publish(history, item);
    return;
  }
  if (!stroke.undo_group || latest_undo(history) != stroke.undo_group) {
    typedef Object*(__cdecl * Allocate)(size_t);
    Object* group = FN(Allocate, 0x35ab0a)(0x28);
    if (!group) {
      publish(history, item);
      return;
    }
    FN(Getter, 0x4f1b0)(group);
    publish(history, group);
    if (latest_undo(history) != group) {
      publish(history, item);
      return;
    }
    stroke.undo_group = group;
  }
  FN(Append, 0x4f220)(stroke.undo_group, item);
}

typedef struct {
  Packet from, to;
  Object *bitmap, *line, *options, *light_table;
  RECT viewport;
  BOOL on_press;
} Segment;

// 0x1e7a60 prepares this reference lazily, even on the first press. Resolve
// the same cache before deciding whether that first seed is on a light line.
static Object* light_lines(Object* options, BOOL prepare) {
  typedef int(__thiscall * Query)(Object*);
  typedef int(__thiscall * Pixels)(Object*, double);
  typedef void(__thiscall * Prepare)(Object*, int, int, Object*);
  Object* table = PTR(stroke.view, 0x4b4);
  if (!FIELD(int, options, 0x58) || FIELD(int, options, 0x64) ||
      FIELD(int, stroke.plane, 0x94) == 4 || !table ||
      !FN(Query, 0x200840)(table))
    return NULL;
  if (prepare) {
    Object* doc = METHOD(Getter, stroke.layer, 0x48)(stroke.layer);
    Object* view_list = PTR(doc, 0x64);
    if (view_list && PTR(view_list, 0) &&
        !FN(Query, 0x59440)(PTR(view_list, 0))) {
      double dpi = FIELD(double, doc, 0x88);
      Pixels pixels = IMPORT(Pixels, 0x5cf630);
      int w = pixels(doc + 0x90, dpi), h = pixels(doc + 0xa8, dpi);
      FN(Prepare, 0x200f80)(table, w, h, doc);
    }
  }
  return table;
}

static void visit(void* context, double t) {
  Segment* s = context;
  Packet p = s->to;
  if (t != 1) {
    p.screen.x = s->from.screen.x + t * (p.screen.x - s->from.screen.x);
    p.screen.y = s->from.screen.y + t * (p.screen.y - s->from.screen.y);
  }
  FillPoint viewport, position = locate(&p, &viewport);
  if (!inside(s->bitmap, position.x, position.y) || viewport.x < 0 ||
      viewport.y < 0 || viewport.x >= s->viewport.right - s->viewport.left ||
      viewport.y >= s->viewport.bottom - s->viewport.top)
    return;
  POINT seed = {(int)position.x, (int)position.y};
  if (stroke.sampled && seed.x == stroke.last.x && seed.y == stroke.last.y)
    return;
  stroke.sampled = TRUE;
  stroke.last = seed;
  BOOL white_key = FIELD(int, stroke.plane, 0x94) == 5;
  if (is_line(s->line, seed.x, seed.y, white_key))
    return;
  if (s->light_table &&
      is_line(PTR(s->light_table, 0xa8),
              (double)seed.x + FIELD(int, stroke.layer, 0x58),
              (double)seed.y + FIELD(int, stroke.layer, 0x5c), TRUE))
    return;
  uint64_t color =
      stroke.clearing ? stroke.clear_color : fill_color(s->options, viewport);
  SeedColor sample = sample_color(s->bitmap, seed, color);
  if (s->on_press && sample.same && !sample.blank) {
    stroke.clearing = TRUE;
    stroke.clear_color = color;
  }
  if (stroke.clearing) {
    if (sample.blank || !sample.same)
      return;
  } else if (sample.same || (!sample.blank && !overwrite)) {
    return;
  }
  // This call owns selection clipping, gap closing, include-colour rules,
  // reference planes, undo and invalidation, just like an ordinary click.
  stroke.capturing = TRUE;
  FN(Down, BucketDown)(stroke.tool, stroke.view, &p, stroke.flags);
  stroke.capturing = FALSE;
}

static void traverse(const Packet* packet, BOOL on_press) {
  Object* settings = PTR(stroke.tool, 0xc);
  Segment s = {.from = stroke.previous,
               .on_press = on_press,
               .to = *packet,
               .bitmap = PTR(stroke.plane, 0xa0),
               .options = settings + 0x18 + 0x68 * FIELD(int, settings, 0x80)};
  // The raster worker resolves the first visible matching companion for this
  // exact owner/plane pair. Its helper only writes the pointer at offset 0x10.
  Object* sources[5] = {0};
  FN(Companion, 0x1ed760)(sources, stroke.layer, stroke.plane);
  DWORD family = FIELD(DWORD, stroke.plane, 0x24);
  s.line =
      (family == 0x11410001 || family == 0x11110002) ? s.bitmap : sources[4];
  s.light_table = light_lines(s.options, !stroke.sampled);
  typedef RECT*(__thiscall * Bounds)(Object*, RECT*, int, int);
  METHOD(Bounds, stroke.view, 0x8c)(stroke.view, &s.viewport, 0, 0);
  FillPoint viewport;
  FillPoint a = locate(&s.from, &viewport);
  FillPoint b = locate(packet, &viewport);
  stroke.previous = *packet;
  visit_segment(a, b, FIELD(int, s.bitmap, 0xc), FIELD(int, s.bitmap, 0x10),
                visit, &s);
}

static void __thiscall begin(Object* tool, Object* view, const Packet* packet,
                             DWORD flags) {
  stroke = (Stroke){0};
  if (FIELD(int, tool, 0x48) != 2) {
    FN(Down, BucketDown)(tool, view, packet, flags);
    return;
  }
  Object* doc = PTR(view, 0xac);
  // The native down handler settles floating selection edits before resolving
  // its target. Resolve after that operation, even if the first seed is
  // skipped.
  FN(Settle, 0x40770)(doc, view, NULL, 0, 0);
  Object* layer = current_layer(doc);
  Object* plane = current_plane(layer);
  Object* bitmap =
      plane && (FIELD(DWORD, plane, 0x24) >> 28) == 1 ? PTR(plane, 0xa0) : NULL;
  int depth = bitmap ? FIELD(int, bitmap, 0x14) : 0;
  if (depth != 1 && depth != 8 && depth != 32 && depth != 64) {
    FN(Down, BucketDown)(tool, view, packet, flags);
    return;
  }
  stroke = (Stroke){.tool = tool,
                    .view = view,
                    .document = doc,
                    .layer = layer,
                    .plane = plane,
                    .previous = *packet,
                    .flags = flags,
                    .history = PTR(doc, 0x2a4)};
  traverse(packet, TRUE);
  if (!FIELD(int, tool, 0x50))
    FN(Down, BaseDown)(tool, view, packet, flags);
}

static void continue_stroke(Object* tool, Object* view, const Packet* packet) {
  if (stroke.view == view && stroke.tool == tool &&
      (packet->screen.x != stroke.previous.screen.x ||
       packet->screen.y != stroke.previous.screen.y)) {
    if (FIELD(int, tool, 0x48) == 2 && FIELD(int, tool, 0x50) &&
        PTR(view, 0xac) == stroke.document &&
        current_layer(stroke.document) == stroke.layer &&
        current_plane(stroke.layer) == stroke.plane &&
        FN(Eligible, 0x145f80)(tool, view))
      traverse(packet, FALSE);
    else
      stroke.view = NULL;
  }
}

static void __thiscall bucket_move(Object* tool, Object* view,
                                   const Packet* packet) {
  continue_stroke(tool, view, packet);
  FN(Motion, BaseMove)(tool, view, packet);
}
static void __thiscall end(Object* tool, Object* view, const Packet* packet) {
  continue_stroke(tool, view, packet);
  stroke = (Stroke){0};
  FN(Motion, BaseUp)(tool, view, packet);
}

static INT_PTR CALLBACK page_proc(HWND page, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg != WM_INITDIALOG)
    return FALSE;
  CheckDlgButton(page, OverwriteColors,
                 overwrite ? BST_CHECKED : BST_UNCHECKED);
  return TRUE;
}

static HWND WINAPI create_page(HWND parent, RECT area) {
  HWND page = CreateDialogParamW(module, MAKEINTRESOURCEW(SlideFillPage),
                                 parent, page_proc, 0);
  if (page)
    SetWindowPos(page, NULL, area.left, area.top, area.right - area.left,
                 area.bottom - area.top, SWP_NOACTIVATE | SWP_NOZORDER);
  return page;
}
static void WINAPI accept_page(HWND page) {
  DWORD value = IsDlgButtonChecked(page, OverwriteColors) == BST_CHECKED;
  if ((BOOL)value == overwrite)
    return;
  if (RegSetKeyValueW(HKEY_CURRENT_USER, settings_key, L"OverwriteColors",
                      REG_DWORD, &value, sizeof value) == ERROR_SUCCESS)
    overwrite = value;
  else
    MessageBoxW(page, L"无法保存覆盖其他颜色设置。", L"划动填充",
                MB_ICONWARNING);
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || host->abi != RETAS_PLUGIN_ABI || !plugin ||
      plugin->size < sizeof(*plugin))
    return FALSE;
  image = (Object*)GetModuleHandleW(NULL);
  ui_thread = GetCurrentThreadId();
  Object** slots = (Object**)(image + BucketTable + 0x1c);
  struct {
    DWORD site, target;
    uintptr_t replacement;
    DWORD protection;
  } calls[] = {{0x1464d5, 0x1ea380, (uintptr_t)connected, 0},
               {0x146400, 0x1ea640, (uintptr_t)separated, 0},
               {0x2b4aea, 0x4f410, (uintptr_t)record_undo, 0}};
  if (slots[0] != image + BucketDown || slots[1] != image + BaseMove ||
      slots[2] != image + BaseUp)
    return FALSE;
  for (unsigned i = 0; i < ARRAYSIZE(calls); ++i) {
    Object* site = image + calls[i].site;
    if (*site != 0xe8 ||
        site + 5 + FIELD(int32_t, site, 1) != image + calls[i].target)
      return FALSE;
  }
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)RetasPluginInit, &module))
    return FALSE;
  DWORD value = 0, size = sizeof value, old;
  RegGetValueW(HKEY_CURRENT_USER, settings_key, L"OverwriteColors",
               RRF_RT_REG_DWORD, NULL, &value, &size);
  overwrite = value != 0;
  if (!VirtualProtect(slots, 3 * sizeof(*slots), PAGE_READWRITE, &old))
    return FALSE;
  unsigned count = 0;
  for (; count < ARRAYSIZE(calls); ++count) {
    if (!VirtualProtect(image + calls[count].site, 5, PAGE_EXECUTE_READWRITE,
                        &calls[count].protection))
      break;
  }
  BOOL ready = count == ARRAYSIZE(calls);
  if (ready) {
    for (unsigned i = 0; i < count; ++i) {
      Object* site = image + calls[i].site;
      FIELD(DWORD, site, 1) = calls[i].replacement - (uintptr_t)(site + 5);
      FlushInstructionCache(GetCurrentProcess(), site, 5);
    }
    slots[0] = (Object*)begin;
    slots[1] = (Object*)bucket_move;
    slots[2] = (Object*)end;
  }
  // The two solver instructions share a page. Unwind protections in reverse.
  while (count) {
    --count;
    DWORD ignored;
    VirtualProtect(image + calls[count].site, 5, calls[count].protection,
                   &ignored);
  }
  VirtualProtect(slots, 3 * sizeof(*slots), old, &old);
  if (!ready)
    return FALSE;
  plugin->create_page = create_page;
  plugin->accept_page = accept_page;
  return TRUE;
}
