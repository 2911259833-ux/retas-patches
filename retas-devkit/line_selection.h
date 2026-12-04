#pragma once
#include "plugin.h"
/* All methods run on the host UI thread. Registered names and executables are
   copied. A backend executable receives input BMP and output geometry paths
   (UTF-16 argv). Output: "LSV1", uint32 path count, then uint32 point count
   and that many little-endian (double x, double y) document-pixel pairs. */
#define RETAS_RASTER_LINES "retas.raster-lines.v1"
typedef struct {
  BOOL(WINAPI* add)
  (const WCHAR* id, const WCHAR* name, const WCHAR* executable);
  BOOL(WINAPI* chosen)(WCHAR executable[MAX_PATH], WCHAR cache[MAX_PATH]);
} RetasRasterLines;

#define RETAS_LINE_TOOL "retas.line-tool.v1"
#define RETAS_LINE_TOOL_ID 0x4c53454cUL /* LSEL */
typedef struct {
  BOOL(WINAPI* active)(BYTE* view);
  /* Owned by the plugin, valid until the next UI message. Returns LSV1. */
  const void*(WINAPI* selection)(BYTE* view, DWORD* bytes);
} RetasLineTool;
