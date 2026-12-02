#pragma once
#include "../multi-cel/native.h"
typedef struct {
  WCHAR path[MAX_PATH];
  int scale, angle, flags;
  double x, y, dpi;
} RetasLightCel;
#define RETAS_CEL_SURFACE "retas.cel-surface-with-dpi.v1"
typedef void*(WINAPI* RetasCelSurface)(DWORD, const WCHAR*, double*);
// Optional coordination with a canvas-originated drop. Native-palette rows
// created by Stylos continue to follow the usual refresh path.
#define RETAS_TRACK_LIGHT_ROW "retas.track-light-row.v1"
typedef void(WINAPI* RetasTrackLightRow)(DWORD, BYTE*, const WCHAR*);
#define RETAS_CEL_REFERENCE_STATE "retas.cel-reference-state.v1"
typedef enum {
  ReferenceUnknown,
  ReferencePending,
  ReferenceCurrent
} RetasReferenceState;
typedef RetasReferenceState(WINAPI* RetasReferenceStatus)(DWORD, const WCHAR*,
                                                          BYTE*,
                                                          const FILETIME*);
#define RETAS_CANVAS_LIGHT_TABLE "retas.canvas-light-table.v1"
typedef struct {
  BOOL(WINAPI* row)(DWORD canvas, int index, RetasLightCel*);
} RetasCanvasLightTable;
static BYTE* light_palette(void) {
  typedef BYTE*(CELCALL * GetPalette)(void*, DWORD);
  void* app = *(void**)(image + 0x7095c8);
  return app ? ((GetPalette)(image + 0x20eb0))(app, 0x4c494754) : NULL;
}
static BYTE* current_set(HWND w) {
  BYTE* obj = cel_window(w);
  return obj ? *(BYTE**)(obj + 0xb0) : NULL;
}
static BOOL light_path(BYTE* row, WCHAR out[MAX_PATH]) {
  NativePath path;
  ((CelGetPath)(image + 0x1fe5e0))(row, &path);
  BOOL ok = to_wide(&path, out) && canvas_file(out);
  path_destroy(&path);
  return ok;
}
