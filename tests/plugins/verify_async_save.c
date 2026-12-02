// Link with archive_guard.obj (as in async-save/build.json) and the same
// Win32 import libraries as the plugin module.
#include <assert.h>

#include "../../stylos/async-save/save.c"  // NOLINT(build/include)

static volatile LONG states[16];
static DWORD tickets;
static HANDLE first_write, resume_write;
static volatile LONG admit;
static DWORD WINAPI enqueue_test(const WCHAR* id, const WCHAR* label, int p,
                                 DWORD threads, DWORD memory, DWORD disk) {
  assert(tickets + 1 < ARRAYSIZE(states));
  return ++tickets;
}
static TaskState WINAPI acquire_test(DWORD ticket, TaskBudget* budget) {
  if (budget && admit) {
    budget->memory_mib = 128;
    InterlockedCompareExchange(&states[ticket], TaskGranted, TaskQueued);
  }
  return (TaskState)InterlockedCompareExchange(&states[ticket], 0, 0);
}
static BOOL WINAPI revise_test(DWORD ticket, DWORD memory, DWORD disk) {
  return acquire_test(ticket, NULL) == TaskQueued;
}
static BOOL WINAPI seal_test(DWORD ticket, BOOL shutting_down) {
  return acquire_test(ticket, NULL) == TaskGranted;
}
static void WINAPI ready_test(DWORD ticket, BOOL ready) {}
static BOOL WINAPI finish_test(DWORD ticket, TaskState state) {
  InterlockedExchange(&states[ticket], state);
  return FALSE;
}
static void WINAPI release_test(DWORD ticket) {}
static void WINAPI progress_test(DWORD ticket, DWORD done, DWORD total,
                                 const WCHAR* detail) {
  if (ticket == 1 && !wcscmp(detail, L"写入临时文件")) {
    SetEvent(first_write);
    assert(WaitForSingleObject(resume_write, 10000) == WAIT_OBJECT_0);
  }
}
static Job* image_job(const WCHAR* path, BYTE value) {
  Job* j = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Job));
  assert(j);
  wcscpy(j->path, path);
  j->refs = 1;
  j->length = 1;
  j->footprint = 1;
  j->bytes = HeapAlloc(GetProcessHeap(), 0, 1);
  assert(j->bytes);
  j->bytes[0] = value;
  return j;
}
static BYTE read_byte(const WCHAR* path) {
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                         OPEN_EXISTING, 0, NULL);
  BYTE value;
  DWORD count;
  assert(f != INVALID_HANDLE_VALUE && ReadFile(f, &value, 1, &count, NULL) &&
         count == 1);
  CloseHandle(f);
  return value;
}
int main(void) {
  const RetasBackgroundTasks service = {.enqueue = enqueue_test,
                                        .acquire = acquire_test,
                                        .progress = progress_test,
                                        .finish = finish_test,
                                        .release = release_test,
                                        .set_ready = ready_test};
  tasks = &service;
  seal = seal_test;
  revise = revise_test;
  first_write = CreateEventW(NULL, TRUE, FALSE, NULL);
  resume_write = CreateEventW(NULL, TRUE, FALSE, NULL);
  WCHAR dir[MAX_PATH], a[MAX_PATH], b[MAX_PATH];
  assert(GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"qa", 0, a) &&
         GetTempFileNameW(dir, L"qa", 0, b));
  BYTE doc_a[0x2a8] = {0}, doc_b[0x2a8] = {0};
  assert(submit(image_job(a, 1), doc_a));
  assert(submit(image_job(a, 2), doc_a));
  assert(tickets == 1 && head->bytes[0] == 2);
  HANDLE worker = CreateThread(NULL, 0, writer, NULL, 0, NULL);
  assert(worker);
  InterlockedExchange(&admit, TRUE);
  assert(WaitForSingleObject(first_write, 10000) == WAIT_OBJECT_0);
  assert(submit(image_job(a, 3), doc_a));
  assert(submit(image_job(b, 7), doc_b));
  assert(submit(image_job(a, 4), doc_a));
  AcquireSRWLockShared(&mutex);
  assert(running->bytes[0] == 2 && newest_locked(a)->bytes[0] == 4);
  assert(tickets == 3 && buffered == 3);
  ReleaseSRWLockShared(&mutex);
  SetEvent(resume_write);
  drain(NULL);
  assert(read_byte(a) == 4 && read_byte(b) == 7);
  assert(states[1] == TaskDone && states[2] == TaskDone &&
         states[3] == TaskDone);
  assert(DeleteFileW(a) && DeleteFileW(b));
  CloseHandle(worker);
  CloseHandle(first_write);
  CloseHandle(resume_write);
  puts(
      "PASS running snapshot retained, queued snapshots replaced by path, "
      "final disk contents");
  return 0;
}
