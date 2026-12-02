#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
// These are direct calls within supported Stylos 2.6 x86. Validate the whole
// group before enabling it and restore earlier sites on installation failure.
typedef struct {
  DWORD site, original;
  void* replacement;
} CelCall;
static BOOL replace_call(BYTE* base, const CelCall* call, BOOL install) {
  BYTE* code = base + call->site;
  int32_t before, after;
  uintptr_t target = (uintptr_t)(base + call->original);
  uintptr_t handler = (uintptr_t)call->replacement;
  uintptr_t end = (uintptr_t)code + 5;
  memcpy(&before, code + 1, 4);
  if (code[0] != 0xe8 ||
      end + (uintptr_t)before != (install ? target : handler)) {
    return FALSE;
  }
  after = (int32_t)((install ? handler : target) - end);
  DWORD protection;
  if (!VirtualProtect(code, 5, PAGE_EXECUTE_READWRITE, &protection)) {
    return FALSE;
  }
  memcpy(code + 1, &after, 4);
  FlushInstructionCache(GetCurrentProcess(), code, 5);
  VirtualProtect(code, 5, protection, &protection);
  return TRUE;
}
static BOOL register_calls(BYTE* base, const CelCall* calls, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (!replace_call(base, calls + i, TRUE)) {
      while (i) {
        replace_call(base, calls + --i, FALSE);
      }
      return FALSE;
    }
  }
  return TRUE;
}
