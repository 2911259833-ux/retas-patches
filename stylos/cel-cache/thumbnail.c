#include <string.h>

#include "../../retas-devkit/motion_preview.h"

// Native kind-1 thumbnails fit in one 256 x 256 BGRA tile.
static DWORD be32(const BYTE* p) {
  return (DWORD)p[0] << 24 | (DWORD)p[1] << 16 | (DWORD)p[2] << 8 | p[3];
}
typedef struct {
  const BYTE* p;
  DWORD left;
} Slice;
static BOOL take(Slice* parent, Slice* child) {
  if (parent->left < 4) {
    return FALSE;
  }
  DWORD n = be32(parent->p);
  if (n > parent->left - 4) {
    return FALSE;
  }
  *child = (Slice){parent->p + 4, n};
  parent->p += 4 + n;
  parent->left -= 4 + n;
  return TRUE;
}
BOOL WINAPI cel_thumbnail(const BYTE* file, DWORD length,
                          RetasCelThumbnail* out) {
  extern const RetasCelPreviewSource cel_preview_source;
  const BYTE* record;
  DWORD length_record;
  if (!out ||
      !cel_preview_source.extract(file, length, 1, &record, &length_record)) {
    return FALSE;
  }
  Slice root = {record, length_record}, header, extent, blocks;
  if (!take(&root, &header) || header.left < 27 || header.p[0] > 1) {
    return FALSE;
  }
  DWORD w = be32(header.p + 2), h = be32(header.p + 6),
        count = be32(header.p + 22);
  if (!w || !h || w > 128 || h > 96 || be32(header.p + 10) != 32 ||
      header.p[26] != 3 || count > 1) {
    return FALSE;
  }
  if (!count) {
    memset(out->pixels, 255, w * h * 4);
    out->width = w;
    out->height = h;
    return TRUE;
  }
  if (!take(&root, &extent) || extent.left < 17 || be32(extent.p) ||
      be32(extent.p + 4) || !take(&root, &blocks) || blocks.left < 1) {
    return FALSE;
  }
  DWORD tile_bytes = 256 * 256 * 4;
  if (!blocks.p[0]) {
    memset(out->pixels, 255, w * h * 4);
    out->width = w;
    out->height = h;
    return TRUE;
  }
  if (blocks.p[0] != 1 || blocks.left < 5 || be32(blocks.p + 1) != tile_bytes) {
    return FALSE;
  }
  const BYTE* pixels = blocks.p + 5;
  BYTE* decoded = NULL;
  if (extent.p[16]) {
    if (blocks.left < 9 || be32(blocks.p + 5) != blocks.left - 9) {
      return FALSE;
    }
    typedef int(__cdecl * Expand)(BYTE*, DWORD*, const BYTE*, DWORD);
    HMODULE z = GetModuleHandleW(L"zlib.dll");
    Expand expand = z ? (Expand)GetProcAddress(z, "uncompress") : NULL;
    decoded = HeapAlloc(GetProcessHeap(), 0, tile_bytes);
    if (!decoded || !expand ||
        expand(decoded, &tile_bytes, blocks.p + 9, blocks.left - 9) ||
        tile_bytes != 256 * 256 * 4) {
      if (decoded) {
        HeapFree(GetProcessHeap(), 0, decoded);
      }
      return FALSE;
    }
    pixels = decoded;
  } else if (blocks.left - 5 != tile_bytes) {
    return FALSE;
  }
  for (DWORD y = 0; y < h; ++y) {
    memcpy(out->pixels + y * w, pixels + y * 256 * 4, w * 4);
  }
  if (decoded) {
    HeapFree(GetProcessHeap(), 0, decoded);
  }
  out->width = w;
  out->height = h;
  return TRUE;
}
