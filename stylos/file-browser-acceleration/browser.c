#define COBJMACROS
#include <shlobj.h>
#include <commctrl.h>
#include <stdlib.h>
#include "../multi-cel/native.h"

#include "../../retas-devkit/plugin.h"
#include "../multi-cel/host_calls.h"

typedef int(__cdecl* Compare)(const void*, const void*);
typedef void(__cdecl* Sort)(void*, size_t, size_t, Compare);
typedef struct {
  BYTE shell_item[0x480];
  void* track;
} TrackItem;

static int __cdecl compare_tracks(const void* a, const void* b) {
  TrackItem* left = *(TrackItem* const*)a;
  TrackItem* right = *(TrackItem* const*)b;
  return ((int(CELCALL*)(void*, void*))(image + 0xa6750))(left->shell_item,
                                                          right->shell_item);
}

// The native comparator resolves both filesystem paths to shell items on
// every comparison. Keep those items only for this sort, preserving Stylos's
// ordering of track names and the host CRT's handling of equivalent entries.
static void __cdecl sort_tracks(void* array, size_t count, size_t size,
                                Compare original) {
  Sort sort = (Sort)(image + 0x35c9e0);
  if (count < 2)
    return;
  TrackItem* items = NULL;
  TrackItem** order = NULL;
  if (size == sizeof(void*) && original == (Compare)(image + 0xc4820) &&
      count <= SIZE_MAX / sizeof(*items)) {
    items = calloc(count, sizeof(*items));
    order = calloc(count, sizeof(*order));
  }
  if (!items || !order) {
    free(items);
    free(order);
    sort(array, count, size, original);
    return;
  }
  void** tracks = array;
  for (size_t i = 0; i < count; ++i) {
    NativePath path;
    ((CelGetPath)(image + 0x8dfd0))(tracks[i], &path);
    items[i].track = tracks[i];
    order[i] = items + i;
    ((void(CELCALL*)(void*))(image + 0xa8cc0))(items[i].shell_item);
    ((int(CELCALL*)(void*, NativePath*))(image + 0xa4fa0))(items[i].shell_item,
                                                           &path);
    path_destroy(&path);
  }
  sort(order, count, sizeof(*order), compare_tracks);
  for (size_t i = 0; i < count; ++i) {
    tracks[i] = order[i]->track;
    ((void(CELCALL*)(void*))(image + 0xa95a0))(items[i].shell_item);
  }
  free(order);
  free(items);
}
typedef void*(__thiscall* First)(BYTE*, int*);
typedef void*(__thiscall* Next)(BYTE*);

// Only the folder tree's First call is redirected. The file grid uses the
// same native enumerator with both SHCONTF_FOLDERS and SHCONTF_NONFOLDERS.
static void* __thiscall first_folder(BYTE* node, int* failed) {
  IShellFolder* parent = *(IShellFolder**)(node + 0x468);
  IShellFolder** folder = (IShellFolder**)(node + 0x46c);
  PCUIDLIST_RELATIVE child = *(PCUIDLIST_RELATIVE*)(node + 0x474);
  IEnumIDList** cursor = (IEnumIDList**)(node + 0x478);
  if (parent && *(void**)(node + 0x470) && child && !*cursor) {
    if (!*folder)
      IShellFolder_BindToObject(parent, child, NULL, &IID_IShellFolder,
                                (void**)folder);
    if (*folder) {
      HWND owner = (*(HWND(__cdecl**)(void))(image + 0x5d00f4))();
      HRESULT hr =
          IShellFolder_EnumObjects(*folder, owner, SHCONTF_FOLDERS, cursor);
      if (SUCCEEDED(hr)) {
        if (failed)
          *failed = 0;
        return *cursor ? ((Next)(image + 0xa8f30))(node) : NULL;
      }
    }
  }
  return ((First)(image + 0xa9650))(node, failed);
}

