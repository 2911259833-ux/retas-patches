#pragma once
#include <commdlg.h>
#include <windowsx.h>

#include "browser.h"
#include "display.h"

enum {
  OpenImages = 109,
  CloseSelected = 110,
  CloseOthers = 111,
  RegisterSelected = 113,
  PrevCel = 115,
  NextCel = 116,
  DisplayMenu = 107,
  GroupList = 100,
  FlipHorizontal = 123,
  FlipVertical = 124,
  ColorMode = 128,
  ShowAll = 0x74a0,
  HideOthers,
  RemoveLight,
  ClearLight,
  AddImages,
  AddReferences,
  RemoveNormal,
  RemoveOtherNormal,
  DragTimer = 22
};
static DWORD shown, painted_revision;
static BYTE *film, *film_group, *stock_collection;
static BYTE* collection;
static void* film_methods[43];
static DWORD model_owner, group_signature;
// The native palette scrolls one group. Its display rows contain the two
// sections in order, with cookie zero reserved for the light-table heading.
typedef struct {
  DWORD cookie;
  int reference_index;
} FilmItem;
static FilmItem* film_items;
static unsigned film_capacity;
static int divider;
static const RetasHost* panel_host;

static int cookie_index(DWORD cookie) {
  for (int i = 0; film_items && i < *(int*)(film_group + 0x34); ++i) {
    if (film_items[i].cookie == cookie) {
      return i;
    }
  }
  return -1;
}
// A private palette row only provides display metadata. The canvas already
// owns the editable document and its thumbnail.
static int CELCALL load_palette_reference(BYTE* row) {
  BYTE* parent = *(BYTE**)(row + 8);
  if (parent && parent == film_group) {
    return FALSE;
  }
  // Pending drops are populated at idle. A palette repaint can otherwise
  // synchronously reopen the same file from inside the input event.
  for (Canvas* c = canvases; c; c = c->next) {
    for (CelRow* r = c->rows; r; r = r->next) {
      if (r->pending_reference == row && r->pending_set == parent) {
        return FALSE;
      }
    }
  }
  return ((int(CELCALL*)(void*))(image + 0x1fece0))(row);
}
// The file previewer and the stock palette share this registration loop.
static int CELCALL prepare_registered_row(BYTE* row) {
  Canvas* c = find_canvas(active_info(NULL));
  BYTE* set = *(BYTE**)(row + 8);
  WCHAR path[MAX_PATH];
  if (c && !c->switching && !c->info.inspecting &&
      set == current_set(c->info.window) && !*(BYTE**)(row + 0xc) &&
      light_path(row, path)) {
    DWORD cookie = add_row(c->info.id, path, CelLightTable);
    CelRow* r = by_cookie(c->info.id, cookie);
    if (r && !r->pending_reference) {
      r->pending_reference = row;
      r->pending_set = set;
      c->light_refresh = TRUE;
      changed(c);
      return TRUE;
    }
  }
  return ((int(CELCALL*)(void*))(image + 0x1fece0))(row);
}
static int scope, pressed_action;
static struct {
  DWORD canvas, cookie;
  POINT down, point;
  int slot;
  BOOL moving;
} drag;
static Canvas* displayed(void) {
  return find_canvas(shown);
}
typedef void(CELCALL* PaletteEvent)(BYTE*, BYTE*, int, void*);
static BYTE* control(BYTE* pal, int id) {
  return pal ? ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(pal, id)
             : NULL;
}
static void notify_control(BYTE* p, int id, int event, void* arg) {
  BYTE* ctrl = control(p, id);
  if (ctrl) {
    ((PaletteEvent)(image + 0xce50))(p, ctrl, event, arg);
  }
}
static void update_light(BYTE* p) {
  if (p) {
    ((void(CELCALL*)(void*, int))(image + 0xd91a0))(p, 0);
  }
}
static int group_size(BYTE* group) {
  return group ? *(int*)(group + 0x34) : 0;
}
static BYTE* group_item(BYTE* group, int i) {
  return (*(BYTE***)(group + 0x1c))[i];
}
static void cancel_drag(HWND w) {
  if (!drag.canvas) {
    return;
  }
  drag.canvas = 0;
  drag.moving = FALSE;
  KillTimer(w, DragTimer);
  if (GetCapture() == w) {
    ReleaseCapture();
  }
  InvalidateRect(w, NULL, FALSE);
}
static void single_selection(Canvas* c, CelRow* selected) {
  for (CelRow* r = c->rows; r; r = r->next) {
    r->selected = r == selected;
  }
  c->anchor = selected;
  changed(c);
}
static void reveal_primary(Canvas* c);
static void refresh_panel(void);
typedef struct {
  BYTE* collection;
  int offset, index;
} Projection;
static Projection show_model(void) {
  BYTE* cb = control(film, GroupList);
  Projection old = {*(BYTE**)(film + 0x260), *(int*)(film + 0x28c),
                    *(int*)(cb + 0x58)};
  *(BYTE**)(film + 0x260) = collection;
  *(int*)(film + 0x28c) = 0;
  *(int*)(cb + 0x58) = 0;
  return old;
}
static void leave_model(Projection old) {
  *(BYTE**)(film + 0x260) = old.collection;
  *(int*)(film + 0x28c) = old.offset;
  *(int*)(control(film, GroupList) + 0x58) = old.index;
}
static BOOL toolbar_cursor(POINT pt) {
  const int widgets[] = {GroupList,
                         102,
                         103,
                         105,
                         DisplayMenu,
                         OpenImages,
                         CloseSelected,
                         CloseOthers,
                         112,
                         RegisterSelected,
                         PrevCel,
                         NextCel,
                         117,
                         119,
                         121,
                         122,
                         FlipHorizontal,
                         FlipVertical,
                         ColorMode};
  for (unsigned i = 0; i < ARRAYSIZE(widgets); ++i) {
    BYTE* ctrl = control(film, widgets[i]);
    if (ctrl && PtInRect((RECT*)(ctrl + 0x10), pt)) {
      SetCursor(
          LoadCursorW(NULL, (*(DWORD*)(ctrl + 8) & 2) ? IDC_ARROW : IDC_NO));
      return TRUE;
    }
  }
  return FALSE;
}
static void sync_controls(void) {
  BYTE* orig = light_palette();
  Canvas* canvas = displayed();
  BYTE* set = canvas ? current_set(canvas->info.window) : NULL;
  int count = group_size(set);
  BOOL has_selection = FALSE;
  for (int i = 0; i < count && !has_selection; ++i)
    has_selection = *(int*)(group_item(set, i) + 0x54) != 0;
  for (int id = 100; id <= 128; ++id) {
    BYTE* to = control(film, id);
    BYTE* from = control(orig, id);
    if (!to || !from) {
      continue;
    }
    DWORD flags = *(DWORD*)(to + 8);
    BOOL canvas_action = id == 100 || id == 107 ||
                         (!scope && (id == 109 || id == 110 || id == 111 ||
                                     id == 113 || id == 115 || id == 116));
    // Native command update (d8af0) sets bit 1 on an enabled control.
    // The icon renderer and the hover hit test both consume this same bit.
    BOOL enabled = canvas_action || (*(DWORD*)(from + 8) & 2u);
    if (scope && set && !canvas->info.inspecting) {
      if (id == OpenImages || id == RegisterSelected)
        enabled = TRUE;
      if (id == CloseSelected)
        enabled = has_selection;
      if (id == CloseOthers)
        enabled = count != 0;
    }
    DWORD next = (flags & ~2u) | (enabled ? 2u : 0);
    if (flags != next) {
      *(DWORD*)(to + 8) = next;
      ((void(CELCALL*)(void*))(*(void***)to)[0x4c / 4])(to);
    }
  }
}
static void redraw_film(BOOL controls) {
  Projection saved = show_model();
  ((void(CELCALL*)(void*))(image + 0xddec0))(film);
  ((void(CELCALL*)(void*))(image + 0xe0e90))(film);
  leave_model(saved);
  if (controls)
    sync_controls();
  InvalidateRect(panel, NULL, FALSE);
}
static BOOL native_list_rect(RECT* out) {
  if (!film) {
    return FALSE;
  }
  ((void(CELCALL*)(void*, RECT*))(image + 0xd6170))(film, out);
  return TRUE;
}
static BOOL part_rect(int section, int index, int part, RECT* out) {
  RECT list, groups_rect[4], parts[5];
  if (index < 0 || !native_list_rect(&list)) {
    return FALSE;
  }
  Projection saved = show_model();
  ((void(CELCALL*)(void*, RECT*, int))(image + 0xdaa70))(film, groups_rect,
                                                         section);
  ((void(CELCALL*)(void*, RECT*, RECT*, int, int))(image + 0xd6d70))(
      film, parts, groups_rect, section, index);
  leave_model(saved);
  *out = parts[part];
  OffsetRect(out, list.left, list.top);
  return TRUE;
}
static BOOL item_rect(int index, RECT* out) {
  return part_rect(1, index, 0, out);
}
static int palette_hit(POINT pt, int hit[8]) {
  RECT list, row;
  if (!native_list_rect(&list) || !PtInRect(&list, pt) || !item_rect(0, &row)) {
    return FALSE;
  }
  int height = row.bottom - row.top;
  if (height <= 0 || pt.y < row.top) {
    return FALSE;
  }
  int index = (pt.y - row.top) / height;
  if (index >= group_size(film_group)) {
    return FALSE;
  }
  hit[0] = index != divider;
  hit[1] = index;
  return TRUE;
}
static CelRow* visible_row(Canvas* c, int index) {
  if (index < 0 || index >= group_size(film_group)) {
    return NULL;
  }
  return index != divider && film_items ? by_cookie(c->info.id, film_items[index].cookie) : NULL;
}
static int reference_index(BYTE* set, const WCHAR* file) {
  WCHAR path[MAX_PATH];
  for (int i = 0; i < group_size(set); ++i) {
    if (light_path(group_item(set, i), path) && !_wcsicmp(path, file)) {
      return i;
    }
  }
  return -1;
}
static BYTE* append_native(BYTE* set, const WCHAR* path) {
  NativePath file;
  if (!set || !make_path(path, &file)) {
    return NULL;
  }
  BYTE* row = ((BYTE * (CELCALL*)(void*, NativePath*, int))(image + 0x202210))(
      set, &file, -1);
  path_destroy(&file);
  return row;
}
static void erase_native(BYTE* set, int i) {
  ((void(CELCALL*)(void*, int))(image + 0x200950))(set, i);
}
static void retire_reference(Canvas* c, BYTE* row) {
  if (!row) {
    return;
  }
  RetiredReference* item = malloc(sizeof(*item));
  if (!item) {
    dispose(row);
    return;
  }
  item->row = row;
  item->next = c->retired;
  c->retired = item;
}
static void release_retired(Canvas* c) {
  RetiredReference* item = c->retired;
  c->retired = item->next;
  dispose(item->row);
  free(item);
}
static BOOL reference_stamp(CelRow* r, FILETIME* stamp) {
  WIN32_FILE_ATTRIBUTE_DATA info;
  if (!GetFileAttributesExW(r->path, GetFileExInfoStandard, &info)) {
    return FALSE;
  }
  *stamp = info.ftLastWriteTime;
  return TRUE;
}
static RetasReferenceState WINAPI reference_state(DWORD id, const WCHAR* path,
                                                  BYTE* row,
                                                  const FILETIME* stamp) {
  Canvas* c = find_canvas(id);
  CelRow* r = c ? find_row(c, path) : NULL;
  if (!r || r->removed) {
    return ReferenceUnknown;
  }
  if (r->pending_reference == row && r->pending_set == *(BYTE**)(row + 8)) {
    return ReferencePending;
  }
  if (row != r->fresh_reference || r->reference_revision != r->paint_revision ||
      !stamp || CompareFileTime(stamp, &r->reference_stamp)) {
    return ReferenceUnknown;
  }
  BYTE* doc = live_doc(path);
  return doc && ((int(CELCALL*)(void*))(*(void***)doc)[14])(doc)
             ? ReferenceUnknown
             : ReferenceCurrent;
}
static void append_existing_reference(BYTE* set, BYTE* row) {
  int n = group_size(set);
  ((void(CELCALL*)(void*, int))(image + 0x25450))(set + 0x14, n + 1);
  (*(BYTE***)(set + 0x1c))[n] = row;
  *(BYTE**)(row + 8) = set;
}
static BYTE* take_film_metadata(Canvas* c, CelRow* r, BYTE* set) {
  if (!film || model_owner != c->info.id) {
    return NULL;
  }
  int index = cookie_index(r->cookie);
  if (index < 0) {
    return NULL;
  }
  BYTE** rows = *(BYTE***)(film_group + 0x1c);
  BYTE* row = rows[index];
  if (!*(void**)(row + 0x1c) || *(void**)(row + 0xc)) {
    return NULL;
  }
  // The film row already owns Stylos's native file sequence and geometry.
  // Transfer that ownership instead of asking Stylos to rediscover the track
  // in the pointer-up handler. The mirror only needs a frame, eye and label.
  // Ask the running host to allocate the empty slot. Its row constructor
  // and allocator must agree even when inbetween extends the native layout.
  NativePath empty;
  path_init(&empty);
  int slot = group_size(set);
  BYTE* mirror =
      ((BYTE * (CELCALL*)(void*, NativePath*, int))(image + 0x202210))(
          set, &empty, -1);
  path_destroy(&empty);
  if (!mirror) {
    return NULL;
  }
  int eye = *(int*)(row + 0x50);
  *(int*)(row + 0x50) = *(int*)(mirror + 0x50);
  *(int*)(mirror + 0x50) = eye;
  *(int*)(mirror + 0x54) = r == c->primary;
  *(BYTE**)(mirror + 8) = film_group;
  *(BYTE**)(row + 8) = set;
  rows[index] = mirror;
  (*(BYTE***)(set + 0x1c))[slot] = row;
  return row;
}
static BOOL register_row(Canvas* c, BYTE* set, CelRow* r) {
  if (!ordinary(r) || !set || reference_index(set, r->path) >= 0) {
    return FALSE;
  }
  BYTE* row;
  FILETIME stamp;
  if (c->last_reference && c->last_set == set && c->last_cookie == r->cookie &&
      c->last_revision == r->paint_revision && reference_stamp(r, &stamp) &&
      !CompareFileTime(&stamp, &c->last_stamp)) {
    row = c->last_reference;
    append_existing_reference(set, row);
    c->last_reference = NULL;
    r->fresh_reference = c->last_clean ? row : NULL;
    r->reference_revision = r->paint_revision;
    r->reference_stamp = stamp;
  } else {
    row = take_film_metadata(c, r, set);
    if (!row) {
      row = append_native(set, r->path);
    }
    if (!row) {
      return FALSE;
    }
    r->pending_set = set;
    r->pending_reference = row;
  }
  *(int*)(row + 0x54) = r->selected;
  r->source |= CelLightTable;
  RetasTrackLightRow track = panel_host->service(RETAS_TRACK_LIGHT_ROW);
  if (track) {
    track(c->info.id, row, r->path);
  }
  return TRUE;
}
static DWORD WINAPI preload_reference(DWORD id, const WCHAR* path) {
  Canvas* c = find_canvas(id);
  if (!c || c->switching || c->info.inspecting)
    return 0;
  BYTE* set = current_set(c->info.window);
  if (!set)
    return 0;
  if (reference_index(set, path) >= 0)
    return add_row(id, path, CelLightTable);
  CelRow* prior = find_row(c, path);
  DWORD cookie = add_row(id, path, prior ? prior->source : CelPreload);
  CelRow* r = by_cookie(id, cookie);
  if (!r || !register_row(c, set, r)) {
    if (!prior && r)
      unlink_source(id, path, CelPreload);
    return 0;
  }
  if (!prior)
    r->source &= ~CelPreload;
  c->light_refresh = TRUE;
  changed(c);
  return cookie;
}
static void register_rows(Canvas* c, CelRow* origin) {
  if (!c || c->info.inspecting) {
    return;
  }
  BYTE* set = current_set(c->info.window);
  BOOL added = FALSE;
  for (CelRow* r = c->rows; r; r = r->next) {
    if (origin && !origin->selected ? r == origin : r->selected) {
      added |= register_row(c, set, r);
    }
  }
  if (added) {
    c->light_refresh = TRUE;
    changed(c);
  }
}
// Native document creation and display changes belong on the owning thread.
// Give queued input priority and materialize at most one new row per tick.
static void cache_reference_thumbnail(CelRow* r, BYTE* row) {
  if (r->pixels || r->thumbnail || !*(void**)(row + 0x10))
    return;
  PaintJob job = {.small = TRUE, .surface = *(void**)(row + 0x10)};
  if (try_native(render_pixels, &job) && job.ok) {
    r->thumbnail = job.pixels;
    r->thumb_w = job.w;
    r->thumb_h = job.h;
  } else {
    free(job.pixels);
  }
}
// The native initializer still owns the document, layer visibility and
// transforms. Substitute only the finished image for this particular row.
static BYTE* initializing_row;
static CelRow* prepared_source;
static DWORD palette_thread;
typedef int(CELCALL* OpenCel)(BYTE*, NativePath*);
static OpenCel native_open;
static int CELCALL open_reference_document(BYTE* blank, NativePath* path) {
  if (GetCurrentThreadId() == palette_thread && prepared_source &&
      initializing_row && *(BYTE**)(initializing_row + 0xc) == blank) {
    BYTE* prepared = prepared_source->prepared;
    *(BYTE**)(initializing_row + 0xc) = prepared;
    prepared_source->prepared = NULL;
    prepared_source->painted_doc = NULL;
    prepared_source = NULL;
    dispose(blank);
    return TRUE;
  }
  return native_open(blank, path);
}
static BOOL can_transfer_document(CelRow* r) {
  BYTE* doc = r->prepared;
  if (!doc || live_doc(r->path) == doc ||
      *(BYTE***)doc != (BYTE**)(image + 0x5d85f4) ||
      ((QueryObject)(*(void***)doc)[14])(doc))
    return FALSE;
  BYTE* undo = *(BYTE**)(doc + 0x2a4);
  FILETIME stamp;
  return (!undo || !*(int*)(undo + 0x24)) && reference_stamp(r, &stamp) &&
         !CompareFileTime(&stamp, &r->stamp);
}
static void* rendered_surface;
static void* CELCALL render_native_row(BYTE* doc, PreviewRequest* request) {
  if (initializing_row && *(BYTE**)(initializing_row + 0xc) == doc &&
      rendered_surface) {
    void* surface = rendered_surface;
    rendered_surface = NULL;
    return surface;
  }
  return ((void*(CELCALL*)(void*, PreviewRequest*))(image + 0x40a10))(doc,
                                                                      request);
}
static void finish_reference_drop(Canvas* c) {
  if (!c || c->switching || c->info.inspecting || GetCapture() ||
      GetTickCount() - c->last_input < 100 ||
      HIWORD(GetQueueStatus(QS_INPUT))) {
    return;
  }
  BYTE* set = current_set(c->info.window);
  for (CelRow* r = c->rows; r; r = r->next) {
    BYTE* row = r->pending_reference;
    if (!row) {
      continue;
    }
    int index = r->pending_set == set ? reference_index(set, r->path) : -1;
    if (index < 0 || group_item(set, index) != row) {
      r->pending_reference = r->pending_set = NULL;
      release_render(r);
      continue;
    }
    BOOL ready = *(BYTE**)(row + 0xc) != NULL;
    void* surface = NULL;
    if (!ready && renderer && cel_file(r->path)) {
      BYTE* doc = live_doc(r->path);
      BOOL clean = !doc || !((QueryObject)(*(void***)doc)[14])(doc);
      DWORD mask = *(DWORD*)(row + 0xa8);
      if (r->reference_job && (!clean || mask != r->render_layer_mask))
        release_render(r);
      if (clean && !r->reference_job) {
        r->render_layer_mask = mask;
        r->reference_job = renderer->begin(r->path, mask);
      }
      if (r->reference_job && !renderer->poll(r->reference_job, &surface))
        return;
    }
    release_render(r);
    r->pending_reference = r->pending_set = NULL;
    if (!ready) {
      // Older light-table extensions may already have supplied a surface.
      // The native initializer overwrites that slot with its own rendering.
      void* prior_surface = *(void**)(row + 0x10);
      *(void**)(row + 0x10) = NULL;
      initializing_row = row;
      prepared_source = native_open && can_transfer_document(r) ? r : NULL;
      rendered_surface = surface;
      ready = ((int(CELCALL*)(void*))(image + 0x1fece0))(row);
      prepared_source = NULL;
      initializing_row = NULL;
      dispose(rendered_surface);
      rendered_surface = NULL;
      dispose(prior_surface);
    }
    if (!ready) {
      erase_native(set, index);
      // A failed file open must keep the original canvas row alive.
      changed(c);
    } else if (reference_stamp(r, &r->reference_stamp)) {
      cache_reference_thumbnail(r, row);
      r->fresh_reference = row;
      r->reference_revision = r->paint_revision;
    }
    c->light_refresh = TRUE;
    // The compositor rebuild covers the entire group. Complete the batch
    // before rebuilding it; native file loads still yield between rows.
    for (CelRow* next = r->next; next; next = next->next)
      if (next->pending_reference)
        return;
    break;
  }
  if (c->retired) {
    release_retired(c);
  }
  if (c->light_refresh) {
    c->light_refresh = FALSE;
    update_light(light_palette());
    refresh_canvas(c);
  }
}
static void return_references(Canvas* c, CelRow* origin, int slot,
                              BOOL native_selection) {
  BYTE* set = current_set(c->info.window);
  CelRow* before = slot < divider ? visible_row(c, slot) : NULL;
  BOOL multi = origin->selected;
  if (native_selection) {
    int k = reference_index(set, origin->path);
    if (k < 0) {
      return;
    }
    multi = *(int*)(group_item(set, k) + 0x54) != 0;
  }
  CelRow *block = NULL, **tail = &block;
  for (int i = 0; i < group_size(set);) {
    BYTE* ref = group_item(set, i);
    WCHAR path[MAX_PATH];
    CelRow* r = light_path(ref, path) ? find_row(c, path) : NULL;
    if (!r || !(r->source & CelLightTable) ||
        !(r == origin ||
          (multi && (native_selection ? *(int*)(ref + 0x54) : r->selected)))) {
      ++i;
      continue;
    }
    // Detach the document before dropping the registration-only source.
    // The editable row and its undo history stay in this canvas.
    BOOL current_image =
        reference_state(c->info.id, r->path, ref, &r->reference_stamp) ==
        ReferenceCurrent;
    release_render(r);
    r->fresh_reference = NULL;
    r->source = (r->source | CelManual) & ~CelLightTable;
    r->pending_reference = r->pending_set = NULL;
    FILETIME stamp;
    if (*(BYTE**)(ref + 0xc) && reference_stamp(r, &stamp) &&
        (!current_image || !CompareFileTime(&stamp, &r->reference_stamp))) {
      c->last_clean = current_image;
      c->last_stamp = stamp;
      retire_reference(c, c->last_reference);
      c->last_reference = ref;
      c->last_set = set;
      c->last_cookie = r->cookie;
      c->last_revision = r->paint_revision;
      (*(BYTE***)(set + 0x1c))[i] = NULL;
      *(BYTE**)(ref + 8) = NULL;
    }
    erase_native(set, i);
    CelRow** link = &c->rows;
    while (*link != r) {
      link = &(*link)->next;
    }
    *link = r->next;
    *tail = r;
    tail = &r->next;
    *tail = NULL;
  }
  if (!block) {
    return;
  }
  CelRow** gap = &c->rows;
  while (*gap != before) {
    gap = &(*gap)->next;
  }
  *tail = *gap;
  *gap = block;
  c->light_refresh = TRUE;
  changed(c);
}
static void open_images(Canvas* c) {
  WCHAR* files = calloc(65536, sizeof(WCHAR));
  if (!files) {
    return;
  }
  OPENFILENAMEW of = {.lStructSize = sizeof(of),
                      .hwndOwner = panel,
                      .lpstrFile = files,
                      .nMaxFile = 65536,
                      .lpstrTitle = L"登记图像到胶片组",
                      .lpstrFilter =
                          L"胶片和图像\0*.dga;*.cel;*.jpg;*.jpeg;*.png;*.bmp;*."
                          L"tif;*.tiff;*.tga\0所有文件\0*.*\0",
                      .Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER |
                               OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR};
  DWORD id = c->info.id;
  if (GetOpenFileNameW(&of)) {
    WCHAR* f = files + wcslen(files) + 1;
    if (!*f) {
      add_row(id, files, CelManual);
    }
    for (; *f; f += wcslen(f) + 1) {
      WCHAR path[MAX_PATH];
      if (wcslen(files) + wcslen(f) + 2 > MAX_PATH) {
        continue;
      }
      swprintf(path, MAX_PATH, L"%ls\\%ls", files, f);
      add_row(id, path, CelManual);
    }
  }
  free(files);
}
static void bulk_visibility(Canvas* c, BOOL all) {
  for (CelRow* r = c->rows; r; r = r->next) {
    if (ordinary(r)) {
      r->visible = all || r == c->primary;
    }
  }
  changed(c);
  refresh_canvas(c);
}
static void light_selection(Canvas* c) {
  BYTE* set = current_set(c->info.window);
  for (int i = 0; i < group_size(set); ++i) {
    WCHAR path[MAX_PATH];
    BYTE* item = group_item(set, i);
    CelRow* r = light_path(item, path) ? find_row(c, path) : NULL;
    *(int*)(item + 0x54) = r && r->selected;
  }
  update_light(light_palette());
}
static void remove_references(Canvas* c, BOOL all) {
  notify_control(light_palette(), all ? 111 : 110, 0, NULL);
  changed(c);
}
static void remove_selection(Canvas* c) {
  if (!c || c->switching || c->info.inspecting)
    return;
  if (scope) {
    remove_references(c, FALSE);
  } else {
    close_rows(c, 1);
  }
}
static void panel_action(Canvas* c, int cmd) {
  if (!c || c->switching || c->info.inspecting) {
    return;
  }
  switch (cmd) {
    case OpenImages:
    case AddImages:
      open_images(c);
      break;
    case RegisterSelected:
    case AddReferences:
      register_rows(c, NULL);
      break;
    case CloseSelected:
      if (scope) {
        remove_references(c, FALSE);
      } else {
        close_rows(c, 1);
      }
      break;
    case CloseOthers:
      if (scope) {
        remove_references(c, TRUE);
      } else {
        close_rows(c, 2);
      }
      break;
    case RemoveNormal:
      close_rows(c, 1);
      break;
    case RemoveOtherNormal:
      close_rows(c, 2);
      break;
    case RemoveLight:
    case ClearLight:
      remove_references(c, cmd == ClearLight);
      break;
    case ShowAll:
    case HideOthers:
      if (overlay) {
        bulk_visibility(c, cmd == ShowAll);
      }
      break;
    case PrevCel:
    case NextCel:
      step_row(c->info.id, cmd == PrevCel ? -1 : 1);
      break;
  }
}
static void popup_film_commands(HMENU menu, POINT pt, HWND owner) {
  DWORD owner_id = shown;
  int n = GetMenuItemCount(menu);
  static const struct {
    UINT id;
    const WCHAR* text;
  } items[] = {{ShowAll, L"全部显示"},
               {HideOthers, L"隐藏全部其他"},
               {AddImages, L"登记图像到胶片组…"},
               {AddReferences, L"登记选中胶片到透光台"},
               {RemoveNormal, L"关闭选中胶片"},
               {RemoveOtherNormal, L"关闭其他所有胶片"},
               {RemoveLight, L"关闭选中透光台胶片"},
               {ClearLight, L"关闭所有透光台胶片"}};
  AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
  for (unsigned i = 0; i < ARRAYSIZE(items); ++i) {
    AppendMenuW(menu, MF_STRING | ((i < 2 && !overlay) ? MF_GRAYED : 0),
                items[i].id, items[i].text);
  }
  UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y,
                            0, owner, NULL);
  while (GetMenuItemCount(menu) > n) {
    RemoveMenu(menu, n, MF_BYPOSITION);
  }
  if (cmd >= ShowAll && cmd <= RemoveOtherNormal) {
    panel_action(find_canvas(owner_id), cmd);
  } else if (cmd) {
    SendMessageW(owner, WM_COMMAND, cmd, 0);
  }
}
static void combo_index(BYTE* p, int id, int i) {
  BYTE* ctrl = control(p, id);
  if (ctrl && *(int*)(ctrl + 0x58) != i) {
    ((void(CELCALL*)(void*, int, int))(image + 0x12cfa0))(ctrl, i, 1);
  }
}
static void CELCALL film_event(BYTE* p, BYTE* ctrl, int event, void* arg) {
  Canvas* c = displayed();
  BYTE* original = light_palette();
  if (!c || !ctrl || !original) {
    return;
  }
  int id = *(int*)(ctrl + 12);
  if (id == GroupList && event == 1) {
    scope = *(int*)(ctrl + 0x58) == 1;
    RECT row, list;
    if (item_rect(divider, &row) && native_list_rect(&list)) {
      *(int*)(film + 0x130) = scope ? max(0, *(int*)(film + 0x130) + row.top - list.top) : 0;
      redraw_film(TRUE);
    }
    return;
  }
  if (id == DisplayMenu && !event) {
    film_menu_open = TRUE;
    ((PaletteEvent)(image + 0xce50))(film, ctrl, event, arg);
    film_menu_open = FALSE;
    return;
  }
  if (scope && id >= OpenImages && id <= 119 && !event && !c->info.inspecting) {
    // The optional cel-navigation plugin redirects the stock palette event
    // calls to ordinary rows. Use the native handlers for this group.
    if (id == PrevCel || id == NextCel) {
      BYTE* native_control = control(original, id);
      if (native_control)
        ((void(CELCALL*)(BYTE*, BYTE*, int))(
            image + (id == PrevCel ? 0xdc0f0 : 0xdc250)))(original,
                                                          native_control, 0);
    } else {
      notify_control(original, id, event, arg);
    }
    changed(c);
    return;
  }
  if (id == OpenImages || id == CloseSelected || id == CloseOthers ||
      id == RegisterSelected || id == PrevCel || id == NextCel) {
    if (!event) {
      panel_action(c, id);
    }
    return;
  }
  if (c->info.inspecting) {
    return;
  }
  if (id == ColorMode && event == 1) {
    combo_index(original, id, *(int*)(ctrl + 0x58));
  }
  if ((id == FlipHorizontal || id == FlipVertical) && !event) {
    BYTE* button = control(original, id);
    if (button) {
      *(int*)(button + 0x84) = *(int*)(ctrl + 0x84);
    }
  }
  notify_control(original, id, event, arg);
  changed(c);
}
static void* new_native(size_t size, int ctor) {
  void* obj = ((void*(__cdecl*)(size_t))(image + 0x35ab0a))(size);
  return obj ? ((void*(CELCALL*)(void*))(image + ctor))(obj) : NULL;
}
static void native_name(BYTE* group, const WCHAR* name) {
  char str[80];
  WideCharToMultiByte(CP_ACP, 0, name, -1, str, sizeof(str), NULL, NULL);
  ((void(CELCALL*)(void*, char*))(*(void**)(image + 0x5d00e4)))(group + 8, str);
}
static BOOL model_row(int pos, DWORD cookie, CelRow* r, BOOL visible,
                      BOOL primary, int native_index) {
  BYTE* group = film_group;
  int n = group_size(group), found = pos;
  while (found < n && film_items[found].cookie != cookie) {
    ++found;
  }
  if (found == n) {
    if ((unsigned)n >= film_capacity) {
      unsigned next = film_capacity ? 2 * film_capacity : 16;
      void* buffer = realloc(film_items, next * sizeof(*film_items));
      if (!buffer) {
        return FALSE;
      }
      film_items = buffer;
      film_capacity = next;
    }
    // Only ordinary rows can transfer their sequence metadata on a later drop.
    // References already own that sequence in the native light-table group.
    NativePath empty;
    BYTE* new_row;
    if (native_index < 0 && cookie) {
      new_row = append_native(group, r->path);
    } else {
      path_init(&empty);
      new_row =
          ((BYTE * (CELCALL*)(void*, NativePath*, int))(image + 0x202210))(
              group, &empty, -1);
      path_destroy(&empty);
    }
    if (!new_row) {
      return FALSE;
    }
  }
  BYTE** rows = *(BYTE***)(group + 0x1c);
  BYTE* item = rows[found];
  if (found != pos) {
    memmove(rows + pos + 1, rows + pos, (found - pos) * sizeof(*rows));
    memmove(film_items + pos + 1, film_items + pos,
            (found - pos) * sizeof(*film_items));
    rows[pos] = item;
  }
  film_items[pos] = (FilmItem){cookie, native_index};
  *(int*)(item + 0x50) = visible;
  *(int*)(item + 0x54) = primary;
  return TRUE;
}
static void refresh_panel(void) {
  Canvas* c = displayed();
  if (!film || !c || !IsWindowVisible(panel)) {
    return;
  }
  BYTE* native = current_set(c->info.window);
  BOOL light_changed = FALSE;
  int count = 0;
  DWORD signature = 2166136261u ^ (DWORD)(uintptr_t)native;
  int nref = group_size(native);
  for (int i = 0; i < nref; ++i) {
    BYTE* row = group_item(native, i);
    signature = (signature ^ (DWORD)(uintptr_t)row) * 16777619u;
    signature = (signature ^ *(DWORD*)(row + 0x20)) * 16777619u;
  }
  if ((model_owner != shown || group_signature != signature) &&
      !panel_host->service(RETAS_TRACK_LIGHT_ROW)) {
    // With no editing extension loaded, still project native registrations
    // and removals into the film palette.
    for (int i = 0; i < nref; ++i) {
      WCHAR path[MAX_PATH];
      if (light_path(group_item(native, i), path))
        add_row(shown, path, CelLightTable);
    }
    for (CelRow *r = c->rows, *next; r; r = next) {
      next = r->next;
      if ((r->source & CelLightTable) && reference_index(native, r->path) < 0)
        unlink_source(shown, r->path, CelLightTable);
    }
  }
  if (painted_revision != c->revision || model_owner != shown ||
      group_signature != signature) {
    for (CelRow* r = c->rows; r; r = r->next) {
      if (ordinary(r)) {
        if (model_row(count, r->cookie, r, overlay ? r->visible : r == c->primary,
                      r == c->primary, -1)) {
          ++count;
        }
      }
    }
    divider = count;
    if (c->primary && model_row(count, 0, c->primary, FALSE, FALSE, -1)) {
      ++count;
    } else {
      divider = -1;
    }
    for (int i = 0; i < nref; ++i) {
      BYTE* ref = group_item(native, i);
      WCHAR path[MAX_PATH];
      CelRow* r = light_path(ref, path) ? find_row(c, path) : NULL;
      if (r && !r->removed && (r->source & CelLightTable) &&
          model_row(count, r->cookie, r, *(int*)(ref + 0x50), r == c->primary, i)) {
        ++count;
      }
    }
    group_signature = signature;
    while (group_size(film_group) > count) {
      erase_native(film_group, group_size(film_group) - 1);
    }
    BYTE* stock = light_palette();
    if (stock && !IsWindowVisible(*(HWND*)(stock + 4)))
      ((void(CELCALL*)(BYTE*))(image + 0xd8af0))(stock);
    painted_revision = c->revision;
    model_owner = shown;
    redraw_film(TRUE);
  }
  // Mirror the stock palette's controls and row eyes without rebinding the real
  // canvas.
  BYTE* orig = light_palette();
  for (int i = divider + 1; i < group_size(film_group); ++i) {
    BYTE* row = group_item(film_group, i);
    int k = film_items[i].reference_index;
    if (k >= 0 && k < nref) {
      BYTE* ref = group_item(native, k);
      CelRow* mirror = visible_row(c, i);
      BOOL selected = *(int*)(ref + 0x54) != 0;
      if (mirror && mirror->selected != selected) {
        mirror->selected = selected;
        light_changed = TRUE;
      }
      for (int off = 0x50; off <= 0x58; off += 8) {
        if (*(int*)(row + off) != *(int*)(ref + off)) {
          *(int*)(row + off) = *(int*)(ref + off);
          light_changed = TRUE;
        }
      }
    }
  }
  if (light_changed) {
    redraw_film(FALSE);
  }
  if (orig) {
    sync_controls();
    const int buttons[] = {102, 103, FlipHorizontal, FlipVertical};
    for (unsigned i = 0; i < sizeof(buttons) / sizeof(buttons[0]); ++i) {
      BYTE *to = control(film, buttons[i]), *from = control(orig, buttons[i]);
      if (to && from && *(int*)(to + 0x84) != *(int*)(from + 0x84)) {
        *(int*)(to + 0x84) = *(int*)(from + 0x84);
        InvalidateRect(panel, NULL, FALSE);
      }
    }
    BYTE* color = control(orig, ColorMode);
    if (color) {
      combo_index(film, ColorMode, *(int*)(color + 0x58));
    }
    HWND e = GetDlgItem(panel, 104), oe = GetDlgItem(*(HWND*)(orig + 4), 104);
    if (e && oe && GetFocus() != e) {
      WCHAR a[24], b[24];
      GetWindowTextW(e, a, 24);
      GetWindowTextW(oe, b, 24);
      if (wcscmp(a, b)) {
        SetWindowTextW(e, b);
      }
    }
  }
}
static void reveal_primary(Canvas* c) {
  if (!film || shown != c->info.id || !c->primary) {
    return;
  }
  if (c->info.inspecting) {
    return;
  }
  scope = !!(c->primary->source & CelLightTable);
  combo_index(film, GroupList, scope);
  refresh_panel();
  int k = cookie_index(c->primary->cookie);
  RECT row, list;
  if (k >= 0 && item_rect(k, &row) && native_list_rect(&list)) {
    int delta = row.top < list.top         ? row.top - list.top
                : row.bottom > list.bottom ? row.bottom - list.bottom
                                           : 0;
    if (delta) {
      *(int*)(film + 0x130) = max(0, *(int*)(film + 0x130) + delta);
      redraw_film(FALSE);
    }
  }
}

