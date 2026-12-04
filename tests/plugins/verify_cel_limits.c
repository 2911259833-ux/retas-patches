// Exercise warning thresholds, cancellation and failed allocation without
// exhausting the desktop's memory. Link with user32, gdi32 and advapi32.
#define UNICODE
#include <assert.h>
#include <stdio.h>
#include <windows.h>
static BOOL exhaust;
static void* WINAPI test_alloc(HANDLE heap, DWORD flags, SIZE_T bytes) {
  return exhaust ? NULL : HeapAlloc(heap, flags, bytes);
}
#define HeapAlloc test_alloc
#include "../../stylos/cel-preload/preload.c"  // NOLINT(build/include)
#undef HeapAlloc
static BOOL cancelled;
static TaskState final_state;
static unsigned deliveries;
static TaskState WINAPI grant(DWORD ticket, TaskBudget* grant) {
  return cancelled ? TaskCancelled : TaskGranted;
}
static void WINAPI progress(DWORD ticket, DWORD done, DWORD total,
                            const WCHAR* path) {}
static BOOL WINAPI finish(DWORD t, TaskState state) {
  final_state = state;
  return state == TaskCancelled;
}
static void WINAPI release_ticket(DWORD t) {}
static LRESULT CALLBACK receiver(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == Deliver) {
    Delivery* d = (void*)lp;
    ++deliveries;
    HeapFree(GetProcessHeap(), 0, d->file);
    return CelAccepted;
  }
  return DefWindowProcW(w, msg, wp, lp);
}
int wmain(int argc, WCHAR** argv) {
  assert(argc == 2);
  config = (Config){10, 10, 0, 0, 256, 100};
  const BOOL expected[5][4] = {{0, 0, 0, 0},
                               {0, 0, 0, 1},
                               {0, 1, 1, 1},
                               {0, 1, 0, 1},
                               {0, 0, 1, 1}};
  for (unsigned i = 0; i < 5; ++i) {
    config.mode = i;
    for (int bits = 0; bits < 4; ++bits) {
      assert(threshold(bits & 2 ? 100 : 99, (bits & 1 ? 256ULL : 255ULL)
                                                << 20) == expected[i][bits]);
    }
  }
  RetasCanvasInfo info = {0};
  wcscpy(info.active,L"C:\\cut\\A\\0002.dga");
  Batch automatic={.automatic=TRUE};
  wcscpy(automatic.origin_path,L"C:\\cut\\A\\0001.dga");
  config.whole=TRUE;
  assert(still_current(&automatic,&info));
  config.whole=FALSE;
  assert(!still_current(&automatic,&info));
  config.whole=TRUE;
  wcscpy(info.active,L"C:\\cut\\A_go\\0001.dga");
  assert(!still_current(&automatic,&info));
  automatic.automatic=FALSE;
  assert(still_current(&automatic,&info));
  HINSTANCE inst = GetModuleHandleW(NULL);
  WNDCLASSW wc = {.hInstance = inst,
                  .lpfnWndProc = receiver,
                  .lpszClassName = L"RetasLoadTest"};
  assert(RegisterClassW(&wc));
  mailbox = CreateWindowW(wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE,
                          NULL, inst, NULL);
  assert(mailbox);
  RetasBackgroundTasks service = {.acquire = grant,
                                  .progress = progress,
                                  .finish = finish,
                                  .release = release_ticket};
  tasks = &service;
  Item items[2] = {0};
  for (int i = 0; i < 2; ++i) {
    wcscpy(items[i].path, argv[1]);
  }
  Batch b = {.canvas = 1, .ticket = 1, .total = 2, .items = items};
  load_batch(&b);
  assert(deliveries == 2 && final_state == TaskDone);
  cancelled = TRUE;
  load_batch(&b);
  assert(deliveries == 2 && final_state == TaskCancelled);
  cancelled = FALSE;
  exhaust = TRUE;
  load_batch(&b);
  assert(deliveries == 2 && final_state == TaskFailed);
  MSG msg;
  assert(PeekMessageW(&msg, mailbox, MemoryWarning, MemoryWarning, PM_REMOVE));
  assert(!PeekMessageW(&msg, mailbox, MemoryWarning, MemoryWarning, PM_REMOVE));
  DestroyWindow(mailbox);
  puts("PASS five threshold modes, cancellation and allocation failure");
  return 0;
}
