#pragma once
#define LINE_TRACE 0x7469
static DWORD trace_microns = 200;
static struct {
  HANDLE mapping, process, job;
  HWND canvas;
  BYTE *doc, *layer, *history_item;
  int cursor;
  DWORD bytes;
  BOOL applying;
  WCHAR result[MAX_PATH];
} trace_job;
static void finish_trace(void) {
  if (trace_job.job) CloseHandle(trace_job.job);
  if (trace_job.process) CloseHandle(trace_job.process);
  if (trace_job.mapping) CloseHandle(trace_job.mapping);
  if (trace_job.result[0]) DeleteFileW(trace_job.result);
  ZeroMemory(&trace_job, sizeof(trace_job));
}
static void trace_error(const WCHAR* text) {
  MessageBoxW(frame, text, L"自动识别矢量线", MB_OK | MB_ICONINFORMATION);
}
static void begin_trace(void) {
  if (trace_job.process) return;
  HWND w = current_canvas();
  BYTE* doc = ptr(view_of(w), 0xac);
  BYTE* owner = current_layer(doc);
  WCHAR method[MAX_PATH] = L"", cache[MAX_PATH] = L"";
  if (!line_source(owner, method, cache)) {
    trace_error(L"请先选择可识别的作画图层。");
    return;
  }
  Job snap = {0};
  if (!capture_image(&snap, doc) || !snap.geometry_size ||
      snap.geometry_size > 256u * 1024 * 1024) {
    if (snap.geometry) HeapFree(GetProcessHeap(), 0, snap.geometry);
    trace_error(L"无法读取当前胶片。");
    return;
  }
  WCHAR name[96], temp[MAX_PATH], exe[MAX_PATH], cmd[MAX_PATH * 5 + 160];
  swprintf(name, 96, L"Local\\StylosTrace-%lu-%lu", GetCurrentProcessId(),
           ++serial);
  trace_job.mapping = CreateFileMappingW(
      INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, snap.geometry_size, name);
  void* shared = trace_job.mapping
                     ? MapViewOfFile(trace_job.mapping, FILE_MAP_WRITE, 0, 0,
                                     snap.geometry_size)
                     : NULL;
  if (shared) memcpy(shared, snap.geometry, snap.geometry_size);
  HeapFree(GetProcessHeap(), 0, snap.geometry);
  if (!shared) goto fail;
  UnmapViewOfFile(shared);
  trace_job.bytes = snap.geometry_size;
  DWORD n = GetTempPathW(MAX_PATH, temp);
  if (!n || n >= MAX_PATH ||
      !GetTempFileNameW(temp, L"LVT", 0, trace_job.result))
    goto fail;
  n = GetModuleFileNameW(NULL, exe, MAX_PATH);
  WCHAR* leaf = wcsrchr(exe, L'\\');
  if (!n || n >= MAX_PATH || !leaf || leaf - exe + 26 >= MAX_PATH) goto fail;
  wcscpy(leaf + 1, L"StylosLineSelection64.exe");
  swprintf(cmd, ARRAYSIZE(cmd),
           L"\"%ls\" --trace \"%ls\" \"%ls\" \"%ls\" \"%ls\" %lu %lu", exe,
           name, trace_job.result, method, cache, trace_microns,
           trace_job.bytes);
  trace_job.job = CreateJobObjectW(NULL, NULL);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  STARTUPINFOW si = {sizeof(si)};
  PROCESS_INFORMATION pi = {0};
  if (!trace_job.job ||
      !SetInformationJobObject(trace_job.job, JobObjectExtendedLimitInformation,
                               &limits, sizeof(limits)) ||
      !CreateProcessW(exe, cmd, NULL, NULL, FALSE,
                      CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &si,
                      &pi))
    goto fail;
  trace_job.process = pi.hProcess;
  BOOL ok = AssignProcessToJobObject(trace_job.job, pi.hProcess) &&
            ResumeThread(pi.hThread) != (DWORD)-1;
  if (!ok) TerminateProcess(pi.hProcess, 1);
  CloseHandle(pi.hThread);
  if (!ok) goto fail;
  trace_job.canvas = w;
  trace_job.doc = doc;
  trace_job.layer = owner;
  trace_job.cursor = history(doc, &trace_job.history_item);
  return;
fail:
  finish_trace();
  trace_error(L"无法启动识别进程。");
}

