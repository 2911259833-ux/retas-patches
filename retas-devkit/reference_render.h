#pragma once
#include <windows.h>

// The helper renders a saved CEL/DGA in an isolated native process.
// UI thread only. A finished request can have no surface (use stock loading).
#define RETAS_REFERENCE_RENDER "retas.reference-render.v1"
typedef struct {
  void*(WINAPI* begin)(const WCHAR* path, DWORD layer_mask);
  BOOL(WINAPI* poll)(void* request, void** surface);
  void(WINAPI* release)(void* request);
} RetasReferenceRender;
