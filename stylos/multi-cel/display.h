#pragma once
#include <math.h>
#include <psapi.h>
#include <stdint.h>

#include "../canvas-light-table/light_table.h"
#include "session.h"
typedef void(CELCALL* DisposeObject)(void*, int);
typedef void(CELCALL* VoidMethod)(void*);
typedef int(CELCALL* QueryObject)(void*);
extern int try_native(void (*body)(void*), void*);
static void dispose(void* obj) {
  if (obj) {
    ((DisposeObject)(*(void***)obj)[0])(obj, 1);
  }
}
static void release_row(CelRow* r) {
  free(r->pixels);
  r->pixels = NULL;
  r->width = r->height = 0;
  dispose(r->prepared);
  r->prepared = NULL;
  r->painted_doc = NULL;
  r->document_bytes = 0;
  r->preview_attempted = FALSE;
}
static BYTE* live_doc(const WCHAR* path) {
  for (Canvas* c = canvases; c; c = c->next) {
    if (!c->switching && c->primary && !_wcsicmp(c->info.active, path)) {
      return cel_doc(cel_window(c->info.window));
    }
  }
  return NULL;
}
typedef struct {
  NativePath path;
  BYTE* doc;
  BOOL ok;
} LoadNative;
static void load_native(void* arg) {
  LoadNative* job = arg;
  typedef void*(__cdecl * New)(size_t);
  typedef BYTE*(CELCALL * Construct)(void*, int);
  typedef int(CELCALL * Open)(BYTE*, NativePath*);
  void* memory = ((New)(image + 0x35ab0a))(0x380);
  if (!memory) {
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return;
  }
  job->doc = ((Construct)(image + 0x3d0e0))(memory, 1);
  if (job->doc) {
    job->ok = ((Open)(*(void***)job->doc)[0x4c / 4])(job->doc, &job->path);
  }
}
static BOOL prepare_doc(CelRow* r) {
  if (r->prepared) {
    return TRUE;
  }
  LoadNative job = {0};
  if (!make_path(r->path, &job.path)) {
    return FALSE;
  }
  BOOL ok = try_native(load_native, &job) && job.ok;
  path_destroy(&job.path);
  if (ok) {
    r->prepared = job.doc;
  } else {
    dispose(job.doc);
  }
  return ok;
}
static SIZE_T process_bytes(void) {
  PROCESS_MEMORY_COUNTERS_EX p = {.cb = sizeof(p)};
  return GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&p,
                              sizeof(p))
             ? p.PrivateUsage
             : 0;
}
// The palette can describe an entire cut, while only a few editable native
// documents fit in the x86 address space. Rows and thumbnails outlive them.
static BOOL editor_headroom(void) {
  MEMORYSTATUSEX mem = {.dwLength = sizeof(mem)};
  return GlobalMemoryStatusEx(&mem) && mem.ullAvailVirtual >= (384ULL << 20) &&
         mem.ullAvailPageFile >= (192ULL << 20);
}
static BOOL document_room(const CelRow* target, BOOL making_room) {
  for (;;) {
    ULONGLONG bytes = 0;
    unsigned count = 0;
    for (Canvas* c = canvases; c; c = c->next) {
      for (CelRow* r = c->rows; r; r = r->next) {
        if (r->prepared) {
          ++count;
          bytes += max(r->document_bytes, 16u << 20);
        }
      }
    }
    // Keep room for the next decode and for undo/paint/exposure surfaces.
    if (bytes + (target ? (96ULL << 20) : 0) <= (256ULL << 20) &&
        count + (target != NULL) <= 8 && editor_headroom())
      return TRUE;
    if (!making_room)
      return FALSE;

    CelRow* oldest = NULL;
    for (Canvas* c = canvases; c; c = c->next) {
      for (CelRow* r = c->rows; r; r = r->next) {
        BYTE* doc = r->prepared;
        if (!doc || r == target || r == c->switch_target || r == c->primary ||
            (overlay && r->visible) || (r->source & CelLightTable) ||
            r->pending_reference || r->reference_job ||
            live_doc(r->path) == doc ||
            (oldest && oldest->last_document_use <= r->last_document_use))
          continue;
        if (*(BYTE***)doc != (BYTE**)(image + 0x5d85f4) ||
            ((QueryObject)(*(void***)doc)[14])(doc))
          continue;
        BYTE* history = *(BYTE**)(doc + 0x2a4);
        if (history && *(int*)(history + 0x24))
          continue;
        // An external replacement or deletion may leave this as the only
        // copy of a previously saved drawing.
        WIN32_FILE_ATTRIBUTE_DATA disk;
        if (GetFileAttributesExW(r->path, GetFileExInfoStandard, &disk) &&
            !(disk.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !CompareFileTime(&r->stamp, &disk.ftLastWriteTime))
          oldest = r;
      }
    }
    if (!oldest)
      return FALSE;
    BYTE* doc = oldest->prepared;
    oldest->prepared = NULL;
    oldest->painted_doc = NULL;
    oldest->preview_attempted = FALSE;
    oldest->document_bytes = 0;
    dispose(doc);
  }
}
static void trim_idle_documents(void) {
  document_room(NULL, TRUE);
}
static RetasCelAdmission prepare_admission(Canvas* c, CelRow* r,
                                           BOOL thumbnail_only_ok) {
  if (live_doc(r->path)) {
    return CelAccepted;
  }
  WIN32_FILE_ATTRIBUTE_DATA attr;
  if (!GetFileAttributesExW(r->path, GetFileExInfoStandard, &attr)) {
    return CelRejected;
  }
  if (CompareFileTime(&r->stamp, &attr.ftLastWriteTime)) {
    release_row(r);
  }
  r->stamp = attr.ftLastWriteTime;
  if (r->prepared) {
    return CelAccepted;
  }
  if (!document_room(r, !thumbnail_only_ok)) {
    if (thumbnail_only_ok)
      return CelAccepted;
    if (!editor_headroom())
      return CelOutOfMemory;
  }
  SIZE_T before = process_bytes();
  SetLastError(ERROR_SUCCESS);
  if (!prepare_doc(r)) {
    DWORD error = GetLastError();
    return error == ERROR_NOT_ENOUGH_MEMORY || error == ERROR_OUTOFMEMORY
               ? CelOutOfMemory
               : CelRejected;
  }
  SIZE_T after = process_bytes();
  r->document_bytes = after > before ? after - before : 0;
  r->last_document_use = GetTickCount64();
  return CelAccepted;
}
static BOOL switch_prepared(Canvas* c, CelRow* target) {
  BYTE* w = cel_window(c->info.window);
  BYTE* old = cel_doc(w);
  if (!old || live_doc(target->path))
    return switch_path(w, target->path, autosave);
  if (!autosave &&
      (!target->prepared || ((QueryObject)(*(void***)old)[14])(old))) {
    if (!editor_headroom()) {
      document_room(target, TRUE);
      if (!editor_headroom())
        return FALSE;
    }
    return switch_path(w, target->path, FALSE);
  }
  if (!target->prepared && prepare_admission(c, target, FALSE) != CelAccepted) {
    return FALSE;
  }
  WIN32_FILE_ATTRIBUTE_DATA attrs;
  if (!GetFileAttributesExW(target->path, GetFileExInfoStandard, &attrs) ||
      CompareFileTime(&target->stamp, &attrs.ftLastWriteTime)) {
    return switch_path(w, target->path, autosave);
  }
  NativePath path;
  if (!make_path(target->path, &path)) {
    return FALSE;
  }
  typedef int(CELCALL * Find)(void*, NativePath*);
  int index = ((Find)(image + 0x70ff0))(w, &path);
  path_destroy(&path);
  void** methods = *(void***)old;
  if (((QueryObject)methods[14])(old) &&
      !((int(CELCALL*)(void*, void*))methods[0x50 / 4])(old, NULL)) {
    return FALSE;
  }
  // The same handoff as the native sequence navigation. A document already
  // used by another window must be resolved by the host's normal sharing path.
  BYTE* app = *(BYTE**)(image + 0x7095c8);
  if (!app) {
    return FALSE;
  }
  NativePath lookup;
  if (!make_path(target->path, &lookup)) {
    return FALSE;
  }
  void* existing =
      ((void*(CELCALL*)(void*, void*, int))(*(void***)app)[0x40 / 4])(
          app, &lookup, 0);
  path_destroy(&lookup);
  if (existing) {
    return switch_path(w, target->path, TRUE);
  }
  // The native window shares a reference-counted sequence across sibling
  // views. Rebuild only this window's sequence on a cross-track handoff.
  int* new_count = NULL;
  if (index < 0) {
    new_count =
        ((void*(__cdecl*)(size_t))(image + 0x35ab0a))(sizeof(*new_count));
    if (!new_count) {
      return FALSE;
    }
    *new_count = 1;
  }
  BYTE* fresh = target->prepared;
  ((void(CELCALL*)(void*, void*))(image + 0x56e60))(*(void**)(w + 0xa0), fresh);
  if (!((QueryObject)(image + 0x31110))(w)) {
    CelRow* leaving = c->primary;
    if (leaving && !leaving->removed && !leaving->prepared &&
        !((QueryObject)methods[14])(old)) {
      WIN32_FILE_ATTRIBUTE_DATA saved;
      if (GetFileAttributesExW(leaving->path, GetFileExInfoStandard, &saved)) {
        leaving->stamp = saved.ftLastWriteTime;
        leaving->prepared = old;
        leaving->last_document_use=GetTickCount64();
      }
    }
    if (!leaving || leaving->prepared != old) {
      ((void(__cdecl*)(void*))(image + 0x49af0))(w + 0x98);
    }
  }
  *(BYTE**)(w + 0x98) = fresh;
  target->prepared = NULL;
  if (new_count) {
    int* old_count = *(int**)(w + 0xa8);
    if (old_count && *old_count == 1) {
      ((void(CELCALL*)(void*))(image + 0x52360))(*(void**)(w + 0xa4));
      ((void(__cdecl*)(void*))(image + 0x49af0))(w + 0xa4);
      ((void(__cdecl*)(void*))(image + 0x70e40))(w + 0xa8);
    } else if (old_count) {
      --*old_count;
      *(void**)(w + 0xa4) = NULL;
      *(void**)(w + 0xa8) = NULL;
    }
    ((void(CELCALL*)(void*))(image + 0x6e140))(w);
    *(int**)(w + 0xa8) = new_count;
  } else {
    *(int*)(w + 0xac) = index;
  }
  ((void(CELCALL*)(void*, int, int, int))(image + 0x20f80))(app, 1, 0, 0);
  return TRUE;
}
typedef struct {
  DWORD flags, pad;
  double sx, sy;
  DWORD options[3];
} PreviewRequest;
typedef struct {
  BYTE* doc;
  void* surface;
  DWORD* pixels;
  int w, h;
  BOOL ok, small;
} PaintJob;
static void render_pixels(void* arg) {
  PaintJob* job = arg;
  HMODULE cmn = GetModuleHandleW(L"rcwCmn.dll");
  typedef void(CELCALL * Cursor)(void*, int, int);
  typedef void(CELCALL * Lock)(void*, int, int, int);
  Cursor move =
      (Cursor)GetProcAddress(cmn, "?MoveCursor@RCVOffscreen@@QAEXHH@Z");
  Lock lock = (Lock)GetProcAddress(cmn, "?Lock@RCVOffscreen@@QAEXHHH@Z");
  VoidMethod unlock =
      (VoidMethod)GetProcAddress(cmn, "?Unlock@RCVOffscreen@@QAEXXZ");
  QueryObject width =
      (QueryObject)GetProcAddress(cmn, "?GetWidth@RCVOffscreen@@QBEHXZ");
  QueryObject height =
      (QueryObject)GetProcAddress(cmn, "?GetHeight@RCVOffscreen@@QBEHXZ");
  if (!move || !lock || !unlock || !width || !height) {
    return;
  }
  // Render the transparent drawing surface just as a native light-table row
  // does.
  PreviewRequest req = {.flags = 1, .sx = 1, .sy = 1};
  if (!job->surface)
    job->surface = ((void*(CELCALL*)(void*, PreviewRequest*))(image + 0x40a10))(
        job->doc, &req);
  if (!job->surface) {
    return;
  }
  int w = job->w = width(job->surface), h = job->h = height(job->surface);
  if (w < 1 || h < 1 || (size_t)w > SIZE_MAX / 4 / (size_t)h) {
    return;
  }
  if (job->small) {
    job->w = min(64, w);
    job->h = max(1, MulDiv(h, job->w, w));
    if (job->h > 64) {
      job->h = 64;
      job->w = max(1, MulDiv(w, 64, h));
    }
  }
  DWORD* pixels = job->pixels = calloc((size_t)job->w * job->h, 4);
  if (!pixels) {
    return;
  }
  typedef int(CELCALL * Present)(void*, int, int);
  Present present = (Present)GetProcAddress(
      cmn, "?IsCreatedBlockByIndex@RCVOffscreen@@QAEHHH@Z");
  QueryObject color = (*(void***)job->surface)[0x68 / 4];
  lock(job->surface, 0, 0, 0);
  if (job->small) {
    for (int y = 0; y < job->h; ++y) {
      for (int x = 0; x < job->w; ++x) {
        move(job->surface, x * w / job->w, y * h / job->h);
        DWORD p = color(job->surface);
        pixels[y * job->w + x] =
            (p & 0xff00ff00) | ((p & 255) << 16) | ((p >> 16) & 255);
      }
    }
    unlock(job->surface);
    job->ok = TRUE;
    return;
  }
  void* rgba32 = GetProcAddress(cmn, "??_7RCVOffscreen32Bit@@6B@");
  for (int ty = 0; ty < h; ty += 256) {
    for (int tx = 0; tx < w; tx += 256) {
      if (present && !present(job->surface, tx / 256, ty / 256)) {
        continue;
      }
      for (int y = ty; y < min(h, ty + 256); ++y) {
        if (*(void**)job->surface == rgba32) {
          move(job->surface, tx, y);
          const BYTE* src = *(BYTE**)((BYTE*)job->surface + 0x6c);
          if (src) {
            memcpy(pixels + (size_t)y * w + tx, src, 4u * min(256, w - tx));
          }
          continue;
        }
        for (int x = tx; x < min(w, tx + 256); ++x) {
          move(job->surface, x, y);
          DWORD p = color(job->surface);
          pixels[(size_t)y * w + x] =
              (p & 0xff00ff00) | ((p & 255) << 16) | ((p >> 16) & 255);
        }
      }
    }
  }
  unlock(job->surface);
  job->ok = TRUE;
}
static void refresh_canvas(Canvas* c) {
  BYTE* win = cel_window(c->info.window);
  BYTE* view = win ? *(BYTE**)(win + 0xa0) : NULL;
  if (view) {
    ((void(CELCALL*)(void*, int, int))(*(void***)view)[0x1c / 4])(view, 0x10,
                                                                  0);
  }
  InvalidateRect(c->info.window, NULL, FALSE);
}
static void discard_display_pixels(CelRow* r) {
  if (!r->pixels)
    return;
  // Keep a palette thumbnail even if this row was first drawn at full size.
  int w = min(r->width, 64), h = max(1, MulDiv(r->height, w, r->width));
  if (h > 64) {
    h = 64;
    w = max(1, MulDiv(r->width, h, r->height));
  }
  DWORD* thumb = malloc((size_t)w * h * sizeof(*thumb));
  if (thumb) {
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
        thumb[y * w + x] = r->pixels[(size_t)(y * r->height / h) * r->width +
                                     x * r->width / w];
    free(r->thumbnail);
    r->thumbnail = thumb;
    r->thumb_w = w;
    r->thumb_h = h;
  }
  free(r->pixels);
  r->pixels = NULL;
  r->width = r->height = 0;
}
static void refresh_displays(void) {
  if (GetCapture() || (GetQueueStatus(QS_INPUT) >> 16)) {
    return;
  }
  for (Canvas* c = canvases; c; c = c->next) {
    if (c->switching || c->info.inspecting ||
        GetTickCount() - c->last_input < 100) {
      continue;
    }
    BOOL composite = FALSE;
    for (CelRow* r = c->rows; overlay && r; r = r->next) {
      if (r != c->primary && !r->removed && r->visible &&
          !(r->source & CelLightTable) && !(hide_registered && r->registered)) {
        composite = TRUE;
        break;
      }
    }
    for (CelRow* r = c->rows; r; r = r->next) {
      if (r->removed || r->pending_reference) {
        continue;
      }
      BYTE* doc = live_doc(r->path);
      BOOL full = composite && r->visible && !(r->source & CelLightTable);
      if (!full && !(r->source & CelLightTable))
        discard_display_pixels(r);
      if (!doc && !full && r->thumbnail && !(r->source & CelLightTable)) {
        continue;
      }
      DWORD generation = 0;
      if (doc) {
        for (Canvas* owner = canvases; owner; owner = owner->next) {
          if (owner->primary && !_wcsicmp(owner->info.active, r->path)) {
            generation += owner->stroke_revision;
          }
        }
      }
      WIN32_FILE_ATTRIBUTE_DATA attr;
      BOOL exists = GetFileAttributesExW(r->path, GetFileExInfoStandard, &attr);
      // A clean reference already has native pixels and a film thumbnail.
      // Reopen its editable document on selection or an external file change.
      if ((r->source & CelLightTable) && r->fresh_reference &&
          (!doc || !((QueryObject)(*(void***)doc)[14])(doc)) &&
          (r->pixels || r->thumbnail) && exists &&
          !CompareFileTime(&r->reference_stamp, &attr.ftLastWriteTime) &&
          r->reference_revision == r->paint_revision)
        continue;
      if (exists && CompareFileTime(&r->stamp, &attr.ftLastWriteTime)) {
        release_row(r);
        r->stamp = attr.ftLastWriteTime;
      }
      if (!doc && !r->prepared && !r->preview_attempted && exists &&
          (r->admitted || (r->source & (CelManual | CelLightTable)))) {
        prepare_admission(c,r,FALSE);
      }
      if (!doc && r->thumbnail && (!overlay || !r->visible) &&
          !(r->source & CelLightTable)) {
        continue;
      }
      if (!doc) {
        doc = r->prepared;
      }
      if (!doc) {
        r->preview_attempted = TRUE;
        continue;
      }
      BYTE* history = *(BYTE**)(doc + 0x2a4);
      int cursor = history ? *(int*)(history + 0x28) : 0;
      void* item = history && cursor > 0 && cursor <= *(int*)(history + 0x24)
                       ? (*(void***)(history + 0xc))[cursor - 1]
                       : NULL;
      if ((!full || r->pixels) && r->preview_attempted &&
          r->painted_doc == doc && r->cursor == cursor &&
          r->history_item == item && generation == r->live_version) {
        continue;
      }
      PaintJob job = {.doc = doc, .small = !full};
      BOOL ok = try_native(render_pixels, &job) && job.ok;
      dispose(job.surface);
      if (ok && job.small) {
        free(r->thumbnail);
        r->thumbnail = job.pixels;
        r->thumb_w = job.w;
        r->thumb_h = job.h;
        free(r->pixels);
        r->pixels = NULL;
        r->width = r->height = 0;
      } else if (ok) {
        free(r->pixels);
        r->pixels = job.pixels;
        r->width = job.w;
        r->height = job.h;
      } else {
        free(job.pixels);
      }
      r->preview_attempted = TRUE;
      r->painted_doc = doc;
      r->cursor = cursor;
      r->history_item = item;
      r->live_version = generation;
      ++r->paint_revision;
      changed(c);
      if (full) {
        refresh_canvas(c);
      }
      return;  // Yield to pen input between documents.
    }
  }
}
static void* WINAPI render_with_dpi(DWORD id, const WCHAR* path, double* dpi) {
  Canvas* c = find_canvas(id);
  CelRow* r = c ? find_row(c, path) : NULL;
  if (!r || r->removed) {
    return NULL;
  }
  BYTE* doc = live_doc(path);
  if (!doc) {
    doc = r->prepared;
  }
  if(!doc && r->admitted && prepare_admission(c,r,FALSE)==CelAccepted)doc=r->prepared;
  if (!doc) {
    return NULL;
  }
  PreviewRequest req = {.flags = 1, .sx = 1, .sy = 1};
  if (dpi) {
    *dpi = *(double*)(doc + 0x88);
  }
  return ((void*(CELCALL*)(void*, PreviewRequest*))(image + 0x40a10))(doc,
                                                                      &req);
}
static void* WINAPI render_reference(DWORD id, const WCHAR* path) {
  return render_with_dpi(id, path, NULL);
}
static void draw_thumb(HDC dc, CelRow* r, RECT box) {
  DWORD* source = r->pixels ? r->pixels : r->thumbnail;
  int sw = r->pixels ? r->width : r->thumb_w,
      sh = r->pixels ? r->height : r->thumb_h;
  if (!source || !sw || !sh) {
    return;
  }
  int w = min(40, box.right - box.left - 2),
      limit = min(34, box.bottom - box.top - 2);
  if (w < 1 || limit < 1) {
    return;
  }
  int h = max(1, MulDiv(sh, w, sw));
  if (h > limit) {
    h = limit;
    w = max(1, MulDiv(sw, h, sh));
  }
  int x = (box.left + box.right - w) / 2, y = (box.top + box.bottom - h) / 2;
  DWORD bits[40 * 34];
  for (int j = 0; j < h; ++j) {
    for (int i = 0; i < w; ++i) {
      DWORD p = source[(size_t)(j * sh / h) * sw + i * sw / w], a = p >> 24,
            out = 0;
      for (int k = 0; k < 24; k += 8) {
        out |= ((((p >> k) & 255) * a + 255 * (255 - a)) / 255) << k;
      }
      bits[j * w + i] = out;
    }
  }
  BITMAPINFO bi = {
      .bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB}};
  StretchDIBits(dc, x, y, w, h, 0, 0, w, h, bits, &bi, DIB_RGB_COLORS, SRCCOPY);
}
typedef struct {
  BYTE head[12];
  BYTE* data;
  int w, h, bpp, pitch;
} Tile;
static int at(const BYTE* v, int offset) {
  return *(const int*)(v + offset);
}
static void palette_tile(BYTE* view, void* bitmap, void* src,
                                RECT* buffer, RECT* updated) {
  if (!overlay || !view || !bitmap || !buffer || !updated) {
    return;
  }
  Canvas* c = NULL;
  for (Canvas* e = canvases; e; e = e->next) {
    BYTE* w = cel_window(e->info.window);
    if (w && *(BYTE**)(w + 0xa0) == view) {
      c = e;
      break;
    }
  }
  Tile* tile = bitmap;
  int scale = at(view, 0x290);
  if (!c || c->info.inspecting || c->switching || scale <= 0 || !tile->data ||
      tile->bpp != 32) {
    return;
  }
  RECT bounds = {0, 0, tile->w, tile->h}, area;
  if (!IntersectRect(&area, updated, &bounds)) {
    return;
  }
  if (!c->primary) {
    return;
  }
  CelRow* visible = NULL;
  CelRow** tail = &visible;
  BOOL need = !c->primary->visible;
  for (CelRow* r = c->rows; r; r = r->next) {
    if (r->removed || !r->pixels || !r->visible ||
        (r != c->primary &&
         ((r->source & CelLightTable) || (hide_registered && r->registered)))) {
      continue;
    }
    *tail = r;
    tail = &r->draw_next;
    if (r != c->primary) {
      need = TRUE;
    }
  }
  *tail = NULL;
  if (!need) {
    return;
  }
  // The native canvas keeps the paper/ink tile and the transformed light-table
  // bitmap separately. Recreate its empty-paper pixel, including alpha, so
  // hiding the editing cel leaves no ink in the tile at fractional zoom.
  DWORD paper = at(view, 0x408) ? 0xffffffff : 0x00ffffff;
  DWORD color;
  if (!c->primary->visible &&
      ((int(CELCALL*)(void*, DWORD*))(image + 0x5f4a0))(view, &color)) {
    paper =
        (color & 0xff00ff00) | ((color & 255) << 16) | ((color >> 16) & 255);
  }
  double left =
      area.left + buffer->left + .5 + at(view, 0x308) - at(view, 0x2c4);
  double top = area.top + buffer->top + .5 + at(view, 0x30c) - at(view, 0x2c8);
  double xx = at(view, 0x2dc), xy = at(view, 0x2e0);
  double yx = at(view, 0x2e4), yy = at(view, 0x2e8);
  double ox = at(view, 0x2fc), oy = at(view, 0x300);
  double inv = 1.0 / scale;
  for (int y = area.top; y < area.bottom; ++y) {
    double dy = top + (y - area.top);
    double px = (left * xx + dy * xy + ox) * inv,
           py = (left * yx + dy * yy + oy) * inv;
    for (int x = area.left; x < area.right;
         ++x, px += xx * inv, py += yx * inv) {
      int sx = (int)floor(px), sy = (int)floor(py);
      if (sx < 0 || sy < 0) {
        continue;
      }
      BYTE* dst = tile->data + (size_t)y * tile->pitch + 4 * x;
      CelRow* active = c->primary;
      if (!active->visible) {
        if (src && (sx >= at(src, 12) || sy >= at(src, 16))) {
          continue;
        }
        memcpy(dst, &paper, 4);
      }
      DWORD sample =
          (active->pixels && sx < active->width && sy < active->height)
              ? active->pixels[(size_t)sy * active->width + sx]
              : 0;
      unsigned active_alpha = sample >> 24;
      unsigned accum[3] = {0}, trans = 255;
      // Rows are displayed top first. Preserve the native drawing and its
      // antialiasing when it is the only visible contribution at this pixel.
      BOOL other = FALSE;
      for (CelRow* r = visible; r && trans; r = r->draw_next) {
        if (sx >= r->width || sy >= r->height) {
          continue;
        }
        DWORD px = r->pixels[(size_t)sy * r->width + sx];
        unsigned coverage = ((px >> 24) * trans + 127) / 255;
        if (!coverage) {
          continue;
        }
        if (r != active) {
          other = TRUE;
        }
        for (int k = 0; k < 3; ++k) {
          accum[k] += coverage * ((px >> (8 * k)) & 255);
        }
        trans -= coverage;
      }
      if (!active->visible) {
        dst[3] = 255 - (trans * (255 - (paper >> 24)) + 127) / 255;
      }
      if (!other && active->visible) {
        continue;
      }
      for (int k = 0; k < 3; ++k) {
        int native_background = active->visible ? 255 : dst[k];
        if (active->visible && active_alpha < 255) {
          int behind = (255 * dst[k] -
                        (int)(active_alpha * ((sample >> (8 * k)) & 255))) /
                       (int)(255 - active_alpha);
          native_background = max(0, min(255, behind));
        }
        dst[k] = (BYTE)((accum[k] + trans * native_background + 127) / 255);
      }
    }
  }
}



