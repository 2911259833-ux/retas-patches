#define UNICODE
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

#include "../../retas-devkit/background_tasks.h"
#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/motion_preview.h"
#include "../../retas-devkit/plugin.h"
#include "../canvas-light-table/light_table.h"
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
  BYTE *set, *origin;
  BOOL automatic, stale;
  WCHAR origin_path[MAX_PATH];
} Batch;
typedef struct Watch {
  struct Watch* next;
  DWORD id, settings;
  BOOL warned;
  WCHAR center[MAX_PATH], observed[MAX_PATH], announced[MAX_PATH];
  DWORD since;
} Watch;
static const RetasCelCanvas* api;
static const RetasBackgroundTasks* tasks;
static const RetasCelPreviewSource* cache;
static HWND mailbox;
static Config config;
static DWORD settings_generation = 1;
static Watch* watched;
static Batch* batches;
static BOOL WINAPI loading(void) {
  return batches != NULL;
}
enum { Deliver = WM_APP + 41, Complete, MemoryWarning };
typedef struct {
  Batch* batch;
  Item* item;
  BYTE* file;
  DWORD size;
  RetasCelThumbnail* thumbnail;
  HANDLE stream;
} Delivery;
static RetasCelLoaded listeners[16];
static unsigned listener_count;
static BOOL WINAPI subscribe_loaded(RetasCelLoaded fn) {
  if (!fn || listener_count == ARRAYSIZE(listeners))
    return FALSE;
  for (unsigned i = 0; i < listener_count; ++i)
    if (listeners[i] == fn)
      return TRUE;
  listeners[listener_count++] = fn;
  return TRUE;
}
static void notify_loaded(const WCHAR* path, HANDLE file) {
  for (unsigned i = 0; i < listener_count; ++i)
    listeners[i](path, file);
}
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
static RetasPreloadReference preload_reference;
static BOOL same_reference(Batch* batch) {
  RetasCanvasInfo info;
  if (!api->info(batch->canvas, &info) || api->active(NULL) != info.id)
    return FALSE;
  BYTE* set = current_set(info.window);
  if (!set || set != batch->set)
    return FALSE;
  BYTE** rows = *(BYTE***)(set + 0x1c);
  for (int i = 0; i < *(int*)(set + 0x34); ++i) {
    WCHAR path[MAX_PATH];
    if (rows[i] == batch->origin && light_path(rows[i], path) &&
        !_wcsicmp(path, batch->origin_path))
      return TRUE;
  }
  return FALSE;
}
// Whole-track loads may follow movement within the same track; moving to a
// different sequence supersedes only the automatically scheduled batch.
static BOOL still_current(Batch* b, const RetasCanvasInfo* info) {
  if (!b->automatic)
    return TRUE;
  if (info->fixed)
    return FALSE;
  if (!config.whole)
    return !_wcsicmp(b->origin_path, info->active);
  const WCHAR *a = wcsrchr(b->origin_path, L'\\'),
              *z = wcsrchr(info->active, L'\\');
  return a && z && a - b->origin_path == z - info->active &&
         !_wcsnicmp(b->origin_path, info->active, (size_t)(a - b->origin_path));
}
static void stop_batch(Batch* b) {
  if (!b->stale) {
    b->stale = TRUE;
    tasks->cancel(b->ticket);
  }
}
static LRESULT CALLBACK deliver(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == Deliver) {
    Delivery* d = (void*)lp;
    if (d->batch->automatic) {
      RetasCanvasInfo info;
      if (d->batch->stale || !api->info(d->batch->canvas, &info) ||
          !still_current(d->batch, &info)) {
        stop_batch(d->batch);
        return CelRejected;
      }
    }
    if (d->batch->origin && !d->item->cookie) {
      if (!same_reference(d->batch)) {
        tasks->cancel(d->batch->ticket);
        return CelRejected;
      }
      if (GetCapture() || HIWORD(GetQueueStatus(QS_INPUT)))
        return CelBusy;
      d->item->cookie = preload_reference(d->batch->canvas, d->item->path);
    }
    RetasCelAdmission state = api->accept(d->batch->canvas, d->item->cookie,
                                          d->file, d->size, d->thumbnail);
    if (state == CelAccepted)
      notify_loaded(d->item->path, d->stream);
    return state;
  }
  if (m == Complete) {
    Batch* b = (void*)lp;
    if (b->automatic && b->stale) {
      Watch* state = observer(b->canvas);
      if (state && !_wcsicmp(state->center, b->origin_path))
        state->center[0] = 0;
    }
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
        Delivery d = {b, &b->items[i], data, n, thumb, f};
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
static const RetasHost* runtime;
static int sequence(RetasCanvasInfo* info, BYTE* reference, int index,
                    WCHAR* path) {
  return reference ? sequence_entry(*(BYTE**)(reference + 0x1c), index, path)
                   : api->sequence(info->id, index, path);
}
static void schedule(RetasCanvasInfo* info, BYTE* reference, DWORD mode) {
  int n = sequence(info, reference, -1, NULL), center = -1;
  WCHAR path[MAX_PATH];
  int cursor = info->sequence_index;
  if (cursor >= 0 && cursor < n && sequence(info, reference, cursor, path) &&
      !_wcsicmp(path, info->active)) {
    center = cursor;
  } else {
    for (int i = 0; i < n; ++i) {
      if (sequence(info, reference, i, path) && !_wcsicmp(path, info->active)) {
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
  b->automatic = reference == NULL;
  if (b->automatic)
    wcscpy(b->origin_path, info->active);
  b->items = calloc(last - first + 1, sizeof(Item));
  if (!b->items) {
    free(b);
    PostMessageW(mailbox, MemoryWarning, info->id, 0);
    return;
  }
  if (mode == LightNeighbors) {
    b->set = current_set(info->window);
    b->origin = reference;
    wcscpy(b->origin_path, info->active);
  }
  DWORD following = 0;
  for (int offset = 0; offset <= last - first; ++offset) {
    int i = mode == LightNeighbors ? first + offset : last - offset;
    if (reference && i == center)
      continue;
    if (!sequence(info, reference, i, path)) {
      continue;
    }
    if (mode == LightNeighbors) {
      wcscpy(b->items[b->total++].path, path);
      continue;
    }
    DWORD cookie = api->preload_before(info->id, path, following);
    if (cookie) {
      following = cookie;
    }
    if (!cookie || (!reference && i == center) ||
        api->loaded(info->id, cookie)) {
      continue;
    }
    b->items[b->total].cookie = cookie;
    wcscpy(b->items[b->total++].path, path);
  }
  if (b->total) {
    WCHAR folder[MAX_PATH], label[96];
    wcscpy(folder, info->active);
    WCHAR* leaf = wcsrchr(folder, L'\\');
    if (leaf)
      *leaf = 0;
    const WCHAR* track = wcsrchr(folder, L'\\');
    swprintf(label, ARRAYSIZE(label), L"加载画布胶片 · %.60ls（%u 张）",
             track ? track + 1 : folder, b->total);
    b->ticket = tasks->enqueue(L"cel-preload", label, 0, 1, 0, 1);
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
static void WINAPI load_neighbors(DWORD id, BYTE* row, DWORD mode) {
  RetasCanvasInfo info;
  if (!row || (mode != FilmNeighbors && mode != LightNeighbors) ||
      (mode == LightNeighbors && !preload_reference) || !api->info(id, &info) ||
      !light_path(row, info.active))
    return;
  info.sequence_index = *(int*)(row + 0x20);
  schedule(&info, row, mode);
}
static void CALLBACK tick(HWND w, UINT m, UINT_PTR id, DWORD t) {
  RetasCanvasInfo info;
  for (Batch* b = batches; b; b = b->next) {
    if (!api->info(b->canvas, &info) || !still_current(b, &info))
      stop_batch(b);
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
  if (_wcsicmp(state->announced, info.active)) {
    wcscpy(state->announced, info.active);
    notify_loaded(info.active, NULL);
  }
  if (state->settings != settings_generation) {
    state->warned = FALSE;
    state->center[0] = state->observed[0] = 0;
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
  if (_wcsicmp(state->observed, info.active)) {
    wcscpy(state->observed, info.active);
    state->since = t;
    // A cancelled partial batch must be able to resume on a return visit.
    for (Batch* b = batches; b; b = b->next)
      if (b->canvas == info.id && b->stale)
        state->center[0] = 0;
  }
  if (info.inspecting || info.fixed || t - state->since < 1000 ||
      !_wcsicmp(info.active, state->center)) {
    return;
  }
  for (Batch* b = batches; b; b = b->next) {
    if (b->canvas == info.id) {
      return;
    }
  }
  wcscpy(state->center, info.active);
  // Native light-table additions get their own sequence and destination.
  // Avoid scheduling the same active reference through the ordinary path.
  if (runtime->service(RETAS_CANVAS_LIGHT_TABLE)) {
    BYTE* set = current_set(info.window);
    for (int i = 0; set && i < *(int*)(set + 0x34); ++i) {
      WCHAR path[MAX_PATH];
      if (light_path((*(BYTE***)(set + 0x1c))[i], path) &&
          !_wcsicmp(path, info.active))
        return;
    }
  }
  schedule(&info, NULL, FilmNeighbors);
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
  if (!native_init())
    return FALSE;
  runtime = h;
  preload_reference = h->service(RETAS_PRELOAD_REFERENCE);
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
  if (!h->provide(RETAS_CEL_LOADING, (void*)loading))
    return FALSE;
  if (!h->provide(RETAS_CEL_LOADED, (void*)subscribe_loaded))
    return FALSE;
  h->provide(RETAS_LOAD_REFERENCE_NEIGHBORS, (void*)load_neighbors);
  p->create_page = settings;
  p->accept_page = accept_page;
  return TRUE;
}
