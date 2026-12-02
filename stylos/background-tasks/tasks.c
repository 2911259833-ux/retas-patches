#define UNICODE
#include "tasks.h"

#include <commctrl.h>
#include <stdio.h>

#include "resources.h"

enum { Capacity = 128, List = 101, Up, Down, Stop, Pin };
typedef struct {
  DWORD ticket, requested[3], done, total;
  WCHAR provider[64], label[96], detail[192];
  int priority;
  ULONGLONG batch, order, stamp;
  TaskState state;
  BOOL released, inPool, deferred, committing;
  TaskBudget grant;
} Task;
static Task jobs[Capacity];
static DWORD serial;
static ULONGLONG sequence, batch, retiredDone;
static SRWLOCK lock = SRWLOCK_INIT;
static HWND panel, statusLabel;
static HINSTANCE instance;
static WCHAR pinned[64];
static int pinMode, displayMode;
static const WCHAR prefKey[] = L"Software\\RETAS\\BackgroundTasks";

typedef struct {
  WCHAR id[64], name[96];
} Provider;
static Provider providers[Capacity];
static Task lastResult[Capacity];
static int providerCount;
static int provider_index(const WCHAR* id) {
  for (int i = 0; i < providerCount; ++i)
    if (!wcscmp(providers[i].id, id))
      return i;
  return -1;
}
// Called under lock. A provider registered by enqueue can supply its label
// later.
static int add_provider(const WCHAR* id, const WCHAR* name) {
  int index = provider_index(id);
  if (index < 0) {
    if (providerCount == Capacity)
      return -1;
    index = providerCount++;
    wcscpy(providers[index].id, id);
    wcscpy(providers[index].name, id);
  }
  if (name)
    wcscpy(providers[index].name, name);
  return index;
}
static BOOL WINAPI register_provider(const WCHAR* id, const WCHAR* name) {
  if (!id || !*id || wcslen(id) >= 64 || !name || !*name || wcslen(name) >= 96)
    return FALSE;
  AcquireSRWLockExclusive(&lock);
  BOOL ok = add_provider(id, name) >= 0;
  ReleaseSRWLockExclusive(&lock);
  return ok;
}
static Task* find(DWORD ticket) {
  for (int i = 0; ticket && i < Capacity; ++i)
    if (jobs[i].ticket == ticket)
      return jobs + i;
  return NULL;
}
static BOOL earlier(const Task* a, const Task* b) {
  return a->priority != b->priority ? a->priority > b->priority
                                    : a->order < b->order;
}
static DWORD WINAPI enqueue(const WCHAR* id, const WCHAR* name, int priority,
                            DWORD threads, DWORD memory, DWORD disk) {
  if (!id || !*id || wcslen(id) >= 64 || !name || !*name || wcslen(name) >= 96)
    return 0;
  AcquireSRWLockExclusive(&lock);
  Task* keep = NULL;
  for (int i = 0; *pinned && i < Capacity; ++i) {
    Task* j = jobs + i;
    if (j->released && !wcscmp(pinned, j->provider) &&
        (!keep || j->stamp > keep->stamp))
      keep = j;
  }
  Task* slot = NULL;
  for (int i = 0; i < Capacity; ++i) {
    Task* j = jobs + i;
    if (!j->ticket) {
      slot = j;
      break;
    }
    if (j != keep && j->released && (!slot || j->stamp < slot->stamp))
      slot = j;
  }
  DWORD ticket = 0;
  if (slot && add_provider(id, NULL) >= 0) {
    BOOL active = FALSE;
    for (int i = 0; i < Capacity; ++i)
      active |= jobs[i].ticket && jobs[i].state <= TaskStopping;
    if (!active) {
      ++batch;
      retiredDone = 0;
    } else if (slot->ticket && slot->batch == batch && slot->state == TaskDone)
      ++retiredDone;
    do {
      ++serial;
    } while (!serial || find(serial));
    *slot = (Task){.ticket = serial,
                   .batch = batch,
                   .priority = priority,
                   .order = ++sequence,
                   .requested = {threads, memory, disk}};
    slot->stamp = sequence;
    wcscpy(slot->provider, id);
    wcscpy(slot->label, name);
    ticket = serial;
  }
  ReleaseSRWLockExclusive(&lock);
  return ticket;
}
static TaskState WINAPI acquire(DWORD ticket, TaskBudget* budget) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  if (budget && j && !j->deferred && j->state == TaskQueued) {
    RenderSettings cfg = render_settings();
    DWORD threads = cfg.threads ? cfg.threads : min(4, render_cpus());
    DWORD capacity[] = {min(threads, max(1, cfg.memory_mib / 128)),
                        cfg.memory_mib, cfg.disk_mib};
    DWORD available[3];
    memcpy(available, capacity, sizeof available);
    BOOL ready = TRUE;
    for (int i = 0; i < Capacity; ++i) {
      Task* other = jobs + i;
      if (!other->ticket)
        continue;
      if (other->state == TaskQueued && !other->deferred && earlier(other, j))
        ready = FALSE;
      if (other->state != TaskGranted && other->state != TaskStopping)
        continue;
      DWORD used[] = {other->grant.threads, other->grant.memory_mib,
                      other->grant.disk_mib};
      for (int n = 0; n < 3; ++n)
        available[n] -= min(available[n], used[n]);
    }
    DWORD want[3];
    for (int n = 0; n < 3; ++n) {
      want[n] =
          j->requested[n] ? min(j->requested[n], capacity[n]) : capacity[n];
      if (want[n] > available[n])
        ready = FALSE;
    }
    if (ready) {
      j->grant = (TaskBudget){want[0], want[1], want[2]};
      wcscpy(j->grant.directory, cfg.directory);
      j->state = TaskGranted;
      j->stamp = ++sequence;
    }
  }
  TaskState state = j ? j->state : TaskFailed;
  if (budget && state == TaskGranted)
    *budget = j->grant;
  ReleaseSRWLockExclusive(&lock);
  return state;
}
static void WINAPI progress(DWORD ticket, DWORD done, DWORD total,
                            const WCHAR* detail) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  if (j && j->state == TaskGranted) {
    j->done = done;
    j->total = total;
    lstrcpynW(j->detail, detail ? detail : L"", ARRAYSIZE(j->detail));
  }
  ReleaseSRWLockExclusive(&lock);
}
static void remember_result(const Task* j) {
  int index = provider_index(j->provider);
  if (index >= 0)
    lastResult[index] = *j;
}
static BOOL WINAPI begin_commit(DWORD ticket, BOOL shutting_down) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  BOOL ok = j && (j->state == TaskGranted || (shutting_down && j->state == TaskQueued));
  if (ok)
    j->committing = TRUE;
  ReleaseSRWLockExclusive(&lock);
  return ok;
}
static BOOL WINAPI revise_queued(DWORD ticket, DWORD memory, DWORD disk) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  BOOL ok = j && !j->committing && j->state == TaskQueued;
  if (ok) {
    j->requested[1] = memory;
    j->requested[2] = disk;
  }
  ReleaseSRWLockExclusive(&lock);
  return ok;
}
static void WINAPI cancel(DWORD ticket) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  if (j && !j->committing && (j->state == TaskQueued || j->state == TaskGranted)) {
    j->state = j->state == TaskQueued ? TaskCancelled : TaskStopping;
    j->stamp = ++sequence;
    if (j->state >= TaskDone)
      remember_result(j);
  }
  ReleaseSRWLockExclusive(&lock);
}
static BOOL WINAPI finish(DWORD ticket, TaskState result) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  BOOL cancelled = j && (j->state == TaskStopping || j->state == TaskCancelled);
  if (j && !j->inPool && j->state <= TaskStopping && result >= TaskDone &&
      result <= TaskFailed) {
    j->state = j->state == TaskStopping ? TaskCancelled : result;
    j->stamp = ++sequence;
    if (j->state >= TaskDone)
      remember_result(j);
  }
  ReleaseSRWLockExclusive(&lock);
  return cancelled;
}
static void WINAPI release(DWORD ticket) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  if (j && j->state >= TaskDone)
    j->released = TRUE;
  ReleaseSRWLockExclusive(&lock);
}
typedef struct {
  Task* job;
  DWORD count, next;
  TaskIndexFn run;
  void* context;
} Group;
static PTP_POOL pool;
static TP_CALLBACK_ENVIRON poolEnv;
static INIT_ONCE poolOnce = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_pool(PINIT_ONCE once, void* arg, void** result) {
  pool = CreateThreadpool(NULL);
  if (!pool)
    return FALSE;
  SetThreadpoolThreadMaximum(pool, 64);
  InitializeThreadpoolEnvironment(&poolEnv);
  SetThreadpoolCallbackPool(&poolEnv, pool);
  return TRUE;
}
static void CALLBACK run_group(PTP_CALLBACK_INSTANCE instance, void* arg,
                               PTP_WORK work) {
  Group* g = arg;
  for (;;) {
    AcquireSRWLockExclusive(&lock);
    if (g->next == g->count || g->job->state != TaskGranted) {
      ReleaseSRWLockExclusive(&lock);
      return;
    }
    DWORD i = g->next++;
    ReleaseSRWLockExclusive(&lock);
    g->run(i, g->context);
  }
}
static BOOL WINAPI parallel(DWORD ticket, DWORD count, TaskIndexFn run,
                            void* context) {
  if (!run || !InitOnceExecuteOnce(&poolOnce, init_pool, NULL, NULL))
    return FALSE;
  Group g = {.count = count, .run = run, .context = context};
  AcquireSRWLockExclusive(&lock);
  g.job = find(ticket);
  if (!g.job || g.job->state != TaskGranted || g.job->inPool) {
    ReleaseSRWLockExclusive(&lock);
    return FALSE;
  }
  g.job->inPool = TRUE;
  DWORD lanes = min(count, g.job->grant.threads);
  ReleaseSRWLockExclusive(&lock);
  PTP_WORK work = CreateThreadpoolWork(run_group, &g, &poolEnv);
  if (work) {
    for (DWORD i = 0; i < lanes; ++i)
      SubmitThreadpoolWork(work);
    WaitForThreadpoolWorkCallbacks(work, FALSE);
    CloseThreadpoolWork(work);
  }
  AcquireSRWLockExclusive(&lock);
  g.job->inPool = FALSE;
  BOOL done = work && g.job->state == TaskGranted;
  ReleaseSRWLockExclusive(&lock);
  return done;
}
static void WINAPI set_ready(DWORD ticket, BOOL ready) {
  AcquireSRWLockExclusive(&lock);
  Task* j = find(ticket);
  if (j && !j->inPool && !j->committing &&
      (j->state == TaskQueued || (!ready && j->state == TaskGranted))) {
    j->deferred = !ready;
    j->state = TaskQueued;
  }
  ReleaseSRWLockExclusive(&lock);
}
static const RetasBackgroundTasks service = {
    enqueue, acquire, progress, cancel, finish, release, parallel, set_ready};
