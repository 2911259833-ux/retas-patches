#pragma once
#include <windows.h>

// Common controls use the base Win32 types.
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../retas-devkit/exposure_sheet.h"
#include "../../retas-devkit/plugin.h"
#include "../exposure-cache/preview_ipc.h"

typedef struct {
  HANDLE control, go, process;
  PreviewControl* data;
  DWORD serial;
} PreviewClient;
static HMODULE module;
static HWND main_frame;
static RetasExposureSheet current_sheet;
static LONG next_session;
static void close_preview(PreviewClient* c) {
  if (c->process) {
    if (WaitForSingleObject(c->process, 0) == WAIT_TIMEOUT)
      TerminateProcess(c->process, 2);
    WaitForSingleObject(c->process, INFINITE);
    CloseHandle(c->process);
  }
  if (c->data)
    UnmapViewOfFile(c->data);
  if (c->control)
    CloseHandle(c->control);
  if (c->go)
    CloseHandle(c->go);
  memset(c, 0, sizeof(*c));
}
static BOOL open_preview_from(PreviewClient* c, BOOL exporting, const WCHAR* sheet) {
  WCHAR path[MAX_PATH] = {0}, name[96], exe[MAX_PATH], cmd[MAX_PATH + 100];
  if (sheet) lstrcpynW(path,sheet,MAX_PATH);
  else if (!current_sheet(path)) {
    if (GetLastError() != ERROR_NOT_FOUND) {
      MessageBoxW(main_frame, L"请先保存当前摄影表。", PreviewTitle,
                  MB_ICONINFORMATION);
      return FALSE;
    }
    OPENFILENAMEW picker = {.lStructSize = sizeof(picker),
                            .hwndOwner = main_frame,
                            .lpstrTitle = L"选择动检使用的摄影表",
                            .lpstrFilter = L"摄影表 (*.sxf)\0*.sxf\0",
                            .lpstrFile = path,
                            .nMaxFile = MAX_PATH,
                            .Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST |
                                     OFN_NOCHANGEDIR | OFN_EXPLORER};
    if (!GetOpenFileNameW(&picker))
      return FALSE;
  }
  DWORD pid = GetCurrentProcessId();
  c->serial = InterlockedIncrement(&next_session);
  preview_object(name, pid, c->serial, exporting, L"ctl");
  c->control = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                  sizeof(PreviewControl), name);
  if (!c->control || GetLastError() == ERROR_ALREADY_EXISTS)
    goto failed;
  c->data = MapViewOfFile(c->control, FILE_MAP_ALL_ACCESS, 0, 0,
                          sizeof(PreviewControl));
  if (!c->data)
    goto failed;
  c->data->version = PreviewVersion;
  c->data->exporting = exporting;
  wcscpy(c->data->sheet, path);
  preview_object(name, pid, c->serial, exporting, L"go");
  c->go = CreateEventW(NULL, FALSE, FALSE, name);
  if (!c->go || GetLastError() == ERROR_ALREADY_EXISTS)
    goto failed;
  DWORD len = GetModuleFileNameW(NULL, exe, MAX_PATH);
  WCHAR* leaf = len && len < MAX_PATH ? wcsrchr(exe, L'\\') : NULL;
  if (!leaf || leaf - exe + 20 >= MAX_PATH)
    goto failed;
  wcscpy(leaf, L"\\StylosRender64.exe");
  swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" --preview %u %u %d", exe,
           (unsigned)pid, (unsigned)c->serial, exporting);
  STARTUPINFOW si = {sizeof(si)};
  PROCESS_INFORMATION pi;
  if (!CreateProcessW(
          exe, cmd, NULL, NULL, FALSE,
          CREATE_NO_WINDOW | (exporting ? BELOW_NORMAL_PRIORITY_CLASS : 0),
          NULL, NULL, &si, &pi))
    goto failed;
  c->process = pi.hProcess;
  CloseHandle(pi.hThread);
  return TRUE;
failed:
  close_preview(c);
  MessageBoxW(main_frame, L"无法启动动检渲染器。请检查后台胶片缓存的安装。",
              PreviewTitle, MB_ICONERROR);
  return FALSE;
}
static LONG preview_state(PreviewClient* c) {
  LONG state = InterlockedCompareExchange(&c->data->state, 0, 0);
  if (state != PreviewComplete &&
      WaitForSingleObject(c->process, 0) == WAIT_OBJECT_0)
    return InterlockedCompareExchange(&c->data->state, 0, 0) == PreviewComplete
               ? PreviewComplete
               : PreviewError;
  return state;
}
static void show_preview_error(PreviewClient* c) {
  MessageBoxW(main_frame,
              c->data->error[0]
                  ? c->data->error
                  : L"渲染器未能完成请求。请核对摄影表与插件版本。",
              PreviewTitle, MB_ICONERROR);
}
static LRESULT CALLBACK menu_proc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
static BOOL CALLBACK find_frame(HWND w, LPARAM unused) {
  WCHAR cls[40];
  if (GetClassNameW(w, cls, 40) && !wcscmp(cls, L"DrawFrameWnd") &&
      SetWindowSubclass(w, menu_proc, PreviewCommand, 0)) {
    main_frame = w;
    return FALSE;
  }
  return TRUE;
}
static void WINAPI find_menu(MSG* msg) {
  if (!main_frame)
    EnumThreadWindows(GetCurrentThreadId(), find_frame, 0);
}
static BOOL preview_init(const RetasHost* host, RetasPlugin* p) {
  if (!host || !p || host->abi != RETAS_PLUGIN_ABI || p->size < sizeof(*p))
    return FALSE;
  current_sheet = host->service(RETAS_EXPOSURE_SHEET);
  if (!current_sheet ||
      !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          (LPCWSTR)preview_init, &module))
    return FALSE;
  p->message = find_menu;
  return TRUE;
}
static HWND settings_page(HWND parent, RECT area, DLGPROC proc) {
  HWND w = CreateDialogParamW(module, MAKEINTRESOURCEW(101), parent, proc, 0);
  if (w)
    SetWindowPos(w, NULL, area.left, area.top, area.right - area.left,
                 area.bottom - area.top, SWP_NOACTIVATE | SWP_NOZORDER);
  return w;
}
