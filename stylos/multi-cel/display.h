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
static RetasCelAdmission prepare_admission(Canvas* c, CelRow* r) {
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
  return CelAccepted;
}
static BOOL switch_prepared(Canvas* c, CelRow* target) {
  BYTE* w = cel_window(c->info.window);
  BYTE* old = cel_doc(w);
  if (!old || !autosave || live_doc(target->path)) {
    return switch_path(w, target->path, autosave);
  }
  if (!target->prepared && prepare_admission(c, target) != CelAccepted) {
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
static void refresh_displays(void) {
  if (GetCapture() || (GetQueueStatus(QS_INPUT) >> 16)) {
    return;
  }
  for (Canvas* c = canvases; c; c = c->next) {
    if (c->switching || c->info.inspecting ||
        GetTickCount() - c->last_input < 100) {
      continue;
    }
    for (CelRow* r = c->rows; r; r = r->next) {
      if (r->removed || r->pending_reference) {
        continue;
      }
      BYTE* doc = live_doc(r->path);
      BOOL full = overlay && (r->visible || r == c->primary) &&
                  !(r->source & CelLightTable);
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
        prepare_doc(r);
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
static void WINAPI display_tile(BYTE* view, void* bitmap, void* src,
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
