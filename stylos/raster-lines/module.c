#define UNICODE
#include <wchar.h>
#include <windows.h>

#include "../../retas-devkit/line_selection.h"

typedef struct {
  WCHAR id[64], label[120], exe[MAX_PATH];
} Method;
static Method methods[32];
static int count;
static WCHAR saved[64] = L"fine-junction-lines";
static DWORD device;  /* 0 = CPU, 1 = Vulkan */
static HMODULE module;
static WCHAR cache_dirs[2][MAX_PATH];
static const WCHAR key[] = L"Software\\RETAS\\Stylos\\RasterLines";
static BOOL register_method(const WCHAR* id, const WCHAR* name, const WCHAR* exe, BOOL builtin) {
  if (!id || !name || !exe || !*id || !*exe || wcslen(id) >= 64 ||
      wcslen(name) >= 120 || wcslen(exe) >= MAX_PATH || count == 32)
    return FALSE;
  for (int i = 0; i < count; ++i)
    if (!wcscmp(methods[i].id, id))
      return FALSE;
  Method* m = methods + count;
  wcscpy(m->id, id);
  wcscpy(m->label, name);
  if (wcschr(exe, L'\\') || wcschr(exe, L'/'))
    return FALSE;
  DWORD n = GetModuleFileNameW(builtin ? module : NULL, m->exe, MAX_PATH);
  if (!n || n >= MAX_PATH)
    return FALSE;
  WCHAR* leaf = wcsrchr(m->exe, L'\\');
  if (!leaf || leaf - m->exe + 1 + (builtin ? 7 : 0) + wcslen(exe) >= MAX_PATH)
    return FALSE;
  wcscpy(leaf + 1, builtin ? L"native\\" : L"");
  wcscat(m->exe, exe);
  ++count;
  return TRUE;
}
static BOOL WINAPI add(const WCHAR* id, const WCHAR* name, const WCHAR* exe) {
  return register_method(id, name, exe, FALSE);
}
static int index_of_saved(void) {
  for (int i = 0; i < count; ++i)
    if (!wcscmp(methods[i].id, saved))
      return i;
  return 0;
}
static BOOL WINAPI chosen(WCHAR out[MAX_PATH], WCHAR cache[MAX_PATH]) {
  if (!count || !out || !cache)
    return FALSE;
  wcscpy(out, methods[index_of_saved()].exe);
  wcscpy(cache, cache_dirs[device]);
  return TRUE;
}
#include "preload.h"
static const RetasRasterLines api = {add, chosen};
static INT_PTR CALLBACK dialog(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m != WM_INITDIALOG)
    return FALSE;
  for (int i = 0; i < count; ++i)
    SendDlgItemMessageW(w, 403, CB_ADDSTRING, 0, (LPARAM)methods[i].label);
  SendDlgItemMessageW(w, 403, CB_SETCURSEL, index_of_saved(), 0);
  SendDlgItemMessageW(w, 404, CB_ADDSTRING, 0, (LPARAM)L"CPU");
  SendDlgItemMessageW(w, 404, CB_ADDSTRING, 0, (LPARAM)L"Vulkan");
  SendDlgItemMessageW(w, 404, CB_SETCURSEL, device, 0);
  return TRUE;
}
static HWND WINAPI page(HWND parent, RECT r) {
  HWND p = CreateDialogParamW(module, MAKEINTRESOURCEW(401), parent, dialog, 0);
  if (p)
    SetWindowPos(p, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOZORDER);
  return p;
}
static void WINAPI accept_settings(HWND p) {
  int i = (int)SendDlgItemMessageW(p, 403, CB_GETCURSEL, 0, 0);
  int selected = (int)SendDlgItemMessageW(p, 404, CB_GETCURSEL, 0, 0);
  if (i < 0 || i >= count || selected < 0 || selected > 1)
    return;
  if (!SetEnvironmentVariableW(L"STYLOS_RASTER_DEVICE", selected ? L"vulkan" : L"cpu"))
    return;
  if (wcscmp(saved, methods[i].id) || device != (DWORD)selected)
    rescan_methods = TRUE;
  device = (DWORD)selected;
  RegSetKeyValueW(HKEY_CURRENT_USER, key, L"Device", REG_DWORD, &device, sizeof(device));
  wcscpy(saved, methods[i].id);
  RegSetKeyValueW(HKEY_CURRENT_USER, key, L"Method", REG_SZ, saved,
                  (wcslen(saved) + 1) * sizeof(WCHAR));
}
BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* p) {
  if (!host || !p || host->abi != 1 || p->size < sizeof(*p))
    return FALSE;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     (LPCWSTR)RetasPluginInit, &module);
  DWORD bytes = sizeof(saved);
  if (RegGetValueW(HKEY_CURRENT_USER, key, L"Method", RRF_RT_REG_SZ, NULL, saved,
                   &bytes) != ERROR_SUCCESS)
    wcscpy(saved, L"fine-junction-lines");
  if (!register_method(L"fine-junction-lines", L"极锐角、三线与近邻线",
                       L"StylosFineLines64.exe", TRUE) ||
      !register_method(L"fast-centerline", L"快速中心线（分块细化）",
                       L"StylosFastLines64.exe", TRUE) ||
      !register_method(L"gaussian-lines", L"轻量高斯曲线重建",
                       L"StylosGaussianLines64.exe", TRUE))
    return FALSE;
  bytes = sizeof(device);
  if (RegGetValueW(HKEY_CURRENT_USER, key, L"Device", RRF_RT_REG_DWORD, NULL,
                   &device, &bytes) != ERROR_SUCCESS || device > 1)
    device = 0;
  if (!SetEnvironmentVariableW(L"STYLOS_RASTER_DEVICE", device ? L"vulkan" : L"cpu"))
    return FALSE;
  WCHAR root[MAX_PATH];
  DWORD n = GetTempPathW(MAX_PATH, root);
  if (!n || n + 70 >= MAX_PATH)
    return FALSE;
  wcscat(root, L"StylosRasterLines");
  CreateDirectoryW(root, NULL);
  DWORD session = GetTickCount();
  for (unsigned d = 0; d < 2; ++d) {
    swprintf(cache_dirs[d], MAX_PATH, L"%ls\\%lu-%lu-%u", root,
             GetCurrentProcessId(), session, d);
    if (!CreateDirectoryW(cache_dirs[d], NULL))
      return FALSE;
  }
  if (!init_preload(host))
    return FALSE;
  p->create_page = page;
  p->accept_page = accept_settings;
  return host->provide(RETAS_RASTER_PREPARED, (void*)previously_prepared) &&
         host->provide(RETAS_RASTER_LINES, (void*)&api);
}
