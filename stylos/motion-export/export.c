#define UNICODE
#define _UNICODE
#define PreviewTitle L"导出动检预览视频"
enum { PreviewCommand = 41003 };
#include <windows.h>

// The common dialog declarations require the base Win32 types.
#include <commdlg.h>
#include <dlgs.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <stddef.h>

#include "../../retas-devkit/background_tasks.h"
#include "../exposure-cache/preview_client.h"

typedef struct {
  WCHAR directory[MAX_PATH], base[80];
  DWORD ask, layers, folder, lo, format;
} Options;
static const WCHAR key[] =
    L"Software\\CELSYS\\RETAS STUDIO\\Stylos\\MotionExport";
static const RetasBackgroundTasks* tasks;
static RetasBeginCommit commit_task;
static const WCHAR* const extension[] = {L".mp4", L".avi", L".mkv"};
static const WCHAR* const format_name[] = {L"MP4", L"AVI", L"MKV"};

static Options options(void) {
  Options result = {0};
  DWORD n = sizeof(result);
  if (RegGetValueW(HKEY_CURRENT_USER, key, L"Options", RRF_RT_REG_BINARY, NULL,
                   &result, &n) != ERROR_SUCCESS ||
      (n != sizeof(result) && n != offsetof(Options, format)) ||
      result.directory[MAX_PATH - 1] || result.base[79])
    result = (Options){.ask = 1};
  if (result.format >= 3)
    result.format = 0;
  return result;
}
static INT_PTR CALLBACK preferences(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == WM_INITDIALOG) {
    Options o = options();
    SendDlgItemMessageW(w, 201, EM_SETLIMITTEXT, MAX_PATH - 1, 0);
    SendDlgItemMessageW(w, 202, EM_SETLIMITTEXT, 79, 0);
    SetDlgItemTextW(w, 201, o.directory);
    SetDlgItemTextW(w, 202, o.base);
    for (unsigned i = 0; i < ARRAYSIZE(format_name); ++i)
      SendDlgItemMessageW(w, 208, CB_ADDSTRING, 0, (LPARAM)format_name[i]);
    SendDlgItemMessageW(w, 208, CB_SETCURSEL, o.format, 0);
    DWORD flags[] = {o.ask, o.layers, o.folder, o.lo};
    for (int i = 0; i < 4; i++)
      CheckDlgButton(w, 203 + i, flags[i] ? BST_CHECKED : BST_UNCHECKED);
    return TRUE;
  }
  if (m == WM_COMMAND && LOWORD(wp) == 207) {
    BROWSEINFOW info = {.hwndOwner = w,
                        .lpszTitle = L"默认导出位置",
                        .ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE};
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
    if (item) {
      WCHAR path[MAX_PATH];
      if (SHGetPathFromIDListW(item, path))
        SetDlgItemTextW(w, 201, path);
      CoTaskMemFree(item);
    }
    return TRUE;
  }
  return FALSE;
}
static HWND WINAPI create_page(HWND parent, RECT area) {
  return settings_page(parent, area, preferences);
}
static void WINAPI accept_page(HWND w) {
  Options o = {0};
  GetDlgItemTextW(w, 201, o.directory, MAX_PATH);
  GetDlgItemTextW(w, 202, o.base, 80);
  LRESULT selected = SendDlgItemMessageW(w, 208, CB_GETCURSEL, 0, 0);
  if (selected >= 0 && selected < 3)
    o.format = (DWORD)selected;
  o.ask = IsDlgButtonChecked(w, 203) == BST_CHECKED;
  o.layers = IsDlgButtonChecked(w, 204) == BST_CHECKED;
  o.folder = IsDlgButtonChecked(w, 205) == BST_CHECKED;
  o.lo = IsDlgButtonChecked(w, 206) == BST_CHECKED;
  if (RegSetKeyValueW(HKEY_CURRENT_USER, key, L"Options", REG_BINARY, &o,
                      sizeof(o)) != ERROR_SUCCESS)
    MessageBoxW(w, L"无法保存导出设置。", PreviewTitle, MB_ICONERROR);
}

