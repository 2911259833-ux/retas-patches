#pragma once
#include <windows.h>
#include <wchar.h>

static BOOL cel_file(const WCHAR* path) {
  const WCHAR* ext = wcsrchr(path, L'.');
  return ext && (!_wcsicmp(ext, L".cel") || !_wcsicmp(ext, L".dga"));
}
static BOOL canvas_file(const WCHAR* path) {
  const WCHAR* ext = wcsrchr(path, L'.');
  static const WCHAR* const images[] = {L".jpg", L".jpeg", L".png", L".bmp",
                                        L".tif", L".tiff", L".tga"};
  if (cel_file(path)) {
    return TRUE;
  }
  for (unsigned i = 0; ext && i < ARRAYSIZE(images); ++i) {
    if (!_wcsicmp(ext, images[i])) {
      return TRUE;
    }
  }
  return FALSE;
}
