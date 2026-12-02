#pragma once
#include <windows.h>
#define RETAS_LIGHT_PAGING "retas.light-paging.v1"
typedef struct {
  // Toggle paging on a canvas. Zero requests an exit only.
  BOOL(WINAPI* toggle)(DWORD canvas);
  DWORD(WINAPI* active)(void);
} RetasLightPaging;
