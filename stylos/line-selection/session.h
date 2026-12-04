#pragma once
#include <windows.h>
/* Pointer-free, identical layout on win32 and win64. One host writer. */
typedef struct {
  LONG generation;
  LONG invert, toggle, opacity, window, snapshot_bytes;
  LONG left, top, right, bottom;
  double origin[2], axis_x[2], axis_y[2];
  WCHAR method[MAX_PATH], cache[MAX_PATH];
  RECT recognition_region; // Document pixels; empty requests the complete layer.
} LineDisplay;
// Flags captured with each pointer sample by the host input pane.
#define LINE_ENDPOINT_TOGGLE 0x10000u
#define LINE_DRAW 0x20000u
#define LINE_COMMIT 0x314c4553u
#define LINE_VIEW (WM_APP + 0x564)
#define LINE_REGION (WM_APP + 0x563)
#define LINE_QUIT 0x7467
#define LINE_TOGGLE 0x7468
