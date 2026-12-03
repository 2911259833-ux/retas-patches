#pragma once
#include <windows.h>

// The worker receives only the native editable archive and scalar rendering
// preferences through an inherited, read-only mapping. Its reply is the
// native length-prefixed preview section (including all thumbnail variants).
enum { SaveProtocol = 0x43535031, ReferenceProtocol = 0x43535231 };
typedef struct {
  DWORD protocol, size, vm_mib;
  int compression, compatible, drawing[3];
  WORD fp_control;
  DWORD mxcsr;
  int plane_mode;
  DWORD render_flags[9];  // pref +0x80..0xa3, including native vector coverage
  DWORD render_colors[10];  // pref +0x128..0x14f, native 64-bit color values
} PreviewInput;
// A reference request adds the native row's layer visibility mask after the
// settings. Saved preview recipes retain their original layout and cache keys.
static SIZE_T preview_header(const PreviewInput* input) {
  return sizeof(*input) +
         (input->protocol == ReferenceProtocol ? sizeof(DWORD) : 0);
}
static BOOL transfer(HANDLE file, void* bytes, DWORD size, BOOL writing) {
  BYTE* p = bytes;
  while (size) {
    DWORD n;
    BOOL ok = writing ? WriteFile(file, p, size, &n, NULL)
                      : ReadFile(file, p, size, &n, NULL);
    if (!ok || !n)
      return FALSE;
    p += n;
    size -= n;
  }
  return TRUE;
}
