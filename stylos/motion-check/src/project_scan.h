#pragma once
/* Some Wine volumes accept ReadDirectoryChangesW without delivering events.
   Walk metadata incrementally so the monitor can still service cancellation. */
typedef struct ScanDir {
  struct ScanDir* parent;
  HANDLE search;
  WCHAR path[MAX_PATH];
} ScanDir;
typedef struct {
  ScanDir* top;
  ULONGLONG partial, previous, next;
  BOOL initialized;
} ProjectScan;

static void pop_scan(ProjectScan* scan) {
  ScanDir* dir = scan->top;
  scan->top = dir->parent;
  if (dir->search != INVALID_HANDLE_VALUE)
    FindClose(dir->search);
  free(dir);
}
static void reset_scan(ProjectScan* scan) {
  while (scan->top)
    pop_scan(scan);
  memset(scan, 0, sizeof(*scan));
}
static BOOL push_scan(ProjectScan* scan, const WCHAR* path) {
  ScanDir* dir = malloc(sizeof(*dir));
  if (!dir)
    return FALSE;
  wcscpy(dir->path, path);
  dir->parent = scan->top;
  dir->search = INVALID_HANDLE_VALUE;
  scan->top = dir;
  return TRUE;
}
static BOOL scan_changed(ProjectScan* scan, const WCHAR* root, ULONGLONG now) {
  if (!scan->top) {
    if (!*root || now < scan->next || !push_scan(scan, root))
      return FALSE;
    scan->partial = 0;
  }
  for (unsigned entries = 0;
       scan->top && entries < 256 && GetTickCount64() - now < 25; ++entries) {
    ScanDir* dir = scan->top;
    WCHAR path[MAX_PATH];
    WIN32_FIND_DATAW data;
    if (dir->search == INVALID_HANDLE_VALUE) {
      if (swprintf(path, MAX_PATH, L"%ls\\*", dir->path) < 0) {
        pop_scan(scan);
        continue;
      }
      dir->search = FindFirstFileW(path, &data);
      if (dir->search == INVALID_HANDLE_VALUE) {
        pop_scan(scan);
        continue;
      }
    } else if (!FindNextFileW(dir->search, &data)) {
      pop_scan(scan);
      continue;
    }
    if (!wcscmp(data.cFileName, L".") || !wcscmp(data.cFileName, L"..") ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        swprintf(path, MAX_PATH, L"%ls\\%ls", dir->path, data.cFileName) < 0)
      continue;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      if (_wcsicmp(data.cFileName, L"StylosMotionRender") &&
          !push_scan(scan, path)) {
        reset_scan(scan);
        return FALSE;
      }
    } else {
      ULONGLONG value = 14695981039346656037ULL;
      for (const WCHAR* s = path; *s; ++s)
        value = (value ^ *s) * 1099511628211ULL;
      ULARGE_INTEGER stamp, size;
      stamp.LowPart = data.ftLastWriteTime.dwLowDateTime;
      stamp.HighPart = data.ftLastWriteTime.dwHighDateTime;
      size.LowPart = data.nFileSizeLow;
      size.HighPart = data.nFileSizeHigh;
      scan->partial +=
          (value ^ stamp.QuadPart) * 1099511628211ULL + size.QuadPart;
    }
  }
  if (scan->top)
    return FALSE;
  BOOL changed = scan->initialized && scan->previous != scan->partial;
  scan->initialized = TRUE;
  scan->previous = scan->partial;
  scan->next = now + 1000;
  return changed;
}
