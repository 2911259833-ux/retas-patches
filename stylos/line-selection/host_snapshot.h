#pragma once
#define CELCALL __attribute__((thiscall))
typedef void(CELCALL* Method)(void*);
typedef void(CELCALL* Set)(void*, int);
typedef int(CELCALL* Mode)(void*, int);
typedef void(CELCALL* Serialize)(void*, void*);
typedef void(CELCALL* Construct)(void*, UINT, UINT);
typedef void*(CELCALL* Pointer)(void*);
typedef int(CELCALL* Query)(void*);
extern void guarded_archive(void*, Method, void (*)(void*), void*);
extern int try_native(void (*)(void*), void*);
static BYTE* host_base;
static void** cel;
static Construct construct;
static Method destroy, flush, unlock;
static Query length;
static Pointer lock_bytes;
typedef struct {
  BOOL cache_eligible;
  BYTE* geometry;
  DWORD geometry_size;
} Job;
#include "../async-save/cel_snapshot.inc"
static BOOL bind_archive(void) {
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
  host_base = (BYTE*)GetModuleHandleW(NULL);
  IMAGE_NT_HEADERS* pe =
      (void*)(host_base + ((IMAGE_DOS_HEADER*)host_base)->e_lfanew);
  if (!common || pe->FileHeader.TimeDateStamp != 0x512adba1 ||
      pe->OptionalHeader.SizeOfImage < 0x7095cc)
    return FALSE;
  cel = (void**)(host_base + 0x5d85f4);
#define BIND(var, name) var = (void*)GetProcAddress(common, name)
  BIND(construct, "??0RCArchiveMem@@QAE@II@Z");
  BIND(destroy, "??1RCArchiveMem@@UAE@XZ");
  BIND(flush, "?DoFlush@RCArchive@@QAEXXZ");
  BIND(length, "?GetLength@RCArchive@@QBEHXZ");
  BIND(lock_bytes, "?Lock@RCArchiveMem@@QAEPAXXZ");
  BIND(unlock, "?Unlock@RCArchiveMem@@QAEXXZ");
#undef BIND
  return construct && destroy && flush && length && lock_bytes && unlock;
}
