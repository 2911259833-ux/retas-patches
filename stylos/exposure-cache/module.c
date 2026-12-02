#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/motion_preview.h"
#include "../../retas-devkit/plugin.h"

typedef int(__attribute__((thiscall)) * OpenDocument)(void*, void*);
typedef void(__cdecl* OpenSheet)(void*);
typedef void(__cdecl* BindTasks)(const RetasBackgroundTasks*);
static OpenDocument open_document;
static OpenSheet open_sheet;

// The playback image reports this event itself. With only the cache installed,
// observe the same successful score-document open on its owning thread.
static int __attribute__((thiscall)) score_open(void* document, void* file) {
  int ok = open_document(document, file);
  if (ok) {
    open_sheet(document);
  }
  return ok;
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->size < sizeof(*plugin)) {
    return FALSE;
  }
  const RetasBackgroundTasks* tasks = host->service(RETAS_BACKGROUND_TASKS);
  RetasRegisterBackgroundProvider reg =
      host->service(RETAS_BACKGROUND_PROVIDER);
  if (!tasks || !reg || !host->service(RETAS_CEL_PREVIEW_SOURCE)) {
    return FALSE;
  }
  BYTE* base = (BYTE*)GetModuleHandleW(NULL);
  OpenDocument* slot = (OpenDocument*)(base + 0x5dca18);
  open_document = (OpenDocument)(base + 0xf3fb0);
  if (*slot != open_document) {
    return FALSE;
  }
  HMODULE engine = GetModuleHandleW(L"MotionRender.dll");
  BOOL linked = base[0xf3fcd] == 0xe9;
  if (!engine) {
    return FALSE;
  }
  BindTasks bind = (BindTasks)GetProcAddress(engine, "BindBackgroundTasks");
  open_sheet = (OpenSheet)GetProcAddress(engine, "OpenSheet");
  if (!bind || !open_sheet || !reg(L"exposure-cache", L"后台曝光缓存")) {
    return FALSE;
  }
  if (!linked) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) {
      return FALSE;
    }
    void* prior = InterlockedCompareExchangePointer(
        (void* volatile*)slot, (void*)score_open, (void*)open_document);
    VirtualProtect(slot, sizeof(*slot), old, &old);
    if (prior != (void*)open_document) {
      return FALSE;
    }
  }
  bind(tasks);
  if (!linked) {
    BYTE* app = *(BYTE**)(base + 0x7095c8);
    if (app) {
      BYTE* window = ((BYTE * (__attribute__((thiscall))*)(void*, DWORD, int))(
          *(void***)app)[0x38 / 4])(app, 0x53434f52, 0);
      if (window) {
        void* doc = ((void*(__attribute__((thiscall))*)(void*))(
            *(void***)window)[0xa0 / 4])(window);
        if (doc && *(BYTE**)doc == base + 0x5dc9cc) {
          open_sheet(doc);
        }
      }
    }
  }
  return TRUE;
}