static DWORD pref(const WCHAR* name) {
  DWORD v = 0, n = sizeof v;
  RegGetValueW(HKEY_CURRENT_USER, prefKey, name, RRF_RT_REG_DWORD, NULL, &v,
               &n);
  return v;
}
int task_display(void) {
  return displayMode;
}
void save_display(int mode) {
  if (mode < 0 || mode > 2)
    return;
  if (RegSetKeyValueW(HKEY_CURRENT_USER, prefKey, L"Display", REG_DWORD, &mode,
                      sizeof mode) == ERROR_SUCCESS)
    displayMode = mode;
}
static const WCHAR* states[] = {L"排队中", L"进行中", L"正在中断",
                                L"已完成", L"已中断", L"失败"};
static int group(const Task* j) {
  return j->state == TaskQueued ? 1 : j->state <= TaskStopping ? 0 : 2;
}
static int compare(const void* lhs, const void* rhs) {
  const Task *a = lhs, *b = rhs;
  if (a == b)
    return 0;
  int g = group(a) - group(b);
  if (g)
    return g;
  if (a->state == TaskQueued)
    return earlier(a, b) ? -1 : 1;
  return a->stamp > b->stamp ? -1 : a->stamp < b->stamp;
}
static BOOL move(DWORD ticket, int direction) {
  AcquireSRWLockExclusive(&lock);
  Task *j = find(ticket), *adj = NULL;
  if (j && j->state == TaskQueued)
    for (int i = 0; i < Capacity; ++i) {
      Task* k = jobs + i;
      if (!k->ticket || k == j || k->state != TaskQueued)
        continue;
      if (direction < 0 && earlier(k, j) && (!adj || earlier(adj, k)))
        adj = k;
      if (direction > 0 && earlier(j, k) && (!adj || earlier(k, adj)))
        adj = k;
    }
  if (adj) {
    int p = j->priority;
    ULONGLONG o = j->order;
    j->priority = adj->priority;
    j->order = adj->order;
    adj->priority = p;
    adj->order = o;
  }
  ReleaseSRWLockExclusive(&lock);
  return adj != NULL;
}
typedef struct {
  int provider, taskIndex;
  DWORD ticket;
  BOOL parent;
} PanelRow;
static PanelRow visibleRows[3 * Capacity];
static Provider providerSnapshot[Capacity];
static BOOL expanded[Capacity];
static int visibleCount;
static PanelRow selected(HWND w) {
  int i = ListView_GetNextItem(GetDlgItem(w, List), -1, LVNI_SELECTED);
  return i >= 0 && i < visibleCount
             ? visibleRows[i]
             : (PanelRow){.provider = -1, .taskIndex = -1};
}
static void pin_provider(const WCHAR* id) {
  AcquireSRWLockExclusive(&lock);
  pinMode = wcscmp(pinned, id) ? 1 : (pinMode + 1) % 3;
  wcscpy(pinned, pinMode ? id : L"");
  ReleaseSRWLockExclusive(&lock);
  RegSetKeyValueW(HKEY_CURRENT_USER, prefKey, L"Pin", REG_SZ, pinned,
                  (wcslen(pinned) + 1) * sizeof(WCHAR));
  RegSetKeyValueW(HKEY_CURRENT_USER, prefKey, L"PinMode", REG_DWORD, &pinMode,
                  sizeof pinMode);
}

