#pragma once
#include <math.h>
#include <stdlib.h>

#include "../../better-canvas/CanvasView.h"
#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/reference_render.h"
#include "native.h"
#include "../../retas-devkit/timeline_canvas.h"
#include "../light-table-edit/paging.h"

static const RetasHost* step_services;
static RetasTimelineStep timeline_step;
static void WINAPI install_timeline_step(RetasTimelineStep step) {
  timeline_step = step;
}

typedef struct CelRow {
  struct CelRow *next, *draw_next;
  DWORD cookie, source, size;
  SIZE_T document_bytes;
  ULONGLONG last_document_use;
  BOOL admitted;
  BOOL selected, visible, removed, manual_visible, registered;
  DWORD live_version;
  BYTE* prepared;
  BYTE *pending_reference, *pending_set, *fresh_reference;
  void* reference_job;
  DWORD render_layer_mask;
  FILETIME reference_stamp;
  DWORD reference_revision;
  DWORD* pixels;
  DWORD* thumbnail;
  int thumb_w, thumb_h;
  int width, height, cursor;
  void* history_item;
  BYTE* painted_doc;
  FILETIME stamp, visited_stamp;
  BOOL visited, preview_attempted;
  DWORD paint_revision;
  WCHAR path[MAX_PATH];
} CelRow;
typedef struct RetiredReference {
  struct RetiredReference* next;
  BYTE* row;
} RetiredReference;
typedef struct Canvas {
  struct Canvas* next;
  RetasCanvasInfo info;
  CelRow *rows, *primary, *anchor, *switch_target;
  DWORD stroke_revision, last_input, revision;
  BOOL switching, pending_single, repaint_pending;
  // One previously displayed native reference, detached on a return drag.
  BYTE *last_reference, *last_set;
  RetiredReference* retired;
  FILETIME last_stamp;
  DWORD last_cookie, last_revision;
  BOOL light_refresh, last_clean;
  WCHAR pending[MAX_PATH];
} Canvas;
static const RetasReferenceRender* renderer;
static void release_render(CelRow* r) {
  if (r->reference_job) {
    renderer->release(r->reference_job);
    r->reference_job = NULL;
  }
}
static Canvas* canvases;
static DWORD next_id, next_cookie;
static BOOL autosave = TRUE, overlay, hide_registered;
static HWND frame, mdi, panel;
static UINT repaint_message;
static Canvas* find_canvas(DWORD id) {
  for (Canvas* c = canvases; c; c = c->next) {
    if (c->info.id == id) {
      return c;
    }
  }
  return NULL;
}
static Canvas* by_window(HWND w) {
  for (Canvas* c = canvases; c; c = c->next) {
    if (c->info.window == w) {
      return c;
    }
  }
  return NULL;
}
static CelRow* find_row(Canvas* c, const WCHAR* path) {
  for (CelRow* r = c->rows; r; r = r->next) {
    if (!_wcsicmp(r->path, path)) {
      return r;
    }
  }
  return NULL;
}
static void changed(Canvas* c) {
  ++c->revision;
  if (panel) {
    InvalidateRect(panel, NULL, FALSE);
  }
}
static DWORD WINAPI add_row(DWORD id, const WCHAR* path, unsigned source) {
  Canvas* c = find_canvas(id);
  WCHAR absolute[MAX_PATH];
  if (!c || !path || !canvas_file(path)) {
    return 0;
  }
  DWORD length = GetFullPathNameW(path, MAX_PATH, absolute, NULL);
  if (!length || length >= MAX_PATH) {
    return 0;
  }
  CelRow** tail = &c->rows;
  while (*tail) {
    CelRow* r = *tail;
    if (!_wcsicmp(r->path, absolute)) {
      if (r->removed) {
        if (source != CelManual && source != CelLightTable) {
          return 0;
        }
        *tail = r->next;
        free(r);
        break;
      }
      if (!(r->source & source)) {
        r->source |= source;
        changed(c);
      }
      return r->cookie;
    }
    tail = &r->next;
  }
  while (*tail) {
    tail = &(*tail)->next;
  }
  CelRow* r = calloc(1, sizeof(*r));
  if (!r) {
    return 0;
  }
  wcscpy(r->path, absolute);
  r->source = source;
  r->visible = source == CelManual;
  r->cookie = ++next_cookie;
  *tail = r;
  changed(c);
  return r->cookie;
}
static void reveal_primary(Canvas*);
static void primary(Canvas* c, CelRow* r) {
  if (overlay && !c->info.inspecting && c->primary && c->primary != r &&
      !c->primary->manual_visible) {
    c->primary->visible = FALSE;
  }
  c->primary = r;
  if (!c->info.inspecting) {
    // A drawing actually opened by the editor also satisfies an automatic
    // preload. Keep this identity when its idle native document is evicted.
    WIN32_FILE_ATTRIBUTE_DATA attr;
    r->visited = GetFileAttributesExW(r->path, GetFileExInfoStandard, &attr);
    if (r->visited)
      r->visited_stamp = attr.ftLastWriteTime;
    r->selected = TRUE;
  }
  if (!c->info.inspecting) {
    r->visible = TRUE;
  }
  wcscpy(c->info.active, r->path);
  changed(c);
  reveal_primary(c);
}
static void refresh_canvas(Canvas*);
static BOOL switch_prepared(Canvas*, CelRow*);
static void trim_idle_documents(void);
static void release_row(CelRow*);
static BOOL WINAPI select_from_palette(DWORD id, const WCHAR* path, HWND palette) {
  Canvas* c = find_canvas(id);
  CelRow* r = c ? find_row(c, path) : NULL;
  if (!r || r->removed || c->switching) {
    return FALSE;
  }
  if (c->primary == r) {
    if (overlay && !c->info.inspecting && !r->visible) {
      r->visible = TRUE;
      changed(c);
      refresh_canvas(c);
    }
    return TRUE;
  }
  HWND capture = GetCapture();
  if (capture && capture != palette) {
    wcscpy(c->pending, r->path);
    c->pending_single = FALSE;
    return FALSE;
  }
  HWND window = c->info.window;
  c->switching = TRUE;
  c->switch_target=r;
  BYTE* old = cel_doc(cel_window(window));
  BOOL dirty = old && ((int(CELCALL*)(void*))(*(void***)old)[14])(old);
  WCHAR previous[MAX_PATH];
  wcscpy(previous, c->info.active);
  // A native document bind may fit a freshly opened paper or restore its own
  // zoom. Preserve the canvas view across both the shared and prepared paths.
  BYTE* view = *(BYTE**)(cel_window(window) + 0xa0);
  RECT area;
  GetClientRect(window, &area);
  double center[] = {area.right * 0.5, area.bottom * 0.5}, paper[2];
  int zoom = *(int*)(view + ZoomScale);
  MapStylosPoint(image + ClientToArtwork, view, paper, center);
  BOOL ok = switch_prepared(c, r);
  c = find_canvas(id);
  if (!c) {
    return FALSE;
  }
  c->switch_target=NULL;
  c->switching = FALSE;
  if (ok && dirty) {
    for (Canvas* other = canvases; other; other = other->next) {
      CelRow* prior = find_row(other, previous);
      if (prior && !(other == c && prior->prepared == old)) {
        release_row(prior);
        prior->preview_attempted = FALSE;
      }
    }
  }
  if (ok) {
    view = *(BYTE**)(cel_window(window) + 0xa0);
    if (*(int*)(view + ZoomScale) != zoom) {
      ApplyStylosZoom(image + SetZoom, view, (double)zoom / ScaleUnits);
    }
    double projected[2];
    MapStylosPoint(image + ArtworkToClient, view, projected, paper);
    int dx = (int)lround(projected[0] - center[0]),
        dy = (int)lround(projected[1] - center[1]);
    if (dx || dy) {
      ScrollStylosView(image + ScrollView, view, dx, dy);
    }
    primary(c, r);
    if (overlay && !c->repaint_pending) {
      c->repaint_pending = PostMessageW(window, repaint_message, id, 0);
    }
    InvalidateRect(window, NULL, FALSE);
    trim_idle_documents();
  }
  return ok;
}
static BOOL WINAPI select_row(DWORD id, const WCHAR* path) {
  return select_from_palette(id,path,NULL);
}
static BOOL ordinary(const CelRow* r) {
  return r && !r->removed && !(r->source & CelLightTable);
}
static BOOL WINAPI step_row(DWORD id, int direction) {
  Canvas* c = find_canvas(id);
  if (!c || !direction || !c->primary) {
    return FALSE;
  }
  RetasTimelineStep light_step =
      step_services ? step_services->service("retas.step-light-page.v1") : NULL;
  if (light_step && light_step(id, direction))
    return TRUE;
  if (!light_step && step_services) {
    const RetasLightPaging* paging = step_services->service(RETAS_LIGHT_PAGING);
    if (paging && paging->active() == id) {
      PostMessageW(c->info.window, WM_KEYDOWN,
                   direction < 0 ? VK_PRIOR : VK_NEXT, 1);
      return TRUE;
    }
  }
  if (c->info.inspecting) {
    return FALSE;
  }
  if (timeline_step && timeline_step(id, direction))
    return TRUE;
  CelRow *first = NULL, *last = NULL, *previous = NULL, *next = NULL;
  BOOL passed = FALSE;
  for (CelRow* r = c->rows; r; r = r->next) {
    if (r == c->primary) {
      passed = TRUE;
    }
    // Navigate the ordinary rows shown in the palette, in display order.
    if (!ordinary(r)) {
      continue;
    }
    if (!first) {
      first = r;
    }
    last = r;
    if (!passed) {
      previous = r;
    }
    if (passed && r != c->primary && !next) {
      next = r;
    }
  }
  CelRow* target =
      direction < 0 ? (previous ? previous : last) : (next ? next : first);
  if (!target) {
    return FALSE;
  }
  if (!select_row(id, target->path)) {
    if (c->pending[0] && !_wcsicmp(c->pending, target->path)) {
      c->pending_single = TRUE;
    }
    return FALSE;
  }
  for (CelRow* r = c->rows; r; r = r->next) {
    r->selected = (r == target);
  }
  c->anchor = target;
  changed(c);
  return TRUE;
}
static void discard(Canvas* c, CelRow* r) {
  release_render(r);
  release_row(r);
  free(r->thumbnail);
  r->thumbnail = NULL;
  r->admitted = r->visited = FALSE;
  r->document_bytes = 0;
  r->size = 0;
  r->selected = FALSE;
  r->source = 0;
  r->removed = TRUE;
  if (c->anchor == r) {
    c->anchor = NULL;
  }
  changed(c);
}
static void WINAPI unlink_source(DWORD id, const WCHAR* path, unsigned source) {
  Canvas* c = find_canvas(id);
  CelRow* r = c ? find_row(c, path) : NULL;
  if (!r || r->removed || !(r->source & source)) {
    return;
  }
  r->source &= ~source;
  if (!r->source && r == c->primary)
    r->source = CelManual;
  if (!r->source) {
    CelRow** link = &c->rows;
    while (*link != r) {
      link = &(*link)->next;
    }
    *link = r->next;
    discard(c, r);
    free(r);
  } else {
    changed(c);
  }
}
static BOOL WINAPI canvas_info(DWORD id, RetasCanvasInfo* out) {
  Canvas* c = find_canvas(id);
  if (!c || !out) {
    return FALSE;
  }
  *out = c->info;
  BYTE* native = cel_window(c->info.window);
  out->sequence_index = native ? *(int*)(native + 0xac) : -1;
  return TRUE;
}
static DWORD WINAPI active_info(RetasCanvasInfo* out) {
  HWND w = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  Canvas* c = by_window(w);
  if (c && out) {
    canvas_info(c->info.id, out);
  }
  return c ? c->info.id : 0;
}
static int WINAPI get_sequence(DWORD id, int index, WCHAR path[MAX_PATH]) {
  Canvas* c = find_canvas(id);
  return c ? sequence_path(cel_window(c->info.window), index, path) : 0;
}
static CelRow* by_cookie(DWORD id, DWORD cookie) {
  Canvas* c = find_canvas(id);
  if (c) {
    for (CelRow* r = c->rows; r; r = r->next) {
      if (!r->removed && r->cookie == cookie) {
        return r;
      }
    }
  }
  return NULL;
}
static BOOL WINAPI loaded(DWORD id, DWORD cookie) {
  CelRow* r = by_cookie(id, cookie);
  if (!r)
    return FALSE;
  if (r->admitted)
    return TRUE;
  WIN32_FILE_ATTRIBUTE_DATA attr;
  return r->visited &&
         GetFileAttributesExW(r->path, GetFileExInfoStandard, &attr) &&
         !CompareFileTime(&attr.ftLastWriteTime, &r->visited_stamp);
}
static RetasCelAdmission prepare_admission(Canvas*, CelRow*, BOOL);
static RetasCelAdmission WINAPI
accept_file(DWORD id, DWORD cookie, BYTE* file, DWORD size,
            const RetasCelThumbnail* thumbnail) {
  CelRow* r = by_cookie(id, cookie);
  if (!r || r->admitted || !file || size < 10 ||
      (cel_file(r->path) && memcmp(file, "CDGA", 4) &&
       memcmp(file, "CCEL", 4))) {
    return FALSE;
  }
  Canvas* c = find_canvas(id);
  if (c->switching || GetCapture() || (GetTickCount() - c->last_input < 100) ||
      (GetQueueStatus(QS_INPUT) >> 16)) {
    return CelBusy;
  }
  RetasCelAdmission status =
      prepare_admission(c, r,
                        thumbnail && thumbnail->width && thumbnail->height &&
                            thumbnail->width <= 128 && thumbnail->height <= 96);
  if (status != CelAccepted) {
    return status;
  }
  if (thumbnail && thumbnail->width && thumbnail->width <= 128 &&
      thumbnail->height && thumbnail->height <= 96) {
    size_t bytes = (size_t)thumbnail->width * thumbnail->height * 4;
    DWORD* copy = malloc(bytes);
    if (copy) {
      memcpy(copy, thumbnail->pixels, bytes);
      free(r->thumbnail);
      r->thumbnail = copy;
      r->thumb_w = thumbnail->width;
      r->thumb_h = thumbnail->height;
    }
  }
  HeapFree(GetProcessHeap(), 0, file);
  r->admitted = TRUE;
  r->size = size;
  r->preview_attempted = FALSE;
  changed(c);
  return CelAccepted;
}
static void WINAPI usage(DWORD id, unsigned* count, ULONGLONG* bytes) {
  Canvas* c = find_canvas(id);
  *count = 0;
  *bytes = 0;
  if (c) {
    for (CelRow* r = c->rows; r; r = r->next) {
      if (!r->removed && (r->admitted || r->prepared || r == c->primary)) {
        ++*count;
        *bytes += max(r->size, r->document_bytes) +
                  (ULONGLONG)r->width * r->height * 4 +
                  (ULONGLONG)r->thumb_w * r->thumb_h * 4;
      }
    }
  }
}
static DWORD WINAPI row_revision(DWORD id, const WCHAR* path) {
  Canvas* c = find_canvas(id);
  CelRow* r = c ? find_row(c, path) : NULL;
  return r ? r->paint_revision : 0;
}
static void* WINAPI render_reference(DWORD id, const WCHAR* path);
static DWORD WINAPI preload_before(DWORD id, const WCHAR* path,
                                   DWORD following) {
  Canvas* c = find_canvas(id);
  if (!c) {
    return 0;
  }
  CelRow* known = find_row(c, path);
  if (known) {
    return add_row(id, path, CelPreload);
  }
  DWORD cookie = add_row(id, path, CelPreload);
  if (!cookie || !following) {
    return cookie;
  }
  CelRow** to = &c->rows;
  while (*to && (*to)->cookie != following) {
    to = &(*to)->next;
  }
  if (!*to) {
    return cookie;
  }
  CelRow** from = to;
  while (*from && (*from)->cookie != cookie) {
    from = &(*from)->next;
  }
  if (*from && from != to) {
    CelRow* r = *from;
    *from = r->next;
    r->next = *to;
    *to = r;
  }
  return cookie;
}
static BOOL WINAPI get_row(DWORD id, unsigned index, RetasCanvasRow* out) {
  Canvas* c = find_canvas(id);
  if (!c || !out) {
    return FALSE;
  }
  for (CelRow* r = c->rows; r; r = r->next) {
    if (!r->removed && index-- == 0) {
      wcscpy(out->path, r->path);
      out->cookie = r->cookie;
      out->source = r->source;
      out->selected = r->selected;
      out->visible = r->visible;
      out->editable = r->prepared || r == c->primary;
      out->preview_ready = r->pixels || r->thumbnail;
      return TRUE;
    }
  }
  return FALSE;
}
static void WINAPI set_inspection(DWORD id, BOOL active) {
  Canvas* c = find_canvas(id);
  if (c && c->info.inspecting != active) {
    c->info.inspecting = active;
    if (!active && overlay && c->primary) {
      c->primary->visible = TRUE;
      refresh_canvas(c);
    }
    changed(c);
  }
}
static const RetasCelCanvas canvas_api = {
    active_info,    canvas_info, get_sequence,  add_row,
    select_row,     step_row,    unlink_source, loaded,
    accept_file,    usage,       row_revision,  render_reference,
    preload_before, get_row,     set_inspection};
