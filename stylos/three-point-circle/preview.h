#pragma once

#include <windows.h>

#include "stylos/three-point-circle/geometry.h"

enum { PreviewVertexCount = 16 };

typedef struct {
  CirclePoint path[PreviewVertexCount];
  CirclePoint markers[2];
  const WCHAR* tip;
  unsigned count;
  float width;
  BOOL fill;
} PreviewFrame;

BOOL preview_init(void);
void preview_shutdown(void);
void preview_release_surface(void);
BOOL preview_present(HWND window, const RECT* bounds,
                     const PreviewFrame* frame);