typedef struct {
  PreviewClient client;
  Options settings;
  WCHAR destination[MAX_PATH], directory[MAX_PATH];
  BOOL replace;
  DWORD ticket;
} Export;
static Export* preparing;
static void part(WCHAR* name, size_t limit, const WCHAR* value) {
  size_t pos = wcslen(name);
  if (!*value || pos + 2 >= limit)
    return;
  if (pos)
    name[pos++] = L'_';
  while (*value && pos + 1 < limit) {
    WCHAR c = *value++;
    name[pos++] = (c < 32 || wcschr(L"<>:\"/\\|?*", c)) ? L'_' : c;
  }
  while (pos && (name[pos - 1] == L'.' || name[pos - 1] == L' '))
    --pos;
  if (pos && name[pos - 1] >= 0xd800 && name[pos - 1] <= 0xdbff)
    --pos;
  name[pos] = 0;
}
static UINT_PTR CALLBACK file_options(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == WM_NOTIFY) {
    OFNOTIFYW* notice = (OFNOTIFYW*)lp;
    if (notice->hdr.code == CDN_TYPECHANGE &&
        notice->lpOFN->nFilterIndex >= 1 && notice->lpOFN->nFilterIndex <= 3) {
      const WCHAR* ext = extension[notice->lpOFN->nFilterIndex - 1];
      HWND dialog = GetParent(w);
      SendMessageW(dialog, CDM_SETDEFEXT, 0, (LPARAM)(ext + 1));
      WCHAR name[MAX_PATH];
      LRESULT count = SendMessageW(dialog, CDM_GETSPEC, MAX_PATH, (LPARAM)name);
      if (count > 0 && count < MAX_PATH) {
        WCHAR* suffix = PathFindExtensionW(name);
        for (unsigned i = 0; i < ARRAYSIZE(extension); ++i)
          if (!_wcsicmp(suffix, extension[i])) {
            wcscpy(suffix, ext);
            SendMessageW(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)name);
            break;
          }
      }
    }
  }
  return 0;
}

