#define UNICODE
#include "../../retas-devkit/motion_preview.h"
#include "../motion-check/src/native_preview_cache.h"

typedef struct {
  BYTE key[32], blob[32], check[32];
} Receipt;
static BOOL WINAPI preview_key(const void* geometry, DWORD size,
                               const void* recipe, DWORD recipe_size,
                               BYTE out[32]) {
  static const char domain[] = "RETAS.Stylos.NativeCelPreview.1";
  Digest hash;
  if (!hash_init(&hash)) {
    return FALSE;
  }
  BOOL ok = add(&hash, domain, sizeof(domain)) &&
            add(&hash, &recipe_size, sizeof(recipe_size)) &&
            add(&hash, recipe, recipe_size) && add(&hash, geometry, size);
  return finish(&hash, out) && ok;
}
static void WINAPI connect_cache(void) {
  typedef void(__cdecl * Enable)(void);
  HMODULE dll = GetModuleHandleW(L"MotionRender.dll");
  Enable enable =
      dll ? (Enable)GetProcAddress(dll, "EnableNativePreviewCache") : NULL;
  if (enable) {
    enable();
  }
}
static HANDLE open_cache(const WCHAR* path) {
  return CreateFileW(path, GENERIC_READ,
                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}
static BOOL read_exact(HANDLE f, void* ptr, DWORD size) {
  DWORD n;
  return ReadFile(f, ptr, size, &n, NULL) && n == size;
}
static BOOL WINAPI lookup_preview(const BYTE key[32], BYTE** bytes,
                                  DWORD* size) {
  RenderSettings s = render_settings();
  WCHAR dir[MAX_PATH], path[MAX_PATH];
  Receipt r;
  BYTE checksum[32], header[32];
  if (!ensure_render_cache(&s, dir) ||
      !native_cache_path(dir, key, TRUE, path)) {
    return FALSE;
  }
  HANDLE f = open_cache(path);
  if (f == INVALID_HANDLE_VALUE) {
    return FALSE;
  }
  LARGE_INTEGER length;
  BOOL ok = GetFileSizeEx(f, &length) && length.QuadPart == sizeof(r) &&
            read_exact(f, &r, sizeof(r));
  CloseHandle(f);
  if (!ok || memcmp(key, r.key, 32) || !sha(&r, 64, checksum) ||
      memcmp(r.check, checksum, 32) ||
      !native_cache_path(dir, r.blob, FALSE, path)) {
    return FALSE;
  }
  f = open_cache(path);
  if (f == INVALID_HANDLE_VALUE) {
    return FALSE;
  }
  BYTE* result = NULL;
  ok = GetFileSizeEx(f, &length) && length.QuadPart > 32 &&
       length.QuadPart <= MaxNativePreview + 32 && read_exact(f, header, 32) &&
       !memcmp(header, r.blob, 32);
  DWORD n = ok ? (DWORD)length.QuadPart - 32 : 0;
  if (ok) {
    result = HeapAlloc(GetProcessHeap(), 0, n);
  }
  ok = result && read_exact(f, result, n) && native_section(result, n) &&
       sha(result, n, checksum) && !memcmp(checksum, r.blob, 32);
  CloseHandle(f);
  if (!ok) {
    if (result) {
      HeapFree(GetProcessHeap(), 0, result);
    }
    return FALSE;
  }
  *bytes = result;
  *size = n;
  return TRUE;
}
static void WINAPI publish_preview(const BYTE key[32], const BYTE* bytes,
                                   DWORD size) {
  RenderSettings s = render_settings();
  WCHAR dir[MAX_PATH], path[MAX_PATH];
  Receipt r;
  memcpy(r.key, key, 32);
  if (!ensure_render_cache(&s, dir) ||
      !native_store_blob(dir, bytes, size, s.disk_mib, r.blob) ||
      !sha(&r, 64, r.check) || !native_cache_path(dir, key, TRUE, path)) {
    return;
  }
  store_cache_file(dir, path, &r, sizeof(r), NULL, 0, s.disk_mib);
}
const RetasMotionPreviewCache motion_native_previews = {
    connect_cache, preview_key, lookup_preview, publish_preview};

static BOOL WINAPI extract_preview(const BYTE* file, DWORD length,
                                   unsigned kind, const BYTE** payload,
                                   DWORD* size) {
  if (!file || !payload || !size || length < 16 ||
      (memcmp(file, "CDGA", 4) && memcmp(file, "CCEL", 4))) {
    return FALSE;
  }
  DWORD section;
  memcpy(&section, file + 6, 4);
  section = _byteswap_ulong(section);
  if (section > length - 10 || !native_section(file + 6, section + 4)) {
    return FALSE;
  }
  for (DWORD at = 10; at < section + 10;) {
    unsigned type = ((unsigned)file[at] << 8) | file[at + 1];
    DWORD n;
    memcpy(&n, file + at + 2, 4);
    n = _byteswap_ulong(n);
    if (type == kind) {
      *payload = file + at + 6;
      *size = n;
      return TRUE;
    }
    at += 6 + n;
  }
  return FALSE;
}
static void WINAPI warm_preview(const BYTE* file, DWORD length) {
  WCHAR dir[MAX_PATH];
  RenderSettings s = render_settings();
  if (file && ensure_render_cache(&s, dir)) {
    warm_native_preview(dir, file, length, s.disk_mib);
  }
}
extern BOOL WINAPI cel_thumbnail(const BYTE*, DWORD, RetasCelThumbnail*);
const RetasCelPreviewSource cel_preview_source = {extract_preview, warm_preview,
                                                  cel_thumbnail};
