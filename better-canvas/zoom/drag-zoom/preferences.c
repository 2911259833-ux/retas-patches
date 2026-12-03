#include "better-canvas/zoom/drag-zoom/preferences.h"
#include <commctrl.h>
#include <math.h>
#include <wchar.h>

static HINSTANCE instance;
static const WCHAR regpath[] = L"Software\\RETAS\\StylosDragZoom";
static double factor = 1.01;
static DWORD reversed;
static BOOL in_range(double value) {
  return value >= 1.001 && value <= 1.05;
}
double zoom_factor(void) {
  return factor;
}
BOOL zoom_reversed(void) {
  return reversed != 0;
}
BOOL init_preferences(HINSTANCE module) {
  instance = module;
  double saved;
  DWORD bytes = sizeof(saved);
  if (RegGetValueW(HKEY_CURRENT_USER, regpath, L"Factor", RRF_RT_REG_BINARY,
                   NULL, &saved, &bytes) == ERROR_SUCCESS &&
      bytes == sizeof(saved) && in_range(saved))
    factor = saved;
  DWORD direction;
  bytes = sizeof(direction);
  reversed = RegGetValueW(HKEY_CURRENT_USER, regpath, L"ReverseDirection",
                          RRF_RT_REG_DWORD, NULL, &direction,
                          &bytes) == ERROR_SUCCESS &&
             direction == 1;
  INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_BAR_CLASSES};
  return InitCommonControlsEx(&controls);
}
static BOOL read_factor(HWND page, double* value) {
  WCHAR text[64], *end;
  GetDlgItemTextW(page, FactorEdit, text, ARRAYSIZE(text));
  *value = wcstod(text, &end);
  return end != text && *end == 0 && in_range(*value);
}
static void show_factor(HWND page, double value) {
  WCHAR text[64];
  swprintf(text, ARRAYSIZE(text), L"%.15g", value);
  SetDlgItemTextW(page, FactorEdit, text);
}
static INT_PTR CALLBACK settings_proc(HWND page, UINT msg, WPARAM wp,
                                      LPARAM lp) {
  HWND slider = GetDlgItem(page, FactorSlider);
  if (msg == WM_INITDIALOG) {
    SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELPARAM(1, 50));
    SendMessageW(slider, TBM_SETTICFREQ, 5, 0);
    SendDlgItemMessageW(page, FactorEdit, EM_SETLIMITTEXT, 48, 0);
    CheckDlgButton(page, ReverseDirection,
                   reversed ? BST_CHECKED : BST_UNCHECKED);
    show_factor(page, factor);
    return TRUE;
  }
  if (msg == WM_HSCROLL && (HWND)lp == slider) {
    show_factor(page, 1.0 + SendMessageW(slider, TBM_GETPOS, 0, 0) / 1000.0);
    return TRUE;
  }
  if (msg == WM_COMMAND && LOWORD(wp) == FactorEdit &&
      HIWORD(wp) == EN_CHANGE) {
    double value;
    if (read_factor(page, &value))
      SendMessageW(slider, TBM_SETPOS, TRUE, lround((value - 1) * 1000));
    return TRUE;
  }
  return FALSE;
}
HWND WINAPI create_settings(HWND parent, RECT area) {
  HWND page = CreateDialogParamW(instance, MAKEINTRESOURCEW(ZoomPage), parent,
                                 settings_proc, 0);
  if (page)
    SetWindowPos(page, NULL, area.left, area.top, area.right - area.left,
                 area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
  return page;
}
void WINAPI accept_settings(HWND page) {
  double value;
  if (!read_factor(page, &value)) {
    MessageBoxW(GetParent(page),
                L"请输入 1.001 至 1.05 的数值。已保留原缩放参数。",
                L"拖动缩放画布", MB_ICONWARNING);
    return;
  }
  if (value != factor) {
    if (RegSetKeyValueW(HKEY_CURRENT_USER, regpath, L"Factor", REG_BINARY,
                        &value, sizeof(value)) != ERROR_SUCCESS) {
      MessageBoxW(GetParent(page), L"无法保存缩放参数。", L"拖动缩放画布",
                  MB_ICONWARNING);
      return;
    }
    factor = value;
  }
  DWORD direction = IsDlgButtonChecked(page, ReverseDirection) == BST_CHECKED;
  if (direction != reversed) {
    if (RegSetKeyValueW(HKEY_CURRENT_USER, regpath, L"ReverseDirection",
                        REG_DWORD, &direction,
                        sizeof(direction)) == ERROR_SUCCESS)
      reversed = direction;
    else
      MessageBoxW(GetParent(page), L"无法保存拖动方向。", L"拖动缩放画布",
                  MB_ICONWARNING);
  }
}
