#define UNICODE
#include <windows.h>  // Win32 types required by commctrl.h.

// Common controls must follow windows.h.
#include <commctrl.h>
#include <psapi.h>
#include <stdio.h>
#include <xmmintrin.h>

#include "retas-devkit/background_tasks.h"
#include "retas-devkit/motion_preview.h"
#include "retas-devkit/plugin.h"
#include "retas-devkit/reference_render.h"
#include "stylos/async-save/preview_ipc.h"

#define CELCALL __attribute__((thiscall))
typedef void(CELCALL* Method)(void*);
typedef int(CELCALL* Query)(void*);
typedef void(CELCALL* Set)(void*, int);
typedef int(CELCALL* Mode)(void*, int);
typedef int(CELCALL* FileMethod)(void*, void*);
typedef void(CELCALL* Serialize)(void*, void*);
typedef void*(CELCALL* Delete)(void*, UINT);
typedef void(CELCALL* Construct)(void*, UINT, UINT);
typedef void*(CELCALL* Pointer)(void*);

typedef void(CELCALL* NativePath)(void*, char*);
void guarded_archive(void*, Method, void (*)(void*), void*);
void guarded_call(void (*)(void*), void (*)(void*), void*);

// Vtable and import slots of CCelDoc in Stylos CHS 2.6.0. Only the two
// imported base methods are shared with other document types.
static void** cel;
static FileMethod original_save, original_open;
static FileMethod native_cel_save;
static Delete original_delete;
static Query original_modified;
static Construct construct;
static Method destroy, flush, unlock;
static Query length;
static Pointer lock_bytes;
static BYTE* host_base;
static Serialize set_path;
static NativePath native_path;
static DWORD ui_thread;
static HWND frame;
static const RetasBackgroundTasks* tasks;
static RetasBeginCommit seal;
static RetasReviseQueued revise;

BOOL try_native(void (*body)(void*), void* context);
typedef void(CELCALL* Block)(void*,void*,DWORD);
static Block write_archive, attach_archive;
static Set archive_mode;
static Pointer detach_archive;
enum { MiB = 1048576, QueueLimit = 192 * MiB };
typedef struct Job {
  struct Job* next;
  WCHAR path[MAX_PATH];
  DWORD ticket, length, footprint, capture_us, preview_us;
  BOOL missing_preview, cache_hit, cache_eligible;
  BYTE* geometry;
  DWORD geometry_size, reference_layers;
  PreviewInput settings;
  LONG refs;
  BYTE* bytes;
} Job;
// Workers only touch immutable archive bytes. Remove bindings when the
// host destroys a document, including when it reuses the same address.
typedef struct Binding {
  struct Binding* next;
  void* doc;
  DWORD ticket;
  BOOL failed;
  int cursor;
  void* history_item;
} Binding;
static Binding* bindings;
static Job *head, *running;
static DWORD buffered;
static DWORD cleaning;
static SRWLOCK mutex = SRWLOCK_INIT;
static CONDITION_VARIABLE changed = CONDITION_VARIABLE_INIT;
static volatile LONG exiting;
static const WCHAR provider[] = L"async-save";
static LARGE_INTEGER frequency;
static DWORD elapsed_us(LARGE_INTEGER start) {
  LARGE_INTEGER end;
  QueryPerformanceCounter(&end);
  return (DWORD)((end.QuadPart - start.QuadPart) * 1000000 /
                 frequency.QuadPart);
}
static UINT notice_msg;
typedef struct Notice {
  struct Notice* next;
  WCHAR text[3 * MAX_PATH];
} Notice;
static Notice* notices;
static void show_notices(HWND w) {
  AcquireSRWLockExclusive(&mutex);
  Notice* list = notices;
  notices = NULL;
  ReleaseSRWLockExclusive(&mutex);
  while (list) {
    Notice* n = list;
    list = n->next;
    MessageBoxW(w, n->text, L"后台保存胶片", MB_ICONWARNING);
    HeapFree(GetProcessHeap(), 0, n);
  }
}