// Drawing-track folders usually contain only artwork. Asking shell handlers
// for SFGAO_HASSUBFOLDER for every one can dominate the first expansion.
static int CELCALL has_children(BYTE* node) {
  typedef int(CELCALL * Probe)(BYTE*);
  Probe original = (Probe)(image + 0xa4b50);
  NativePath path;
  WCHAR name[MAX_PATH];
  path_init(&path);
  BOOL valid =
      ((int(CELCALL*)(BYTE*, NativePath*))(image + 0xa4ce0))(node, &path) &&
      to_wide(&path, name);
  path_destroy(&path);
  if (!valid || name[1] != L':' || wcslen(name) + 3 >= MAX_PATH)
    return original(node);
  WCHAR drive[] = {name[0], L':', L'\\', 0};
  if (GetDriveTypeW(drive) != DRIVE_FIXED)
    return original(node);
  DWORD attrs = GetFileAttributesW(name);
  if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
      (attrs & (FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_REPARSE_POINT |
                FILE_ATTRIBUTE_READONLY)))
    return original(node);
  wcscat(name, L"\\*");
  WIN32_FIND_DATAW item;
  HANDLE search = FindFirstFileExW(name, FindExInfoBasic, &item,
                                   FindExSearchNameMatch, NULL, 0);
  if (search == INVALID_HANDLE_VALUE)
    return original(node);
  int answer = 0;
  do {
    if (!wcscmp(item.cFileName, L".") || !wcscmp(item.cFileName, L"..") ||
        (item.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
      continue;
    if (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      answer = 1;
      break;
    }
    // Shortcuts and shell extensions can expose a virtual directory.
    if (!canvas_file(item.cFileName)) {
      answer = -1;
      break;
    }
  } while (FindNextFileW(search, &item));
  if (!answer && GetLastError() != ERROR_NO_MORE_FILES)
    answer = -1;
  FindClose(search);
  return answer < 0 ? original(node) : answer;
}
typedef int(CELCALL* SelectPath)(BYTE*, NativePath*, HTREEITEM);
static BOOL select_loaded(HWND tree, HTREEITEM item, const WCHAR* target) {
  for (; item; item = TreeView_GetNextSibling(tree, item)) {
    TVITEMA entry = {.mask = TVIF_PARAM, .hItem = item};
    if (!SendMessageA(tree, TVM_GETITEMA, 0, (LPARAM)&entry) || !entry.lParam)
      continue;
    NativePath path;
    WCHAR name[MAX_PATH];
    path_init(&path);
    BOOL valid = ((int(CELCALL*)(void*, NativePath*))(image + 0xa4ce0))(
                     (void*)entry.lParam, &path) &&
                 to_wide(&path, name);
    path_destroy(&path);
    if (!valid)
      continue;
    size_t n = wcslen(name);
    while (n && (name[n - 1] == L'\\' || name[n - 1] == L'/'))
      --n;
    if (!n || _wcsnicmp(name, target, n))
      continue;
    if (!target[n] || (target[n] == L'\\' && !target[n + 1]))
      return TreeView_SelectItem(tree, item);
    if (target[n] != L'\\')
      continue;
    if (!(TreeView_GetItemState(tree, item, TVIS_EXPANDED) & TVIS_EXPANDED))
      TreeView_Expand(tree, item, TVE_EXPAND);
    if (select_loaded(tree, TreeView_GetChild(tree, item), target))
      return TRUE;
  }
  return FALSE;
}
static int CELCALL select_path(BYTE* model, NativePath* path, HTREEITEM start) {
  HWND tree = *(HWND*)(model + 4);
  WCHAR target[MAX_PATH];
  // Selecting an existing path used to rebuild every ancestor, even when
  // its children had just been inserted by TVN_ITEMEXPANDING.
  if (start == TVI_ROOT && tree && to_wide(path, target) && target[0] &&
      target[1] == L':' &&
      GetFileAttributesW(target) != INVALID_FILE_ATTRIBUTES &&
      select_loaded(tree, TreeView_GetRoot(tree), target))
    return TRUE;
  return ((SelectPath)(image + 0xcf180))(model, path, start);
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || host->abi != RETAS_PLUGIN_ABI || !plugin ||
      plugin->size < sizeof(*plugin))
    return FALSE;
  if (!native_init())
    return FALSE;
  const CelCall calls[] = {
      {0xceb5c, 0xa4b50, has_children}, {0xcec23, 0xa9650, first_folder},
      {0xc718b, 0x35c9e0, sort_tracks}, {0xbf786, 0xcf180, select_path},
      {0xc037c, 0xcf180, select_path},  {0xc0a02, 0xcf180, select_path},
      {0xc1bc0, 0xcf180, select_path},  {0xc29f1, 0xcf180, select_path}};
  return register_calls(image, calls, ARRAYSIZE(calls));
}
