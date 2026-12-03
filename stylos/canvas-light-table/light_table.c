#define UNICODE
#include "light_table.h"

#include <stdlib.h>

#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/plugin.h"
#include "../multi-cel/preferences.h"
static const RetasCelCanvas* api;
static RetasCelSurface cel_surface;
static RetasReferenceStatus reference_status;
typedef struct Member {
  struct Member* next;
  WCHAR path[MAX_PATH];
  BOOL seen;
  FILETIME stamp;
  DWORD revision;
  BYTE* native_row;
} Member;
typedef struct Group {
  struct Group* next;
  DWORD id;
  Member* members;
} Group;
static Group* groups;
static DWORD neighbor_mode;
static RetasLoadReferenceNeighbors load_neighbors;
static HWND WINAPI settings(HWND parent, RECT area) {
  HWND page = page_window(parent, area);
  setting_control(page, L"STATIC", L"登记参考张时，同轨其他胶片", 0, 0, 8, 8,
                  280, 22);
  HWND box =
      setting_control(page, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP,
                      101, 8, 34, 240, 120);
  const WCHAR* names[] = {L"不加载（默认）", L"加载到胶片组",
                          L"加载到透光台组"};
  for (int i = 0; i < 3; ++i)
    SendMessageW(box, CB_ADDSTRING, 0, (LPARAM)names[i]);
  SendMessageW(box, CB_SETCURSEL, neighbor_mode, 0);
  return page;
}
static void WINAPI accept_settings(HWND page) {
  DWORD index = (DWORD)SendDlgItemMessageW(page, 101, CB_GETCURSEL, 0, 0);
  if (index <= LightNeighbors && pref_set(L"ReferenceNeighbors", index))
    neighbor_mode = index;
}
static BOOL WINAPI inspect_row(DWORD id, int index, RetasLightCel* cel) {
  RetasCanvasInfo info;
  if (!api->info(id, &info) || index < 0 || !cel) {
    return FALSE;
  }
  BYTE* set = current_set(info.window);
  if (!set || index >= *(int*)(set + 0x34)) {
    return FALSE;
  }
  BYTE* r = (*(BYTE***)(set + 0x1c))[index];
  if (!r || !light_path(r, cel->path)) {
    return FALSE;
  }
  typedef double(CELCALL * Length)(void*, int);
  Length length = (Length)GetProcAddress(GetModuleHandleW(L"rcwCmn.dll"),
                                         "?GetAs@RCLength@@QBENH@Z");
  if (!length) {
    return FALSE;
  }
  cel->scale = *(int*)(r + 0x98);
  cel->angle = *(int*)(r + 0x9c);
  cel->flags = *(int*)(r + 0xa4);
  cel->x = length(r + 0x68, 1);
  cel->y = length(r + 0x80, 1);
  cel->dpi = *(double*)(r + 0x60);
  return TRUE;
}
static const RetasCanvasLightTable light_api = {inspect_row};
static void clear_absent(Group* g) {
  Member** link = &g->members;
  while (*link) {
    Member* m = *link;
    if (m->seen) {
      m->seen = FALSE;
      link = &m->next;
    } else {
      *link = m->next;
      Member* remaining = g->members;
      while (remaining && _wcsicmp(remaining->path, m->path)) {
        remaining = remaining->next;
      }
      if (!remaining) {
        api->unlink_source(g->id, m->path, CelLightTable);
      }
      free(m);
    }
  }
}
static Group* group_for(DWORD id) {
  Group* g = groups;
  while (g && g->id != id) {
    g = g->next;
  }
  if (!g) {
    g = calloc(1, sizeof(*g));
    if (!g) {
      return NULL;
    }
    g->id = id;
    g->next = groups;
    groups = g;
  }
  return g;
}
static Member* member_for(Group* g, BYTE* row, const WCHAR* path,
                          BOOL discovered) {
  Member* m = g->members;
  while (m && (m->native_row != row || _wcsicmp(m->path, path))) {
    m = m->next;
  }
  if (!m) {
    m = calloc(1, sizeof(*m));
    if (!m) {
      return NULL;
    }
    wcscpy(m->path, path);
    m->native_row = row;
    m->next = g->members;
    g->members = m;
    api->add(g->id, path, CelLightTable);
    if (discovered && load_neighbors && neighbor_mode)
      load_neighbors(g->id, row, neighbor_mode);
  }
  return m;
}
static void WINAPI track_drop(DWORD id, BYTE* row, const WCHAR* path) {
  Group* g = group_for(id);
  if (!g) {
    return;
  }
  Member* m = member_for(g, row, path, FALSE);
  if (m) {
    // A cached native row can leave and re-enter between two timer ticks.
    api->add(id, path, CelLightTable);
    m->seen = TRUE;
    m->stamp = (FILETIME){0};
  }
}
static void CALLBACK tick(HWND w, UINT msg, UINT_PTR timer, DWORD now) {
  RetasCanvasInfo info;
  Group** link = &groups;
  while (*link) {
    Group* g = *link;
    if (api->info(g->id, &info)) {
      link = &g->next;
    } else {
      *link = g->next;
      while (g->members) {
        Member* m = g->members;
        g->members = m->next;
        free(m);
      }
      free(g);
    }
  }
  if (!api->active(&info) || info.inspecting || GetCapture()) {
    return;
  }
  BYTE *obj = cel_window(info.window), *set = current_set(info.window);
  Group* g = group_for(info.id);
  if (!g) {
    return;
  }
  int n = set ? *(int*)(set + 0x34) : 0;
  if (n < 0 || n > 100000) {
    return;
  }
  BOOL redraw = FALSE;
  for (int i = 0; i < n; ++i) {
    BYTE* row = (*(BYTE***)(set + 0x1c))[i];
    WCHAR path[MAX_PATH];
    if (!row || !light_path(row, path)) {
      continue;
    }
    Member* m = member_for(g, row, path, TRUE);
    if (!m) {
      return;
    }
    m->seen = TRUE;
    WIN32_FILE_ATTRIBUTE_DATA attr = {0};
    BOOL exists = GetFileAttributesExW(path, GetFileExInfoStandard, &attr);
    DWORD version = api->revision(info.id, path);
    if ((m->revision != version || m->native_row != row ||
         (exists && CompareFileTime(&attr.ftLastWriteTime, &m->stamp)))) {
      // Use the latest editable document. The native transform rebuild keeps
      // the row's position, projection, visibility, group and row opacity.
      RetasReferenceState state =
          reference_status
              ? reference_status(info.id, path, row,
                                 exists ? &attr.ftLastWriteTime : NULL)
              : ReferenceUnknown;
      if (state == ReferenceCurrent) {
        m->stamp = attr.ftLastWriteTime;
        m->revision = version;
        continue;
      }
      // Process every membership change, but only one full image per idle tick.
      if (state == ReferencePending || redraw ||
          HIWORD(GetQueueStatus(QS_INPUT))) {
        continue;
      }
      double dpi = 0;
      void* surface = cel_surface(info.id, path, &dpi);
      if (surface) {
        void* prior = *(void**)(row + 0x10);
        *(void**)(row + 0x10) = surface;
        if (dpi > 0) {
          *(double*)(row + 0x60) = dpi;
        }
        *(int*)(row + 0x28) = *(int*)((BYTE*)surface + 12);
        *(int*)(row + 0x2c) = *(int*)((BYTE*)surface + 16);
        ((void(CELCALL*)(void*))(image + 0x1fd3a0))(row);
        if (prior) {
          ((void(CELCALL*)(void*, int))(*(void***)prior)[0])(prior, 1);
        }
        redraw = TRUE;
        m->revision = version;
        m->stamp = attr.ftLastWriteTime;
        m->native_row = row;
      }
    }
  }
  clear_absent(g);
  if (redraw && obj && *(BYTE**)(obj + 0xb0) == set) {
    BYTE* view = *(BYTE**)(obj + 0xa0);
    if (*(void**)(view + 0x4b4)) {
      ((void(CELCALL*)(void*, int, int))(image + 0x64370))(view, 1, 0);
    }
    ((void(CELCALL*)(void*, int, int))(*(void***)view)[0x1c / 4])(view, 0, 0);
    InvalidateRect(info.window, NULL, FALSE);
  }
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || h->abi != RETAS_PLUGIN_ABI || p->size < sizeof(*p) ||
      !native_init()) {
    return FALSE;
  }
  api = h->service(RETAS_CEL_CANVAS);
  reference_status = h->service(RETAS_CEL_REFERENCE_STATE);
  cel_surface = h->service(RETAS_CEL_SURFACE);
  if (!api || !cel_surface) {
    return FALSE;
  }
  neighbor_mode = pref_get(L"ReferenceNeighbors", SkipNeighbors);
  if (neighbor_mode > LightNeighbors)
    neighbor_mode = SkipNeighbors;
  load_neighbors = h->service(RETAS_LOAD_REFERENCE_NEIGHBORS);
  p->create_page = settings;
  p->accept_page = accept_settings;
  UINT_PTR timer = SetTimer(NULL, 0, 160, tick);
  if (timer && h->provide(RETAS_CANVAS_LIGHT_TABLE, (void*)&light_api)) {
    h->provide(RETAS_TRACK_LIGHT_ROW, (void*)track_drop);
    return TRUE;
  }
  if (timer) {
    KillTimer(NULL, timer);
  }
  return FALSE;
}