static void drop(Job* j) {
  if (j && !InterlockedDecrement(&j->refs)) {
    if (j->geometry) HeapFree(GetProcessHeap(),0,j->geometry);
    if (j->bytes)
      HeapFree(GetProcessHeap(), 0, j->bytes);
    HeapFree(GetProcessHeap(), 0, j);
  }
}
static Binding** binding(void* doc) {
  Binding** b = &bindings;
  while (*b && (*b)->doc != doc)
    b = &(*b)->next;
  return b;
}
// The native dirty counters can return to zero on undo past a save. Track
// the saved position in this document's CCelDoManager as a second signal.
// The item distinguishes divergent redo branches at the same cursor.
static int history(void* doc, void** item) {
  BYTE* manager = *(BYTE**)((BYTE*)doc + 0x2a4);
  *item = NULL;
  if (!manager)
    return 0;
  int cursor = *(int*)(manager + 0x28);
  int count = *(int*)(manager + 0x24);
  void** items = *(void***)(manager + 0xc);
  if (items && cursor > 0 && cursor <= count)
    *item = items[cursor - 1];
  return cursor;
}
static void remove_binding(Binding** b) {
  Binding* old = *b;
  *b = old->next;
  HeapFree(GetProcessHeap(), 0, old);
}
static void forget(void* doc) {
  AcquireSRWLockExclusive(&mutex);
  Binding** b = binding(doc);
  if (*b)
    remove_binding(b);
  ReleaseSRWLockExclusive(&mutex);
}
static void* CELCALL delete_doc(void* doc, UINT flags) {
  forget(doc);
  return original_delete(doc, flags);
}
static int CELCALL modified(void* doc) {
  if (original_modified(doc))
    return TRUE;
  void* item;
  int cursor = history(doc, &item);
  AcquireSRWLockShared(&mutex);
  Binding* b = *binding(doc);
  BOOL changed_since_save =
      b && (b->failed || b->cursor != cursor || b->history_item != item);
  ReleaseSRWLockShared(&mutex);
  return changed_since_save;
}
static BOOL bind_locked(void* doc, DWORD ticket) {
  Binding** entry = binding(doc);
  if (!*entry)
    *entry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Binding));
  if (!*entry)
    return FALSE;
  (*entry)->doc = doc;
  (*entry)->ticket = ticket;
  (*entry)->failed = FALSE;
  (*entry)->cursor = history(doc, &(*entry)->history_item);
  return TRUE;
}
static BOOL filename(void* obj, WCHAR path[MAX_PATH]) {
  char raw[8192] = {0};
  native_path(obj, raw);
  WCHAR name[MAX_PATH];
  if (!raw[0] || !MultiByteToWideChar(CP_ACP, 0, raw, -1, name, MAX_PATH))
    return FALSE;
  DWORD n = GetFullPathNameW(name, MAX_PATH, path, NULL);
  return n && n < MAX_PATH;
}
static Job* newest_locked(const WCHAR* path) {
  Job* match =
      running && (!path || !_wcsicmp(running->path, path)) ? running : NULL;
  for (Job* j = head; j; j = j->next)
    if (!path || !_wcsicmp(j->path, path))
      match = j;
  return match;
}
static void drain(const WCHAR* path) {
  AcquireSRWLockExclusive(&mutex);
  while (newest_locked(path) || (!path && cleaning))
    SleepConditionVariableSRW(&changed, &mutex, INFINITE, 0);
  ReleaseSRWLockExclusive(&mutex);
}
static LRESULT CALLBACK frame_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                   UINT_PTR id, DWORD_PTR data) {
  if (msg == WM_DESTROY || (msg == WM_ENDSESSION && wp)) {
    InterlockedExchange(&exiting, TRUE);
    drain(NULL);
    show_notices(NULL);
  }
  if (msg == notice_msg) {
    show_notices(w);
    return 0;
  }
  return DefSubclassProc(w, msg, wp, lp);
}
static BOOL CALLBACK find_frame(HWND w, LPARAM unused) {
  WCHAR cls[48];
  if (GetClassNameW(w, cls, ARRAYSIZE(cls)) && !wcscmp(cls, L"DrawFrameWnd") &&
      SetWindowSubclass(w, frame_proc, (UINT_PTR)frame_proc, 0)) {
    frame = w;
    return FALSE;
  }
  return TRUE;
}

