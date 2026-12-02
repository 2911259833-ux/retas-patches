#pragma once
#include <windows.h>

// Whole-cel, native embedded previews. Exposure/display frames are not valid
// entries. Calls run off the UI thread, except connect (post-init).
#define RETAS_MOTION_PREVIEW_CACHE "retas.motion-native-preview.v1"
typedef struct {
  void(WINAPI* connect)(void);
  BOOL(WINAPI* key)(const void* geometry, DWORD geometry_size,
                    const void* recipe, DWORD recipe_size, BYTE key[32]);
  // Returns a process-heap allocation containing the native section length
  // and payload. The caller frees it with HeapFree(GetProcessHeap(),0,...).
  BOOL(WINAPI* find)(const BYTE key[32], BYTE** bytes, DWORD* size);
  void(WINAPI* publish)(const BYTE key[32], const BYTE* bytes, DWORD size);
} RetasMotionPreviewCache;

// Borrowed record payload from a whole CEL/DGA file. Kinds 1, 2 and 4 are
// native thumbnail sizes. The returned pointer lives as long as the input.
#define RETAS_CEL_PREVIEW_SOURCE "retas.cel-preview-source.v1"
typedef struct {
  DWORD width, height, pixels[128 * 96];
} RetasCelThumbnail;
typedef struct {
  BOOL(WINAPI* extract)(const BYTE* file, DWORD length, unsigned kind,
                        const BYTE** payload, DWORD* size);
  void(WINAPI* warm)(const BYTE* file, DWORD length);
  BOOL(WINAPI* thumbnail)(const BYTE* file, DWORD length,
                          RetasCelThumbnail* result);
} RetasCelPreviewSource;
