#pragma once
#include <windows.h>

#include "motion_preview.h"

// UI-thread service. Session IDs outlive neither their canvas nor the process.
// Paths are copied on admission. A cookie identifies one admission of one path,
// so a cancelled load cannot resurrect a removed row or attach to a reused
// HWND.
/* UI-thread completion notification after admission. The read-only file handle
   pins the loaded version until return. Duplicate it for asynchronous work.
   A NULL handle identifies a foreground cel already loaded by the host. */
#define RETAS_CEL_LOADING "retas.cel-loading.v1"
#define RETAS_CEL_LOADED "retas.cel-loaded.v1"
typedef void(WINAPI* RetasCelLoaded)(const WCHAR* path, HANDLE file);
typedef BOOL(WINAPI* RetasSubscribeCelLoaded)(RetasCelLoaded callback);
#define RETAS_CEL_CANVAS "retas.cel-canvas.v1"
#define RETAS_CEL_SELECT_ORDINAL "retas.cel-select-ordinal.v1"
typedef BOOL(WINAPI* RetasSelectOrdinal)(DWORD canvas, unsigned index);
enum CelSource { CelManual = 1, CelPreload = 2, CelLightTable = 4 };
typedef struct {
  DWORD id;
  HWND window;
  BOOL fixed, inspecting;
  int sequence_index;
  WCHAR active[MAX_PATH];
} RetasCanvasInfo;
typedef struct {
  WCHAR path[MAX_PATH];
  DWORD cookie, source;
  BOOL selected, visible, editable, preview_ready;
} RetasCanvasRow;
typedef enum {
  CelRejected,
  CelAccepted,
  CelBusy,
  CelOutOfMemory
} RetasCelAdmission;
typedef struct {
  DWORD(WINAPI* active)(RetasCanvasInfo*);
  BOOL(WINAPI* info)(DWORD id, RetasCanvasInfo*);
  int(WINAPI* sequence)(DWORD id, int index, WCHAR path[MAX_PATH]);
  DWORD(WINAPI* add)(DWORD id, const WCHAR* path, unsigned source);
  BOOL(WINAPI* select)(DWORD id, const WCHAR* path);
  BOOL(WINAPI* step)(DWORD id, int direction);
  void(WINAPI* unlink_source)(DWORD id, const WCHAR* path, unsigned source);
  BOOL(WINAPI* loaded)(DWORD id, DWORD cookie);
  // Transfers ownership of the process-heap allocation only on success.
  RetasCelAdmission(WINAPI* accept)(DWORD id, DWORD cookie, BYTE* file,
                                    DWORD size,
                                    const RetasCelThumbnail* thumbnail);
  void(WINAPI* usage)(DWORD id, unsigned* count, ULONGLONG* bytes);
  DWORD(WINAPI* revision)(DWORD id, const WCHAR* path);
  // Returns a newly owned native RCVOffscreen for the light-table compositor.
  void*(WINAPI* render)(DWORD id, const WCHAR* path);
  DWORD(WINAPI* preload_before)(DWORD id, const WCHAR* path, DWORD following);
  BOOL(WINAPI* row)(DWORD id, unsigned index, RetasCanvasRow* out);
  void(WINAPI* inspect)(DWORD id, BOOL active);
} RetasCelCanvas;
