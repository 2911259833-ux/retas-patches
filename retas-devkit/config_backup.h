#pragma once
#include <windows.h>

/* Declare backupTitle in the enabled plugin's manifest and export this entry
   from its x86 module. The manager loads the module in its own process without
   calling RetasPluginInit. Files passed in are provider payloads. Inspect
   receives NULL for current settings. Trackers are newline-separated
   name=value pairs. A draft path is only supplied by the modifier editor. */
enum { BackupCapture = 1, BackupRestore, BackupInspect };
#define RETAS_CONFIG_BACKUP_ENTRY                                              \
  __declspec(dllexport) BOOL __cdecl RetasConfigBackup(                        \
      UINT action, const WCHAR* file, const WCHAR* draftFile, WCHAR* trackers, \
      DWORD capacity)
