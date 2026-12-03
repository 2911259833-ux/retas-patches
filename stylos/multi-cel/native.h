#pragma once
#include <string.h>
#include <wchar.h>
#include <windows.h>
#define CELCALL __attribute__((thiscall))
static BYTE* image;
typedef struct {
  DWORD data[4];
} NativePath;
typedef void(CELCALL* PathInit)(NativePath*);
typedef void(CELCALL* PathSet)(NativePath*, char*);
typedef void(CELCALL* PathText)(const NativePath*, char*);
typedef void(CELCALL* CelGetPath)(void*, NativePath*);
static PathInit path_init, path_destroy;
static PathSet path_set;
static PathText path_text;
static BOOL native_init(void) {
  image = (BYTE*)GetModuleHandleW(NULL);
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
  if (!common) {
    return FALSE;
  }
  path_init = (PathInit)GetProcAddress(common, "??0RCFilePath@@QAE@XZ");
  path_destroy = (PathInit)GetProcAddress(common, "??1RCFilePath@@UAE@XZ");
  path_set =
      (PathSet)GetProcAddress(common, "?SetNativePath@RCFilePath@@QAEXQAD@Z");
  path_text =
      (PathText)GetProcAddress(common, "?GetNativePath@RCFilePath@@QBEXQAD@Z");
  return path_init && path_destroy && path_set && path_text;
}
static BOOL to_wide(const NativePath* path, WCHAR out[MAX_PATH]) {
  char text[8192] = {0};
  path_text(path, text);
  return text[0] && MultiByteToWideChar(CP_ACP, 0, text, -1, out, MAX_PATH) > 0;
}
static BOOL make_path(const WCHAR* path, NativePath* out) {
  char text[2 * MAX_PATH];
  BOOL substituted = FALSE;
  if (!WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, text,
                           sizeof(text), NULL, &substituted) ||
      substituted) {
    return FALSE;
  }
  path_init(out);
  path_set(out, text);
  return TRUE;
}
static BYTE* cel_window(HWND w) {
  WCHAR cls[24];
  if (!w || !GetClassNameW(w, cls, 24) || wcscmp(cls, L"CCelWindow")) {
    return NULL;
  }
  BYTE* obj = (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA);
  return obj && *(BYTE**)obj == image + 0x5d279c && *(HWND*)(obj + 4) == w
             ? obj
             : NULL;
}
static BYTE* cel_doc(BYTE* window) {
  BYTE* doc = window ? *(BYTE**)(window + 0x98) : NULL;
  return doc && *(BYTE**)doc == image + 0x5d85f4 ? doc : NULL;
}
static BOOL cel_path(BYTE* window, WCHAR out[MAX_PATH]) {
  BYTE* doc = cel_doc(window);
  return doc && to_wide((NativePath*)(doc + 16), out);
}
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
static int sequence_entry(BYTE* list, int index, WCHAR out[MAX_PATH]) {
  int n = list ? *(int*)(list + 0x20) : 0;
  if (n < 0 || n > 1000000) {
    return 0;
  }
  if (index < 0 || !out) {
    return n;
  }
  if (index >= n) {
    return 0;
  }
  void* item = (*(void***)(list + 8))[index];
  if (!item) {
    return 0;
  }
  NativePath path;
  path_init(&path);
  ((CelGetPath)(image + 0xa4ce0))(item, &path);
  BOOL ok = to_wide(&path, out) && canvas_file(out);
  path_destroy(&path);
  return ok;
}
static int sequence_path(BYTE* window, int index, WCHAR out[MAX_PATH]) {
  return sequence_entry(window ? *(BYTE**)(window + 0xa4) : NULL, index, out);
}
static BOOL switch_path(BYTE* window, const WCHAR* path, BOOL autosave) {
  typedef int(CELCALL * Query)(BYTE*);
  typedef int(CELCALL * Save)(BYTE*, void*);
  typedef int(CELCALL * Switch)(BYTE*, NativePath*, int, int, int);
  BYTE* doc = cel_doc(window);
  if (!doc || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
    return FALSE;
  }
  NativePath target;
  if (!make_path(path, &target)) {
    return FALSE;
  }
  void** vt = *(void***)doc;
  BOOL ok = TRUE;
  if (autosave && ((Query)vt[14])(doc)) {
    ok = ((Save)vt[0x50 / 4])(doc, NULL);
  }
  if (ok) {
    ok = ((Switch)(image + 0x6f3a0))(window, &target, autosave ? 0 : 1, 1, 0);
  }
  path_destroy(&target);
  WCHAR actual[MAX_PATH];
  return ok && cel_path(window, actual) && !_wcsicmp(actual, path);
}
