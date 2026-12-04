#pragma once
#include "preview_transport.h"
static HMODULE module;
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
