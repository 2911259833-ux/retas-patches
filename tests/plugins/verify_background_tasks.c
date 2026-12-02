/* Build with background-tasks/preferences.c and the Win32 module libraries. */
#include <assert.h>

#include "../../stylos/background-tasks/tasks.c"
static LONG visits[23];
static void WINAPI visit(DWORD i, void* unused) {
  InterlockedIncrement(visits + i);
}
int main(void) {
  WCHAR key[100];
  swprintf(key, 100, L"Software\\RetasTaskTest%lu", GetCurrentProcessId());
  HKEY isolated;
  assert(RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, NULL, REG_OPTION_VOLATILE,
                         KEY_ALL_ACCESS, NULL, &isolated, NULL) == 0);
  assert(RegOverridePredefKey(HKEY_CURRENT_USER, isolated) == 0);
  HKEY prefs;
  assert(RegCreateKeyExW(isolated, prefKey, 0, NULL, REG_OPTION_VOLATILE,
                         KEY_ALL_ACCESS, NULL, &prefs, NULL) == 0);
  RegCloseKey(prefs);
  assert(RegCreateKeyExW(isolated, MOTION_SETTINGS_KEY, 0, NULL,
                         REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &prefs,
                         NULL) == 0);
  RegCloseKey(prefs);
  RenderSettings config = render_settings();
  config.threads = 2;
  assert(save_render_settings(&config));
  TaskBudget b;
  DWORD first = enqueue(L"render", L"曝光", 3, 0, 0, 0);
  DWORD later = enqueue(L"cache", L"缓存", 1, 1, 128, 128);
  assert(acquire(later, &b) == TaskQueued && acquire(first, &b) == TaskGranted);
  assert(b.threads > 0 && b.memory_mib == 1024 && b.disk_mib == 8192);
  assert(parallel(first, 23, visit, NULL));
  for (int i = 0; i < 23; ++i)
    assert(visits[i] == 1);
  progress(first, 3, 4, L"渲染 3/4");
  assert(acquire(later, &b) == TaskQueued);
  DWORD moved = enqueue(L"index", L"索引", 0, 1, 128, 128);
  assert(move(moved, -1));
  set_ready(moved, FALSE);
  assert(!finish(first, TaskDone));
  assert(acquire(later, &b) == TaskGranted);
  set_ready(later, FALSE);
  set_ready(moved, TRUE);
  release(first);
  assert(acquire(later, &b) == TaskQueued &&
         acquire(moved, &b) == TaskGranted && b.threads == 1);
  set_ready(later, TRUE);
  assert(acquire(later, &b) == TaskGranted);
  cancel(later);
  assert(acquire(later, NULL) == TaskStopping);
  assert(finish(later, TaskFailed));
  release(later);
  INITCOMMONCONTROLSEX init = {sizeof init, ICC_BAR_CLASSES};
  InitCommonControlsEx(&init);
  HWND root = CreateWindowW(L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 620, 120,
                            NULL, NULL, NULL, NULL);
  HWND bar = CreateWindowW(STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE, 0, 0,
                           620, 30, root, (HMENU)101, NULL, NULL);
  int parts[] = {100, -1};
  SendMessageW(bar, SB_SETPARTS, 2, (LPARAM)parts);
  instance = GetModuleHandleW(NULL);
  assert(!attach(bar, 0) && statusLabel);
  SendMessageW(statusLabel, BM_CLICK, 0, 0);
  assert(IsWindow(panel));
  assert(register_provider(L"idle", L"空闲插件"));
  DWORD again = enqueue(L"render", L"第二次渲染", 1, 0, 0, 0);
  cancel(again);
  release(again);
  refresh();
  HWND list = GetDlgItem(panel, List);
  assert(ListView_GetItemCount(list) == 4);
  int parent = -1;
  for (int i = 0; i < visibleCount; ++i)
    if (!wcscmp(providerSnapshot[visibleRows[i].provider].id, L"render"))
      parent = i;
  assert(parent >= 0);
  NMITEMACTIVATE click = {.hdr = {list, List, NM_CLICK},
                          .iItem = parent,
                          .iSubItem = 0};
  SendMessageW(panel, WM_NOTIFY, List, (LPARAM)&click);
  assert(ListView_GetItemCount(list) == 6 && !visibleRows[parent + 1].parent);
  SendMessageW(panel, WM_NOTIFY, List, (LPARAM)&click);
  assert(ListView_GetItemCount(list) == 4);
  pin_provider(L"idle");
  pin_provider(L"idle");
  refresh();
  assert(wcsstr(caption, L"空闲插件"));
  pin_provider(L"idle");
  pin_provider(L"render");
  refresh();
  assert(wcsstr(caption, L"索引"));
  pin_provider(L"render");
  refresh();
  assert(wcsstr(caption, L"第二次渲染"));
  pin_provider(L"render");
  refresh();
  assert(wcsstr(caption, L"索引"));
  save_display(2);
  refresh();
  assert(percent == 50);
  assert(!finish(moved, TaskDone));
  release(moved);
  DWORD q = enqueue(L"queued", L"排队", 0, 0, 0, 0);
  save_display(0);
  refresh();
  assert(wcsstr(caption, L"索引"));
  cancel(q);
  assert(acquire(q, NULL) == TaskCancelled);
  assert(!begin_commit(q, TRUE) && !revise_queued(q, 8, 16));
  release(q);
  DWORD save = enqueue(L"save", L"snapshot", 1, 1, 1, 1);
  assert(revise_queued(save, 8, 16));
  TaskBudget updated;
  assert(acquire(save, &updated) == TaskGranted);
  assert(updated.memory_mib == 8 && updated.disk_mib == 16);
  assert(!revise_queued(save, 4, 4) && begin_commit(save, FALSE));
  cancel(save);
  set_ready(save, FALSE);
  assert(acquire(save, NULL) == TaskGranted);
  assert(!finish(save, TaskDone));
  release(save);
  DestroyWindow(panel);
  DestroyWindow(root);
  RegOverridePredefKey(HKEY_CURRENT_USER, NULL);
  RegCloseKey(isolated);
  RegDeleteTreeW(HKEY_CURRENT_USER, key);
  puts(
      "PASS queue order, concurrent grants, pooled execution, cancellation, "
      "status button, pin cycle and aggregate progress");
}
