#pragma once
#include <windows.h>
#define CEL_PREF_KEY L"Software\\CELSYS\\RETAS STUDIO\\Stylos\\MultiCel"
static DWORD pref_get(const WCHAR* key, DWORD fallback) {
  DWORD value = 0, size = sizeof(value);
  return RegGetValueW(HKEY_CURRENT_USER, CEL_PREF_KEY, key, RRF_RT_REG_DWORD,
                      NULL, &value, &size) == ERROR_SUCCESS
             ? value
             : fallback;
}
static BOOL pref_set(const WCHAR* key, DWORD value) {
  return RegSetKeyValueW(HKEY_CURRENT_USER, CEL_PREF_KEY, key, REG_DWORD,
                         &value, sizeof(value)) == ERROR_SUCCESS;
}
static HWND page_window(HWND parent, RECT area) {
  return CreateWindowExW(WS_EX_CONTROLPARENT, L"STATIC", NULL, WS_CHILD,
                         area.left, area.top, area.right - area.left,
                         area.bottom - area.top, parent, NULL, NULL, NULL);
}
static HWND setting_control(HWND parent, LPCWSTR cls, LPCWSTR label,
                            DWORD style, int id, int x, int y, int w, int h) {
  HWND child =
      CreateWindowExW(0, cls, label, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                      parent, (HMENU)(UINT_PTR)id, NULL, NULL);
  SendMessageW(child, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT),
               TRUE);
  return child;
}