// One timeline owns the frame composite. Keep temporary drawing surfaces
// separate from palette visibility, native light-table rows and editable
// documents.
typedef struct {
  RetasOnion style;
  BYTE* mask;
  DWORD* pixels;
  BOOL registered;
  int width, height;
  FILETIME stamp;
  DWORD revision;
} OnionImage;
enum { MaxTimelineLayers = 120 };
static OnionImage onions[MaxTimelineLayers];
static BOOL hide_timeline_current;
static unsigned onion_count;
static DWORD onion_owner;
static BOOL on_table(Canvas* c, const WCHAR* path) {
  CelRow* r = find_row(c, path);
  if (r && (r->source & CelLightTable))
    return TRUE;
  BYTE* set = current_set(c->info.window);
  int n = set ? *(int*)(set + 0x34) : 0;
  for (int i = 0; i < n; ++i) {
    WCHAR name[MAX_PATH];
    BYTE* row = (*(BYTE***)(set + 0x1c))[i];
    if (row && light_path(row, name) && !_wcsicmp(name, path))
      return TRUE;
  }
  return FALSE;
}
static BOOL WINAPI timeline_on_table(DWORD id, const WCHAR* path) {
  Canvas* c = find_canvas(id);
  return c && on_table(c, path);
}
static void load_timeline_image(Canvas* c, const WCHAR* path, BOOL drawing,
                                OnionImage* dest) {
  CelRow temp = {0};
  wcscpy(temp.path, path);
  PaintJob job = {.doc = live_doc(path)};
  CelRow* r = find_row(c, path);
  if (!job.doc && r)
    job.doc = r->prepared;
  if (!job.doc && prepare_doc(&temp))
    job.doc = temp.prepared;
  if (job.doc && try_native(render_pixels, &job) && job.ok) {
    size_t n = (size_t)job.w * job.h;
    if (drawing) {
      dest->pixels = job.pixels;
      job.pixels = NULL;
      dest->width = job.w;
      dest->height = job.h;
    } else
      dest->mask = malloc(n);
    if (dest->mask) {
      for (size_t k = 0; k < n; ++k)
        dest->mask[k] = job.pixels[k] >> 24;
      dest->width = job.w;
      dest->height = job.h;
    }
  }
  free(job.pixels);
  dispose(job.surface);
  dispose(temp.prepared);
}
typedef struct CachedMask {
  struct CachedMask* next;
  OnionImage image;
} CachedMask;
static CachedMask* masks;
static size_t mask_bytes, mask_budget;
static DWORD cache_canvas;
static void WINAPI cache_limit(DWORD canvas, unsigned mib) {
  size_t limit = (size_t)min(mib, 256) << 20;
  if (canvas != cache_canvas || mask_bytes > limit) {
    while (masks) {
      CachedMask* next = masks->next;
      free(masks->image.mask);
      free(masks);
      masks = next;
    }
    mask_bytes = 0;
  }
  cache_canvas = canvas;
  mask_budget = limit;
}
static CachedMask** find_mask(const WCHAR* path) {
  CachedMask** link = &masks;
  while (*link && _wcsicmp((*link)->image.style.path, path))
    link = &(*link)->next;
  return link;
}
static BOOL remember_mask(OnionImage* image) {
  size_t bytes = (size_t)image->width * image->height;
  if (!image->mask || bytes > mask_budget - mask_bytes ||
      *find_mask(image->style.path))
    return FALSE;
  CachedMask* item = malloc(sizeof(*item));
  if (!item)
    return FALSE;
  item->image = *image;
  image->mask = NULL;
  item->next = masks;
  masks = item;
  mask_bytes += bytes;
  return TRUE;
}
static BOOL WINAPI warm_mask(DWORD id, const WCHAR* path) {
  Canvas* c = find_canvas(id);
  if (!c || !mask_budget || cache_canvas != id || GetCapture() ||
      c->switching || c->info.inspecting)
    return FALSE;
  if (*find_mask(path) || on_table(c, path))
    return TRUE;
  for (unsigned i = 0; i < onion_count; ++i)
    if (onions[i].mask && !_wcsicmp(onions[i].style.path, path))
      return TRUE;
  WIN32_FILE_ATTRIBUTE_DATA attr;
  if (!GetFileAttributesExW(path, GetFileExInfoStandard, &attr))
    return TRUE;
  OnionImage image = {0};
  load_timeline_image(c, path, FALSE, &image);
  if (!image.mask)
    return TRUE;
  wcscpy(image.style.path, path);
  image.stamp = attr.ftLastWriteTime;
  image.revision = row_revision(id, path);
  BOOL stored = remember_mask(&image);
  free(image.mask);
  return stored;
}
static void WINAPI set_onions(DWORD id, const RetasOnion* list, unsigned count,
                              BOOL hide_current) {
  Canvas* c = find_canvas(id);
  if (!count && !onion_count && hide_current == hide_timeline_current &&
      (!hide_current || id == onion_owner))
    return;
  static OnionImage next[MaxTimelineLayers];
  memset(next, 0, sizeof(next));
  unsigned used = 0;
  for (unsigned i = 0; c && i < min(count, MaxTimelineLayers); ++i) {
    const WCHAR* path = list[i].path;
    if (!*path || (!hide_current && !_wcsicmp(path, c->info.active)))
      continue;
    WIN32_FILE_ATTRIBUTE_DATA attr;
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &attr))
      continue;
    DWORD rev = row_revision(id, path);
    OnionImage* dest = next + used;
    for (unsigned j = 0; j < onion_count; ++j) {
      OnionImage* old = onions + j;
      if (onion_owner == id && (old->mask || old->pixels) &&
          old->style.drawing == list[i].drawing &&
          !_wcsicmp(old->style.path, path) &&
          !CompareFileTime(&old->stamp, &attr.ftLastWriteTime) &&
          old->revision == rev) {
        *dest = *old;
        old->mask = NULL;
        old->pixels = NULL;
        break;
      }
    }
    if (!list[i].drawing && !dest->mask && mask_budget) {
      CachedMask** link = find_mask(path);
      if (*link) {
        CachedMask* item = *link;
        *link = item->next;
        mask_bytes -= (size_t)item->image.width * item->image.height;
        if (item->image.revision == rev &&
            !CompareFileTime(&item->image.stamp, &attr.ftLastWriteTime))
          *dest = item->image;
        else
          free(item->image.mask);
        free(item);
      }
    }
    if (!dest->mask && !dest->pixels) {
      load_timeline_image(c, path, list[i].drawing, dest);
    }
    if (dest->mask || dest->pixels) {
      dest->registered = !list[i].drawing && on_table(c, path);
      dest->style = list[i];
      dest->stamp = attr.ftLastWriteTime;
      dest->revision = rev;
      ++used;
    }
  }
  for (unsigned j = 0; j < onion_count; ++j) {
    if (id && cache_canvas == id && mask_budget)
      remember_mask(onions + j);
    free(onions[j].mask);
    free(onions[j].pixels);

}
  Canvas* old = find_canvas(onion_owner);
  memcpy(onions, next, sizeof(next));
  onion_count = used;
  hide_timeline_current = hide_current;
  onion_owner = used || hide_current ? id : 0;
  if (old && old != c)
    refresh_canvas(old);
  if (c)
    refresh_canvas(c);
}
static const RetasTimelineCanvas timeline_canvas = {
    install_timeline_step, set_onions, cache_limit, warm_mask};
