#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/motion_preview.h"
#include "../../retas-devkit/plugin.h"
#include "../multi-cel/native.h"
#include "../background-tasks/resources.h"
extern const RetasMotionPreviewCache motion_native_previews;
extern const RetasCelPreviewSource cel_preview_source;
static const RetasBackgroundTasks* tasks;
static BOOL(__cdecl* prepare)(const WCHAR*, DWORD, const TaskBudget*);
static void(__cdecl* release)(DWORD);
static BOOL(__cdecl* renderer_ready)(void);
static BOOL(__cdecl* prepare_with_path)(const WCHAR*, DWORD, const TaskBudget*,
                                        WCHAR*);
typedef struct {
  FILETIME updated;
  DWORD high, low;
} FileVersion;
static BOOL file_version(const WCHAR* path, FileVersion* version) {
  WIN32_FILE_ATTRIBUTE_DATA a;
  if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a) ||
      a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
    return FALSE;
  *version = (FileVersion){a.ftLastWriteTime, a.nFileSizeHigh, a.nFileSizeLow};
  return TRUE;
}
typedef struct {
  WCHAR path[MAX_PATH], artifact[MAX_PATH];
  FileVersion source, output;
  ULONGLONG retry_at;
} PreparedCel;
static PreparedCel recent[256];
static unsigned next_slot;
static struct CacheContext {
  WCHAR directory[MAX_PATH];
  FileVersion color, vector;
} context;
static BOOL update_context(void) {
  struct CacheContext now = {0};
  RenderSettings settings = render_settings();
  if (!render_cache_path(&settings, now.directory))
    return FALSE;
  WCHAR appdata[MAX_PATH], file[MAX_PATH];
  DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
  if (!n || n >= MAX_PATH)
    return FALSE;
  const WCHAR* suffixes[] = {
      L"\\CELSYS\\RETAS "
      L"STUDIO\\Stylos\\2.0\\Preference\\Data\\AppColor\\pref.pff",
      L"\\CELSYS\\RETAS "
      L"STUDIO\\Stylos\\2.0\\Preference\\Data\\AppVecSetting\\pref.pff"};
  for (int i = 0; i < 2; ++i) {
    if (n + wcslen(suffixes[i]) >= MAX_PATH)
      return FALSE;
    wcscpy(file, appdata);
    wcscat(file, suffixes[i]);
    file_version(file, i ? &now.vector : &now.color);
  }
  if (memcmp(&now, &context, sizeof(now))) {
    context = now;
    memset(recent, 0, sizeof(recent));
    return TRUE;
  }
  return FALSE;
}
static BOOL cached(const WCHAR* path, const FileVersion* source) {
  for (unsigned i = 0; i < ARRAYSIZE(recent); ++i) {
    PreparedCel* cel = &recent[i];
    if (*cel->path && !_wcsicmp(path, cel->path)) {
      if (!*cel->artifact && !memcmp(source, &cel->source, sizeof(*source)) &&
          GetTickCount64() < cel->retry_at)
        return TRUE;
      FileVersion output;
      if (!memcmp(source, &cel->source, sizeof(output)) &&
          file_version(cel->artifact, &output) &&
          !memcmp(&output, &cel->output, sizeof(output)))
        return TRUE;
      cel->path[0] = 0;
    }
  }
  return FALSE;
}
typedef struct {
  DWORD ticket;
  WCHAR path[MAX_PATH];
  FileVersion source;
  WCHAR published[MAX_PATH];
} CelJob;
static HANDLE worker;
static CelJob active;
static HWND frame;
static WCHAR observed[MAX_PATH];
static FileVersion observed_version;
static DWORD since;
static BOOL attempted;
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
    result = (prepare_with_path ? prepare_with_path(active.path, active.ticket,
                                                    &grant, active.published)
                                : prepare(active.path, active.ticket, &grant))
                 ? TaskDone
                 : TaskFailed;
    release(active.ticket);
    if (result == TaskDone) {
      tasks->progress(active.ticket, 1, 1, active.path);
    }
  }
  tasks->finish(active.ticket, result);
  tasks->release(active.ticket);
  return result == TaskDone;
}
static void CALLBACK observe(HWND unused, UINT msg, UINT_PTR timer, DWORD now) {
  if (worker) {
    if (WaitForSingleObject(worker, 0) == WAIT_TIMEOUT) {
      return;
    }
    DWORD ok = 0;
    FileVersion output;
    PreparedCel* row = &recent[next_slot++ % ARRAYSIZE(recent)];
    wcscpy(row->path, active.path);
    row->source = active.source;
    if (GetExitCodeThread(worker, &ok) && ok && *active.published &&
        file_version(active.published, &output)) {
      wcscpy(row->artifact, active.published);
      row->output = output;
      attempted = FALSE;
    } else {
      // Avoid creating a history row on every revisit to a busy renderer or
      // repeatedly unreadable cel. A new file version is eligible immediately.
      row->artifact[0] = 0;
      row->retry_at = GetTickCount64() + 30000;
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
  FileVersion source;
  if (!cel_path(cel_window(canvas), path) || !cel_file(path) ||
      !file_version(path, &source)) {
    observed[0] = 0;
    return;
  }
  BOOL changed = update_context();
  if (changed || _wcsicmp(path, observed) ||
      memcmp(&source, &observed_version, sizeof(source))) {
    wcscpy(observed, path);
    observed_version = source;
    since = now;
    attempted = FALSE;
    return;
  }
  if (now - since < 600 || attempted || cached(path, &source))
    return;
  if (renderer_ready && !renderer_ready())
    return;
  const WCHAR* leaf = wcsrchr(path, L'\\');
  WCHAR label[96];
  lstrcpynW(label,
            wcslen(path) < ARRAYSIZE(label) ? path : (leaf ? leaf + 1 : path),
            ARRAYSIZE(label));
  DWORD ticket = tasks->enqueue(L"cel-cache", label, -1, 1, 0, 0);
  if (!ticket)
    return;
  attempted = TRUE;
  active.ticket = ticket;
  wcscpy(active.path, path);
  active.source = source;
  active.published[0] = 0;
  worker = CreateThread(NULL, 0, prepare_one, NULL, 0, NULL);
  if (!worker) {
    tasks->finish(ticket, TaskFailed);
    tasks->release(ticket);
    attempted = FALSE;
    since = now;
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
  prepare_with_path = (void*)GetProcAddress(engine, "PrepareCachedCelWithPath");
  renderer_ready = (void*)GetProcAddress(engine, "CachedCelRendererReady");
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
