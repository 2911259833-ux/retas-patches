#define UNICODE
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/motion_preview.h"
#include "../../retas-devkit/plugin.h"
#include "../multi-cel/preferences.h"

typedef struct {
  DWORD before, after, whole, mode, mib, rows;
} Config;
typedef struct {
  DWORD cookie;
  WCHAR path[MAX_PATH];
} Item;
typedef struct Batch {
  struct Batch* next;
  DWORD canvas, ticket, total;
  Item* items;
} Batch;
typedef struct Watch {
  struct Watch* next;
  DWORD id, settings;
  BOOL warned;
  WCHAR center[MAX_PATH];
} Watch;
static const RetasCelCanvas* api;
static const RetasBackgroundTasks* tasks;
static const RetasCelPreviewSource* cache;
static HWND mailbox;
static Config config;
static DWORD settings_generation = 1;
static Watch* watched;
static Batch* batches;
enum { Deliver = WM_APP + 41, Complete, MemoryWarning };
typedef struct {
  Batch* batch;
  DWORD cookie;
  BYTE* file;
  DWORD size;
  RetasCelThumbnail* thumbnail;
} Delivery;
static Watch* observer(DWORD id) {
  for (Watch* w = watched; w; w = w->next) {
    if (w->id == id) {
      return w;
    }
  }
  Watch* w = calloc(1, sizeof(*w));
  if (w) {
    w->id = id;
    w->next = watched;
    watched = w;
  }
  return w;
}
static BOOL threshold(unsigned count, ULONGLONG bytes) {
  BOOL mem = bytes >= ((ULONGLONG)config.mib << 20),
       rows = count >= config.rows;
  switch (config.mode) {
    case 1:
      return mem && rows;
    case 2:
      return mem || rows;
    case 3:
      return mem;
    case 4:
      return rows;
    default:
      return FALSE;
  }
}
static LRESULT CALLBACK deliver(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == Deliver) {
    Delivery* d = (void*)lp;
    return api->accept(d->batch->canvas, d->cookie, d->file, d->size,
                       d->thumbnail);
  }
  if (m == Complete) {
    Batch* b = (void*)lp;
    Batch** link = &batches;
    while (*link && *link != b) {
      link = &(*link)->next;
    }
    if (*link) {
      *link = b->next;
    }
    free(b->items);
    free(b);
    return 0;
  }
  if (m == MemoryWarning) {
    RetasCanvasInfo info;
    if (api->info((DWORD)wp, &info)) {
      MessageBoxW(info.window,
                  L"可用内存不足，已暂停本次补载。已载胶片保留在画布中。",
                  L"后台加载胶片", MB_ICONWARNING);
    }
    return 0;
  }
  return DefWindowProcW(w, m, wp, lp);
}
static BOOL interrupted(Batch* b) {
  TaskState s = tasks->acquire(b->ticket, NULL);
  return s == TaskCancelled || s == TaskStopping;
}
static DWORD WINAPI load_batch(void* arg) {
  Batch* b = arg;
  TaskBudget budget;
  TaskState s;
  while ((s = tasks->acquire(b->ticket, &budget)) == TaskQueued) {
    Sleep(25);
  }
  TaskState result = s == TaskGranted ? TaskDone : TaskCancelled;
  for (DWORD i = 0; s == TaskGranted && i < b->total; ++i) {
    if (interrupted(b)) {
      result = TaskCancelled;
      break;
    }
    HANDLE f = CreateFileW(b->items[i].path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    LARGE_INTEGER size = {0};
    if (f != INVALID_HANDLE_VALUE && GetFileSizeEx(f, &size) &&
        size.QuadPart >= 10 && size.QuadPart <= INT32_MAX) {
      DWORD n = (DWORD)size.QuadPart;
      BYTE* data = HeapAlloc(GetProcessHeap(), 0, n);
      if (!data) {
        CloseHandle(f);
        PostMessageW(mailbox, MemoryWarning, b->canvas, 0);
        result = TaskFailed;
        break;
      }
      DWORD done = 0;
      while (done < n && !interrupted(b)) {
        DWORD read = 0;
        if (!ReadFile(f, data + done, min(1024 * 1024, n - done), &read,
                      NULL) ||
            !read) {
          break;
        }
        done += read;
      }
      if (done == n && !interrupted(b)) {
        RetasCelThumbnail* thumb = NULL;
        if (cache) {
          cache->warm(data, n);
          thumb = malloc(sizeof(*thumb));
          if (thumb && !cache->thumbnail(data, n, thumb)) {
            free(thumb);
            thumb = NULL;
          }
        }
        Delivery d = {b, b->items[i].cookie, data, n, thumb};
        RetasCelAdmission state;
        do {
          state =
              (RetasCelAdmission)SendMessageW(mailbox, Deliver, 0, (LPARAM)&d);
          if (state == CelBusy) {
            Sleep(40);
          }
        } while (state == CelBusy && !interrupted(b));
        if (state == CelAccepted) {
          data = NULL;
        }
        if (state == CelOutOfMemory) {
          PostMessageW(mailbox, MemoryWarning, b->canvas, 0);
          result = TaskFailed;
        }
        free(thumb);
        if (state == CelOutOfMemory) {
          HeapFree(GetProcessHeap(), 0, data);
          CloseHandle(f);
          break;
        }
      } else if (done < n && !interrupted(b)) {
        result = TaskFailed;
      }
      if (data) {
        HeapFree(GetProcessHeap(), 0, data);
      }
    } else {
      result = TaskFailed;
    }
    if (f != INVALID_HANDLE_VALUE) {
      CloseHandle(f);
    }
    tasks->progress(b->ticket, i + 1, b->total, b->items[i].path);
  }
  tasks->finish(b->ticket, result);
  tasks->release(b->ticket);
  PostMessageW(mailbox, Complete, 0, (LPARAM)b);
  return 0;
}
static void schedule(RetasCanvasInfo* info) {
  int n = api->sequence(info->id, -1, NULL), center = -1;
  WCHAR path[MAX_PATH];
  int cursor = info->sequence_index;
  if (cursor >= 0 && cursor < n && api->sequence(info->id, cursor, path) &&
      !_wcsicmp(path, info->active)) {
    center = cursor;
  } else {
    for (int i = 0; i < n; ++i) {
      if (api->sequence(info->id, i, path) && !_wcsicmp(path, info->active)) {
        center = i;
        break;
      }
    }
  }
  if (center < 0) {
    return;
  }
  int first =
      config.whole ? 0 : center - (int)min(config.before, (DWORD)center);
  int last = config.whole
                 ? n - 1
                 : center + (int)min(config.after, (DWORD)(n - center - 1));
  Batch* b = calloc(1, sizeof(*b));
  if (!b) {
    return;
  }
  b->canvas = info->id;
  b->items = calloc(last - first + 1, sizeof(Item));
  if (!b->items) {
    free(b);
    PostMessageW(mailbox, MemoryWarning, info->id, 0);
    return;
  }
  DWORD following = 0;
  for (int i = last; i >= first; --i) {
    if (!api->sequence(info->id, i, path)) {
      continue;
    }
    DWORD cookie = api->preload_before(info->id, path, following);
    if (cookie) {
      following = cookie;
    }
    if (!cookie || api->loaded(info->id, cookie)) {
      continue;
    }
    b->items[b->total].cookie = cookie;
    wcscpy(b->items[b->total++].path, path);
  }
  if (b->total) {
    b->ticket = tasks->enqueue(L"cel-preload", L"加载画布胶片", 0, 1, 0, 1);
  }
  if (b->ticket) {
    b->next = batches;
    batches = b;
    HANDLE t = CreateThread(NULL, 0, load_batch, b, 0, NULL);
    if (t) {
      CloseHandle(t);
      return;
    }
    batches = b->next;
    tasks->finish(b->ticket, TaskFailed);
    tasks->release(b->ticket);
  }
  free(b->items);
  free(b);
}
static void CALLBACK tick(HWND w, UINT m, UINT_PTR id, DWORD t) {
  RetasCanvasInfo info;
  for (Batch* b = batches; b; b = b->next) {
    if (!api->info(b->canvas, &info)) {
      tasks->cancel(b->ticket);
    }
  }
  Watch** link = &watched;
  while (*link) {
    Watch* old = *link;
    if (api->info(old->id, &info)) {
      link = &old->next;
    } else {
      *link = old->next;
      free(old);
    }
  }
  if (!api->active(&info)) {
    return;
  }
  Watch* state = observer(info.id);
  if (!state) {
    return;
  }
  if (state->settings != settings_generation) {
    state->warned = FALSE;
    state->center[0] = 0;
    state->settings = settings_generation;
  }
  unsigned count;
  ULONGLONG bytes;
  api->usage(info.id, &count, &bytes);
  if (!state->warned && threshold(count, bytes)) {
    state->warned = TRUE;
    MessageBoxW(info.window,
                L"此画布已达到配置的容量提醒条件。后台将继续加载。",
                L"后台加载胶片", MB_ICONINFORMATION);
    return;
  }
  if (info.inspecting || info.fixed || !_wcsicmp(info.active, state->center)) {
    return;
  }
  for (Batch* b = batches; b; b = b->next) {
    if (b->canvas == info.id) {
      return;
    }
  }
  wcscpy(state->center, info.active);
  schedule(&info);
}
static void WINAPI link_cache(const RetasHost* h) {
  cache = h->service(RETAS_CEL_PREVIEW_SOURCE);
}
static HWND WINAPI settings(HWND parent, RECT area) {
  HWND p = page_window(parent, area);
  const WCHAR* labels[] = {L"向前张数", L"向后张数", L"内存提醒 (MiB)",
                           L"张数提醒"};
  DWORD v[] = {config.before, config.after, config.mib, config.rows};
  for (int i = 0; i < 4; ++i) {
    setting_control(p, L"STATIC", labels[i], 0, 0, 8, 8 + i * 26, 105, 22);
    setting_control(p, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_NUMBER,
                    101 + i, 120, 8 + i * 26, 72, 22);
    SetDlgItemInt(p, 101 + i, v[i], FALSE);
  }
  setting_control(p, L"BUTTON", L"加载整轨", BS_AUTOCHECKBOX | WS_TABSTOP, 105,
                  8, 114, 180, 22);
  CheckDlgButton(p, 105, config.whole);
  HWND mode =
      setting_control(p, L"COMBOBOX", NULL, CBS_DROPDOWNLIST | WS_TABSTOP, 106,
                      8, 145, 200, 150);
  const WCHAR* modes[] = {L"无上限", L"两项均达到", L"达到其中一项",
                          L"仅内存上限", L"仅张数上限"};
  for (int i = 0; i < 5; ++i) {
    SendMessageW(mode, CB_ADDSTRING, 0, (LPARAM)modes[i]);
  }
  SendMessageW(mode, CB_SETCURSEL, config.mode, 0);
  return p;
}
static void WINAPI accept_page(HWND p) {
  Config next = config;
  DWORD* values[] = {&next.before, &next.after, &next.mib, &next.rows};
  const WCHAR* names[] = {L"Before", L"After", L"MiB", L"Count"};
  for (int i = 0; i < 4; ++i) {
    BOOL valid = FALSE;
    DWORD v = GetDlgItemInt(p, 101 + i, &valid, FALSE);
    if (valid && (i < 2 || v)) {
      *values[i] = v;
    }
  }
  next.whole = IsDlgButtonChecked(p, 105) == BST_CHECKED;
  next.mode = (DWORD)SendDlgItemMessageW(p, 106, CB_GETCURSEL, 0, 0);
  for (int i = 0; i < 4; ++i) {
    pref_set(names[i], *values[i]);
  }
  pref_set(L"Whole", next.whole);
  pref_set(L"WarnMode", next.mode);
  if (memcmp(&next, &config, sizeof(next))) {
    config = next;
    ++settings_generation;
  }
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || h->abi != RETAS_PLUGIN_ABI || p->size < sizeof(*p)) {
    return FALSE;
  }
  api = h->service(RETAS_CEL_CANVAS);
  tasks = h->service(RETAS_BACKGROUND_TASKS);
  RetasRegisterBackgroundProvider reg = h->service(RETAS_BACKGROUND_PROVIDER);
  if (!api || !tasks || !reg || !reg(L"cel-preload", L"后台加载胶片")) {
    return FALSE;
  }
  HMODULE mod;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     (LPCWSTR)&deliver, &mod);
  WNDCLASSW wc = {.lpfnWndProc = deliver,
                  .hInstance = mod,
                  .lpszClassName = L"RetasCelPreloadMailbox"};
  RegisterClassW(&wc);
  mailbox = CreateWindowW(wc.lpszClassName, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE,
                          NULL, mod, NULL);
  if (!mailbox || !SetTimer(mailbox, 1, 200, tick)) {
    return FALSE;
  }
  config = (Config){pref_get(L"Before", 10), pref_get(L"After", 10),
                    pref_get(L"Whole", 0),   pref_get(L"WarnMode", 0),
                    pref_get(L"MiB", 256),   pref_get(L"Count", 100)};
  RetasWhenOptionalReady when = h->service(RETAS_OPTIONAL_DEPENDENCY);
  if (when) {
    when(L"cel-cache", link_cache);
  }
  p->create_page = settings;
  p->accept_page = accept_page;
  return TRUE;
}
