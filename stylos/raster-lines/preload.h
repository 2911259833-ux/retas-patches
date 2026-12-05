#pragma once
#include <stdint.h>

#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/cel_file_types.h"

typedef struct Pending {
  struct Pending* next;
  HANDLE mapping, process, job;
  DWORD size, ticket, device;
  WCHAR map_name[96], method[MAX_PATH], path[MAX_PATH];
  BY_HANDLE_FILE_INFORMATION identity;
} Pending;
static Pending* queue;
static struct {
  WCHAR path[MAX_PATH];
  int method;
  DWORD device;
} prepared_cels[128];
static unsigned prepared_next;
static BOOL WINAPI previously_prepared(const WCHAR* path) {
  for (unsigned i = 0; i < ARRAYSIZE(prepared_cels); ++i)
    if (prepared_cels[i].method == index_of_saved() && prepared_cels[i].device == device &&
        !_wcsicmp(path, prepared_cels[i].path))
      return TRUE;
  return FALSE;
}
static const RetasBackgroundTasks* scheduler;
static BOOL(WINAPI* loading)(void);
static const RetasCelCanvas* canvases;
static WCHAR helper[MAX_PATH];
static DWORD sequence;
static HWND mailbox;
// Skip bounded, big-endian archive sections. Only declared layer family words
// count; compressed pixels and embedded thumbnails can contain the same bytes.
static DWORD be32(const BYTE* p) {
  return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | p[3];
}
static BOOL raster_layers(const BYTE* p, DWORD size) {
  if (size < 18 || (memcmp(p, "CCEL", 4) && memcmp(p, "CDGA", 4)))
    return FALSE;
  DWORD pos = 6;
  for (int i = 0; i < 2; ++i) {
    if (size - pos < 4)
      return FALSE;
    DWORD n = be32(p + pos);
    pos += 4;
    if (n > size - pos)
      return FALSE;
    pos += n;
  }
  if (size - pos < 12)
    return FALSE;
  DWORD n = be32(p + pos);
  pos += 4;
  if (n < 8 || n > size - pos)
    return FALSE;
  DWORD end = pos + n, count = be32(p + pos);
  pos += 8;
  while (count--) {
    if (end - pos < 8)
      return FALSE;
    DWORD family = be32(p + pos);
    n = be32(p + pos + 4);
    pos += 8;
    if (n > end - pos)
      return FALSE;
    if ((family >> 28) == 1)
      return TRUE;
    pos += n;
  }
  return FALSE;
}
static BOOL raster_enabled(void) {
  DWORD enabled = 1, len = 4;
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\RETAS\\Stylos\\LineSelection",
               L"Raster", RRF_RT_REG_DWORD, NULL, &enabled, &len);
  return enabled != 0;
}
static DWORD enqueue_recognition(void) {
  DWORD ticket = scheduler->enqueue(L"raster-lines", L"识别胶片光栅线稿", -1, 4, 0, 1);
  if (ticket && loading()) scheduler->set_ready(ticket, FALSE);
  return ticket;
}
static void WINAPI admitted(const WCHAR* path, HANDLE loaded) {
  if (!canvas_file(path) || !raster_enabled())
    return;
  HANDLE file = loaded ? loaded
                       : CreateFileW(path, GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                                     OPEN_EXISTING, 0, NULL);
  if (file == INVALID_HANDLE_VALUE)
    return;
  BY_HANDLE_FILE_INFORMATION info;
  WCHAR method[MAX_PATH], dir[MAX_PATH];
  if (!GetFileInformationByHandle(file, &info) || info.nFileSizeHigh ||
      info.nFileSizeLow > 256u * 1024 * 1024 || !chosen(method, dir))
    goto done;
  for (Pending* p = queue; p; p = p->next)
    if (!_wcsicmp(p->path, path) && !wcscmp(p->method, method) && p->device == device &&
        info.nFileIndexLow == p->identity.nFileIndexLow &&
        info.nFileIndexHigh == p->identity.nFileIndexHigh &&
        !CompareFileTime(&info.ftLastWriteTime, &p->identity.ftLastWriteTime))
      goto done;
  Pending* p = calloc(1, sizeof(*p));
  if (!p)
    goto done;
  swprintf(p->map_name, 96, L"Local\\StylosCelLines-%lu-%lu-%lu",
           GetCurrentProcessId(), GetTickCount(), ++sequence);
  p->mapping = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, p->map_name);
  BOOL raster = p->mapping != NULL;
  if (raster && cel_file(path)) {
    const BYTE* view = MapViewOfFile(p->mapping, FILE_MAP_READ, 0, 0, 0);
    raster = view && raster_layers(view, info.nFileSizeLow);
    if (view) UnmapViewOfFile(view);
  }
  if (raster) {
    p->ticket = enqueue_recognition();
    p->device = device;
    wcscpy(p->method, method);
    wcscpy(p->path, path);
    p->identity = info;
    p->size = info.nFileSizeLow;
    Pending** tail = &queue;
    while (*tail)
      tail = &(*tail)->next;
    *tail = p;
  } else {
    if (p->mapping)
      CloseHandle(p->mapping);
    free(p);
  }
