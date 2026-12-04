#pragma once
#define PreviewTitle L"时间轴曝光"
#include "../exposure-cache/preview_transport.h"
#include "../background-tasks/resources.h"

typedef struct {
  LONG frame, bank, split;
  BYTE tracks[100], included[100];
} ExposureSelection;
static PreviewClient viewer;
static TimelinePreview* editing;
static HANDLE editing_map;
static RetasExposurePlanes planes;
static const DWORD* shown_planes[3];
static RetasTimelineOnTable registered;
static TimelineSkins candidates, visible_skins;
static TimelineSkins* shared_skins;
static HANDLE skins_map;
static DWORD last_table_check;
static ExposureSelection wanted, sent;
static BOOL changed_view, running, painting;
static LONG request_id, warm_frame, failed_frames;
static DWORD settled;
static void clear_planes(void) {
  if (shown_planes[0] || shown_planes[1] || shown_planes[2])
    planes(session, 0, 0, NULL, NULL, NULL);
  for (int i = 0; i < 3; ++i) {
    if (shown_planes[i])
      UnmapViewOfFile(shown_planes[i]);
    shown_planes[i] = NULL;
  }
}
static void close_exposures(void) {
  clear_planes();
  close_preview(&viewer);
  if (shared_skins)
    UnmapViewOfFile(shared_skins);
  if (skins_map)
    CloseHandle(skins_map);
  shared_skins = NULL;
  skins_map = NULL;
  candidates.count = visible_skins.count = 0;
  if (editing)
    UnmapViewOfFile(editing);
  if (editing_map)
    CloseHandle(editing_map);
  editing = NULL;
  editing_map = NULL;
  running = painting = changed_view = FALSE;
  request_id = warm_frame = failed_frames = 0;
  wanted = (ExposureSelection){.split = -1};
}
static BOOL open_exposures(const WCHAR* sheet) {
  close_exposures();
  main_frame = frame;
  if (!next_session)
    next_session = 0x30000000;
  if (!open_preview_from(&viewer, FALSE, sheet))
    return FALSE;
  RenderSettings settings = render_settings();
  viewer.data->threads = settings.threads;
  viewer.data->memory_mib = settings.memory_mib;
  viewer.data->disk_mib = settings.disk_mib;
  wcscpy(viewer.data->directory, settings.directory);
  WCHAR name[96];
  preview_object(name, GetCurrentProcessId(), viewer.serial, 0, L"editing");
  editing_map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                   0, sizeof(*editing), name);
  editing = editing_map ? MapViewOfFile(editing_map, FILE_MAP_ALL_ACCESS, 0, 0,
                                        sizeof(*editing))
                        : NULL;
  preview_object(name, GetCurrentProcessId(), viewer.serial, 0, L"onions");
  skins_map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                 sizeof(TimelineSkins), name);
  shared_skins = skins_map ? MapViewOfFile(skins_map, FILE_MAP_ALL_ACCESS, 0, 0,
                                           sizeof(TimelineSkins))
                           : NULL;
  if (!editing || !shared_skins) {
    close_exposures();
    return FALSE;
  }
  return TRUE;
}
static void select_exposure(const ExposureSelection* s) {
  if (!memcmp(s, &wanted, sizeof(*s)))
    return;
  BOOL track = s->split != wanted.split || s->bank != wanted.bank;
  BOOL scope = memcmp(s->tracks, wanted.tracks, sizeof(s->tracks)) != 0;
  if (track || scope)
    settled = GetTickCount();
  if (memcmp(s->included, wanted.included, sizeof(s->included)) ||
      s->bank != wanted.bank) {
    warm_frame = failed_frames = 0;
  }
  wanted = *s;
  changed_view = TRUE;
  clear_planes();
}
static void check_table(void) {
  TimelineSkins next = {0};
  for (unsigned i = 0; i < candidates.count; ++i)
    if (!registered(session, candidates.items[i].path))
      next.items[next.count++] = candidates.items[i];
  if (memcmp(&next, &visible_skins, sizeof(next))) {
    visible_skins = next;
    changed_view = TRUE;
    clear_planes();
  }
  last_table_check = GetTickCount();
}
static void exposure_tick(void) {
  if (!editing || preview_state(&viewer) != PreviewReady || wanted.split < 0)
    return;
  if (candidates.count && GetTickCount() - last_table_check >= 200)
    check_table();
  PreviewControl* r = viewer.data;
  if (r->layers < 1 || r->layers > 100 || wanted.split >= r->layers)
    return;
  if (running) {
    if (InterlockedCompareExchange(&r->response, 0, 0) != request_id)
      return;
    running = FALSE;
    if (painting && !changed_view && !editing->failed) {
      clear_planes();
      for (int i = 0; i < 3; ++i)
        if (editing->groups & (1 << i)) {
          WCHAR name[96];
          timeline_surface_name(name, GetCurrentProcessId(), viewer.serial,
                                request_id, i);
          HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
          if (map) {
            shown_planes[i] = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(map);
          }
        }
      planes(session, r->width, r->height, shown_planes[0], shown_planes[1],
             shown_planes[2]);
    } else if (!painting && sent.bank == wanted.bank &&
               !memcmp(sent.included, wanted.included, 100)) {
      ++warm_frame;
      if (editing->failed)
        ++failed_frames;
    }
  }
  if (GetTickCount() - settled < 500)
    return;
  if (!changed_view && warm_frame >= r->frames)
    return;
  painting = changed_view;
  changed_view = FALSE;
  sent = wanted;
  r->frame = painting ? wanted.frame : warm_frame;
  memset(r->selected, 0, sizeof(r->selected));
  memcpy(r->selected + wanted.bank * r->layers,
         painting ? wanted.tracks : wanted.included, r->layers);
  memcpy(editing->included, wanted.included, 100);
  *shared_skins = visible_skins;
  editing->split = wanted.split;
  editing->bank = wanted.bank;
  editing->interactive = painting;
  InterlockedExchange(&r->request, ++request_id);
  running = SetEvent(viewer.go);
}