#include "status_pane.h"

/* Snapshots are private to the UI thread. Never hold the scheduler lock
   while Windows dispatches list, paint or accessibility messages. */
static Task rows[2 * Capacity];
static WCHAR caption[320];
static int percent;
static void refresh(void) {
  int count = 0;
  ULONGLONG currentBatch, completed;
  AcquireSRWLockShared(&lock);
  for (int i = 0; i < Capacity; ++i)
    if (jobs[i].ticket)
      rows[count++] = jobs[i];
  int providersShown = providerCount;
  memcpy(providerSnapshot, providers, sizeof(Provider) * providersShown);
  for (int i = 0; i < providersShown; ++i) {
    Task* prior = lastResult + i;
    if (prior->ticket && !find(prior->ticket)) {
      rows[count] = *prior;
      rows[count++].batch =
          0;  // A recycled completion is already counted by retiredDone.
    }
  }
  currentBatch = batch;
  completed = retiredDone;
  ReleaseSRWLockShared(&lock);
  qsort(rows, count, sizeof *rows, compare);
  Task *running = NULL, *last = NULL, *pinRow = NULL;
  ULONGLONG sum = completed * 10000, units = completed;
  for (int i = 0; i < count; ++i) {
    Task* j = rows + i;
    if (!running && group(j) == 0)
      running = j;
    if (!last && group(j) == 2)
      last = j;
    if (!wcscmp(pinned, j->provider) &&
        (!pinRow || (pinRow->state == TaskQueued && j->state >= TaskDone)))
      pinRow = j;
    if (j->batch == currentBatch && j->state != TaskCancelled &&
        j->state != TaskFailed) {
      ++units;
      if (j->state == TaskDone)
        sum += 10000;
      else if (j->total)
        sum += 10000ULL * min(j->done, j->total) / j->total;
    }
  }
  Task* show = running ? running : last ? last : count ? rows : NULL;
  if (pinRow && (pinMode == 2 || (pinMode == 1 && !running)))
    show = pinRow;
  int value = -1;
  WCHAR next[320];
  const WCHAR* idlePin = NULL;
  if (!pinRow && (pinMode == 2 || (pinMode == 1 && !running))) {
    for (int i = 0; i < providersShown; ++i)
      if (!wcscmp(providerSnapshot[i].id, pinned))
        idlePin = providerSnapshot[i].name;
  }
  if (idlePin) {
    swprintf(next, ARRAYSIZE(next), L"%ls · 空闲", idlePin);
    if (displayMode == 2 && units) {
      wcscat(next, L"　总进度");
      value = (int)(sum / (100 * units));
    }
  } else if (!show)
    wcscpy(next, L"后台任务 · 空闲");
  else if (displayMode == 2) {
    if (units)
      value = (int)(sum / (100 * units));
    if (pinMode && pinRow)
      swprintf(next, ARRAYSIZE(next), L"%ls · %ls　总进度", show->label,
               states[show->state]);
    else
      wcscpy(next, L"后台任务总进度");
    if (!units)
      wcscpy(next, states[show->state]);
  } else {
    swprintf(next, ARRAYSIZE(next), L"%ls · %ls", show->label,
             !displayMode && *show->detail &&
                     (show->state == TaskGranted || show->state == TaskDone)
                 ? show->detail
                 : states[show->state]);
    if (displayMode == 1 && !show->total && group(show) == 0)
      value = -2;
    if (displayMode == 1 && show->total)
      value = (int)(100ULL * min(show->done, show->total) / show->total);
    if (displayMode == 1 && show->state == TaskDone)
      value = 100;
  }
  if (value >= 0)
    swprintf(next + wcslen(next), ARRAYSIZE(next) - wcslen(next), L"  %d%%",
             value);
  if (IsWindow(statusLabel)) {
    if (wcscmp(caption, next) || value != percent) {
      wcscpy(caption, next);
      percent = value;
      SetWindowTextW(statusLabel, next);
      InvalidateRect(statusLabel, NULL, TRUE);
    }
    if (percent == -2)
      InvalidateRect(statusLabel, NULL, FALSE);
    HWND bar = GetParent(statusLabel);
    RECT r;
    fit_progress_pane(bar, status_text_width(statusLabel, next) + 12);
    if (SendMessageW(bar, SB_GETRECT, 0, (LPARAM)&r))
      SetWindowPos(statusLabel, HWND_TOP, r.left + 2, r.top,
                   max(1, r.right - r.left - 2), r.bottom - r.top,
                   SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }
  if (!IsWindow(panel))
    return;
  HWND list = GetDlgItem(panel, List);
  PanelRow chosen = selected(panel);
  visibleCount = 0;
  // First appearance follows execution / queue priority; idle plugins follow.
  BOOL listed[Capacity] = {0};
  for (int n = 0; n < count + providersShown; ++n) {
    int provider = n - count;
    if (n < count) {
      for (provider = 0; provider < providersShown; ++provider)
        if (!wcscmp(providerSnapshot[provider].id, rows[n].provider))
          break;
    }
    if (provider == providersShown || listed[provider])
      continue;
    listed[provider] = TRUE;
    visibleRows[visibleCount++] = (PanelRow){
        provider, n < count ? n : -1, n < count ? rows[n].ticket : 0, TRUE};
    if (expanded[provider])
      for (int j = 0; j < count; ++j)
        if (!wcscmp(providerSnapshot[provider].id, rows[j].provider))
          visibleRows[visibleCount++] =
              (PanelRow){provider, j, rows[j].ticket, FALSE};
  }
  int selection = -1, chosenParent = -1;
  for (int i = 0; i < visibleCount; ++i) {
    PanelRow itemRow = visibleRows[i];
    Provider* provider = providerSnapshot + itemRow.provider;
    Task* task = itemRow.taskIndex < 0 ? NULL : rows + itemRow.taskIndex;
    WCHAR label[140], number[48] = L"";
    if (itemRow.parent)
      swprintf(label, ARRAYSIZE(label), L"%ls %ls",
               !task                        ? L" "
               : expanded[itemRow.provider] ? L"▾"
                                            : L"▸",
               provider->name);
    else
      swprintf(label, ARRAYSIZE(label), L"     %ls", task->label);
    if (task && task->total)
      swprintf(number, ARRAYSIZE(number), L"%lu / %lu", task->done,
               task->total);
    const WCHAR* values[] = {label, task ? states[task->state] : L"空闲",
                             task && *task->detail ? task->detail : number,
                             !itemRow.parent || wcscmp(provider->id, pinned)
                                 ? L""
                             : pinMode == 1 ? L"空闲钉选"
                                            : L"始终钉选"};
    if (i >= ListView_GetItemCount(list)) {
      LVITEMW item = {.mask = LVIF_TEXT, .iItem = i, .pszText = label};
      ListView_InsertItem(list, &item);
    }
    for (int col = 0; col < 4; ++col) {
      WCHAR old[220];
      ListView_GetItemText(list, i, col, old, ARRAYSIZE(old));
      if (wcscmp(old, values[col]))
        ListView_SetItemText(list, i, col, (WCHAR*)values[col]);
    }
    if (chosen.provider == itemRow.provider) {
      if (itemRow.parent)
        chosenParent = i;
      if (chosen.parent == itemRow.parent &&
          (chosen.parent || chosen.ticket == itemRow.ticket))
        selection = i;
    }
  }
  while (ListView_GetItemCount(list) > visibleCount)
    ListView_DeleteItem(list, visibleCount);
  if (selection < 0)
    selection = chosenParent >= 0 ? chosenParent : visibleCount ? 0 : -1;
  if (selection >= 0 &&
      !(ListView_GetItemState(list, selection, LVIS_SELECTED) & LVIS_SELECTED))
    ListView_SetItemState(list, selection, LVIS_SELECTED | LVIS_FOCUSED,
                          LVIS_SELECTED | LVIS_FOCUSED);
  PanelRow r = selected(panel);
  Task* task = r.taskIndex < 0 ? NULL : rows + r.taskIndex;
  EnableWindow(GetDlgItem(panel, Stop), task && !task->committing && task->state <= TaskGranted);
  EnableWindow(GetDlgItem(panel, Up),
               task && task->state == TaskQueued && r.taskIndex > 0 &&
                   rows[r.taskIndex - 1].state == TaskQueued);
  EnableWindow(GetDlgItem(panel, Down),
               task && task->state == TaskQueued && r.taskIndex + 1 < count &&
                   rows[r.taskIndex + 1].state == TaskQueued);
  EnableWindow(GetDlgItem(panel, Pin), r.provider >= 0);
  SetDlgItemTextW(
      panel, Pin,
      r.provider < 0 || wcscmp(providerSnapshot[r.provider].id, pinned)
          ? L"钉选"
      : pinMode == 1 ? L"空闲钉选"
                     : L"始终钉选");
}
static LRESULT CALLBACK panel_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_CREATE) {
    const WCHAR* titles[] = {L"", L"上移", L"下移", L"中断", L"钉选"};
    for (int id = List; id <= Pin; ++id) {
      HWND h = CreateWindowExW(
          id == List ? WS_EX_CLIENTEDGE : 0,
          id == List ? WC_LISTVIEWW : L"BUTTON", titles[id - List],
          WS_CHILD | WS_VISIBLE | WS_TABSTOP |
              (id == List ? (LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL)
                          : 0),
          0, 0, 1, 1, w, (HMENU)(UINT_PTR)id, instance, NULL);
      SendMessageW(h, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT),
                   FALSE);
      if (id == List) {
        ListView_SetExtendedListViewStyle(
            h, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        const WCHAR* names[] = {L"后台任务", L"状态", L"进度", L"钉选"};
        for (int col = 0; col < 4; ++col) {
          LVCOLUMNW def = {.mask = LVCF_WIDTH | LVCF_TEXT,
                           .cx = 90,
                           .pszText = (WCHAR*)names[col]};
          ListView_InsertColumn(h, col, &def);
        }
      }
    }
    return 0;
  }
  if (msg == WM_SIZE) {
    int width = LOWORD(lp), height = HIWORD(lp);
    MoveWindow(GetDlgItem(w, List), 8, 8, max(1, width - 16),
               max(1, height - 54), TRUE);
    HWND list = GetDlgItem(w, List);
    ListView_SetColumnWidth(list, 0, max(95, width / 3));
    ListView_SetColumnWidth(list, 1, 70);
    ListView_SetColumnWidth(list, 2, max(100, width - width / 3 - 196));
    ListView_SetColumnWidth(list, 3, 76);
    for (int id = Up; id <= Pin; ++id)
      MoveWindow(GetDlgItem(w, id), 8 + (id - Up) * 84, height - 38, 80, 28,
                 TRUE);
    return 0;
  }
  if (msg == WM_NOTIFY && ((NMHDR*)lp)->idFrom == List) {
    NMHDR* hdr = (NMHDR*)lp;
    if (hdr->code == NM_CLICK) {
      NMITEMACTIVATE* click = (NMITEMACTIVATE*)lp;
      if (click->iItem >= 0 && click->iItem < visibleCount &&
          click->iSubItem == 0) {
        PanelRow r = visibleRows[click->iItem];
        if (r.parent && r.ticket) {
          expanded[r.provider] = !expanded[r.provider];
          refresh();
        }
      }
    } else if (hdr->code == LVN_KEYDOWN) {
      PanelRow r = selected(w);
      WORD key = ((NMLVKEYDOWN*)lp)->wVKey;
      if (r.parent && r.ticket &&
          (key == VK_LEFT || key == VK_RIGHT || key == VK_RETURN)) {
        expanded[r.provider] =
            key == VK_RETURN ? !expanded[r.provider] : key == VK_RIGHT;
        refresh();
        return 0;
      }
    }
  }
  if (msg == WM_COMMAND) {
    PanelRow row = selected(w);
    DWORD id = row.ticket;
    switch (LOWORD(wp)) {
      case Up:
      case Down:
        move(id, LOWORD(wp) == Up ? -1 : 1);
        break;
      case Stop:
        cancel(id);
        break;
      case Pin:
        if (row.provider >= 0)
          pin_provider(providerSnapshot[row.provider].id);
        break;
      default:
        return DefWindowProcW(w, msg, wp, lp);
    }
    refresh();
    return 0;
  }
  if (msg == WM_NCDESTROY)
    panel = NULL;
  return DefWindowProcW(w, msg, wp, lp);
}
static void open_panel(HWND bar) {
  if (!IsWindow(panel)) {
    INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&ic);
    WNDCLASSW cls = {0};
    cls.lpfnWndProc = panel_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(NULL, IDC_ARROW);
    cls.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    cls.lpszClassName = L"RETAS.BackgroundTasks";
    RegisterClassW(&cls);
    panel =
        CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"后台任务",
                        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 680,
                        330, GetAncestor(bar, GA_ROOT), NULL, instance, NULL);
  }
  if (panel) {
    refresh();
    ShowWindow(panel, SW_SHOWNORMAL);
    SetForegroundWindow(panel);
  }
}
static LRESULT CALLBACK status_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
  if (msg == WM_TIMER) {
    refresh();
    return 0;
  }
  if (msg == WM_PAINT && displayMode && percent != -1) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    RECT r;
    GetClientRect(w, &r);
    FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
    RECT fill = r;
    fill.left += 2;
    fill.bottom -= 1;
    fill.top = max(0, fill.bottom - 3);
    fill.right = fill.left + max(0, r.right - 4) * percent / 100;
    if (percent == -2) {
      int width = max(1, r.right / 4);
      fill.left =
          (int)((GetTickCount64() / 12) % (max(1, r.right) + width)) - width;
      fill.right = min(r.right, fill.left + width);
      fill.left = max(0, fill.left);
    }
    FillRect(dc, &fill, GetSysColorBrush(COLOR_HIGHLIGHT));
    r.bottom -= 3;
    HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageW(w, WM_GETFONT, 0, 0));
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, caption, -1, &r,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, old);
    EndPaint(w, &ps);
    return 0;
  }
  if (msg == WM_NCDESTROY) {
    statusLabel = NULL;
    caption[0] = 0;
    RemoveWindowSubclass(w, status_proc, id);
  }
  return DefSubclassProc(w, msg, wp, lp);
}
static LRESULT CALLBACK bar_proc(HWND bar, UINT msg, WPARAM wp, LPARAM lp,
                                 UINT_PTR id, DWORD_PTR data) {
  if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED &&
      (HWND)lp == statusLabel) {
    open_panel(bar);
    return 0;
  }
  if (msg == WM_NCDESTROY)
    RemoveWindowSubclass(bar, bar_proc, id);
  return DefSubclassProc(bar, msg, wp, lp);
}
static BOOL CALLBACK attach(HWND w, LPARAM arg) {
  WCHAR cls[64];
  if (GetDlgCtrlID(w) != 101 || !GetClassNameW(w, cls, 64) ||
      lstrcmpiW(cls, STATUSCLASSNAMEW))
    return TRUE;
  HWND h = CreateWindowExW(0, L"BUTTON", L"后台任务",
                           WS_CHILD | WS_VISIBLE | BS_FLAT | BS_LEFT, 0, 0, 1,
                           1, w, NULL, instance, NULL);
  if (!h)
    return TRUE;
  if (!SetWindowSubclass(h, status_proc, 1, 0) ||
      !SetWindowSubclass(w, bar_proc, 1, 0)) {
    DestroyWindow(h);
    return TRUE;
  }
  SetWindowLongPtrW(w, GWL_STYLE,
                    GetWindowLongPtrW(w, GWL_STYLE) | WS_CLIPCHILDREN);
  statusLabel = h;
  progressFirstEdge = -1;
  SendMessageW(h, WM_SETFONT, SendMessageW(w, WM_GETFONT, 0, 0), FALSE);
  SetTimer(h, 1, 250, NULL);
  refresh();
  return FALSE;
}
static void WINAPI observe(MSG* m) {
  if (statusLabel || !m->hwnd)
    return;
  HWND root = GetAncestor(m->hwnd, GA_ROOTOWNER);
  WCHAR cls[48];
  if (GetClassNameW(root, cls, 48) && !wcscmp(cls, L"DrawFrameWnd"))
    EnumChildWindows(root, attach, 0);
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!InitTaskPage(h, p) ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)RetasPluginInit, &instance) ||
      !h->provide(RETAS_BACKGROUND_PROVIDER, (void*)register_provider) ||
      !h->provide(RETAS_BACKGROUND_COMMIT, (void*)begin_commit) ||
      !h->provide(RETAS_BACKGROUND_REVISE, (void*)revise_queued) ||
      !h->provide(RETAS_BACKGROUND_TASKS, (void*)&service))
    return FALSE;
  DWORD size = sizeof pinned;
  RegGetValueW(HKEY_CURRENT_USER, prefKey, L"Pin", RRF_RT_REG_SZ, NULL, pinned,
               &size);
  pinMode = pref(L"PinMode") % 3;
  displayMode = pref(L"Display") % 3;
  p->message = observe;
  return TRUE;
}
