#pragma once
#include <windows.h>

// UI-thread extension. The step handler returns FALSE to use palette order.
// Select while the specified palette owns pointer capture. Other captures
// retain the ordinary pen/drag deferral in RetasCelCanvas.select.
#define RETAS_TIMELINE_SELECT "retas.timeline-select.v1"
typedef BOOL(WINAPI* RetasTimelineSelect)(DWORD canvas, const WCHAR* path,
                                          HWND palette);

#define RETAS_TIMELINE_CANVAS "retas.timeline-canvas.v1"
typedef BOOL(WINAPI* RetasTimelineStep)(DWORD canvas, int direction);
typedef struct {
  WCHAR path[MAX_PATH];
  DWORD rgb, opacity;
  BOOL drawing, above;
} RetasOnion;
typedef struct {
  void(WINAPI* install_step)(RetasTimelineStep);
  void(WINAPI* onions)(DWORD canvas, const RetasOnion* list, unsigned count,
                       BOOL hide_current);
  void(WINAPI* cache_limit)(DWORD canvas, unsigned mib);
  BOOL(WINAPI* warm_mask)(DWORD canvas, const WCHAR* path);
} RetasTimelineCanvas;

// Borrowed pixels are valid until the next UI-thread call (including clear).
#define RETAS_EXPOSURE_PLANES "retas.timeline-exposure-planes.v1"
typedef void(WINAPI* RetasExposurePlanes)(DWORD canvas, int width, int height,
                                          const DWORD* below,
                                          const DWORD* above,
                                          const DWORD* onion);

#define RETAS_TIMELINE_ON_TABLE "retas.timeline-on-table.v1"
typedef BOOL(WINAPI* RetasTimelineOnTable)(DWORD canvas, const WCHAR* path);