static const RetasMotionPreviewCache* volatile motion_cache;
static void WINAPI link_motion_cache(const RetasHost* host) {
  const RetasMotionPreviewCache* cache =
      host->service(RETAS_MOTION_PREVIEW_CACHE);
  if (cache && cache->connect && cache->key && cache->find && cache->publish) {
    cache->connect();
    InterlockedExchangePointer((void* volatile*)&motion_cache, (void*)cache);
  }
}
static BOOL preview_process(Job*, const BYTE*, DWORD);
static BOOL preview_for_snapshot(Job* j, const BYTE* geometry, DWORD size) {
  const RetasMotionPreviewCache* cache = InterlockedCompareExchangePointer(
      (void* volatile*)&motion_cache, NULL, NULL);
  BYTE key[32];
  PreviewInput recipe;
  memcpy(&recipe, &j->settings, sizeof(recipe));
  // Allocation limits and sticky FP exception flags do not affect pixels.
  recipe.vm_mib = 0;
  recipe.size = 0;
  recipe.mxcsr &= ~0x3fu;
  BOOL keyed = cache && j->cache_eligible &&
               cache->key(geometry, size, &recipe, sizeof(recipe), key);
  if (keyed) {
    DWORD n = 0;
    BYTE* section = NULL;
    if (cache->find(key, &section, &n)) {
      DWORD net = 0;
      if (n >= 4)
        memcpy(&net, section, 4);
      if (n > 4 && _byteswap_ulong(net) == n - 4 && n - 4 <= INT_MAX - size) {
        j->length = size + n - 4;
        j->bytes = HeapAlloc(GetProcessHeap(), 0, j->length);
        if (j->bytes) {
          memcpy(j->bytes, geometry, 6);
          memcpy(j->bytes + 6, section, n);
          memcpy(j->bytes + 6 + n, geometry + 10, size - 10);
          j->cache_hit = TRUE;
        }
      }
      HeapFree(GetProcessHeap(), 0, section);
      if (j->cache_hit)
        return TRUE;
    }
  }
  if (!preview_process(j, geometry, size))
    return FALSE;
  if (keyed)
    cache->publish(key, j->bytes + 6, j->length - size + 4);
  return TRUE;
}
#include "stylos/async-save/cel_image.inc"
#include "stylos/async-save/preview_process.inc"

typedef struct {
  Job* job;
  void* doc;
  void* file;
} Restore;

