#pragma once
#include <windows.h>
#define RETAS_LIGHT_PAGING "retas.light-paging.v1"
typedef struct {
  // Toggle paging on a canvas. Zero requests an exit only.
  BOOL(WINAPI* toggle)(DWORD canvas);
  DWORD(WINAPI* active)(void);
} RetasLightPaging;

#define RETAS_SELECT_LIGHT_PAGE "retas.select-light-page.v1"
typedef BOOL(WINAPI* RetasSelectLightPage)(DWORD canvas, int ordinal);
