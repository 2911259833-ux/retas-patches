/* Backups contain one validated profile and its CRC32. Import/export never
   interpret member names or paths from the archive. */
static WCHAR folder[MAX_PATH];
static DWORD crc32(const BYTE* p, DWORD n) {
  DWORD c = ~0u;
  while (n--) {
    c ^= *p++;
    for (int b = 0; b < 8; b++)
      c = (c >> 1) ^ ((0u - (c & 1)) & 0xedb88320u);
  }
  return ~c;
}
typedef struct {
  DWORD magic, size, crc;
  FILETIME created;
} ArchiveHeader;
static BOOL archive_read(const WCHAR* path, Profile* p, FILETIME* created) {
  HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                         OPEN_EXISTING, 0, NULL);
  if (f == INVALID_HANDLE_VALUE)
    return FALSE;
  ArchiveHeader h;
  DWORD got, n = GetFileSize(f, NULL);
  SYSTEMTIME stamp;
  BOOL ok = n >= sizeof h && n <= sizeof h + sizeof(*p) &&
            ReadFile(f, &h, sizeof h, &got, NULL) && got == sizeof h &&
            h.magic == 0x31444f4d && FileTimeToSystemTime(&h.created, &stamp) &&
            h.size == n - sizeof h && ReadFile(f, p, h.size, &got, NULL) &&
            got == h.size && crc32((BYTE*)p, got) == h.crc &&
            valid_profile(p, got);
  if (ok && created)
    *created = h.created;
  CloseHandle(f);
  return ok;
}
static BOOL archive_write(const WCHAR* path, const Profile* p, BOOL replace,
                          const FILETIME* created) {
  WCHAR temp[MAX_PATH], dir[MAX_PATH];
  lstrcpynW(dir, path, MAX_PATH);
  WCHAR* last = wcsrchr(dir, L'\\');
  if (!last)
    return FALSE;
  last[1] = 0;
  if (!GetTempFileNameW(dir, L"mod", 0, temp))
    return FALSE;
  HANDLE f =
      CreateFileW(temp, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, 0, NULL);
  DWORD n = (DWORD)PROFILE_SIZE(p), w;
  ArchiveHeader h = {0x31444f4d, n, crc32((const BYTE*)p, n)};
  if (created)
    h.created = *created;
  else
    GetSystemTimeAsFileTime(&h.created);
  BOOL ok = f != INVALID_HANDLE_VALUE && WriteFile(f, &h, sizeof h, &w, NULL) &&
            w == sizeof h && WriteFile(f, p, n, &w, NULL) && w == n &&
            FlushFileBuffers(f);
  if (f != INVALID_HANDLE_VALUE)
    CloseHandle(f);
  ok = ok && MoveFileExW(temp, path,
                         (replace ? MOVEFILE_REPLACE_EXISTING : 0) |
                             MOVEFILE_WRITE_THROUGH);
  if (!ok)
    DeleteFileW(temp);
  return ok;
}
static void backup_list(HWND d) {
  HWND list = GetDlgItem(d, 206);
  ListView_DeleteAllItems(list);
  SetDlgItemTextW(d, 202, folder);
  WCHAR pattern[MAX_PATH];
  if (swprintf(pattern, MAX_PATH, L"%ls\\*.smods", folder) < 0)
    return;
  WIN32_FIND_DATAW fd;
  HANDLE search = FindFirstFileW(pattern, &fd);
  if (search == INVALID_HANDLE_VALUE)
    return;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
      WCHAR path[MAX_PATH], date[48] = L"无法读取此备份";
      FILETIME utc, local;
      SYSTEMTIME t;
      static Profile inspected;
      BOOL valid =
          swprintf(path, MAX_PATH, L"%ls\\%ls", folder, fd.cFileName) > 0 &&
          archive_read(path, &inspected, &utc);
      if (valid && FileTimeToLocalFileTime(&utc, &local) &&
          FileTimeToSystemTime(&local, &t))
        swprintf(date, 48, L"%04u-%02u-%02u %02u:%02u:%02u", t.wYear, t.wMonth,
                 t.wDay, t.wHour, t.wMinute, t.wSecond);
      LVITEMW row = {.mask = LVIF_TEXT,
                     .iItem = ListView_GetItemCount(list),
                     .pszText = fd.cFileName};
      int i = ListView_InsertItem(list, &row);
      ListView_SetItemText(list, i, 1, date);
      ListView_SetItemText(
          list, i, 2,
          valid ? (uses_space(&inspected) ? L"开启" : L"关闭") : L"—");
    }
  } while (FindNextFileW(search, &fd));
  FindClose(search);
}
static BOOL version_path(HWND d, WCHAR* path) {
  WCHAR name[128];
  GetDlgItemTextW(d, 203, name, 128);
  if (!*name) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    swprintf(name, 128, L"%04u-%02u-%02u %02u-%02u-%02u", t.wYear, t.wMonth,
             t.wDay, t.wHour, t.wMinute, t.wSecond);
  }
  if (wcspbrk(name, L"<>:\"/\\|?*") || name[0] == L'.' ||
      name[wcslen(name) - 1] == L' ')
    return FALSE;
  return swprintf(path, MAX_PATH, L"%ls\\%ls.smods", folder, name) > 0;
}
static INT_PTR CALLBACK backup_proc(HWND d, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_INITDIALOG) {
    DWORD n = sizeof folder;
    if (RegGetValueW(HKEY_CURRENT_USER, regpath, L"BackupFolder", RRF_RT_REG_SZ,
                     NULL, folder, &n) != ERROR_SUCCESS) {
      if (SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, 0, folder) != S_OK ||
          wcslen(folder) + 18 >= MAX_PATH)
        return EndDialog(d, 0);
      wcscat(folder, L"\\Stylos 修饰键备份");
    }
    HWND list = GetDlgItem(d, 206);
    RECT rect;
    GetClientRect(list, &rect);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT);
    LVCOLUMNW col = {.mask = LVCF_WIDTH | LVCF_TEXT,
                     .cx = rect.right * 42 / 100,
                     .pszText = L"标题／版本"};
    ListView_InsertColumn(list, 0, &col);
    col.pszText = L"创建日期";
    col.cx = rect.right * 37 / 100;
    ListView_InsertColumn(list, 1, &col);
    col.pszText = L"空格修饰键";
    col.cx = rect.right * 21 / 100 - GetSystemMetrics(SM_CXVSCROLL) - 3;
    ListView_InsertColumn(list, 2, &col);
    backup_list(d);
    return TRUE;
  }
  if (msg != WM_COMMAND)
    return FALSE;
  int id = LOWORD(wp);
  if (id == IDOK || id == IDCANCEL) {
    EndDialog(d, 0);
    return TRUE;
  }
  if (id == 201) {
    BROWSEINFOW bi = {.hwndOwner = d,
                      .lpszTitle = L"选择修饰键备份位置",
                      .ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE};
    PIDLIST_ABSOLUTE pid = SHBrowseForFolderW(&bi);
    if (pid) {
      if (SHGetPathFromIDListW(pid, folder)) {
        RegSetKeyValueW(HKEY_CURRENT_USER, regpath, L"BackupFolder", REG_SZ,
                        folder, (wcslen(folder) + 1) * sizeof(WCHAR));
        backup_list(d);
      }
      CoTaskMemFree(pid);
    }
    return TRUE;
  }
  if (id < 204 || id > 210 || id == 206)
    return FALSE;
  WCHAR path[MAX_PATH] = {0}, dest[MAX_PATH] = {0}, name[MAX_PATH];
  BOOL ok = FALSE;
  if (id >= 207) {
    HWND list = GetDlgItem(d, 206);
    int sel = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (sel < 0) {
      MessageBoxW(d, L"请先选择一个备份版本。", L"修饰键备份", MB_OK);
      return TRUE;
    }
    ListView_GetItemText(list, sel, 0, name, MAX_PATH);
    if (swprintf(path, MAX_PATH, L"%ls\\%ls", folder, name) < 0)
      return TRUE;
  }
  static Profile imported;
  OPENFILENAMEW file = {.lStructSize = sizeof file,
                        .hwndOwner = d,
                        .lpstrFilter = L"修饰键备份 (*.smods)\0*.smods\0",
                        .lpstrFile = dest,
                        .nMaxFile = MAX_PATH,
                        .lpstrDefExt = L"smods",
                        .Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST};
  FILETIME stamp;
  if (id == 204 || id == 205)
    CreateDirectoryW(folder, NULL);
  if (id == 204)
    ok = version_path(d, path) && archive_write(path, &draft, FALSE, NULL);
  if (id == 205) {
    file.Flags |= OFN_FILEMUSTEXIST;
    if (!GetOpenFileNameW(&file))
      return TRUE;
    ok = archive_read(dest, &imported, &stamp) && version_path(d, path) &&
         archive_write(path, &imported, FALSE, &stamp);
    if (ok && !uses_space(&draft) && uses_space(&imported))
      MessageBoxW(d, L"备份已导入。此备份启用了空格修饰键，恢复时与当前快捷键可能会有冲突。",
                  L"可能会有冲突", MB_OK | MB_ICONINFORMATION);
  }
  if (id == 207) {
    ok = archive_read(path, &imported, NULL);
    if (ok) {
      if (restore_mode(&imported, &draft))
        MessageBoxW(d,
                    L"此备份启用了空格修饰键，与当前快捷键可能会有冲突。配置将"
                    L"载入；空格组合在重新开启后生效。",
                    L"可能会有冲突", MB_OK | MB_ICONINFORMATION);
      draft = imported;
      EndDialog(d, 1);
      return TRUE;
    }
  }
  if (id == 208) {
    file.Flags |= OFN_OVERWRITEPROMPT;
    if (!GetSaveFileNameW(&file))
      return TRUE;
    ok = archive_read(path, &imported, &stamp) &&
         archive_write(dest, &imported, TRUE, &stamp);
  }
  if (id == 209)
    ok = version_path(d, dest) && MoveFileW(path, dest);
  if (id == 210) {
    if (MessageBoxW(d, L"删除所选备份？", L"修饰键备份",
                    MB_YESNO | MB_DEFBUTTON2) != IDYES)
      return TRUE;
    ok = DeleteFileW(path);
  }
  if (!ok)
    MessageBoxW(d,
                L"操作失败。请检查版本标题、文件是否已存在，以及备份是否完整。",
                L"修饰键备份", MB_ICONWARNING);
  backup_list(d);
  return TRUE;
}
