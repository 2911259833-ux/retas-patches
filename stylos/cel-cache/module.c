#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/motion_preview.h"
#include "../../retas-devkit/plugin.h"
#include "../multi-cel/native.h"
extern const RetasMotionPreviewCache motion_native_previews;
extern const RetasCelPreviewSource cel_preview_source;
static const RetasBackgroundTasks* tasks;
static BOOL(__cdecl* prepare)(const WCHAR*, DWORD, const TaskBudget*);
static void(__cdecl* release)(DWORD);
typedef struct {
  DWORD ticket;
  WCHAR path[MAX_PATH];
  FILETIME stamp;
} CelJob;
static HANDLE worker;
static CelJob active;
static HWND frame;
static BOOL CALLBACK locate_frame(HWND w, LPARAM ignored) {
  WCHAR cls[32];
  if (!GetClassNameW(w, cls, 32) || wcscmp(cls, L"DrawFrameWnd")) {
    return TRUE;
  }
  frame = w;
  return FALSE;
}
static DWORD WINAPI prepare_one(void* ignored) {
  TaskBudget grant;
  TaskState state;
  while ((state = tasks->acquire(active.ticket, &grant)) == TaskQueued) {
    Sleep(40);
  }
  TaskState result = TaskCancelled;
  if (state == TaskGranted) {
    result =
        prepare(active.path, active.ticket, &grant) ? TaskDone : TaskFailed;
    release(active.ticket);
    if (result == TaskDone) {
      tasks->progress(active.ticket, 1, 1, active.path);
    }
  }
  tasks->finish(active.ticket, result);
  tasks->release(active.ticket);
  return 0;
}
static void CALLBACK observe(HWND unused, UINT msg, UINT_PTR timer, DWORD now) {
  if (worker) {
    if (WaitForSingleObject(worker, 0) == WAIT_TIMEOUT) {
      return;
    }
    CloseHandle(worker);
    worker = NULL;
  }
  if (!frame) {
    EnumThreadWindows(GetCurrentThreadId(), locate_frame, 0);
  }
  HWND mdi = frame ? FindWindowExW(frame, NULL, L"MDIClient", NULL) : NULL;
  HWND canvas = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  WCHAR path[MAX_PATH];
  WIN32_FILE_ATTRIBUTE_DATA attr;
  if (!cel_path(cel_window(canvas), path) || !cel_file(path) ||
      !GetFileAttributesExW(path, GetFileExInfoStandard, &attr)) {
    return;
  }
  if (!_wcsicmp(path, active.path) &&
      !CompareFileTime(&attr.ftLastWriteTime, &active.stamp)) {
    return;
  }
  DWORD ticket = tasks->enqueue(L"cel-cache", path, -1, 1, 0, 0);
  if (!ticket) {
    return;
  }
  active.ticket = ticket;
  wcscpy(active.path, path);
  active.stamp = attr.ftLastWriteTime;
  worker = CreateThread(NULL, 0, prepare_one, NULL, 0, NULL);
  if (!worker) {
    tasks->finish(ticket, TaskFailed);
    tasks->release(ticket);
    active.path[0] = 0;
  }
}
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || host->abi != RETAS_PLUGIN_ABI || !plugin ||
      plugin->size < sizeof(*plugin) || !native_init()) {
    return FALSE;
  }
  tasks = host->service(RETAS_BACKGROUND_TASKS);
  RetasRegisterBackgroundProvider reg =
      host->service(RETAS_BACKGROUND_PROVIDER);
  if (!tasks || !reg) {
    return FALSE;
  }
  WCHAR path[MAX_PATH];
  DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
  WCHAR* name = n && n < MAX_PATH ? wcsrchr(path, L'\\') : NULL;
  if (!name ||
      (size_t)(name - path) + ARRAYSIZE(L"\\MotionRender.dll") > MAX_PATH) {
    return FALSE;
  }
  wcscpy(name + 1, L"MotionRender.dll");
  HMODULE engine = LoadLibraryW(path);
  if (!engine) {
    return FALSE;
  }
  prepare = (void*)GetProcAddress(engine, "PrepareCachedCel");
  release = (void*)GetProcAddress(engine, "ReleaseCachedCel");
  typedef void(__cdecl * Bind)(const RetasBackgroundTasks*);
  Bind bind = (Bind)GetProcAddress(engine, "BindBackgroundTasks");
  if (!prepare || !release || !bind || !reg(L"cel-cache", L"后台胶片缓存")) {
    return FALSE;
  }
  bind(tasks);
  motion_native_previews.connect();
  UINT_PTR timer = SetTimer(NULL, 0, 450, observe);
  if (timer &&
      host->provide(RETAS_CEL_PREVIEW_SOURCE, (void*)&cel_preview_source) &&
      host->provide(RETAS_MOTION_PREVIEW_CACHE,
                    (void*)&motion_native_previews)) {
    return TRUE;
  }
  if (timer) {
    KillTimer(NULL, timer);
  }
  return FALSE;
}
