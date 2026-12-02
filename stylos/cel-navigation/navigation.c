#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/plugin.h"
#include "../multi-cel/host_calls.h"
static const RetasCelCanvas* api;
static BYTE* image;
typedef void(__attribute__((thiscall)) * Step)(void*, void*, int);
static void navigate(void* palette, void* control, int flags, int direction) {
  DWORD canvas = api->active(NULL);
  if (canvas) {
    api->step(canvas, direction);
    return;
  }
  ((Step)(image + (direction < 0 ? 0xdc0f0 : 0xdc250)))(palette, control,
                                                        flags);
}
static void __attribute__((thiscall)) previous(void* palette, void* control,
                                               int flags) {
  navigate(palette, control, flags, -1);
}
static void __attribute__((thiscall)) next(void* palette, void* control,
                                           int flags) {
  navigate(palette, control, flags, 1);
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || h->abi != RETAS_PLUGIN_ABI || p->size < sizeof(*p)) {
    return FALSE;
  }
  api = h->service(RETAS_CEL_CANVAS);
  image = (BYTE*)GetModuleHandleW(NULL);
  const CelCall calls[] = {{0xcf19, 0xdc0f0, previous},
                           {0xe1c5f, 0xdc0f0, previous},
                           {0xcf2c, 0xdc250, next},
                           {0xe1c44, 0xdc250, next}};
  return api && register_calls(image, calls, ARRAYSIZE(calls));
}
