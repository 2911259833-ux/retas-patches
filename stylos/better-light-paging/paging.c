#define UNICODE
#include "../light-table-edit/paging.h"

#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/plugin.h"
#include "../multi-cel/preferences.h"
#include "../multi-cel/host_calls.h"
#include <commctrl.h>

static const RetasLightPaging* paging;
static const RetasCelCanvas* canvas;
static BOOL enabled, ordinary_digits;
static DWORD chord;
static BYTE* image;
static UINT page_message, held_digits;
static RetasSelectLightPage select_page;
typedef int(__thiscall* Swatch)(BYTE*, UINT);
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
// Keyboard focus can remain on the film palette after a drag or row click.
static BOOL paging_window(HWND target, HWND canvas) {
  if (target == canvas || IsChild(canvas, target))
    return TRUE;
  HWND frame = GetAncestor(canvas, GA_ROOT);
  if (!target || GetAncestor(target, GA_ROOTOWNER) != frame ||
      !IsWindowEnabled(frame))
    return FALSE;
  if (target == frame || target == GetParent(canvas))
    target = GetFocus();
  if (target == canvas || target == frame || target == GetParent(canvas) ||
      IsChild(canvas, target))
    return TRUE;
  WCHAR cls[48];
  return GetClassNameW(target, cls, ARRAYSIZE(cls)) &&
         (!wcscmp(cls, L"CLightTablePalette") ||
          !wcscmp(cls, L"CToolPalette") || !wcscmp(cls, L"CLayerPalette"));
}

static BOOL canvas_message(const MSG* m, RetasCanvasInfo* info) {
  return canvas->active(info) && paging_window(m->hwnd, info->window);
}
static BOOL WINAPI toggle(const MSG* msg) {
  RetasCanvasInfo info;
  if (!enabled || !canvas_message(msg, &info)) {
    return FALSE;
  }
  return (msg->lParam & (1UL << 30)) || paging->toggle(info.id);
}
static int ordinal(UINT key) {
  if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
    key = '0' + key - VK_NUMPAD0;
  return key == '0' ? 9 : key >= '1' && key <= '9' ? (int)(key - '1') : -1;
}
static BOOL plain(void) {
  return GetKeyState(VK_SHIFT) >= 0 && GetKeyState(VK_CONTROL) >= 0 &&
         GetKeyState(VK_MENU) >= 0 && GetKeyState(VK_SPACE) >= 0;
}
static BOOL owns_digit(const RetasCanvasInfo* info) {
  return paging->active() == info->id || (ordinary_digits && !info->inspecting);
}
static void choose(const RetasCanvasInfo* info, int index) {
  if (paging->active() == info->id)
    select_page(info->id, index);
  else if (ordinary_digits && !info->inspecting)
    select_ordinal(info->id, index);
}
static LRESULT CALLBACK canvas_proc(HWND w, UINT m, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
  if (m == page_message) {
    RetasCanvasInfo info;
    if (canvas->active(&info) == (DWORD)lp && info.window == w)
      choose(&info, (int)wp);
    return 0;
  }
  if (m == WM_NCDESTROY)
    RemoveWindowSubclass(w, canvas_proc, id);
  return DefSubclassProc(w, m, wp, lp);
}
static LRESULT CALLBACK digit_keys(int code, WPARAM remove, LPARAM lp) {
  if (code == HC_ACTION && (remove & PM_REMOVE)) {
    MSG* m = (MSG*)lp;
    int index = ordinal((UINT)m->wParam);
    RetasCanvasInfo info;
    if (index >= 0) {
      // Keep the top row and keypad distinct until each claimed key is up.
      UINT bit = 1u << (index + (m->wParam >= VK_NUMPAD0 ? 10 : 0));
      BOOL release = m->message == WM_KEYUP || m->message == WM_SYSKEYUP;
      if (release && (held_digits & bit)) {
        held_digits &= ~bit;
        m->message = WM_NULL;
      } else if (m->message == WM_KEYDOWN && plain() &&
                 canvas_message(m, &info) && owns_digit(&info)) {
        BOOL repeat = (m->lParam & (1UL << 30)) != 0;
        if (!repeat && SetWindowSubclass(info.window, canvas_proc,
                                         (UINT_PTR)canvas_proc, 0)) {
          held_digits |= bit;
          m->message = page_message;
          m->hwnd = info.window;
          m->wParam = index;
          m->lParam = info.id;
        } else if (held_digits & bit) {
          m->message = WM_NULL;
        }
      }
    }
    if (m->message == WM_ACTIVATEAPP && !m->wParam)
      held_digits = 0;
  }
  return CallNextHookEx(NULL, code, remove, lp);
}
// Sent key messages can bypass the queue. Guard the canvas key dispatcher
// while leaving direct calls from the swatch picker available.
static int __thiscall canvas_digit(BYTE* view, UINT key) {
  RetasCanvasInfo info;
  int index = ordinal(key);
  if (index >= 0 && plain() && canvas->active(&info) && owns_digit(&info)) {
    BYTE* window = (BYTE*)GetWindowLongPtrW(info.window, GWLP_USERDATA);
    if (window && *(BYTE**)(window + 0x24) == view) {
      choose(&info, index);
      return TRUE;
    }
  }
  return ((Swatch)(image + 0x65580))(view, key);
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
  select_page = h->service(RETAS_SELECT_LIGHT_PAGE);
  if (!select_page || !paging || !canvas || !select_ordinal || !keys) {
    return FALSE;
  }
  page_message = RegisterWindowMessageW(L"Retas.BetterLightPaging.Choose");
  image = (BYTE*)GetModuleHandleW(NULL);
  const CelCall digit = {0x6c7e2, 0x65580, canvas_digit};
  if (!page_message || !register_calls(image, &digit, 1))
    return FALSE;
  HHOOK hook =
      SetWindowsHookExW(WH_GETMESSAGE, digit_keys, NULL, GetCurrentThreadId());
  if (!hook || !keys->control(&key, toggle)) {
    if (hook)
      UnhookWindowsHookEx(hook);
    replace_call(image, &digit, FALSE);
    return FALSE;
  }
  p->create_page = page;
  p->accept_page = accept_page;
  return TRUE;
}
