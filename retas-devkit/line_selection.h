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

/* Scheduling hint only. The selection worker still validates the actual pixels. */
#define RETAS_RASTER_PREPARED "retas.raster-lines.prepared.v1"
typedef BOOL (WINAPI* RetasRasterPrepared)(const WCHAR* path);

#define RETAS_LINE_TOOL "retas.line-tool.v1"
/* UI thread. Returns TRUE after setting the active selection pane's cursor
   when it owns the pointer over this view (including a captured stroke). */
#define RETAS_LINE_CURSOR "retas.line-tool.cursor.v1"
typedef BOOL (WINAPI* RetasLineCursor)(BYTE* view);
#define RETAS_LINE_TOOL_ID 0x4c53454cUL /* LSEL */
typedef struct {
  BOOL(WINAPI* active)(BYTE* view);
  /* Owned by the plugin, valid until the next UI message. Returns LSV1. */
  const void*(WINAPI* selection)(BYTE* view, DWORD* bytes);
} RetasLineTool;
