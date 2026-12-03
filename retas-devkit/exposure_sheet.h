#pragma once
#include <windows.h>

// UI thread only. Returns the path of the active project score when saved.
// On failure GetLastError is ERROR_NOT_FOUND when no score is open, or
// ERROR_NOT_READY when the open score must be saved first.
#define RETAS_EXPOSURE_SHEET "retas.exposure-sheet.v1"
typedef BOOL(WINAPI* RetasExposureSheet)(WCHAR path[MAX_PATH]);