done:
  if (!loaded)
    CloseHandle(file);
}
static BOOL launch_preload(Pending* p, DWORD threads) {
  WCHAR cmd[4 * MAX_PATH + 160];
  const WCHAR* ext = wcsrchr(p->path, L'.');
  swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" \"%ls\" %lu \"%ls\" \"%ls\" %ls %lu", helper,
           p->map_name, p->size, p->method, cache_dirs[p->device], ext + 1, threads);
  STARTUPINFOW si = {sizeof(si)};
  PROCESS_INFORMATION pi = {0};
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = {0};
  lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  p->job = CreateJobObjectW(NULL, NULL);
  if (!p->job ||
      !SetInformationJobObject(p->job, JobObjectExtendedLimitInformation, &lim,
                               sizeof(lim)) ||
      !CreateProcessW(
          helper, cmd, NULL, NULL, FALSE,
          CREATE_SUSPENDED | CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
          NULL, NULL, &si, &pi))
    return FALSE;
  p->process = pi.hProcess;
  BOOL ok = AssignProcessToJobObject(p->job, pi.hProcess) &&
            ResumeThread(pi.hThread) != (DWORD)-1;
  if (!ok)
    TerminateProcess(pi.hProcess, 1);
  CloseHandle(pi.hThread);
  return ok;
}
static BOOL rescan_methods;
static void CALLBACK poll_jobs(HWND w, UINT msg, UINT_PTR id, DWORD time) {
  // The loader may already have announced this canvas while recognition was off.
  static DWORD last_check;
  static BOOL enabled = TRUE;
  if (rescan_methods || time - last_check >= 500) {
    last_check = time;
    BOOL now = raster_enabled();
    RetasCanvasInfo info;
    if (now && (!enabled || rescan_methods) && canvases && canvases->active(&info)) {
      admitted(info.active, NULL);
      RetasCanvasRow row;
      for (unsigned i = 0; canvases->row(info.id, i, &row); ++i)
        if (_wcsicmp(row.path, info.active) && canvases->loaded(info.id, row.cookie))
          admitted(row.path, NULL);
    }
    rescan_methods = FALSE;
    enabled = now;
  }
  BOOL busy = loading();
  for (Pending** link = &queue; *link;) {
    Pending* p = *link;
    BOOL outdated = p->device != device || wcscmp(p->method, methods[index_of_saved()].exe) != 0;
    if (!p->ticket && !outdated) {
      p->ticket = enqueue_recognition();
      if (!p->ticket)
        break;
    }
    TaskState s = outdated ? TaskCancelled : scheduler->acquire(p->ticket, NULL);
    if (s != TaskStopping && s != TaskCancelled && enabled) {
      // A newly admitted load can require the whole memory pool. Release
      // a running inference grant so the interactive load can start.
      if (busy && p->job && WaitForSingleObject(p->process, 0) == WAIT_TIMEOUT) {
        CloseHandle(p->job);
        p->job = NULL;
      }
      if (p->process && !p->job) {
        if (WaitForSingleObject(p->process, 0) == WAIT_TIMEOUT) {
          link = &p->next;
          continue;
        }
        CloseHandle(p->process);
        p->process = NULL;
        scheduler->set_ready(p->ticket, FALSE);
      }
      if (busy && !p->process) {
        scheduler->set_ready(p->ticket, FALSE);
        link = &p->next;
        continue;
      } else if (!p->process) {
        TaskBudget budget;
        scheduler->set_ready(p->ticket, TRUE);
        s = scheduler->acquire(p->ticket, &budget);
        if (s == TaskGranted) {
          if (launch_preload(p, budget.threads)) {
            scheduler->progress(p->ticket, 0, 1, p->path);
            link = &p->next;
            continue;
          }
          s = TaskFailed;
        } else if (s == TaskQueued) {
          link = &p->next;
          continue;
        }
      } else {
        DWORD status;
        if (!GetExitCodeProcess(p->process, &status))
          s = TaskFailed;
        else if (status == STILL_ACTIVE) {
          link = &p->next;
          continue;
        } else
          s = status ? TaskFailed : TaskDone;
      }
    } else
      s = TaskCancelled;
    if (s == TaskDone && !previously_prepared(p->path)) {
      unsigned i = prepared_next++ % ARRAYSIZE(prepared_cels);
      wcscpy(prepared_cels[i].path, p->path);
      prepared_cels[i].method = index_of_saved();
      prepared_cels[i].device = p->device;
    }
    if (p->job)
      CloseHandle(p->job);
    if (p->process)
      CloseHandle(p->process);
    CloseHandle(p->mapping);
    if (p->ticket) {
      scheduler->finish(p->ticket, s);
      scheduler->release(p->ticket);
    }
    *link = p->next;
    free(p);
  }
}
static BOOL init_preload(const RetasHost* host) {
  scheduler = host->service(RETAS_BACKGROUND_TASKS);
  loading = host->service(RETAS_CEL_LOADING);
  canvases = host->service(RETAS_CEL_CANVAS);
  RetasSubscribeCelLoaded subscribe = host->service(RETAS_CEL_LOADED);
  RetasRegisterBackgroundProvider reg =
      host->service(RETAS_BACKGROUND_PROVIDER);
  if (!scheduler || !loading || !subscribe || !reg ||
      !reg(L"raster-lines", L"位图线条识别"))
    return FALSE;
  if (!GetModuleFileNameW(NULL, helper, MAX_PATH))
    return FALSE;
  WCHAR* leaf = wcsrchr(helper, L'\\');
  if (!leaf || leaf - helper + 24 >= MAX_PATH)
    return FALSE;
  wcscpy(leaf + 1, L"StylosRasterCel64.exe");
  mailbox = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE,
                            NULL, module, NULL);
  return mailbox && SetTimer(mailbox, 1, 80, poll_jobs) && subscribe(admitted);
}