static BOOL destination(Export* job) {
  PreviewControl* r = job->client.data;
  Options* o = &job->settings;
  WCHAR parent[MAX_PATH], stem[MAX_PATH], name[190] = {0};
  wcscpy(parent, r->sheet);
  PathRemoveFileSpecW(parent);
  wcscpy(stem, PathFindFileNameW(r->sheet));
  PathRemoveExtensionW(stem);
  if (o->folder)
    part(name, 150, PathFindFileNameW(parent));
  part(name, 165, o->base[0] ? o->base : stem);
  if (o->layers) {
    for (int i = 0; i < 2 * r->layers; i++)
      if (r->enabled[i])
        part(name, 180, r->labels[i]);
  }
  if (o->lo)
    part(name, 186, L"LO");
  if (!*name)
    wcscpy(name, L"动检");
  wcscat(name, extension[o->format]);
  const WCHAR* dir = o->directory[0] ? o->directory : parent;
  if (PathIsRelativeW(dir) || !PathCombineW(job->destination, dir, name)) {
    MessageBoxW(main_frame, L"默认导出目录需要是有效的绝对路径。", PreviewTitle,
                MB_ICONERROR);
    return FALSE;
  }
  if (o->ask) {
    OPENFILENAMEW dialog = {
        .lStructSize = sizeof(dialog),
        .hwndOwner = main_frame,
        .lpstrFile = job->destination,
        .nMaxFile = MAX_PATH,
        .lpstrFilter =
            L"MP4 视频 (*.mp4)\0*.mp4\0AVI 视频 (*.avi)\0*.avi\0Matroska 视频 "
            L"(*.mkv)\0*.mkv\0",
        .lpstrDefExt = extension[o->format] + 1,
        .nFilterIndex = o->format + 1,
        .lpfnHook = file_options,
        .Flags = OFN_ENABLEHOOK | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST |
                 OFN_NOCHANGEDIR | OFN_EXPLORER};
    if (!GetSaveFileNameW(&dialog))
      return FALSE;
    const WCHAR* ext = PathFindExtensionW(job->destination);
    unsigned i = 0;
    while (i < ARRAYSIZE(extension) && _wcsicmp(ext, extension[i]))
      ++i;
    if (i == ARRAYSIZE(extension)) {
      MessageBoxW(main_frame, L"请选择 .mp4、.avi 或 .mkv 文件。", PreviewTitle,
                  MB_ICONINFORMATION);
      return FALSE;
    }
    o->format = i;
    job->replace = PathFileExistsW(job->destination);
  }
  wcscpy(job->directory, job->destination);
  PathRemoveFileSpecW(job->directory);
  if (!PathIsDirectoryW(job->directory)) {
    MessageBoxW(main_frame, L"导出目录不存在，请在插件设置中选择可写文件夹。",
                PreviewTitle, MB_ICONERROR);
    return FALSE;
  }
  return TRUE;
}
static BOOL publish(Export* job) {
  WCHAR original[MAX_PATH];
  wcscpy(original, job->destination);
  PathRemoveExtensionW(original);
  for (unsigned i = 1; i <= 9999; i++) {
    if (i > 1 && swprintf(job->destination, MAX_PATH, L"%ls (%u)%ls", original,
                          i, extension[job->settings.format]) < 0)
      return FALSE;
    if (MoveFileExW(job->client.data->temporary, job->destination,
                    MOVEFILE_WRITE_THROUGH |
                        (job->replace ? MOVEFILE_REPLACE_EXISTING : 0)))
      return TRUE;
    DWORD err = GetLastError();
    if (job->settings.ask ||
        (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS))
      return FALSE;
  }
  return FALSE;
}
static VOID CALLBACK encode(PTP_CALLBACK_INSTANCE instance, void* argument) {
  Export* job = argument;
  DWORD ticket = job->ticket;
  PreviewControl* r = job->client.data;
  TaskBudget grant;
  TaskState state, result = TaskFailed;
  WCHAR detail[MAX_PATH] = L"视频导出失败";
  WCHAR cleanup[MAX_PATH];
  do {
    state = tasks->acquire(ticket, &grant);
    if (state == TaskQueued)
      Sleep(80);
  } while (state == TaskQueued);
  if (state != TaskGranted)
    goto done;
  DWORD length = GetModuleFileNameW(module, r->encoder, MAX_PATH);
  if (!length || length >= MAX_PATH || !PathRemoveFileSpecW(r->encoder) ||
      !PathAppendW(r->encoder, L"StylosVideoEncoder.dll"))
    goto done;
  WCHAR temporary[MAX_PATH] = {0};
  if (!GetTempFileNameW(job->directory, L"smv", 0, temporary)) {
    wcscpy(detail, L"无法在导出目录创建临时文件");
    goto done;
  }
  if (swprintf(r->temporary, MAX_PATH, L"%ls%ls", temporary,
               extension[job->settings.format]) < 0 ||
      !MoveFileW(temporary, r->temporary)) {
    r->temporary[0] = 0;
    DeleteFileW(temporary);
    wcscpy(detail, L"无法保留临时视频文件");
    goto done;
  }
  wcscpy(r->directory, grant.directory);
  r->threads = grant.threads;
  r->memory_mib = grant.memory_mib;
  r->disk_mib = grant.disk_mib;
  WCHAR activity[32];
  swprintf(activity, 32, L"正在导出 %ls", format_name[job->settings.format]);
  SetEvent(job->client.go);
  for (;;) {
    if (tasks->acquire(ticket, NULL) != TaskGranted) {
      result = TaskCancelled;
      break;
    }
    LONG status = preview_state(&job->client);
    if (status == PreviewError) {
      if (r->error[0])
        lstrcpynW(detail, r->error, MAX_PATH);
      break;
    }
    if (status == PreviewComplete) {
      if (!commit_task(ticket, FALSE)) {
        result = TaskCancelled;
        break;
      }
      if (publish(job)) {
        result = TaskDone;
        wcscpy(detail, job->destination);
      } else {
        wcscpy(detail, L"无法写入目标文件，原文件已保留");
      }
      break;
    }
    tasks->progress(ticket, InterlockedCompareExchange(&r->progress, 0, 0),
                    r->frames, activity);
    WaitForSingleObject(job->client.process, 100);
  }
done:
  wcscpy(cleanup, r->temporary);
  LONG completed = r->progress, total = r->frames;
  close_preview(&job->client);
  if (*cleanup && result != TaskDone)
    DeleteFileW(cleanup);
  tasks->progress(ticket, completed, total, detail);
  tasks->finish(ticket, result);
  tasks->release(ticket);
  free(job);
}
static void CALLBACK prepared(HWND w, UINT m, UINT_PTR timer, DWORD time) {
  Export* job = preparing;
  if (!job)
    return;
  LONG state = preview_state(&job->client);
  if (state == PreviewOpening)
    return;
  KillTimer(NULL, timer);
  preparing = NULL;
  if (state == PreviewError) {
    show_preview_error(&job->client);
  } else if (destination(job)) {
    WCHAR label[96];
    lstrcpynW(label, PathFindFileNameW(job->destination), ARRAYSIZE(label));
    job->ticket = tasks->enqueue(L"motion-export", label, 0, 0, 0, 0);
    if (job->ticket && TrySubmitThreadpoolCallback(encode, job, NULL))
      return;
    if (job->ticket) {
      tasks->finish(job->ticket, TaskFailed);
      tasks->release(job->ticket);
    }
    MessageBoxW(main_frame, L"无法将导出加入后台任务。", PreviewTitle,
                MB_ICONERROR);
  }
  close_preview(&job->client);
  free(job);
}
static void invoke_preview(void) {
  if (preparing)
    return;
  Export* job = calloc(1, sizeof(*job));
  if (!job)
    return;
  job->settings = options();
  if (open_preview_from(&job->client, TRUE, NULL)) {
    preparing = job;
    if (SetTimer(NULL, 0, 45, prepared))
      return;
    preparing = NULL;
    close_preview(&job->client);
  }
  free(job);
}
static LRESULT CALLBACK menu_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR ref) {
  if (m == WM_COMMAND && !lp && LOWORD(wp) == PreviewCommand) {
    invoke_preview();
    return 0;
  }
  return DefSubclassProc(w, m, wp, lp);
}
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* p) {
  if (!preview_init(host, p))
    return FALSE;
  tasks = host->service(RETAS_BACKGROUND_TASKS);
  commit_task = host->service(RETAS_BACKGROUND_COMMIT);
  RetasRegisterBackgroundProvider reg =
      host->service(RETAS_BACKGROUND_PROVIDER);
  if (!tasks || !commit_task || !reg || !reg(L"motion-export", PreviewTitle))
    return FALSE;
  p->create_page = create_page;
  p->accept_page = accept_page;
  return TRUE;
}