static BOOL drop_to_light(HWND w, POINT pt) {
  BYTE* orig = light_palette();
  HWND other = orig ? *(HWND*)(orig + 4) : NULL;
  POINT screen = pt;
  ClientToScreen(w, &screen);
  HWND hit = WindowFromPoint(screen);
  if (other && IsWindowVisible(other) &&
      (hit == other || IsChild(other, hit))) {
    return TRUE;
  }
  BYTE *selector = control(film, GroupList),
       *add = control(film, RegisterSelected);
  RECT list, heading;
  if (divider >= 0 && native_list_rect(&list) && PtInRect(&list, pt) &&
      item_rect(divider, &heading) && pt.y >= heading.top) {
    return TRUE;
  }
  return (selector && PtInRect((RECT*)(selector + 0x10), pt)) ||
         (add && PtInRect((RECT*)(add + 0x10), pt));
}
static int drop_slot(POINT pt) {
  RECT list;
  if (!native_list_rect(&list) || !PtInRect(&list, pt)) {
    return -1;
  }
  int hit[8] = {0};
  RECT row;
  if (palette_hit(pt, hit) && hit[1] < divider && item_rect(hit[1], &row)) {
    return hit[1] + (pt.y >= (row.top + row.bottom) / 2);
  }

  // The ordinary heading is also a target when every cel is on the light table.
  if (item_rect(0, &row) && pt.y < row.top && pt.y >= row.top - 20) return 0;
  return -1;
}
// Observe the stock palette's existing gesture. Its clicks, tools and internal
// drags still go through its original window procedure.
static struct {
  DWORD canvas, cookie;
  POINT down;
} native_drag;
static void finish_native_drag(HWND source, POINT pt) {
  DWORD id = native_drag.canvas, cookie = native_drag.cookie;
  native_drag.canvas = 0;
  if (!id || !panel || !IsWindowVisible(panel) || shown != id) {
    return;
  }
  ClientToScreen(source, &pt);
  if (abs(pt.x - native_drag.down.x) < GetSystemMetrics(SM_CXDRAG) &&
      abs(pt.y - native_drag.down.y) < GetSystemMetrics(SM_CYDRAG)) {
    return;
  }
  HWND hit = WindowFromPoint(pt);
  if (hit != panel && !IsChild(panel, hit)) {
    return;
  }
  ScreenToClient(panel, &pt);
  Canvas* c = find_canvas(id);
  CelRow* r = by_cookie(id, cookie);
  int slot = drop_slot(pt);
  if (c && !c->switching && !c->info.inspecting && r && slot >= 0) {
    return_references(c, r, slot, TRUE);
  }
}
static LRESULT CALLBACK native_drag_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                         UINT_PTR id, DWORD_PTR data) {
  POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  if (m == WM_LBUTTONDOWN) {
    native_drag.canvas = 0;
    Canvas* c = displayed();
    BYTE* pal = light_palette();
    RECT list, bounds[4], parts[5];
    if (pal && c && !c->info.inspecting && panel && IsWindowVisible(panel)) {
      ((void(CELCALL*)(void*, RECT*))(image + 0xd6170))(pal, &list);
      if (PtInRect(&list, pt)) {
        ((void(CELCALL*)(void*, RECT*, int))(image + 0xdaa70))(pal, bounds, 1);
        ((void(CELCALL*)(void*, RECT*, RECT*, int, int))(image + 0xd6d70))(
            pal, parts, bounds, 1, 0);
        int first = list.top + parts[0].top,
            height = parts[0].bottom - parts[0].top;
        BYTE* cb = control(pal, GroupList);
        BYTE* collection = *(BYTE**)(pal + 0x260);
        int g = cb ? *(int*)(cb + 0x58) - !!*(int*)(pal + 0x28c) : -1;
        BYTE* set = current_set(c->info.window);
        if (height > 0 && pt.y >= first && pt.x >= list.left + parts[3].left &&
            collection && g >= 0 && g < *(int*)(collection + 0x24) &&
            (*(BYTE***)(collection + 0xc))[g] == set) {
          int i = (pt.y - first) / height;
          WCHAR path[MAX_PATH];
          if (i < group_size(set) && light_path(group_item(set, i), path)) {
            CelRow* r = find_row(c, path);
            if (r && !r->removed && (r->source & CelLightTable)) {
              native_drag.canvas = c->info.id;
              native_drag.cookie = r->cookie;
              native_drag.down = pt;
              ClientToScreen(w, &native_drag.down);
            }
          }
        }
      }
    }
  } else if (m == WM_LBUTTONUP && native_drag.canvas) {
    LRESULT result = DefSubclassProc(w, m, wp, lp);
    finish_native_drag(w, pt);
    return result;
  } else if (m == WM_CANCELMODE || m == WM_NCDESTROY ||
             (m == WM_KEYDOWN && wp == VK_ESCAPE)) {
    native_drag.canvas = 0;
  }
  return DefSubclassProc(w, m, wp, lp);
}
static void reorder_rows(Canvas* c, CelRow* origin, int slot) {
  CelRow *before = NULL, *block = NULL;
  CelRow** tail = &block;
  int i = 0;
  for (CelRow** link = &c->rows; *link;) {
    CelRow* r = *link;
    if (!ordinary(r)) {
      link = &r->next;
      continue;
    }
    BOOL move = r == origin || (origin->selected && r->selected);
    if (!move && !before && i >= slot) {
      before = r;
    }
    ++i;
    if (move) {
      *link = r->next;
      *tail = r;
      tail = &r->next;
    } else {
      link = &r->next;
    }
  }
  CelRow** gap = &c->rows;
  while (*gap != before) {
    gap = &(*gap)->next;
  }
  *tail = *gap;
  *gap = block;
  changed(c);
  if (overlay) {
    refresh_canvas(c);
  }
}
static void select_item(Canvas* c, CelRow* r, int index, WPARAM keys,
                        BOOL check) {
  if (!r) {
    return;
  }
  if (keys & MK_SHIFT) {
    int a = c->anchor ? cookie_index(c->anchor->cookie) : -1;
    if (a < 0) {
      a = index;
    }
    for (int i = 0; i < group_size(film_group); ++i) {
      CelRow* e = visible_row(c, i);
      if (e) {
        e->selected = e == c->primary ||
                      (i >= min(a, index) && i <= max(a, index)) ||
                      ((keys & MK_CONTROL) && e->selected);
      }
    }
  } else if (check || (keys & MK_CONTROL)) {
    if (r != c->primary) {
      r->selected = !r->selected;
    }
    c->anchor = r;
  } else if (select_row(c->info.id, r->path)) {
    single_selection(c, r);
  }
  if (scope) {
    light_selection(c);
  }
  changed(c);
}
static void draw_group_title(HDC dc, RECT row, const WCHAR* title) {
  FillRect(dc, &row, GetSysColorBrush(COLOR_BTNFACE));
  DrawEdge(dc, &row, EDGE_ETCHED, BF_RECT | BF_ADJUST);
  row.left += 3;
  DrawTextW(dc, title, -1, &row, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
}
static void draw_secondary_selection(HDC dc, int index, RECT row, CelRow* r) {
  int saved = SaveDC(dc);
  RECT box;
  // Keep the native eye, swatch and thumbnail (including their frames).
  for (int part = 1; part <= 3; ++part) {
    if (part_rect(1, index, part, &box)) {
      ExcludeClipRect(dc, box.left, box.top, box.right, box.bottom);
    }
  }
  --row.bottom;
  SetDCBrushColor(dc, RGB(195, 222, 248));
  FillRect(dc, &row, GetStockObject(DC_BRUSH));
  if (part_rect(1, index, 4, &box)) {
    box.left += 5;
    box.right = row.right - 21;
    const WCHAR* name = wcsrchr(r->path, L'\\');
    DrawTextW(dc, name ? name + 1 : r->path, -1, &box,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
  }
  RestoreDC(dc, saved);
}
static void draw_checks(HDC dc, Canvas* c) {
  RECT list;
  if (!native_list_rect(&list)) {
    return;
  }
  int save = SaveDC(dc);
  IntersectClipRect(dc, list.left, list.top, list.right, list.bottom);
  SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
  SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
  SetBkMode(dc, TRANSPARENT);
  RECT first_row, owner_row, title;
  if (item_rect(0, &first_row) && part_rect(0, 0, 0, &owner_row)) {
    title = first_row;
    title.top = owner_row.bottom;
    title.bottom = first_row.top;
    draw_group_title(dc, title, L"胶片组");
  }
  RECT thumb;
  if (c->primary && part_rect(0, 0, 3, &thumb)) {
    draw_thumb(dc, c->primary, thumb);
  }
  int n = group_size(film_group);
  RECT first;
  int start = 0;
  if (n && item_rect(0, &first) && first.bottom > first.top) {
    start = max(0, (list.top - first.top) / (first.bottom - first.top));
  }
  for (int i = start; i < n; ++i) {
    RECT row;
    if (!item_rect(i, &row) || row.bottom <= list.top) {
      continue;
    }
    if (row.top >= list.bottom) {
      break;
    }
    if (i == divider) {
      draw_group_title(dc, row, L"透光台组");
      continue;
    }
    CelRow* r = visible_row(c, i);
    if (!r) {
      continue;
    }
    if (r != c->primary && r->selected) {
      draw_secondary_selection(dc, i, row, r);
    } else if (!*(void**)(group_item(film_group, i) + 0x1c)) {
      RECT label;
      if (part_rect(1, i, 4, &label)) {
        label.left += 5;
        label.right = row.right - 21;
        const WCHAR* name = wcsrchr(r->path, L'\\');
        COLORREF prior =
            SetTextColor(dc, GetSysColor(r == c->primary ? COLOR_HIGHLIGHTTEXT
                                                         : COLOR_WINDOWTEXT));
        DrawTextW(dc, name ? name + 1 : r->path, -1, &label,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        SetTextColor(dc, prior);
      }
    }
    if (part_rect(1, i, 3, &thumb)) {
      draw_thumb(dc, r, thumb);
    }
    int y = (row.top + row.bottom - 13) / 2;
    RECT mark = {list.right - 17, y, list.right - 4, y + 13};
    DrawFrameControl(dc, &mark, DFC_BUTTON,
                     DFCS_BUTTONCHECK | (r->selected ? DFCS_CHECKED : 0));
  }
  if (drag.moving && drag.slot >= 0 && divider > 0) {
    RECT row;
    if (item_rect(min(drag.slot, divider - 1), &row)) {
      int y = drag.slot == divider ? row.bottom - 2 : row.top;
      RECT line = {list.left, y, list.right, y + 2};
      FillRect(dc, &line, GetSysColorBrush(COLOR_HIGHLIGHT));
    }
  }
  RestoreDC(dc, save);
}
static void release_collection(BYTE*);
static LRESULT CALLBACK film_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR data) {
  Canvas* c = displayed();
  if (c && (m == WM_PAINT || m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) &&
      (painted_revision != c->revision || model_owner != shown)) {
    refresh_panel();
  }
  if (m == WM_COMMAND && !lp && LOWORD(wp) >= ShowAll &&
      LOWORD(wp) <= RemoveOtherNormal) {
    panel_action(c, LOWORD(wp));
    return 0;
  }
  if (m == WM_COMMAND && LOWORD(wp) == 104 &&
      (HIWORD(wp) == EN_KILLFOCUS || HIWORD(wp) == 1) && c &&
      !c->info.inspecting) {
    WCHAR text[32];
    GetWindowTextW(GetDlgItem(w, 104), text, 32);
    WCHAR* end = NULL;
    long value = wcstol(text, &end, 10);
    if (end != text && value >= 0 && value <= 100) {
      BYTE *set = current_set(c->info.window), *orig = light_palette(),
           *mode = control(orig, 103);
      if (set && mode) {
        if (*(int*)(mode + 0x84)) {
          *(int*)(set + 0x60) = (int)value;
        } else {
          for (int i = 0; i < group_size(set); ++i) {
            BYTE* ref = group_item(set, i);
            if (*(int*)(ref + 0x54)) {
              *(int*)(ref + 0x58) = (int)value;
            }
          }
        }
        update_light(orig);
        changed(c);
      }
    }
  }
  if (m == WM_CAPTURECHANGED || m == WM_CANCELMODE) {
    pressed_action = 0;
  }
  if (m == WM_CLOSE) {
    cancel_drag(w);
    ShowWindow(w, SW_HIDE);
    return 0;
  }
  if (m == WM_DESTROY) {
    cancel_drag(w);
    *(void**)(film + 0x260) = stock_collection;
    *(void***)film = (void**)(image + 0x5d2c24);
    return DefSubclassProc(w, m, wp, lp);
  }
  if (m == WM_NCDESTROY) {
    RemoveWindowSubclass(w, film_proc, id);
    LRESULT result = DefSubclassProc(w, m, wp, lp);
    BYTE* clone = film;
    film = NULL;
    panel = NULL;
    model_owner = 0;
    *(int*)(collection + 0x24) = 0;
    release_collection(collection);
    collection = NULL;
    *(BYTE**)(clone + 0x260) = NULL;
    release_collection(stock_collection);
    stock_collection = NULL;
    dispose(film_group);
    film_group = NULL;
    free(film_items);
    film_items = NULL;
    film_capacity = 0;
    dispose(clone);
    return result;
  }
  if (m == WM_SETCURSOR && LOWORD(lp) == HTCLIENT && !drag.canvas) {
    POINT pt;
    if (GetCursorPos(&pt) && ScreenToClient(w, &pt) && toolbar_cursor(pt))
      return TRUE;
  }
  if (m == WM_PAINT || m == WM_PRINTCLIENT) {
    if (c)
      sync_controls();
    Projection saved = show_model();
    LRESULT value = DefSubclassProc(w, m, wp, lp);
    leave_model(saved);
    if (c) {
      HDC dc = m == WM_PRINTCLIENT ? (HDC)wp : GetDC(w);
      if (dc) {
        draw_checks(dc, c);
        if (m == WM_PAINT) ReleaseDC(w, dc);
      }
    }
    return value;
  }
  if (!c) {
    return DefSubclassProc(w, m, wp, lp);
  }
  if (drag.canvas &&
      (m == WM_CAPTURECHANGED || m == WM_CANCELMODE ||
       (m == WM_KEYDOWN && wp == VK_ESCAPE) || m == WM_RBUTTONDOWN)) {
    cancel_drag(w);
    if (m == WM_KEYDOWN) {
      return 0;
    }
  }
  POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  if (m == WM_MOUSEMOVE && !GetCapture() && !drag.canvas &&
      toolbar_cursor(pt)) {
    LRESULT value = DefSubclassProc(w, m, wp, lp);
    toolbar_cursor(pt);
    return value;
  }
  if (m == WM_LBUTTONDOWN) native_drag.canvas = 0;
  if (m == WM_LBUTTONUP && native_drag.canvas) {
    finish_native_drag(w, pt);
  }
  // The clone's native mouse dispatcher consults its private collection,
  // even when the corresponding button is enabled in the original palette.
  // Resolve this row against the same controls used for command dispatch.
  if ((m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK || m == WM_LBUTTONUP) &&
      !drag.canvas && !c->info.inspecting) {
    const int actions[] = {OpenImages,       CloseSelected, CloseOthers,
                           RegisterSelected, 112,           PrevCel,
                           NextCel,          117,           119,
                           FlipHorizontal,   FlipVertical};
    int hit = 0;
    for (unsigned i = 0; i < ARRAYSIZE(actions); ++i) {
      BYTE* button = control(film, actions[i]);
      if (button && PtInRect((RECT*)(button + 0x10), pt)) {
        hit = actions[i];
        break;
      }
    }
    if (hit && m != WM_LBUTTONUP) {
      sync_controls();
      if (hit == FlipHorizontal || hit == FlipVertical ||
          (*(DWORD*)(control(film, hit) + 8) & 2)) {
        pressed_action = hit;
        SetCapture(w);
      }
      return 0;
    }
    if (m == WM_LBUTTONUP && pressed_action) {
      int pressed = pressed_action;
      pressed_action = 0;
      ReleaseCapture();
      if (pressed != hit)
        return 0;
      BYTE* button = control(film, hit);
      if (hit == FlipHorizontal || hit == FlipVertical) {
        BYTE* set = current_set(c->info.window);
        int bit = hit == FlipHorizontal ? 1 : 2;
        BOOL selected = FALSE, all_flipped = TRUE;
        for (int i = 0; i < group_size(set); ++i) {
          BYTE* row = group_item(set, i);
          if (*(int*)(row + 0x54)) {
            selected = TRUE;
            all_flipped &= !!(*(int*)(row + 0xa4) & bit);
          }
        }
        if (!selected)
          return 0;
        *(int*)(button + 0x84) = !all_flipped;
      }
      film_event(film, button, 0, NULL);
      return 0;
    }
  }
  if (drag.canvas &&
      (m == WM_MOUSEMOVE || (m == WM_TIMER && wp == DragTimer))) {
    if (m == WM_MOUSEMOVE) {
      drag.point = pt;
    } else {
      pt = drag.point;
    }
    if (!drag.moving &&
        (abs(pt.y - drag.down.y) >= GetSystemMetrics(SM_CYDRAG) ||
         abs(pt.x - drag.down.x) >= GetSystemMetrics(SM_CXDRAG))) {
      drag.moving = TRUE;
      SetTimer(w, DragTimer, 90, NULL);
    }
    if (drag.moving) {
      RECT list;
      native_list_rect(&list);
      if (m == WM_TIMER && PtInRect(&list, pt)) {
        int step = pt.y - list.top < 12      ? -18
                   : list.bottom - pt.y < 12 ? 18
                                             : 0;
        if (step) {
          *(int*)(film + 0x130) = max(0, *(int*)(film + 0x130) + step);
          redraw_film(FALSE);
        }
      }
      int slot = drop_slot(pt);
      if (slot != drag.slot) {
        drag.slot = slot;
        InvalidateRect(w, NULL, FALSE);
      }
      SetCursor(LoadCursorW(NULL, drop_to_light(w, pt) ? IDC_HAND
                                  : drag.slot >= 0     ? IDC_ARROW
                                                       : IDC_NO));
    }
    return 0;
  }
  if (drag.canvas && m == WM_LBUTTONUP) {
    DWORD cookie = drag.cookie;
    BOOL moving = drag.moving;
    int slot = drop_slot(pt);
    BOOL light = moving && drop_to_light(w, pt);
    cancel_drag(w);
    CelRow* r = by_cookie(c->info.id, cookie);
    if (!r || c->info.inspecting) {
      return 0;
    }
    if (moving && !ordinary(r)) {
      if (!light && slot >= 0) {
        return_references(c, r, slot, FALSE);
      }
    } else if (light) {
      register_rows(c, r);
    } else if (moving && slot >= 0) {
      reorder_rows(c, r, slot);
    } else if (!moving) {
      int k = cookie_index(r->cookie);
      select_item(c, r, k, 0, FALSE);
    }
    SetFocus(w);
    return 0;
  }
  if (m == WM_KEYDOWN && wp == VK_DELETE) {
    remove_selection(c);
    return 0;
  }
  if (m == WM_KEYDOWN && wp == VK_RETURN) {
    if (c->primary) {
      single_selection(c, c->primary);
    }
    return 0;
  }
  if (m == WM_CONTEXTMENU) {
    POINT screen = pt;
    if (pt.x != -1) {
      ScreenToClient(w, &pt);
      RECT list;
      native_list_rect(&list);
      if (!PtInRect(&list, pt)) {
        return DefSubclassProc(w, m, wp, lp);
      }
      int h[8] = {0};
      if (palette_hit(pt, h) && h[0] == 1) {
        scope = h[1] > divider;
        CelRow* r = visible_row(c, h[1]);
        if (r && !r->selected) {
          single_selection(c, r);
        }
      }
    } else {
      screen = (POINT){12, 100};
      ClientToScreen(w, &screen);
    }
    panel_menu(c, screen);
    return 0;
  }
  if (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK || m == WM_RBUTTONDOWN) {
    RECT list;
    native_list_rect(&list);
    if (PtInRect(&list, pt)) {
      if (m == WM_RBUTTONDOWN) {
        return 0;
      }
      int h[8] = {0};
      if (!palette_hit(pt, h)) {
        return 0;
      }
      scope = h[1] >= divider;
      if (!h[0]) {
        return 0;
      }
      CelRow* r = visible_row(c, h[1]);
      if (!r) {
        return 0;
      }
      SetFocus(w);
      if (pt.x < list.left + 23) {
        if (scope) {
          BYTE* set = current_set(c->info.window);
          int k = reference_index(set, r->path);
          if (k >= 0) {
            BYTE* ref = group_item(set, k);
            *(int*)(ref + 0x50) = !*(int*)(ref + 0x50);
            update_light(light_palette());
          }
        } else if (overlay) {
          r->visible = !r->visible;
          r->manual_visible = r->visible;
          refresh_canvas(c);
        }
        changed(c);
      } else if ((wp & (MK_SHIFT | MK_CONTROL)) ||
                 pt.x >= list.right - 20) {
        select_item(c, r, h[1], wp, pt.x >= list.right - 20);
      } else {
        drag.canvas = shown;
        drag.cookie = r->cookie;
        drag.down = drag.point = pt;
        drag.slot = -1;
        drag.moving = FALSE;
        SetCapture(w);
      }
      return 0;
    }
  }
  if (m == WM_RBUTTONUP) {
    RECT list;
    native_list_rect(&list);
    if (PtInRect(&list, pt)) {
      ClientToScreen(w, &pt);
      SendMessageW(w, WM_CONTEXTMENU, (WPARAM)w, MAKELPARAM(pt.x, pt.y));
      return 0;
    }
  }
  if (m == WM_VSCROLL || m == WM_MOUSEWHEEL) {
    Projection saved = show_model();
    LRESULT value = DefSubclassProc(w, m, wp, lp);
    leave_model(saved);
    redraw_film(FALSE);
    return value;
  }
  return DefSubclassProc(w, m, wp, lp);
}
static void release_collection(BYTE* model) {
  if (!model) {
    return;
  }
  // The stock collection destructor also saves the global light-table profile.
  // This second window owns display data only. Dispose its array and elements
  // without persisting it. A temporarily attached document group is borrowed.
  if (*(int*)(model + 0x28) && *(int*)(model + 0x24) > 0) {
    --*(int*)(model + 0x24);
  }
  ((void(CELCALL*)(void*))(image + 0x52360))(model + 4);
  ((void(CELCALL*)(void*))(image + 0xe43e0))(model + 4);
  ((void(__cdecl*)(void*))(image + 0x35ac76))(model);
}
static void create_panel(void) {
  BYTE* p = new_native(0x2e0, 0x10d40);
  if (!p) {
    return;
  }
  ((void(CELCALL*)(void*, void*))(image + 0x189070))(p + 0x7c,
                                                     image + 0x7083b0);
  RECT f;
  GetWindowRect(frame, &f);
  RECT bounds = {max(0, f.right - 355), max(0, f.top + 80), 340, 455};
  ((void(CELCALL*)(void*, HWND, RECT*))(image + 0x2f180))(p, frame, &bounds);
  HWND w = *(HWND*)(p + 4);
  if (!w) {
    dispose(p);
    return;
  }
  stock_collection = *(BYTE**)(p + 0x260);
  film_group = new_native(0xc8, 0x200680);
  if (!film_group) {
    DestroyWindow(w);
    return;
  }
  native_name(film_group, L"胶片组");
  collection = new_native(0x2c, 0x201ae0);
  if (!collection) {
    dispose(film_group);
    DestroyWindow(w);
    return;
  }
  ((void(CELCALL*)(void*, int))(image + 0x25450))(collection + 4, 1);
  **(BYTE***)(collection + 0xc) = film_group;
  BYTE* cb = control(p, GroupList);
  ((void(CELCALL*)(void*))(image + 0x12da80))(cb);
  for (int i = 0; i < 2; ++i) {
    char text[48];
    WideCharToMultiByte(CP_ACP, 0, i ? L"透光台组" : L"胶片组", -1, text,
                        sizeof(text), NULL, NULL);
    ((void(CELCALL*)(void*, char*))(image + 0x12d900))(cb, text);
  }
  combo_index(p, GroupList, 0);
  memcpy(film_methods, *(void***)p - 1, sizeof(film_methods));
  film_methods[1 + 0x78 / 4] = film_event;
  *(void***)p = film_methods + 1;
  film = p;
  panel = w;
  scope = 0;
  model_owner = 0;
  SetWindowSubclass(w, film_proc, (UINT_PTR)film_proc, 0);
  BYTE* stock = light_palette();
  if (stock) {
    SetWindowSubclass(*(HWND*)(stock + 4), native_drag_proc,
                      (UINT_PTR)native_drag_proc, 0);
  }
  SetWindowTextW(w, L"胶片图层");
  ShowWindow(w, SW_SHOWNOACTIVATE);
}
