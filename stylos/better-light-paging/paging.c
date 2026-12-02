#define UNICODE
#include "../light-table-edit/paging.h"

#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/plugin.h"
#include "../multi-cel/preferences.h"

static const RetasLightPaging* paging;
static const RetasCelCanvas* canvas;
static BOOL enabled, ordinary_digits;
static DWORD chord;
static RetasSelectOrdinal select_ordinal;
static DWORD WINAPI read_chord(void) {
  return chord;
}
static BOOL WINAPI valid_chord(DWORD c) {
  return !c || (c <= 0x7ff && LOBYTE(c) >= 8 && LOBYTE(c) != VK_MENU &&
                LOBYTE(c) != VK_CONTROL && LOBYTE(c) != VK_SHIFT);
}
static BOOL WINAPI save_chord(DWORD c) {
  if (!valid_chord(c) || !pref_set(L"PagingChord", c)) {
    return FALSE;
  }
  chord = c;
  return TRUE;
}
static BOOL canvas_message(const MSG* m, RetasCanvasInfo* info) {
  return canvas->active(info) &&
         (m->hwnd == info->window || IsChild(info->window, m->hwnd) ||
          (m->hwnd == GetAncestor(info->window, GA_ROOT) &&
           GetFocus() == info->window));
}
static BOOL WINAPI toggle(const MSG* msg) {
  RetasCanvasInfo info;
  if (!enabled || !canvas_message(msg, &info)) {
    return FALSE;
  }
  return (msg->lParam & (1UL << 30)) || paging->toggle(info.id);
}
static void WINAPI message(MSG* msg) {
  if (!ordinary_digits || msg->message != WM_KEYDOWN || msg->wParam < '0' ||
      msg->wParam > '9' || GetKeyState(VK_MENU) < 0 ||
      GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_CONTROL) < 0 ||
      GetKeyState(VK_SPACE) < 0) {
    return;
  }
  RetasCanvasInfo info;
  if (!canvas_message(msg, &info) || info.inspecting || paging->active()) {
    return;
  }
  int index = msg->wParam == '0' ? 9 : (int)msg->wParam - '1';
  if (msg->lParam & (1UL << 30) || select_ordinal(info.id, index)) {
    msg->message = WM_NULL;
  }
}
static HWND WINAPI page(HWND parent, RECT area) {
  HWND w = page_window(parent, area);
  setting_control(w, L"BUTTON", L"启用按键切换选项",
                  BS_AUTOCHECKBOX | WS_TABSTOP, 101, 8, 8, 250, 24);
  setting_control(w, L"BUTTON",
                  L"未进入透光台模式时，1–0 切换普通胶片第 1–10 张",
                  BS_AUTOCHECKBOX | WS_TABSTOP, 102, 8, 38, 375, 24);
  CheckDlgButton(w, 101, enabled ? BST_CHECKED : BST_UNCHECKED);
  CheckDlgButton(w, 102, ordinary_digits ? BST_CHECKED : BST_UNCHECKED);
  return w;
}
static void WINAPI accept_page(HWND w) {
  enabled = IsDlgButtonChecked(w, 101) == BST_CHECKED;
  ordinary_digits = IsDlgButtonChecked(w, 102) == BST_CHECKED;
  pref_set(L"PagingEnabled", enabled);
  pref_set(L"OrdinaryDigits", ordinary_digits);
  if (!enabled) {
    paging->toggle(0);
  }
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  if (!h || !p || h->abi != RETAS_PLUGIN_ABI || p->size < sizeof(*p)) {
    return FALSE;
  }
  paging = h->service(RETAS_LIGHT_PAGING);
  canvas = h->service(RETAS_CEL_CANVAS);
  const RetasShortcuts* keys = h->service(RETAS_SHORTCUT_SERVICE);
  select_ordinal = h->service(RETAS_CEL_SELECT_ORDINAL);
  chord = pref_get(L"PagingChord", 'F');
  enabled = pref_get(L"PagingEnabled", 0) != 0;
  ordinary_digits = pref_get(L"OrdinaryDigits", 0) != 0;
  RetasToolShortcut key = {0x73f1,     L"切换透光台数字翻页模式",
                           read_chord, valid_chord,
                           save_chord, 'F'};
  if (!paging || !canvas || !select_ordinal || !keys ||
      !keys->control(&key, toggle)) {
    return FALSE;
  }
  p->message = message;
  p->create_page = page;
  p->accept_page = accept_page;
  return TRUE;
}