typedef struct {
  Restore* restore;
  DWORD archive[0xac/4];
} ReadCapture;
static void read_records(void* data) {
  ReadCapture* reader=data;
  Restore* r=reader->restore;
  DWORD* ar=reader->archive;
  write_archive(ar,r->job->geometry,r->job->geometry_size);
  flush(ar);
  void* backing=detach_archive(ar);
  archive_mode(ar,10);
  attach_archive(ar,backing,r->job->geometry_size);
  set_path(r->doc,r->file);
  // CCelDoc::Serialize's native read branch includes the header, base info,
  // layer records and selected layer. It reads the same bytes as a disk open.
  ((Serialize)cel[0x5c/4])(r->doc,ar);
  ((Method)cel[0x3c/4])(r->doc);
  r->file=NULL;
}
static void restore_layers(void* arg) {
  ReadCapture reader={.restore=arg};
  construct(reader.archive,9,512000);
  guarded_archive(reader.archive,destroy,read_records,&reader);
}
static void release_restore(void* arg) {
  Restore* r=arg;
  drop(r->job);
}
static int CELCALL open_doc(void* doc, void* file) {
  WCHAR path[MAX_PATH];
  if (*(void***)doc != cel || GetCurrentThreadId() != ui_thread ||
      !filename(file, path))
    return original_open(doc, file);
  Restore r = {.doc = doc, .file = file};
  AcquireSRWLockExclusive(&mutex);
  r.job = newest_locked(path);
  if (r.job) {
    bind_locked(doc, r.job->ticket);
    InterlockedIncrement(&r.job->refs);
  }
  ReleaseSRWLockExclusive(&mutex);
  if (!r.job) {
    forget(doc);
    return original_open(doc, file);
  }
  guarded_call(restore_layers, release_restore, &r);
  return r.file == NULL;
}
static BOOL fits_queue(DWORD other, DWORD added) {
  // A large drawing may occupy the queue on its own.
  return !other || (other < QueueLimit && added <= QueueLimit - other);
}
static BOOL submit(Job* j, void* doc) {
  DWORD mib = 1 + (j->footprint - 1) / MiB;
  DWORD memory_request =
      64 + 2 * mib;  // private layer copy and codec tile pool
  const WCHAR* leaf = wcsrchr(j->path, L'\\');
  WCHAR label[96];
  lstrcpynW(label, leaf ? leaf + 1 : j->path, ARRAYSIZE(label));
  AcquireSRWLockExclusive(&mutex);
  Job** slot = &head;
  while (*slot) {
    Job* old = *slot;
    if (!_wcsicmp(old->path, j->path) &&
        fits_queue(buffered - old->footprint, j->footprint) &&
        revise(old->ticket, memory_request, mib)) {
      if (!bind_locked(doc, old->ticket)) {
        ReleaseSRWLockExclusive(&mutex);
        return FALSE;
      }
      j->ticket = old->ticket;
      j->next = old->next;
      *slot = j;
      buffered = buffered - old->footprint + j->footprint;
      ++cleaning;
      WakeAllConditionVariable(&changed);
      ReleaseSRWLockExclusive(&mutex);
      retire_image(old);
      return TRUE;
    }
    slot = &old->next;
  }
  if (!fits_queue(buffered, j->footprint)) {
    ReleaseSRWLockExclusive(&mutex);
    return FALSE;
  }
  j->ticket = tasks->enqueue(provider, label, 1, 1, memory_request, mib);
  BOOL ok = j->ticket && bind_locked(doc, j->ticket);
  if (ok) {
    j->next = NULL;
    if (running)
      tasks->set_ready(j->ticket, FALSE);
    *slot = j;
    buffered += j->footprint;
    WakeAllConditionVariable(&changed);
  } else if (j->ticket) {
    tasks->finish(j->ticket, TaskFailed);
    tasks->release(j->ticket);
  }
  ReleaseSRWLockExclusive(&mutex);
  return ok;
}
static int CELCALL save_if_modified(void* doc, void* file) {
  if (!file && !((Query)cel[0x28 / 4])(doc) && !((Query)cel[0x18 / 4])(doc) &&
      !((Query)cel[0x1c / 4])(doc) && !modified(doc))
    return TRUE;
  return native_cel_save(doc, file);
}
static void snapshot_settings(PreviewInput* settings) {
  BYTE* app = *(BYTE**)(host_base + 0x7095c8);
  BYTE* prefs = *(BYTE**)(app + 0x7c);

  settings->vm_mib = 64;
  settings->compression = *(int*)(prefs + 0x4c);
  settings->compatible = *(int*)(prefs + 0xa4);
  memcpy(settings->render_flags, prefs + 0x80, sizeof(settings->render_flags));
  memcpy(settings->render_colors, prefs + 0x128,
         sizeof(settings->render_colors));
  typedef BYTE*(CELCALL * FindPalette)(void*, DWORD);
  BYTE* palette = ((FindPalette)(host_base + 0x20eb0))(app, 0x4c415950);
  settings->plane_mode = palette ? *(int*)(palette + 0x1dc) : 0;
  memcpy(settings->drawing, *(BYTE**)(app + 0x78) + 4,
         sizeof(settings->drawing));
  __asm__ volatile("fnstcw %0" : "=m"(settings->fp_control));
  settings->mxcsr = _mm_getcsr();
}
#include "reference_render.inc"
static int CELCALL save_doc(void* doc, void* file) {
  if (*(void***)doc != cel || GetCurrentThreadId() != ui_thread)
    return original_save(doc, file);
  WCHAR path[MAX_PATH] = {0};
  BOOL valid = filename(file ? file : (BYTE*)doc + 16, path);
  if (!frame)
    EnumThreadWindows(ui_thread, find_frame, 0);
  const WCHAR* ext = valid ? wcsrchr(path,L'.') : NULL;
  BOOL editable_archive = ext && (!_wcsicmp(ext,L".dga") || !_wcsicmp(ext,L".cel"));
  if (!file && editable_archive && frame && !exiting && !((Query)cel[0x1c / 4])(doc)) {
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    Job* job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (job) {
      job->refs = 1;
      wcscpy(job->path, path);
      snapshot_settings(&job->settings);
      job->settings.protocol = SaveProtocol;
      BOOL captured=capture_image(job,doc);
      job->footprint=max(1u,job->geometry_size);
      job->capture_us = elapsed_us(start);
      if (captured && submit(job, doc)) {
        ((Method)cel[0x3c / 4])(doc);
        ((Set)cel[0x14 / 4])(doc, 0);
        ((Method)cel[0x0c / 4])(doc);
        return TRUE;
      }
      drop(job);
    }
    MessageBoxW(frame,
                L"胶片快照未能入队。请检查可用内存并重新保存，当前编辑仍保留。",
                L"后台保存胶片", MB_ICONWARNING);
    return FALSE;
  }
  // Named saves retain the native file dialog, path/backup and copy-save
  // semantics. A synchronous fallback must never overtake an older write.
  AcquireSRWLockShared(&mutex);
  BOOL pending = newest_locked(valid ? path : NULL) != NULL;
  ReleaseSRWLockShared(&mutex);
  if (pending) {
    // Do not synchronously wait for a grant: the competing provider may need
    // callbacks from this very UI thread to finish. Preserve the live edit.
    MessageBoxW(frame, L"此文件仍有后台保存任务。请在任务结束后重试此次保存。",
                L"后台保存胶片", MB_ICONWARNING);
    return FALSE;
  }
  int result = original_save(doc, file);
  if (result && !((Query)cel[0x1c / 4])(doc)) {
    AcquireSRWLockExclusive(&mutex);
    bind_locked(doc, 0);
    ReleaseSRWLockExclusive(&mutex);
  }
  return result;
}

