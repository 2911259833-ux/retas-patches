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
