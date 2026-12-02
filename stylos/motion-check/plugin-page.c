#include "../../retas-devkit/motion_preview.h"
#include "../../retas-devkit/plugin.h"

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  return host && plugin && host->abi == RETAS_PLUGIN_ABI &&
         plugin->size >= sizeof(*plugin) &&
         host->service(RETAS_CEL_PREVIEW_SOURCE) &&
         GetModuleHandleW(L"MotionRender.dll") != NULL;
}