static DWORD write_image(Job* j, const WCHAR* temp, BOOL recovery) {
  HANDLE f = CreateFileW(temp, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, NULL);
  if (f == INVALID_HANDLE_VALUE)
    return GetLastError();
  DWORD error = 0;
  for (DWORD pos = 0; pos < j->length;) {
    if (!recovery) {
      TaskState state = tasks->acquire(j->ticket, NULL);
      if (state == TaskCancelled || state == TaskStopping) {
        error = ERROR_CANCELLED;
        break;
      }
    }
    DWORD remaining = j->length - pos;
    DWORD count = remaining < MiB ? remaining : MiB, written;
    if (!WriteFile(f, j->bytes + pos, count, &written, NULL)) {
      error = GetLastError();
      break;
    }
    if (!written) {
      error = ERROR_WRITE_FAULT;
      break;
    }
    pos += written;
    if (!recovery)
      tasks->progress(j->ticket, pos, j->length, L"写入临时文件");
  }
  if (!error && !FlushFileBuffers(f))
    error = GetLastError();
  if (!CloseHandle(f) && !error)
    error = GetLastError();
  return error;
}
static BOOL recovery_copy(Job* j, WCHAR path[MAX_PATH]) {
  WCHAR dir[MAX_PATH];
  DWORD n = GetTempPathW(MAX_PATH, dir);
  if (!n || n >= MAX_PATH || !GetTempFileNameW(dir, L"cel", 0, path))
    return FALSE;
  if (write_image(j, path, TRUE)) {
    DeleteFileW(path);
    return FALSE;
  }
  return TRUE;
}
static void recover(Job* j, DWORD error, WCHAR* complete_temp) {
  WCHAR temp[MAX_PATH], text[3 * MAX_PATH];
  while (!complete_temp) {
    if (recovery_copy(j, temp)) {
      complete_temp = temp;
      break;
    }
    swprintf(text, ARRAYSIZE(text),
             L"无法保存 %ls，也无法写入临时恢复副本。"
             L"请释放空间后重试。选择“取消”将放弃这次保存的内存快照。",
             j->path);
    if (MessageBoxW(NULL, text, L"后台保存胶片",
                    MB_RETRYCANCEL | MB_ICONERROR) != IDRETRY)
      return;
  }
  swprintf(text, ARRAYSIZE(text),
           L"%ls\n%ls（%lu）。这次保存的完整快照在下列位置，"
           L"可复制后改回原扩展名打开。\n%ls",
           j->path,
           error == ERROR_CANCELLED ? L"已中断保存"
           : j->missing_preview
               ? L"预览生成失败；恢复稿含可编辑图层，缺少内嵌预览"
               : L"写入失败",
           error, complete_temp);
  Notice* n = HeapAlloc(GetProcessHeap(), 0, sizeof(*n));
  if (!n) {
    MessageBoxW(NULL, text, L"后台保存胶片", MB_ICONWARNING);
    return;
  }
  wcscpy(n->text, text);
  AcquireSRWLockExclusive(&mutex);
  n->next = notices;
  notices = n;
  ReleaseSRWLockExclusive(&mutex);
  PostMessageW(frame, notice_msg, 0, 0);
}
static DWORD persist(Job* j, BOOL shutdown_drain, BOOL* recovered) {
  WCHAR dir[MAX_PATH], temp[MAX_PATH];
  wcscpy(dir, j->path);
  WCHAR* slash = wcsrchr(dir, L'\\');
  if (!slash)
    return ERROR_BAD_PATHNAME;
  slash[1] = 0;
  if (!GetTempFileNameW(dir, L"cel", 0, temp))
    return GetLastError();
  DWORD error = write_image(j, temp, FALSE);
  if (!error && !seal(j->ticket, shutdown_drain))
    error = ERROR_CANCELLED;
  if (error) {
    DeleteFileW(temp);
    return error;
  }
  if (!MoveFileExW(temp, j->path,
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    error = GetLastError();
    recover(j, error, temp);
    *recovered = TRUE;
    return error;
  }
  WCHAR detail[96];
  swprintf(
      detail, ARRAYSIZE(detail),
      L"已写入 %lu KiB · 前台快照 %lu.%lu ms · %ls %lu ms",
      (j->length + 1023) / 1024, j->capture_us / 1000, j->capture_us / 100 % 10,
      j->cache_hit ? L"复用胶片预览" : L"后台预览",
      j->preview_us / 1000);
  tasks->progress(j->ticket, j->length, j->length, detail);
  return 0;
}
static DWORD WINAPI writer(void* unused) {
  for (;;) {
    AcquireSRWLockExclusive(&mutex);
    TaskState state = TaskQueued;
    Job* j = NULL;
    while (!j) {
      for (Job** slot = &head; *slot; slot = &(*slot)->next) {
        TaskBudget budget;
        state = tasks->acquire((*slot)->ticket, &budget);
        if (state == TaskQueued && !exiting)
          continue;
        j = *slot;
        if (state == TaskGranted) {
          DWORD half = budget.memory_mib / 2;
          j->settings.vm_mib = half < 8 ? 8 : half > 128 ? 128 : half;
        }
        *slot = j->next;
        running = j;
        break;
      }
      if (!j)
        SleepConditionVariableSRW(&changed, &mutex, head ? 15 : INFINITE, 0);
    }
    for (Job* other = head; other; other = other->next)
      tasks->set_ready(other->ticket, FALSE);
    ReleaseSRWLockExclusive(&mutex);
    // At final window destruction the UI can no longer dispatch a competing
    // provider's callbacks. Drain already accepted snapshots before process
    // exit.
    BOOL shutdown_drain = state == TaskQueued && exiting;
    BOOL recovered = FALSE;
    // Even an interrupted ticket can need a complete recovery file.
    if (!j->bytes)
      tasks->progress(j->ticket, 0, 1, L"生成内嵌预览");
    while (!j->bytes && !encode_image(j)) {
      if (MessageBoxW(NULL,
                      L"后台编码未完成，快照仍在内存中。重试编码，或取消并放弃"
                      L"这次快照。",
                      j->path, MB_RETRYCANCEL | MB_ICONERROR) != IDRETRY)
        break;
    }
    DWORD error = !j->bytes || j->missing_preview ? ERROR_INVALID_DATA
                  : state == TaskGranted || shutdown_drain
                      ? persist(j, shutdown_drain, &recovered)
                      : ERROR_CANCELLED;
    if (error && j->bytes && !recovered)
      recover(j, error, NULL);
    AcquireSRWLockExclusive(&mutex);
    Binding** b = &bindings;
    while (*b) {
      if ((*b)->ticket == j->ticket) {
        (*b)->ticket = 0;
        (*b)->failed = error != 0;
      }
      b = &(*b)->next;
    }
    running = NULL;
    for (Job* other = head; other; other = other->next)
      tasks->set_ready(other->ticket, TRUE);
    buffered -= j->footprint;
    DWORD ticket = j->ticket;
    ++cleaning;
    ReleaseSRWLockExclusive(&mutex);
    drop(j);
    AcquireSRWLockExclusive(&mutex);
    tasks->finish(ticket, error == ERROR_CANCELLED ? TaskCancelled
                          : error                  ? TaskFailed
                                                   : TaskDone);
    tasks->release(ticket);
    --cleaning;
    WakeAllConditionVariable(&changed);
    ReleaseSRWLockExclusive(&mutex);
  }
}

typedef struct {
  void** slot;
  void* expected;
  void* replacement;
} Hook;
static BOOL exchange_slot(const Hook* h, BOOL install) {
  DWORD old;
  if (!VirtualProtect(h->slot, sizeof(void*), PAGE_READWRITE, &old))
    return FALSE;
  void* before = install ? h->expected : h->replacement;
  void* after = install ? h->replacement : h->expected;
  BOOL ok = InterlockedCompareExchangePointer(h->slot, after, before) == before;
  VirtualProtect(h->slot, sizeof(void*), old, &old);
  return ok;
}
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  BYTE* base = host_base = (BYTE*)GetModuleHandleW(NULL);
  DWORD path_length = GetModuleFileNameW(NULL, codec_exe, MAX_PATH);
  WCHAR* leaf =
      path_length && path_length < MAX_PATH ? wcsrchr(codec_exe, L'\\') : NULL;
  if (!leaf ||
      (size_t)(leaf - codec_exe) + ARRAYSIZE(L"\\StylosSaveWorker.exe") >
          MAX_PATH)
    return FALSE;
  wcscpy(leaf + 1, L"StylosSaveWorker.exe");
  if (GetFileAttributesW(codec_exe) == INVALID_FILE_ATTRIBUTES)
    return FALSE;
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
  if (!common || host->abi != RETAS_PLUGIN_ABI)
    return FALSE;
  IMAGE_NT_HEADERS* pe = (void*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
  if (pe->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
      pe->OptionalHeader.SizeOfImage < 0x5d8660)
    return FALSE;
  cel = (void**)(base + 0x5d85f4);
  if (cel[0x50 / 4] != base + 0x45a60 || cel[0x5c / 4] != base + 0x43db0)
    return FALSE;
#define PROC(name) (void*)GetProcAddress(common, name)
  original_save = PROC("?OnSaveDocument@RCDocument@@UAEHPAVRCFilePath@@@Z");
  original_open = PROC("?OnOpenDocument@RCDocument@@UAEHAAVRCFilePath@@@Z");
  native_path = PROC("?GetNativePath@RCFilePath@@QBEXQAD@Z");
  construct = PROC("??0RCArchiveMem@@QAE@II@Z");
  destroy = PROC("??1RCArchiveMem@@UAE@XZ");
  flush = PROC("?DoFlush@RCArchive@@QAEXXZ");
  length = PROC("?GetLength@RCArchive@@QBEHXZ");
  lock_bytes = PROC("?Lock@RCArchiveMem@@QAEPAXXZ");
  write_archive=PROC("?Write@RCArchive@@QAEXPBXI@Z");
  attach_archive=PROC("?Attach@RCArchiveMem@@QAEXPAURTHANDLE__@@I@Z");
  detach_archive=PROC("?Dettach@RCArchiveMem@@QAEPAURTHANDLE__@@XZ");
  archive_mode=PROC("?SetMode@RCArchiveMem@@QAEXH@Z");
  unlock = PROC("?Unlock@RCArchiveMem@@QAEXXZ");
  set_path = PROC("?SetDocumentFilePath@RCDocument@@QAEXAAVRCFilePath@@@Z");
#undef PROC
  tasks = host->service(RETAS_BACKGROUND_TASKS);
  seal = host->service(RETAS_BACKGROUND_COMMIT);
  revise = host->service(RETAS_BACKGROUND_REVISE);
  RetasRegisterBackgroundProvider reg =
      host->service(RETAS_BACKGROUND_PROVIDER);
  if (!reg || !tasks || !seal || !revise || !original_save || !original_open ||
      !construct || !destroy || !flush || !length || !lock_bytes || !unlock ||
      !native_path || !write_archive || !attach_archive || !detach_archive || !archive_mode || !set_path)
    return FALSE;
  ui_thread = GetCurrentThreadId();
  if (!QueryPerformanceFrequency(&frequency))
    return FALSE;
  notice_msg = RegisterWindowMessageW(L"RETAS.Stylos.AsyncSave.Result");
  original_modified = (Query)(base + 0x3d2c0);
  original_delete = (Delete)(base + 0x484f0);
  native_cel_save = (FileMethod)(base + 0x45a60);
  Hook hooks[] = {{(void**)(base + 0x5d002c), original_save, save_doc},
                  {(void**)(base + 0x5d0028), original_open, open_doc},
                  {cel + 14, original_modified, modified},
                  {cel, original_delete, delete_doc},
                  {cel + 0x50 / 4, native_cel_save, save_if_modified}};
  unsigned installed = 0;
  while (installed < ARRAYSIZE(hooks) && exchange_slot(hooks + installed, TRUE))
    ++installed;
  if (installed == ARRAYSIZE(hooks) && notice_msg &&
      reg(provider, L"后台保存胶片")) {
    HANDLE thread = CreateThread(NULL, 0, writer, NULL, 0, NULL);
    if (thread) {
      CloseHandle(thread);
      host->provide(RETAS_REFERENCE_RENDER, (void*)&reference_render);
      RetasWhenOptionalReady when = host->service(RETAS_OPTIONAL_DEPENDENCY);
      if (when)
        when(L"cel-cache", link_motion_cache);
      return TRUE;
    }
  }
  while (installed)
    exchange_slot(hooks + --installed, FALSE);
  return FALSE;
}
