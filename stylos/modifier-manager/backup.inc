/* Backups contain one validated profile and its CRC32. Import/export never
   interpret member names or paths from the archive. */
#include "../../retas-devkit/config_backup.h"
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
static BOOL current_backup_profile(const WCHAR *draftFile,Profile *p) {
  if (draftFile) return archive_read(draftFile,p,NULL);
  DWORD bytes=sizeof(*p);
  LONG status=RegGetValueW(HKEY_CURRENT_USER,regpath,L"Profile",RRF_RT_REG_BINARY,NULL,p,&bytes);
  if (status==ERROR_SUCCESS && valid_profile(p,bytes))return TRUE;
  if (status!=ERROR_SUCCESS && status!=ERROR_FILE_NOT_FOUND && status!=ERROR_MORE_DATA && status!=ERROR_UNSUPPORTED_TYPE)return FALSE;
  reset(p);p->flags &= BrushFlagMask;p->version=1;return TRUE;
}
RETAS_CONFIG_BACKUP_ENTRY {
  Profile current, saved;
  if (!(action==BackupInspect && file) && !current_backup_profile(draftFile,&current)) return FALSE;
  if (action==BackupCapture) return archive_write(file,&current,FALSE,NULL);
  if (file && !archive_read(file,&saved,NULL)) return FALSE;
  if (action==BackupInspect)
    return trackers && swprintf(trackers,capacity,L"空格键作为修饰键=%ls",
             uses_space(file?&saved:&current)?L"开启":L"关闭")>0;
  if (action!=BackupRestore || !file) return FALSE;
  if(current.version==1 && saved.version==1){
    /* Let Stylos import the native hand preference on next startup. */
  }else restore_mode(&saved,&current);
  return draftFile?archive_write(draftFile,&saved,TRUE,NULL):save_profile(&saved);
}
static INT_PTR CALLBACK wait_manager(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
  if(msg==WM_INITDIALOG){
    SetWindowLongPtrW(w,DWLP_USER,lp);SetTimer(w,1,200,NULL);return TRUE;
  }
  if(msg==WM_TIMER && WaitForSingleObject((HANDLE)GetWindowLongPtrW(w,DWLP_USER),0)==WAIT_OBJECT_0)
    EndDialog(w,1);
  if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL))return TRUE;
  return FALSE;
}
static BOOL open_config_backups(HWND owner) {
  WCHAR dir[MAX_PATH],file[MAX_PATH],exe[MAX_PATH],cmd[3*MAX_PATH];
  DWORD n=GetModuleFileNameW(NULL,exe,MAX_PATH);
  WCHAR *leaf=n && n<MAX_PATH?wcsrchr(exe,L'\\'):NULL;
  DWORD temp=GetTempPathW(MAX_PATH,dir);
  if(!leaf || leaf-exe+26>=MAX_PATH || !temp || temp>=MAX_PATH || !GetTempFileNameW(dir,L"mod",0,file))return FALSE;
  wcscpy(leaf+1,L"StylosPluginManager.exe");
  swprintf(cmd,ARRAYSIZE(cmd),L"\"%ls\" --modifier-draft \"%ls\"",exe,file);
  STARTUPINFOW si={sizeof si};PROCESS_INFORMATION pi={0};
  BOOL ok=archive_write(file,&draft,TRUE,NULL) &&
          CreateProcessW(exe,cmd,NULL,NULL,FALSE,0,NULL,NULL,&si,&pi);
  if(ok){
    CloseHandle(pi.hThread);
    ok=DialogBoxParamW(module,MAKEINTRESOURCEW(102),owner,wait_manager,(LPARAM)pi.hProcess)==1;
    CloseHandle(pi.hProcess);
    Profile restored;
    if(ok && archive_read(file,&restored,NULL))draft=restored;else ok=FALSE;
  }
  DeleteFileW(file);
  if(!ok)MessageBoxW(owner,L"无法打开配置备份管理器或读取修饰键草稿。",L"修饰键配置",MB_ICONWARNING);
  return ok;
}