typedef struct {
  DWORD archive[0xac / 4];
  BYTE* bytes;
  DWORD size;
  BYTE *doc, *owner, *undo;
  int mode;
  BOOL queued;
} TraceInsert;
typedef void(CELCALL* WriteBytes)(void*, const void*, DWORD);
typedef void(CELCALL* TwoArgs)(void*, void*, int);
typedef void(CELCALL* OnePtr)(void*, void*);
typedef void(CELCALL* Refresh)(void*, int, int, int);
static void read_trace_archive(void* arg) {
  TraceInsert* tx = arg;
  HMODULE cm = GetModuleHandleW(L"rcwCmn.dll");
  WriteBytes write =
      (WriteBytes)GetProcAddress(cm, "?Write@RCArchive@@QAEXPBXI@Z");
  Set set_mode = (Set)GetProcAddress(cm, "?SetMode@RCArchiveMem@@QAEXH@Z");
  if (!write || !set_mode) return;
  write(tx->archive, tx->bytes, tx->size);
  flush(tx->archive);
  set_mode(tx->archive, tx->mode | 2);
  ((Serialize)(*(void***)tx->owner)[0x40 / 4])(tx->owner, tx->archive);
}
static void insert_archive(void* arg) {
  // Stylos 2.6 uses the same CCelDoItemAddLayer transaction for Duplicate
  // Layer. Decode the detached owner before changing the live layer list.
  TraceInsert* tx = arg;
  typedef BYTE*(__cdecl * Factory)(DWORD);
  if (!ptr(tx->doc, 0x2a4)) return;
  tx->owner = ((Factory)(host_base + 0x20f1a0))(0x22100000);
  if (!tx->owner) return;
  if (!GetProcAddress(GetModuleHandleW(L"rcwCmn.dll"),
                      "?Write@RCArchive@@QAEXPBXI@Z") ||
      !GetProcAddress(GetModuleHandleW(L"rcwCmn.dll"),
                      "?SetMode@RCArchiveMem@@QAEXH@Z"))
    return;
  tx->mode = ((Mode)cel[0x34 / 4])(tx->doc, 0) & ~3;
  construct(tx->archive, tx->mode | 1, 65536);
  guarded_archive(tx->archive, destroy, read_trace_archive, tx);
  typedef void*(__cdecl * Allocate)(size_t);
  BYTE* raw = ((Allocate)(host_base + 0x35ab0a))(0x54);
  if (!raw) return;
  typedef BYTE*(CELCALL * Ctor)(void*, int);
  tx->undo = ((Ctor)(host_base + 0x4b400))(raw, 1);
  // Bind history while detached. Slot zero is replaced by the actual insertion
  // index.
  ((OnePtr)(*(void***)tx->owner)[0x4c / 4])(tx->owner, tx->doc);
  ((TwoArgs)(host_base + 0x4b490))(tx->undo, tx->owner, 0);
  ((TwoArgs)cel[0x78 / 4])(tx->doc, tx->owner, -1);
  typedef int(CELCALL * Find)(void*, void*);
  int index = ((Find)(host_base + 0x1fb6c0))(tx->doc + LayersOffset, tx->owner);
  **(int**)(tx->undo + 0x38) = index;
  *(int*)(tx->owner + 0x2c) = 1;
  ((OnePtr)(host_base + 0x4f410))(ptr(tx->doc, 0x2a4), tx->undo);
  tx->queued = TRUE;
  ((Method)(host_base + 0x40350))(tx->doc);
  ((Refresh)cel[0x74 / 4])(tx->doc, 0, 0, 0);
  typedef void*(__cdecl * Application)(void);
  typedef BYTE*(CELCALL * Palette)(void*, UINT);
  void* app = ((Application)(host_base + 0x1d8d0))();
  BYTE* panel = app ? ((Palette)(host_base + 0x20eb0))(app, 0x4c415950) : NULL;
  for (int offset = 0xe0; panel && offset <= 0xe4; offset += 4) {
    BYTE* list = ptr(panel, offset);
    if (list) {
      typedef void(CELCALL * Update)(void*, UINT, int);
      ((Update)(*(void***)list)[0x18 / 4])(list, 0x10, 0);
    }
  }
}
static void delete_trace_object(void* obj) {
  if (obj) ((Set)(*(void***)obj)[0])(obj, 1);
}
static void rollback_trace(void* arg) {
  TraceInsert* tx = arg;
  if (tx->queued) return;
  delete_trace_object(tx->undo);
  if (tx->owner) {
    typedef int(CELCALL * Find)(void*, void*);
    if (((Find)(host_base + 0x1fb6c0))(tx->doc + LayersOffset, tx->owner) >= 0)
      ((OnePtr)cel[0x80 / 4])(
          tx->doc, tx->owner);  // removes and destroys the attached owner
    else
      delete_trace_object(tx->owner);
  }
}
static void poll_trace(void) {
  if (!trace_job.process || trace_job.applying) return;
  BYTE* item = NULL;
  BYTE* doc = ptr(view_of(current_canvas()), 0xac);
  if (current_canvas() != trace_job.canvas || doc != trace_job.doc ||
      current_layer(doc) != trace_job.layer ||
      history(doc, &item) != trace_job.cursor ||
      item != trace_job.history_item) {
    finish_trace();
    return;
  }
  DWORD code = 1;
  if (GetExitCodeProcess(trace_job.process, &code) && code == STILL_ACTIVE)
    return;
  trace_job.applying = TRUE;
  BOOL ok = FALSE, changed = FALSE;
  if (!code) {
    // Visibility and other non-history edits also invalidate a pending trace.
    Job snap = {0};
    void* shared = MapViewOfFile(trace_job.mapping, FILE_MAP_READ, 0, 0, 0);
    changed = !shared || !capture_image(&snap, doc) ||
              snap.geometry_size != trace_job.bytes ||
              memcmp(snap.geometry, shared, trace_job.bytes);
    if (snap.geometry) HeapFree(GetProcessHeap(), 0, snap.geometry);
    if (shared) UnmapViewOfFile(shared);
    if (!changed) {
      HANDLE f = CreateFileW(trace_job.result, GENERIC_READ, FILE_SHARE_READ,
                             NULL, OPEN_EXISTING, 0, NULL);
      if (f != INVALID_HANDLE_VALUE) {
        DWORD n = GetFileSize(f, NULL), got = 0;
        if (n >= 8 && n <= 128u * 1024 * 1024) {
          BYTE* p = malloc(n);
          if (p && ReadFile(f, p, n, &got, NULL) && got == n &&
              ((DWORD)p[0] << 24 | (DWORD)p[1] << 16 | (DWORD)p[2] << 8 |
               p[3]) == n - 4) {
            TraceInsert tx = {.bytes = p, .size = n, .doc = doc};
            stop();
            try_native(insert_archive, &tx);
            ok = tx.queued;
            if (!ok) try_native(rollback_trace, &tx);
          }
          free(p);
        }
        CloseHandle(f);
      }
    }
  }
  finish_trace();
  if (!ok)
    trace_error(changed ? L"识别期间胶片发生变化，请重新执行。"
                : code == 4 ? L"当前图层没有可描线的线条。"
                            : L"未能添加矢量作画图层。");
}
static void trace_menu(void) {
  HMENU main = GetMenu(frame);
  for (int i = 0; i < GetMenuItemCount(main); ++i) {
    HMENU edit = GetSubMenu(main, i);
    if (!edit || GetMenuState(edit, 0x9d78, MF_BYCOMMAND) == (UINT)-1) continue;
    if (GetMenuState(edit, LINE_TRACE, MF_BYCOMMAND) == (UINT)-1)
      AppendMenuW(edit, MF_STRING, LINE_TRACE, L"自动识别矢量线");
    EnableMenuItem(
        edit, LINE_TRACE,
        MF_BYCOMMAND |
            (!trace_job.process && available_view() ? MF_ENABLED : MF_GRAYED));
    break;
  }
}
