/* Test-only plugin for verify_line_palette.py --cursor-probe. Run inside the
   disposable Stylos UI thread so GetCursor, capture and keyboard state belong
   to the window receiving the input. No global mouse or keyboard injection. */
#define UNICODE
#define _UNICODE
#include "../../retas-devkit/line_selection.h"
#include "../../retas-devkit/modifiers.h"
#include "../../better-canvas/CanvasView.h"

enum { SetModifiers = WM_APP + 0x6d0, SamplePointer, QueryMenu };
static const RetasHost* host;
static void WINAPI observe(MSG* msg) {
  if (msg->message < SetModifiers || msg->message > QueryMenu) return;
  HWND canvas = msg->hwnd;
  HWND pane = FindWindowExW(canvas, NULL, L"StylosLineSelectionInput", NULL);
  if (!pane) return;
  UINT result = 1;
  if (msg->message == SetModifiers) {
    BYTE keys[256];
    GetKeyboardState(keys);
    keys[VK_MENU] = msg->wParam & 4 ? 0x80 : 0;
    keys[VK_SHIFT] = msg->wParam & 2 ? 0x80 : 0;
    SetKeyboardState(keys);
    BYTE* object = (BYTE*)GetWindowLongPtrW(canvas, GWLP_USERDATA);
    BYTE* view = *(BYTE**)(object + CanvasView);
    const RetasModifiers* lines = host->service(RETAS_LINE_GESTURE_MODIFIERS);
    const RetasModifiers* native = host->service(RETAS_MODIFIERS);
    if (lines && native && msg->wParam) {
      DWORD expected = msg->wParam == 6 ? ModLineDrawToggle : ModLineDraw;
      if (lines->resolve(view, lines->pressed()) == expected) result |= 2;
      if (native->resolve(view, native->pressed()) == ModNative) result |= 4;
    }
  } else if (msg->message == SamplePointer) {
    // Reproduce the previous tool clearing the system cursor between packets.
    SetCursor(NULL);
    SendMessageW(pane, msg->wParam, GetCapture() == pane ? MK_LBUTTON : 0, msg->lParam);
    if (GetCursor() == LoadCursorW(NULL, IDC_CROSS)) result |= 2;
    if (GetCapture() == pane) result |= 4;
  } else {
    GUITHREADINFO gui = {sizeof(gui)};
    if (GetGUIThreadInfo(GetCurrentThreadId(), &gui) &&
        !(gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE))) result |= 2;
  }
  SetPropW(canvas, L"LineCursorTestResult", (HANDLE)(UINT_PTR)result);
  msg->message = WM_NULL;
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* plugin) {
  host = h;
  plugin->message = observe;
  return TRUE;
}