static struct {
  DWORD owner;
  int width, height;
  const DWORD *below, *above, *onion;
} exposure;
static void WINAPI set_exposure(DWORD owner, int width, int height,
                                const DWORD* below, const DWORD* above,
                                const DWORD* onion) {
  if(!below && !above && !onion && !exposure.owner)return;
  DWORD previous = exposure.owner;
  exposure.owner = (below || above || onion) ? owner : 0;
  exposure.width = width;
  exposure.height = height;
  exposure.below = below;
  exposure.above = above;
  exposure.onion = onion;
  Canvas* c = find_canvas(owner ? owner : previous);
  if (c && !c->repaint_pending)
    c->repaint_pending =
        PostMessageW(c->info.window, repaint_message, c->info.id, 0);
}
static void WINAPI display_tile(BYTE* view, void* bitmap, void* src,
                                RECT* buffer, RECT* updated) {
  palette_tile(view, bitmap, src, buffer, updated);
  Canvas* c = find_canvas(onion_owner ? onion_owner : exposure.owner);
  if (!c || c->switching || c->info.inspecting || !view || !bitmap || !buffer ||
      !updated)
    return;
  BYTE* win = cel_window(c->info.window);
  if (!win || *(BYTE**)(win + 0xa0) != view)
    return;
  Tile* tile = bitmap;
  RECT bounds = {0, 0, tile->w, tile->h}, area;
  int scale = at(view, 0x290);
  if (scale <= 0 || !tile->data || tile->bpp != 32 ||
      !IntersectRect(&area, updated, &bounds))
    return;
  if (hide_timeline_current) {
    for (int y = area.top; y < area.bottom; ++y)
      memset(tile->data + (size_t)y * tile->pitch + 4 * area.left, 255,
             4 * (area.right - area.left));
  }
  if (exposure.owner == c->info.id) {
    for (int y = area.top; y < area.bottom; ++y) {
      double dy = y + buffer->top + .5 + at(view, 0x30c) - at(view, 0x2c8);
      double dx =
          area.left + buffer->left + .5 + at(view, 0x308) - at(view, 0x2c4);
      double px = dx * at(view, 0x2dc) + dy * at(view, 0x2e0) + at(view, 0x2fc);
      double py = dx * at(view, 0x2e4) + dy * at(view, 0x2e8) + at(view, 0x300);
      for (int x = area.left; x < area.right;
           ++x, px += at(view, 0x2dc), py += at(view, 0x2e4)) {
        int sx = (int)floor(px / scale), sy = (int)floor(py / scale);
        if ((unsigned)sx >= (unsigned)exposure.width ||
            (unsigned)sy >= (unsigned)exposure.height)
          continue;
        size_t offset = (size_t)sy * exposure.width + sx;
        DWORD lower = exposure.below ? exposure.below[offset] : 0xffffff;
        DWORD upper = exposure.above ? exposure.above[offset] : 0;
        DWORD tint = exposure.onion ? exposure.onion[offset] : 0xffffff;
        BYTE* dst = tile->data + (size_t)y * tile->pitch + 4 * x;
        for (unsigned k = 0; k < 3; ++k) {
          unsigned base = dst[k] * ((lower >> (8 * k)) & 255) / 255;
          unsigned a = upper >> 24;
          dst[k] = a ? max(0, (int)((upper >> (8 * k)) & 255) -
                                  (int)(((255 - a) * (255 - base)) >> 8))
                     : base;
          dst[k] = dst[k] * ((tint >> (8 * k)) & 255) / 255;
        }
      }
    }
  }
  for (unsigned i = 0; i < onion_count; ++i) {
    OnionImage* o = onions + i;
    if (o->registered)
      continue;
    for (int y = area.top; y < area.bottom; ++y) {
      double dy = y + buffer->top + .5 + at(view, 0x30c) - at(view, 0x2c8);
      double dx =
          area.left + buffer->left + .5 + at(view, 0x308) - at(view, 0x2c4);
      double px = dx * at(view, 0x2dc) + dy * at(view, 0x2e0) + at(view, 0x2fc);
      double py = dx * at(view, 0x2e4) + dy * at(view, 0x2e8) + at(view, 0x300);
      for (int x = area.left; x < area.right;
           ++x, px += at(view, 0x2dc), py += at(view, 0x2e4)) {
        int sx = (int)floor(px / scale), sy = (int)floor(py / scale);
        if ((unsigned)sx >= (unsigned)o->width ||
            (unsigned)sy >= (unsigned)o->height)
          continue;
        size_t pos = (size_t)sy * o->width + sx;
        DWORD sample = o->pixels ? o->pixels[pos] : ((DWORD)o->mask[pos] << 24);
        DWORD color = o->style.drawing ? sample : o->style.rgb;
        unsigned a = sample >> 24;
        if (!o->style.drawing)
          a = a * o->style.opacity / 255;
        if (!a)
          continue;
        BYTE* p = tile->data + (size_t)y * tile->pitch + 4 * x;
        for (unsigned k = 0; k < 3; ++k) {
          unsigned tint = (color >> (8 * k)) & 255;
          if (o->style.above) {
            p[k] = (BYTE)((p[k] * (255 - a) + tint * a + 127) / 255);
            continue;
          }
          p[k] = (BYTE)(p[k] * (255 * 255 - a * (255 - tint)) / (255 * 255));
        }
      }
    }
  }
}
// The two 1:1 draw branches bypass the bridge's scale/rotation callbacks.
static int CELCALL unscaled_tile(BYTE* view, void* dst, void* src, void* origin,
                                 RECT* buffer, RECT* input, RECT* output) {
  typedef int(CELCALL * Draw)(BYTE*, void*, void*, void*, RECT*, RECT*, RECT*);
  int ok =
      ((Draw)(image + 0x62200))(view, dst, src, origin, buffer, input, output);
  if (ok) {
    display_tile(view, dst, src, buffer, output);
  }
  return ok;
}
static void update_registered(Canvas* c) {
  if (c->info.id == onion_owner) {
    BOOL dirty = FALSE;
    for (unsigned i = 0; i < onion_count; ++i) {
      if (onions[i].style.drawing)
        continue;
      BOOL registered = on_table(c, onions[i].style.path);
      if (registered != onions[i].registered) {
        onions[i].registered = registered;
        dirty = TRUE;
      }
    }
    if (dirty)
      refresh_canvas(c);
  }
  if (!overlay || !hide_registered) {
    return;
  }
  BYTE* set = current_set(c->info.window);
  int n = set ? *(int*)(set + 0x34) : 0;
  for (CelRow* r = c->rows; r; r = r->next) {
    if (r->removed || (r->source & CelLightTable)) {
      continue;
    }
    BOOL match = FALSE;
    for (int i = 0; i < n && !match; ++i) {
      WCHAR path[MAX_PATH];
      BYTE* row = (*(BYTE***)(set + 0x1c))[i];
      match = row && light_path(row, path) && !_wcsicmp(path, r->path);
    }
    if (r->registered != match) {
      r->registered = match;
      refresh_canvas(c);
    }
  }
}
