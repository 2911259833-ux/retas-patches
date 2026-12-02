#pragma once
#include "cache_space.h"  // NOLINT(build/include_subdir)
#include "frame_cache.h"  // NOLINT(build/include_subdir)

enum { MaxNativePreview = 32 * 1024 * 1024 };
static void native_cache_name(const BYTE digest[32], BOOL receipt,
                              WCHAR name[72]) {
  worker_frame_name(digest, name);
  name[0] = receipt ? L'k' : L'p';
  wcscpy(name + 66, receipt ? L".key" : L".prv");
}
static BOOL native_cache_path(const WCHAR* dir, const BYTE digest[32],
                              BOOL receipt, WCHAR path[MAX_PATH]) {
  WCHAR leaf[72];
  native_cache_name(digest, receipt, leaf);
  return swprintf(path, MAX_PATH, L"%ls\\%ls", dir, leaf) >= 0;
}
static BOOL native_section(const BYTE* bytes, DWORD size) {
  DWORD n;
  if (!bytes || size < 10 || size > MaxNativePreview)
    return FALSE;
  memcpy(&n, bytes, 4);
  if (_byteswap_ulong(n) != size - 4)
    return FALSE;
  DWORD pos = 4;
  unsigned expected = 1;
  while (pos + 6 <= size) {
    unsigned type = ((unsigned)bytes[pos] << 8) | bytes[pos + 1];
    // The optional v5 composite precedes the ordinary thumbnail sequence.
    if (type != 8 || pos != 4) {
      if (type != expected || expected > 4)
        return FALSE;
      expected *= 2;
    }
    memcpy(&n, bytes + pos + 2, 4);
    n = _byteswap_ulong(n);
    pos += 6;
    if (!n || n > size - pos)
      return FALSE;
    pos += n;
  }
  return pos == size && expected >= 4;
}
// Pre-render can prime the content pool with an embedded section from the
// exact cel it just read. Only the save renderer can certify a recipe -> blob
// association. Thus an old embedded thumbnail cannot certify its own freshness.
static BOOL native_store_blob(const WCHAR* dir, const BYTE* section, DWORD size,
                              DWORD budget, BYTE digest[32]) {
  WCHAR path[MAX_PATH];
  if (!native_section(section, size) || !sha(section, size, digest) ||
      !native_cache_path(dir, digest, FALSE, path))
    return FALSE;
  return store_cache_file(dir, path, digest, 32, section, size, budget);
}
static void warm_native_preview(const WCHAR* dir, const BYTE* file, size_t size,
                                DWORD budget) {
  if (size < 16 || (memcmp(file, "CDGA", 4) && memcmp(file, "CCEL", 4)))
    return;
  DWORD n;
  memcpy(&n, file + 6, 4);
  n = _byteswap_ulong(n);
  if (n > size - 10 || n > MaxNativePreview - 4)
    return;
  BYTE digest[32];
  WCHAR path[MAX_PATH];
  if (!native_section(file + 6, n + 4) || !sha(file + 6, n + 4, digest) ||
      !native_cache_path(dir, digest, FALSE, path))
    return;
  WIN32_FILE_ATTRIBUTE_DATA existing;
  if (GetFileAttributesExW(path, GetFileExInfoStandard, &existing) &&
      !existing.nFileSizeHigh && existing.nFileSizeLow == 32 + n + 4)
    return;
  store_cache_file(dir, path, digest, 32, file + 6, n + 4, budget);
}
