#pragma once
#include <commctrl.h>

#include "session.h"
typedef struct {
  WCHAR (*path)[MAX_PATH];
  unsigned count, capacity;
} Paths;
static BOOL append_path(Paths* items, const WCHAR* path) {
  if (items->count == items->capacity) {
    unsigned cap = items->capacity ? items->capacity * 2 : 8;
    if (cap < items->capacity || cap > SIZE_MAX / sizeof(*items->path)) {
      return FALSE;
    }
    void* next = realloc(items->path, cap * sizeof(*items->path));
    if (!next) {
      return FALSE;
    }
    items->path = next;
    items->capacity = cap;
  }
  wcscpy(items->path[items->count++], path);
  return TRUE;
}
static HWND browser_window(BYTE* ctrl) {
  BYTE* owner = ctrl ? *(BYTE**)(ctrl + 4) : NULL;
  return owner ? *(HWND*)(owner + 4) : NULL;
}
static BOOL CALLBACK find_browser(HWND w, LPARAM arg) {
  WCHAR cls[48];
  if (!GetClassNameW(w, cls, 48) || wcscmp(cls, L"CFilePreviewerPalette")) {
    return TRUE;
  }
  BYTE* obj = (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA);
  if (obj && *(BYTE**)obj == image + 0x5d2ecc) {
    BYTE* ctrl = *(BYTE**)(obj + 0xdc);
    if (ctrl && *(BYTE**)ctrl == image + 0x5da25c) {
      *(BYTE**)arg = ctrl;
      return FALSE;
    }
  }
  return TRUE;
}
static BYTE* preview_control(void) {
  BYTE* ctrl = NULL;
  EnumThreadWindows(GetCurrentThreadId(), find_browser, (LPARAM)&ctrl);
  return ctrl;
}
typedef void(CELCALL* AppendName)(NativePath*, void*);
static BOOL browser_path(BYTE* group, BYTE* entry, WCHAR path[MAX_PATH]) {
  NativePath full;
  ((CelGetPath)(image + 0x8dfd0))(group, &full);
  (*(AppendName*)(image + 0x5cf74c))(&full, entry);
  BOOL ok = to_wide(&full, path);
  path_destroy(&full);
  return ok;
}
static BOOL browser_selection(BYTE* ctrl, Paths* result) {
  typedef int(CELCALL * Selected)(BYTE*, int);
  typedef BYTE*(CELCALL * Entry)(BYTE*, int);
  int groups = *(int*)(ctrl + 0x1b8);
  for (int g = 0; g < groups; ++g) {
    BYTE* group = *(BYTE**)((*(BYTE***)(ctrl + 0x1a0))[g] + 4);
    if (!group) {
      continue;
    }
    int index = -1;
    while ((index = ((Selected)(image + 0xc6bc0))(group, index)) >= 0) {
      BYTE* item = ((Entry)(image + 0x9c150))(group, index);
      WCHAR path[MAX_PATH];
      if (!item || !browser_path(group, item, path) || !canvas_file(path) ||
          !append_path(result, path)) {
        return FALSE;
      }
    }
  }
  return result->count > 0;
}
static BOOL panel_selection(Canvas* c, Paths* result) {
  for (CelRow* r = c->rows; r; r = r->next) {
    if (!r->removed && r->selected && !append_path(result, r->path)) {
      return FALSE;
    }
  }
  return result->count > 0;
}
static BOOL same_selection(const Paths* a, const Paths* b) {
  if (a->count != b->count) {
    return FALSE;
  }
  for (unsigned i = 0; i < a->count; ++i) {
    unsigned j = 0;
    while (j < b->count && _wcsicmp(a->path[i], b->path[j])) {
      ++j;
    }
    if (j == b->count) {
      return FALSE;
    }
  }
  return TRUE;
}
static void append_selection(Canvas* c, const Paths* paths) {
  if (!c) {
    return;
  }
  for (unsigned i = 0; i < paths->count; ++i) {
    add_row(c->info.id, paths->path[i], CelManual);
  }
}
static BOOL closing_row(CelRow* r, int mode) {
  if (r->removed) {
    return FALSE;
  }
  if (!mode) {
    return r->selected;
  }
  return !(r->source & CelLightTable) &&
         (mode == 1 ? r->selected : !r->selected);
}
static void close_rows(Canvas* c, int mode) {
  if (!c || c->switching || GetCapture()) {
    return;
  }
  CelRow* old = c->primary;
  if (old && closing_row(old, mode)) {
    CelRow* keep = NULL;
    BOOL passed = FALSE;
    for (CelRow* r = c->rows; r; r = r->next) {
      if (r == old) {
        passed = TRUE;
      }
      if (!r->removed && !closing_row(r, mode)) {
        keep = r;
        if (passed) {
          break;
        }
      }
    }
    if (!keep) {
      BYTE* doc = cel_doc(cel_window(c->info.window));
      void** methods = doc ? *(void***)doc : NULL;
      if (autosave && methods && ((int(CELCALL*)(void*))methods[14])(doc) &&
          !((int(CELCALL*)(void*, void*))methods[0x50 / 4])(doc, NULL)) {
        return;
      }
      SendMessageW(c->info.window, WM_CLOSE, 0, 0);
      return;
    }
    if (!select_row(c->info.id, keep->path)) {
      return;
    }
  }
  for (CelRow* r = c->rows; r; r = r->next) {
    if (r != c->primary && closing_row(r, mode)) {
      discard(c, r);
    }
  }
}
static void remove_selection(Canvas* c) {
  close_rows(c, 0);
}
enum { RemoveRows = 0x7801, FirstCanvas = 0x7802 };
typedef struct {
  HMENU menu, destinations;
  DWORD *ids, source;
  unsigned count;
} CanvasMenu;
static LRESULT CALLBACK enable_destinations(HWND w, UINT msg, WPARAM wp,
                                            LPARAM lp, UINT_PTR id,
                                            DWORD_PTR data) {
  LRESULT value = DefSubclassProc(w, msg, wp, lp);
  CanvasMenu* state = (CanvasMenu*)data;
  if (msg == WM_INITMENUPOPUP && (HMENU)wp == state->menu) {
    for (int i = 0; i < GetMenuItemCount(state->menu); ++i) {
      if (GetSubMenu(state->menu, i) == state->destinations) {
        EnableMenuItem(state->menu, i,
                       MF_BYPOSITION | (state->count ? MF_ENABLED : MF_GRAYED));
      }
    }
    if (state->source) {
      EnableMenuItem(state->menu, RemoveRows, MF_BYCOMMAND | MF_ENABLED);
    }
  }
  if (msg == WM_INITMENUPOPUP && (HMENU)wp == state->destinations) {
    for (unsigned i = 0; i < state->count; ++i) {
      BOOL available =
          state->ids[i] != state->source && find_canvas(state->ids[i]);
      EnableMenuItem(state->destinations, i,
                     MF_BYPOSITION | (available ? MF_ENABLED : MF_GRAYED));
    }
  }
  return value;
}
static void extended_popup(HMENU menu, HWND owner, POINT pt, Canvas* source,
                           const Paths* items, BOOL native) {
  unsigned n = 0;
  for (Canvas* c = canvases; c; c = c->next) {
    ++n;
  }
  DWORD* ids = calloc(n ? n : 1, sizeof(*ids));
  HMENU dest = CreatePopupMenu();
  if (!ids || !dest) {
    free(ids);
    if (dest) {
      DestroyMenu(dest);
    }
    return;
  }
  unsigned i = 0;
  for (Canvas* c = canvases; c && i < 0x800; c = c->next, ++i) {
    WCHAR label[2 * MAX_PATH];
    const WCHAR* leaf = wcsrchr(c->info.active, L'\\');
    swprintf(label, ARRAYSIZE(label), L"%lu · %ls", c->info.id,
             leaf ? leaf + 1 : c->info.active);
    ids[i] = c->info.id;
    AppendMenuW(dest, MF_STRING | (c == source ? MF_GRAYED : 0),
                FirstCanvas + i, label);
  }
  int original = GetMenuItemCount(menu);
  UINT* states = NULL;
  if (!native && original > 0) {
    states = calloc(original, sizeof(*states));
    if (!states) {
      free(ids);
      DestroyMenu(dest);
      return;
    }
    for (int k = 0; k < original; ++k) {
      states[k] = EnableMenuItem(menu, k, MF_BYPOSITION | MF_GRAYED);
    }
  }
  if (original) {
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
  }
  AppendMenuW(menu, MF_POPUP | (i ? 0 : MF_GRAYED), (UINT_PTR)dest,
              L"添加到指定画布");
  if (source) {
    AppendMenuW(menu, MF_STRING, RemoveRows, L"从此画布移除选中胶片");
  }
  DWORD source_id = source ? source->info.id : 0;
  CanvasMenu state = {menu, dest, ids, source_id, i};
  SetWindowSubclass(owner, enable_destinations, (UINT_PTR)&state,
                    (DWORD_PTR)&state);
  UINT chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x,
                               pt.y, 0, owner, NULL);
  RemoveWindowSubclass(owner, enable_destinations, (UINT_PTR)&state);
  while (GetMenuItemCount(menu) > original) {
    RemoveMenu(menu, original, MF_BYPOSITION);
  }
  DestroyMenu(dest);
  if (states) {
    for (int k = 0; k < original; ++k) {
      EnableMenuItem(menu, k,
                     MF_BYPOSITION | (states[k] & (MF_DISABLED | MF_GRAYED)));
    }
    free(states);
  }
  if (chosen >= FirstCanvas && chosen - FirstCanvas < i) {
    Canvas* target = find_canvas(ids[chosen - FirstCanvas]);
    if (target && target->info.id != source_id) {
      append_selection(target, items);
    }
  } else if (chosen == RemoveRows && source_id) {
    remove_selection(find_canvas(source_id));
  } else if (chosen && native) {
    BYTE* ctrl = preview_control();
    Paths current = {0};
    if (ctrl && browser_selection(ctrl, &current) &&
        same_selection(items, &current)) {
      SendMessageW(owner, WM_COMMAND, chosen, 0);
    }
    free(current.path);
  }
  free(ids);
}
typedef int(CELCALL* TrackRCMenu)(void*, POINT, HWND, int, int, int);
static TrackRCMenu original_track;
static DWORD menu_source;
static BOOL film_menu_open;
static void popup_film_commands(HMENU menu, POINT pt, HWND owner);
static int CELCALL track_menu(void* menu, POINT pt, HWND owner, int align,
                              int result, int reserved) {
  if (film_menu_open &&
      __builtin_return_address(0) == (void*)(image + 0xd70ed)) {
    popup_film_commands(*(HMENU*)((BYTE*)menu + 4), pt, owner);
    return TRUE;
  }
  if (__builtin_return_address(0) != (void*)(image + 0x8e0d8)) {
    return original_track(menu, pt, owner, align, result, reserved);
  }
  Paths items = {0};
  BYTE* ctrl = preview_control();
  Canvas* source = find_canvas(menu_source);
  BOOL valid = ctrl && (source ? panel_selection(source, &items)
                               : browser_selection(ctrl, &items));
  if (valid) {
    extended_popup(*(HMENU*)((BYTE*)menu + 4), owner, pt, source, &items, TRUE);
  }
  free(items.path);
  return valid ? TRUE
               : original_track(menu, pt, owner, align, result, reserved);
}
static BOOL choose_browser_rows(BYTE* ctrl, const Paths* items) {
  if (!ctrl || !items->count) {
    return FALSE;
  }
  BYTE* cut = *(BYTE**)(ctrl + 0xc8);
  if (!cut) {
    return FALSE;
  }
  int tabs = *(WORD*)(cut + 8) == 1 ? 4 : 1;
  for (int tab = 0; tab < tabs; ++tab) {
    BYTE* vector = ctrl + (tabs == 1 ? 0x24c : 0x1bc + tab * 0x24);
    int count = *(int*)(vector + 0x20), matches = 0, focus = -1;
    for (int pass = 0; pass < 2; ++pass) {
      for (int g = 0; g < count; ++g) {
        BYTE* group = *(BYTE**)((*(BYTE***)(vector + 8))[g] + 4);
        if (!group) {
          continue;
        }
        if (pass) {
          ((void(CELCALL*)(BYTE*, int))(image + 0xc6d20))(group, 0);
        }
        int n = *(int*)(group + 0x48);
        BYTE** rows = *(BYTE***)(group + 0x30);
        for (int j = 0; j < n; ++j) {
          WCHAR path[MAX_PATH];
          if (!browser_path(group, rows[j], path)) {
            continue;
          }
          for (unsigned k = 0; k < items->count; ++k) {
            if (!_wcsicmp(items->path[k], path)) {
              if (!pass) {
                ++matches;
                if (k == 0) {
                  focus = g;
                }
              } else {
                ((void(CELCALL*)(BYTE*, int, int))(image + 0xc6c40))(
                    group, *(int*)(rows[j] + 0x18), 1);
              }
              break;
            }
          }
        }
      }
      if (!pass && (matches != (int)items->count || focus < 0)) {
        break;
      }
      if (!pass) {
        if (tabs > 1 && *(int*)(ctrl + 0x88) != tab) {
          *(int*)(ctrl + 0x88) = tab;
          ((void(CELCALL*)(BYTE*))(image + 0x95ae0))(ctrl);
        }
        // Use the active tab's projected order for the native focused group.
        BYTE* focused = (*(BYTE***)(vector + 8))[focus];
        int groups = *(int*)(ctrl + 0x1b8);
        int index = 0;
        while (index < groups && (*(BYTE***)(ctrl + 0x1a0))[index] != focused) {
          ++index;
        }
        if (index == groups) {
          return FALSE;
        }
        *(int*)(ctrl + 0xac) = index;
      } else {
        ((void(CELCALL*)(BYTE*))(*(void***)ctrl)[0x4c / 4])(ctrl);
        Paths actual = {0};
        BOOL ok =
            browser_selection(ctrl, &actual) && same_selection(&actual, items);
        free(actual.path);
        return ok;
      }
    }
  }
  return FALSE;
}
static BOOL bind_cut_index(BYTE* ctrl, const WCHAR* filename) {
  NativePath index, folder;
  if (!make_path(filename, &index)) {
    return FALSE;
  }
  path_init(&folder);
  (*(CelGetPath*)(image + 0x5cf698))(&index, &folder);
  BYTE item[0x480] __attribute__((aligned(8)));
  ((void(CELCALL*)(void*, NativePath*))(image + 0xa8db0))(item, &folder);
  BYTE* lease = ((BYTE * (CELCALL*)(void*))(image + 0xa7490))(item);
  ((void(CELCALL*)(void*))(image + 0xa95a0))(item);
  path_destroy(&folder);
  path_destroy(&index);
  if (!lease) {
    return FALSE;
  }
  BYTE* palette = *(BYTE**)(ctrl + 4);
  ((int(CELCALL*)(BYTE*, void*, int))(image + 0x97aa0))(
      ctrl, *(void**)(lease + 4), 0);
  BYTE* previous = *(BYTE**)(palette + 0xe0);
  *(BYTE**)(palette + 0xe0) = lease;
  if (previous) {
    ((void(CELCALL*)(void*))(image + 0xc96d0))(previous);
    ((void(__cdecl*)(void*))(image + 0x35ac76))(previous);
  }
  ((void(CELCALL*)(BYTE*))(image + 0xd35c0))(palette);
  ((void(CELCALL*)(BYTE*))(image + 0xd36e0))(palette);
  ((void(CELCALL*)(BYTE*, int, int))(*(void***)palette)[0x1c / 4])(palette, 0,
                                                                   0);
  return TRUE;
}
static BOOL bind_browser_cut(BYTE* ctrl, const WCHAR* file) {
  // Use the native index belonging to the selected drawing.
  WCHAR dir[MAX_PATH];
  wcscpy(dir, file);
  WCHAR* slash;
  while ((slash = wcsrchr(dir, L'\\')) != NULL) {
    *slash = 0;
    if (!dir[0] || wcslen(dir) + 8 >= MAX_PATH) {
      break;
    }
    WCHAR pattern[MAX_PATH];
    swprintf(pattern, MAX_PATH, L"%ls\\*.mn6", dir);
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) {
      continue;
    }
    WIN32_FIND_DATAW extra;
    BOOL unique = !FindNextFileW(search, &extra);
    FindClose(search);
    if (!unique || (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        wcslen(dir) + wcslen(found.cFileName) + 2 > MAX_PATH) {
      return FALSE;
    }
    swprintf(pattern, MAX_PATH, L"%ls\\%ls", dir, found.cFileName);
    return bind_cut_index(ctrl, pattern);
  }
  return FALSE;
}
static void panel_menu(Canvas* c, POINT pt) {
  Paths selected = {0}, current = {0};
  BYTE* ctrl = preview_control();
  if (panel_selection(c, &selected)) {
    BOOL matched = ctrl && browser_selection(ctrl, &current) &&
                   same_selection(&current, &selected);
    if (!matched && ctrl) {
      matched = choose_browser_rows(ctrl, &selected);
      if (!matched && bind_browser_cut(ctrl, selected.path[0])) {
        matched = choose_browser_rows(ctrl, &selected);
      }
    }
    if (matched) {
      POINT local = pt;
      ScreenToClient(browser_window(ctrl), &local);
      menu_source = c->info.id;
      ((int(CELCALL*)(BYTE*, int, int))(image + 0x8e040))(ctrl, local.x,
                                                          local.y);
      menu_source = 0;
    } else {
      HMENU stock = LoadMenuW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(120));
      HMENU menu = stock ? GetSubMenu(stock, 0) : CreatePopupMenu();
      if (menu) {
        extended_popup(menu, panel, pt, c, &selected, FALSE);
      }
      if (stock) {
        DestroyMenu(stock);
      } else if (menu) {
        DestroyMenu(menu);
      }
    }
  }
  free(current.path);
  free(selected.path);
}
