#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/motion_preview.h"
#include "../../retas-devkit/plugin.h"
extern const RetasMotionPreviewCache motion_native_previews;

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->size < sizeof(*plugin))
    return FALSE;
  const RetasBackgroundTasks* tasks = host->service(RETAS_BACKGROUND_TASKS);
  HMODULE engine = GetModuleHandleW(L"MotionRender.dll");
  typedef void(__cdecl * Bind)(const RetasBackgroundTasks*);
  Bind bind =
      engine ? (Bind)GetProcAddress(engine, "BindBackgroundTasks") : NULL;
  if (!tasks || !bind)
    return FALSE;
  RetasRegisterBackgroundProvider registerProvider =
      (RetasRegisterBackgroundProvider)host->service(RETAS_BACKGROUND_PROVIDER);
  if (registerProvider && !registerProvider(L"motion-check", L"动检预渲染"))
    return FALSE;
  bind(tasks);
  return host->provide(RETAS_MOTION_PREVIEW_CACHE,
                       (void*)&motion_native_previews);
}
