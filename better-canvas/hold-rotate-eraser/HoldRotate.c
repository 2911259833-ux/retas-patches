#define WIN32_LEAN_AND_MEAN
// Win32 extension headers require windows.h first.
// clang-format off
#include <windows.h>
#include <commctrl.h>
// clang-format on
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "../../retas-devkit/plugin.h"
#include "../../retas-devkit/modifiers.h"

enum {
  TriggerOff = 0,
  ChordFlag = 0x10000,
  ModCtrl = 1,
  ModShift = 2,
  ModAlt = 4,
  Application = 0x7095c8,
  CanvasPreferences = 0x7c,
  AppShortcutSettings = 0x80,
  AppTools = 0x98,
  ShortcutSettingsVtable = 0x5d350c,
  SpaceHandPreference = 0xc4,
  CanvasVtable = 0x5d279c,
  CanvasView = 0x24,
  ViewTool = 0x59af0,
  ViewManager = 0x59b00,
  ReadHover = 0x58e50,
  ToolLookup = 0x131e40,
  ToolCursor = 0x131920,
  HideBrushCursor = 0x719b0,
  MousePacket = 0x1312e0,
  StartDrag = 0x6a1e0,
  TemporaryEraser = 0x136df0,
  ShortcutInit = 0x30a960,
  ShortcutMenuObject = 0x120,
  MenuDraftOwner = 0x9c,
  DraftShortcutSettings = 0xa0,
  MenuNewKey = 0x274,
  MenuNewModifiers = 0x276,
  KeyToVirtual = 0x18370,
  VirtualToKey = 0x18500,
  AddNativeBinding = 0x18c10,
  FindNativeBinding = 0x18cb0,
  FindNativeConflict = 0x18d20,
  RefreshNativeBindings = 0x19d50,
  NativeKeyDown = 0x5d0260,
  ToolId = 0x10,
  CursorMode = 0x48,
  BrushCursor = 0x58,
  CurvePending = 0x88,
  LineDragging = 0x8c,
  EraserReturn = 0x46c,
  LineVtable = 0x5dff7c,
  CurveVtable = 0x5dffe4,
  PenVtable = 0x5debf4,
  EraserVtable = 0x5de894,
  Pen = 0x50454e20,
  Line = 0x4c494e45,
  Curve = 0x43555256,
  Rotate = 0x524f5420,
  Eraser = 0x45524153,
  RotateMenuCommand = 0x6e54,
  NativeRotate90 = 40139,
  NativeShortcutSettings = 40049,
  ShortcutLink = 0x70836c,
  LinkVtable = 0x5d0c44,
  LinkCommand = 0xde60,
  NativeCategories = 0x6d3,
  NativeCommands = 0x6d0,
  NativeCurrent = 0x6cd,
  NativeNew = 0x6cf,
  NativeConflict = 0x6d5,
  NativeAssign = 0x6da,
  NativeClear = 0x6dd,
  NativeClearAll = 0x6dc,
  CanvasSubclass = 0x6d81,
  SettingsSubclass = 0x6d82,
  FrameSubclass = 0x6d83,
  NewAssignmentSubclass = 0x6d84,
  MenuPageSubclass = 0x6d86
};

typedef struct {
  double x, y, pressure, azimuth, altitude;
  DWORD kind, reserved;
} StylosPacket;

typedef BYTE*(__thiscall* GetTool)(BYTE*);
typedef BYTE*(__thiscall* LookupTool)(BYTE*, DWORD);
typedef void(__thiscall* HoverTool)(BYTE*, BYTE*, const StylosPacket*);
typedef void(__thiscall* HideCursor)(BYTE*);
typedef int(__thiscall* ReadHoverPacket)(BYTE*, StylosPacket*, int, BYTE*, int);
typedef void(__thiscall* DragTool)(BYTE*, BYTE*, int, DWORD, int);
typedef BOOL(__thiscall* SwitchToEraser)(BYTE*, BYTE*);
typedef StylosPacket*(__cdecl* GetMousePacket)(StylosPacket*, BYTE*);
typedef int(__thiscall* InitDialog)(BYTE*);
typedef int(__cdecl* KeyQuery)(int);

_Static_assert(sizeof(void*) == 4 && sizeof(StylosPacket) == 0x30,
               "Stylos 2.6.0 x86 only");
_Static_assert(offsetof(StylosPacket, kind) == 0x28,
               "Unexpected Stylos packet layout");

static const WCHAR settings_key[] = L"Software\\StylosHoldRotate";
static const WCHAR settings_value[] = L"Trigger";
static const char shortcut_name[] = "VIEW_HOLD_ROTATE";
static BYTE* image;
static UINT refresh_message;
static DWORD trigger;
static const RetasShortcuts* shared_keys;
static const RetasShortcutsV2* checked_keys;
static const RetasModifiers* modifier_manager;
static RetasSpaceEnabled space_modifier;
static BYTE *pending_rotation_view, *pending_rotate;
static BOOL free_rotation;
static HWND cursor_window;
static BYTE* cursor_tool;
static BOOL cursor_was_rotating;
static HWND watched_canvas, watched_frame;
static UINT reserved_key;
static BYTE posted_keys[256];
static BOOL keyboard_hook_installed, shortcut_registered;

static void watch_frame(HWND frame);
static void ensure_rotation_menu(HWND frame);
static BOOL capture_assignment_message(const MSG* message, UINT key, BOOL up,
                                       BOOL repeat);
static void restore_native_shortcut(void);

static BYTE* pointer_at(const BYTE* object, size_t offset) {
  return *(BYTE* const*)(object + offset);
}

static DWORD number_at(const BYTE* object, size_t offset) {
  return *(const DWORD*)(object + offset);
}

static DWORD tool_id(const BYTE* tool) {
  return tool ? number_at(tool, ToolId) : 0;
}

static DWORD chord(UINT key, UINT modifiers) {
  return ChordFlag | (modifiers << 8) | key;
}

static UINT chord_key(DWORD binding) {
  return binding & 0xff;
}

static UINT chord_modifiers(DWORD binding) {
  return (binding >> 8) & 7;
}

static BOOL recordable_key(UINT key, UINT modifiers) {
  // The unmodified forms navigate or close the recorder itself.
  if (key == VK_TAB || key == VK_RETURN || key == VK_ESCAPE)
    return modifiers != 0;
  return key == VK_BACK || key == VK_CLEAR || key == VK_SPACE ||
         (key >= VK_PRIOR && key <= VK_DOWN) || key == VK_INSERT ||
         key == VK_DELETE || (key >= '0' && key <= '9') ||
         (key >= 'A' && key <= 'Z') ||
         (key >= VK_NUMPAD0 && key <= VK_DIVIDE) ||
         (key >= VK_F1 && key <= VK_F24) ||
         (key >= VK_OEM_1 && key <= VK_OEM_3) ||
         (key >= VK_OEM_4 && key <= VK_OEM_8) || key == VK_OEM_102;
}

static BOOL valid_binding(DWORD binding) {
  if (!binding)
    return TRUE;
  UINT key = chord_key(binding);
  UINT mods = chord_modifiers(binding);
  return (binding & 0xfffff800u) == ChordFlag &&
         (key ? recordable_key(key, mods) : mods != 0 && mods != ModAlt);
}

static DWORD migrate_binding(DWORD saved) {
  if (saved == 1 || saved == 2)
    return chord(0, saved == 1 ? ModCtrl : ModCtrl | ModShift);
  if (saved && saved <= 0xff && recordable_key(saved, 0))
    return chord(saved, 0);
  return valid_binding(saved) ? saved : chord(0, ModCtrl);
}

static BOOL space_hand_enabled(void) {
  // Stylos's own temporary hand-tool resolver reads this preference.
  BYTE* app = pointer_at(image, Application);
  BYTE* settings = app ? pointer_at(app, CanvasPreferences) : NULL;
  return !settings || number_at(settings, SpaceHandPreference) != 0;
}

static BOOL space_reserved(DWORD binding) {
  return chord_key(binding) == VK_SPACE &&
         ((!space_modifier || space_modifier()) ||
          (chord_modifiers(binding) == 0 && space_hand_enabled()));
}

static void load_trigger(void) {
  DWORD mode = 1;
  DWORD size = sizeof(mode);
  if (RegGetValueW(HKEY_CURRENT_USER, settings_key, settings_value,
                   RRF_RT_REG_DWORD, NULL, &mode, &size) != ERROR_SUCCESS)
    mode = 1;
  trigger = migrate_binding(mode);
}

static BOOL key_down(int key) {
  return GetKeyState(key) < 0;
}

static BOOL keyboard_state(UINT key) {
  return key_down((int)key) || GetAsyncKeyState((int)key) < 0;
}

static BOOL rotation_key_down(UINT key) {
  if (keyboard_state(key) || posted_keys[key])
    return TRUE;
  switch (key) {
    case VK_CONTROL:
      return keyboard_state(VK_LCONTROL) || keyboard_state(VK_RCONTROL) ||
             posted_keys[VK_LCONTROL] || posted_keys[VK_RCONTROL];
    case VK_SHIFT:
      return keyboard_state(VK_LSHIFT) || keyboard_state(VK_RSHIFT) ||
             posted_keys[VK_LSHIFT] || posted_keys[VK_RSHIFT];
    case VK_MENU:
      return keyboard_state(VK_LMENU) || keyboard_state(VK_RMENU) ||
             posted_keys[VK_LMENU] || posted_keys[VK_RMENU];
    default:
      return FALSE;
  }
}

static HWND canvas_window(BYTE* view);

static UINT current_modifiers(void) {
  return (rotation_key_down(VK_CONTROL) ? ModCtrl : 0) |
         (rotation_key_down(VK_SHIFT) ? ModShift : 0) |
         (rotation_key_down(VK_MENU) ? ModAlt : 0);
}

static BOOL chord_down(void) {
  UINT key = chord_key(trigger);
  return trigger && !space_reserved(trigger) &&
         current_modifiers() == chord_modifiers(trigger) &&
         (key ? rotation_key_down(key) : !rotation_key_down(VK_SPACE));
}

static BOOL rotation_keys_down(BYTE* view) {
  UINT mask = modifier_manager->pressed();
  if (mask && modifier_manager->resolve(view, mask) == ModRotate)
    return TRUE;
  if (!chord_key(trigger) || space_reserved(trigger))
    return FALSE;
  if (!chord_down())
    return FALSE;
  UINT key = chord_key(trigger);
  if (key != VK_SPACE && rotation_key_down(VK_SPACE))
    return FALSE;
  if (!key)
    return TRUE;
  HWND canvas = canvas_window(view);
  HWND focus = GetFocus();
  return canvas && (focus == canvas || IsChild(canvas, focus));
}

static BYTE* selected_tool(BYTE* manager) {
  if (!manager)
    return NULL;
  DWORD group_index = number_at(manager, 0x28);
  if (group_index >= number_at(manager, 0x24))
    return NULL;
  BYTE* groups = pointer_at(manager, 0x0c);
  BYTE* group = groups ? pointer_at(groups, 4u * group_index) : NULL;
  if (!group)
    return NULL;
  DWORD index = number_at(group, 0x24);
  if (index >= number_at(group, 0x20))
    return NULL;
  BYTE* tools = pointer_at(group, 0x08);
  return tools ? pointer_at(tools, 4u * index) : NULL;
}

static BOOL idle_shape(const BYTE* tool) {
  DWORD id = tool_id(tool);
  if (id != Line && id != Curve)
    return FALSE;
  if (pointer_at(tool, 0) != image + (id == Line ? LineVtable : CurveVtable))
    return FALSE;
  return !number_at(tool, LineDragging) &&
         (id == Line || !number_at(tool, CurvePending));
}

static BOOL rotation_source(const BYTE* tool) {
  DWORD id = tool_id(tool);
  return id == Pen || id == Line || id == Curve;
}

static BOOL temporary_eraser(const BYTE* tool) {
  return tool_id(tool) == Eraser &&
         pointer_at(tool, 0) == image + EraserVtable &&
         pointer_at(tool, EraserReturn);
}

static BYTE* lookup(BYTE* manager, DWORD id) {
  return ((LookupTool)(image + ToolLookup))(manager, id);
}

static BYTE* active_view(HWND* canvas) {
  HWND frame = GetForegroundWindow();
  if (!frame || GetWindowThreadProcessId(frame, NULL) != GetCurrentThreadId())
    return NULL;
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  HWND cel = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  WCHAR klass[24];
  if (!cel || !GetClassNameW(cel, klass, ARRAYSIZE(klass)) ||
      lstrcmpW(klass, L"CCelWindow"))
    return NULL;
  BYTE* window = (BYTE*)GetWindowLongPtrW(cel, GWLP_USERDATA);
  if (!window || pointer_at(window, 0) != image + CanvasVtable ||
      pointer_at(window, 4) != (BYTE*)cel)
    return NULL;
  BYTE* view = pointer_at(window, CanvasView);
  if (!view || pointer_at(pointer_at(view, 0), 0x94) != image + ViewManager)
    return NULL;
  *canvas = cel;
  return view;
}

static HWND canvas_window(BYTE* view) {
  HWND canvas = (HWND)pointer_at(view, 4);
  BYTE* window =
      canvas ? (BYTE*)GetWindowLongPtrW(canvas, GWLP_USERDATA) : NULL;
  if (window && pointer_at(window, 0) == image + CanvasVtable &&
      pointer_at(window, 4) == (BYTE*)canvas &&
      pointer_at(window, CanvasView) == view)
    return canvas;
  return active_view(&canvas) == view ? canvas : NULL;
}

static BOOL pointer_over(HWND canvas) {
  POINT point;
  if (!GetCursorPos(&point))
    return FALSE;
  HWND hit = WindowFromPoint(point);
  return hit == canvas || IsChild(canvas, hit);
}

static BYTE* effective_tool(BYTE* view, GetTool original, BYTE* manager,
                            BYTE* selected, BOOL* rotating) {
  *rotating = FALSE;
  if (!GetCapture()) {
    BOOL hold = rotation_keys_down(view);
    if (temporary_eraser(selected) &&
        (hold || (!key_down(VK_MENU) && !key_down(VK_SPACE))))
      return selected;
    BOOL eligible = selected && ((tool_id(selected) != Line && tool_id(selected) != Curve) ||
                                 idle_shape(selected));
    if (eligible && hold) {
      BYTE* tool = lookup(manager, Rotate);
      if (tool) {
        *rotating = TRUE;
        return tool;
      }
    }
  }
  return original(view);
}

static void hide_pen_cursor(BYTE* tool) {
  if (tool_id(tool) == Pen && pointer_at(tool, 0) == image + PenVtable) {
    BYTE* cursor = pointer_at(tool, BrushCursor);
    if (cursor)
      ((HideCursor)(image + HideBrushCursor))(cursor);
  }
}

static void draw_cursor(HWND canvas, BYTE* view, BYTE* tool,
                        const StylosPacket* packet, BOOL rotating) {
  if (!tool)
    return;
  if (cursor_window != canvas || cursor_tool != tool)
    *(DWORD*)(tool + CursorMode) = UINT32_MAX;
  ((HoverTool)(image + ToolCursor))(tool, view, packet);
  cursor_window = canvas;
  cursor_tool = tool;
  cursor_was_rotating = rotating;
}

static BOOL refresh_cursor(HWND canvas, BOOL force) {
  HWND active;
  BYTE* view = active_view(&active);
  if (!view || active != canvas || GetCapture() || !pointer_over(canvas))
    return FALSE;
  BYTE* manager = ((GetTool)(image + ViewManager))(view);
  BYTE* selected = selected_tool(manager);
  BOOL rotating;
  BYTE* tool = effective_tool(view, (GetTool)(image + ViewTool), manager,
                              selected, &rotating);
  if (!rotating && (cursor_window != canvas || !cursor_was_rotating))
    return FALSE;
  StylosPacket packet;
  ((GetMousePacket)(image + MousePacket))(&packet, view);
  if (force && tool)
    *(DWORD*)(tool + CursorMode) = UINT32_MAX;
  if (rotating)
    hide_pen_cursor(selected);
  draw_cursor(canvas, view, tool, &packet, rotating);
  return tool != NULL;
}

static LRESULT CALLBACK canvas_proc(HWND canvas, UINT message, WPARAM wp,
                                    LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  (void)data;
  if (message == refresh_message) {
    refresh_cursor(canvas, FALSE);
    return 0;
  }
  if (message == WM_MOUSEMOVE || message == WM_POINTERUPDATE) {
    LRESULT result = DefSubclassProc(canvas, message, wp, lp);
    if (!GetCapture() && (cursor_was_rotating || modifier_manager->pressed()))
      refresh_cursor(canvas, FALSE);
    return result;
  }
  if (message == WM_SETCURSOR && LOWORD(lp) == HTCLIENT) {
    LRESULT result = DefSubclassProc(canvas, message, wp, lp);
    return refresh_cursor(canvas, TRUE) ? TRUE : result;
  }
  if (message == WM_CAPTURECHANGED || message == WM_SETFOCUS)
    PostMessageW(canvas, refresh_message, 0, 0);
  if (message == WM_KILLFOCUS || message == WM_NCDESTROY) {
    if (cursor_window == canvas) {
      cursor_tool = NULL;
      if (message == WM_NCDESTROY) {
        cursor_window = NULL;
        cursor_was_rotating = FALSE;
      }
    }
  }
  if (message == WM_NCDESTROY) {
    if (watched_canvas == canvas)
      watched_canvas = NULL;
    RemoveWindowSubclass(canvas, canvas_proc, id);
  }
  return DefSubclassProc(canvas, message, wp, lp);
}

static LRESULT CALLBACK frame_proc(HWND window, UINT message, WPARAM wp,
                                   LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  (void)data;
  if ((message == WM_ACTIVATEAPP && !wp) || message == WM_NCDESTROY) {
    memset(posted_keys, 0, sizeof(posted_keys));
    reserved_key = 0;
  }
  if (message == WM_COMMAND && LOWORD(wp) == RotateMenuCommand && !lp) {
    if (!HIWORD(wp))
      PostMessageW(window, WM_COMMAND, NativeShortcutSettings, 0);
    return 0;
  }
  if (message == WM_INITMENU ||
      (message == WM_COMMAND && LOWORD(wp) == NativeShortcutSettings))
    ensure_rotation_menu(window);
  if (message == WM_NCDESTROY) {
    if (watched_frame == window)
      watched_frame = NULL;
    RemoveWindowSubclass(window, frame_proc, id);
  }
  LRESULT result = DefSubclassProc(window, message, wp, lp);
  if (message == WM_INITMENUPOPUP)
    EnableMenuItem((HMENU)wp, RotateMenuCommand, MF_BYCOMMAND | MF_ENABLED);
  return result;
}

static void watch_frame(HWND frame) {
  if (!frame || frame == watched_frame)
    return;
  WCHAR name[32];
  if (GetClassNameW(frame, name, ARRAYSIZE(name)) &&
      !lstrcmpW(name, L"DrawFrameWnd") && GetMenu(frame) &&
      SetWindowSubclass(frame, frame_proc, FrameSubclass, 0)) {
    watched_frame = frame;
    ensure_rotation_menu(frame);
  }
}

static void watch_canvas(HWND canvas) {
  if (!canvas || watched_canvas == canvas)
    return;
  if (!SetWindowSubclass(canvas, canvas_proc, CanvasSubclass, 0))
    return;
  watched_canvas = canvas;
  watch_frame(GetAncestor(canvas, GA_ROOT));
}

static void queue_refresh(HWND canvas) {
  if (canvas) {
    watch_canvas(canvas);
    PostMessageW(canvas, refresh_message, 0, 0);
  }
}

static UINT side_of_modifier(UINT key, LPARAM details) {
  BOOL extended = (details & (1L << 24)) != 0;
  switch (key) {
    case VK_CONTROL:
      return extended ? VK_RCONTROL : VK_LCONTROL;
    case VK_MENU:
      return extended ? VK_RMENU : VK_LMENU;
    case VK_SHIFT:
      return ((details >> 16) & 0xff) == 0x36 ? VK_RSHIFT : VK_LSHIFT;
    default:
      return key;
  }
}

static BOOL tracked_key(UINT key) {
  return key == VK_CONTROL || key == VK_SHIFT || key == VK_MENU ||
         key == VK_SPACE || (key >= VK_LSHIFT && key <= VK_RMENU) ||
         key == chord_key(trigger);
}

static void WINAPI keyboard_message(MSG* message) {
  if (!message ||
      (message->message != WM_KEYDOWN && message->message != WM_KEYUP &&
       message->message != WM_SYSKEYDOWN && message->message != WM_SYSKEYUP))
    return;
  UINT key = (UINT)message->wParam;
  if (key >= ARRAYSIZE(posted_keys))
    return;
  BOOL up = message->message == WM_KEYUP || message->message == WM_SYSKEYUP;
  BOOL repeat = (message->lParam & (1L << 30)) != 0;
  if (tracked_key(key))
    posted_keys[side_of_modifier(key, message->lParam)] = !up;
  if (capture_assignment_message(message, key, up, repeat))
    return;
  if (!tracked_key(key) && key != reserved_key)
    return;
  if (key == reserved_key) {
    if (up || repeat)
      message->message = WM_NULL;
    if (up || !repeat)
      reserved_key = 0;
  }
  HWND canvas;
  BYTE* view = active_view(&canvas);
  if (!view)
    return;
  HWND focus = GetFocus();
  BOOL canvas_focus = focus == canvas || IsChild(canvas, focus);
  BOOL over_canvas = pointer_over(canvas);
  if (key == chord_key(trigger) && !up && !repeat && canvas_focus &&
      over_canvas && chord_down() && !GetCapture() &&
      rotation_source(selected_tool(((GetTool)(image + ViewManager))(view)))) {
    reserved_key = key;
    message->message = WM_NULL;
  }
  if (canvas_focus || over_canvas ||
      (cursor_window == canvas && cursor_was_rotating))
    queue_refresh(canvas);
}

static LRESULT CALLBACK keyboard_hook(int code, WPARAM operation,
                                      LPARAM param) {
  // Stylos also has a private PeekMessage loop during a drag.
  if (code == HC_ACTION && (operation & PM_REMOVE))
    keyboard_message((MSG*)param);
  return CallNextHookEx(NULL, code, operation, param);
}

static void WINAPI app_message(MSG* message) {
  if (!message)
    return;
  if (!watched_frame && message->hwnd)
    watch_frame(GetAncestor(message->hwnd, GA_ROOTOWNER));
  restore_native_shortcut();
  if (!keyboard_hook_installed)
    keyboard_message(message);
}

static BYTE* __fastcall resolve_canvas_tool(BYTE* view, BYTE** table) {
  GetTool original = (GetTool)table[0x90 / 4];
  pending_rotation_view = NULL;
  pending_rotate = NULL;
  if (original != (GetTool)(image + ViewTool) ||
      table[0x94 / 4] != image + ViewManager)
    return original(view);
  BYTE* manager = ((GetTool)(image + ViewManager))(view);
  BOOL rotating;
  BYTE* tool = effective_tool(view, original, manager, selected_tool(manager),
                              &rotating);
  if (rotating) {
    pending_rotation_view = view;
    pending_rotate = tool;
  }
  return tool;
}

static void __fastcall start_canvas_drag(BYTE* view, void* unused, BYTE* tool,
                                         int left, DWORD flags, int mode) {
  (void)unused;
  BOOL previous = free_rotation;
  BOOL rotating = view == pending_rotation_view && tool == pending_rotate;
  HWND canvas = rotating || cursor_was_rotating ? canvas_window(view) : NULL;
  free_rotation = rotating && (current_modifiers() & ModShift);
  pending_rotation_view = NULL;
  pending_rotate = NULL;
  if (rotating)
    hide_pen_cursor(selected_tool(((GetTool)(image + ViewManager))(view)));
  ((DragTool)(image + StartDrag))(view, tool, left, flags, mode);
  free_rotation = previous;
  if (canvas && IsWindow(canvas) &&
      (rotating || (cursor_window == canvas && cursor_was_rotating))) {
    cursor_window = canvas;
    cursor_tool = NULL;
    cursor_was_rotating = TRUE;
    queue_refresh(canvas);
  }
}

static int __cdecl read_rotation_shift(int key) {
  KeyQuery original = *(KeyQuery*)(image + NativeKeyDown);
  return free_rotation ? 0 : original(key);
}

static void native_hover(BYTE* tool, BYTE* view, const StylosPacket* packet) {
  ((HoverTool)pointer_at(pointer_at(tool, 0), 0x38))(tool, view, packet);
}

static BOOL can_start_eraser(void) {
  return !GetCapture() && !key_down(VK_LBUTTON) && !key_down(VK_MENU) &&
         !key_down(VK_SPACE);
}

static int __fastcall read_canvas_hover(BYTE* view, void* unused,
                                        StylosPacket* packet, int count,
                                        BYTE* tool, int flags) {
  (void)unused;
  ReadHoverPacket read = (ReadHoverPacket)(image + ReadHover);
  int result = read(view, packet, count, tool, flags);
  BOOL rotating = pending_rotation_view == view && pending_rotate == tool;
  if (count != 1 || !can_start_eraser() || !(idle_shape(tool) || rotating) ||
      pointer_at(pointer_at(view, 0), 0x94) != image + ViewManager)
    return result;
  BYTE* manager = ((GetTool)(image + ViewManager))(view);
  BYTE* selected = selected_tool(manager);
  if (rotating && tool_id(selected) != Pen && !idle_shape(selected))
    return result;

  // Line, curve and rotate opt out of native tablet hover. Ask the same
  // canvas reader with the pen as its eligibility argument. Forward only
  // an eraser packet so ordinary shape hover keeps its original input.
  BYTE* pen = lookup(manager, Pen);
  StylosPacket input;
  if (pen && pointer_at(pen, 0) == image + PenVtable &&
      read(view, &input, 1, pen, flags) > 0 && input.kind == 3) {
    *packet = input;
    return 1;
  }
  return result;
}

// The canvas has already decoded the WinTab packet when it calls tool hover.
void __fastcall handle_canvas_hover(BYTE* tool, void* unused, BYTE* view,
                                    const StylosPacket* packet) {
  (void)unused;
  HWND canvas = canvas_window(view);
  if (!canvas || pointer_at(pointer_at(view, 0), 0x94) != image + ViewManager) {
    native_hover(tool, view, packet);
    return;
  }
  watch_canvas(canvas);
  BYTE* manager = ((GetTool)(image + ViewManager))(view);
  BYTE* selected = selected_tool(manager);
  BOOL rotating = pending_rotation_view == view && pending_rotate == tool;
  BOOL eraser_signal = packet->kind == 3;
  if (eraser_signal && rotating &&
      (tool_id(selected) == Pen || idle_shape(selected))) {
    tool = selected;
    rotating = FALSE;
  }
  if (eraser_signal && tool == selected && idle_shape(selected) &&
      can_start_eraser()) {
    BYTE* eraser = lookup(manager, Eraser);
    if (eraser && pointer_at(eraser, 0) == image + EraserVtable &&
        ((SwitchToEraser)(image + TemporaryEraser))(eraser, selected)) {
      draw_cursor(canvas, view, eraser, packet, FALSE);
      return;
    }
  }
  BOOL leaving_eraser = temporary_eraser(tool) && !eraser_signal;
  if (rotating)
    hide_pen_cursor(selected);
  if ((rotating || (cursor_window == canvas && cursor_was_rotating)) &&
      (cursor_window != canvas || cursor_tool != tool))
    *(DWORD*)(tool + CursorMode) = UINT32_MAX;
  native_hover(tool, view, packet);
  BYTE* after = selected_tool(manager);
  if (after && after != selected &&
      (temporary_eraser(after) || leaving_eraser)) {
    draw_cursor(canvas, view, after, packet, FALSE);
    queue_refresh(canvas);
  } else {
    // Some tool hover methods skip their cursor pass while a modifier is down.
    // WinTab supplies the authoritative pen coordinates in this packet.
    UINT mask = modifier_manager->pressed();
    if (after == selected && !GetCapture() &&
        (rotating ||
         (mask && modifier_manager->resolve(view, mask) != ModNative))) {
      draw_cursor(canvas, view, tool, packet, rotating);
    } else {
      cursor_window = canvas;
      cursor_tool = tool;
      cursor_was_rotating = rotating;
    }
  }
}

typedef struct {
  BOOL chinese, japanese;
} Language;

typedef struct {
  int command;
  WORD key, modifiers;
} NativeBinding;

typedef struct {
  DWORD draft, pending;
  Language labels;
  HWND page, edit;
  BYTE* native_page;
  UINT held_key;
  BOOL editing, native_assignment;
  BOOL space_hint;
} ShortcutDraft;

static ShortcutDraft* shortcut_draft;

static void binding_name(WCHAR* result, int length, DWORD binding,
                         Language labels) {
  if (!binding) {
    lstrcpynW(result,
              labels.chinese    ? L"关闭"
              : labels.japanese ? L"オフ"
                                : L"Off",
              length);
    return;
  }
  UINT key = chord_key(binding), mods = chord_modifiers(binding);
  WCHAR name[48] = L"";
  if (key == VK_SPACE) {
    lstrcpynW(name, labels.chinese ? L"空格" : L"Space", ARRAYSIZE(name));
  } else if (key >= VK_F1 && key <= VK_F24) {
    swprintf(name, ARRAYSIZE(name), L"F%u", key - VK_F1 + 1);
  } else if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
    name[0] = (WCHAR)key;
  } else if (key) {
    UINT scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
    LONG bits = (LONG)((scan & 0xff) << 16);
    if ((scan & 0xff00) == 0xe000)
      bits |= 1L << 24;
    if (!GetKeyNameTextW(bits, name, ARRAYSIZE(name)))
      swprintf(name, ARRAYSIZE(name), L"0x%02X", key);
  }
  swprintf(
      result, length, L"%ls%ls%ls%ls",
      mods & ModCtrl
          ? (key || (mods & (ModShift | ModAlt)) ? L"Ctrl + " : L"Ctrl")
          : L"",
      mods & ModShift ? (key || (mods & ModAlt) ? L"Shift + " : L"Shift") : L"",
      mods & ModAlt ? (key ? L"Alt + " : L"Alt") : L"", name);
}

static UINT modifier_bit(UINT key) {
  switch (key) {
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
      return ModCtrl;
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
      return ModShift;
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
      return ModAlt;
    default:
      return 0;
  }
}

static BOOL save_binding(HWND dialog, Language labels, DWORD value) {
  if (value == trigger)
    return TRUE;
  if (!valid_binding(value) || space_reserved(value))
    return FALSE;
  if (RegSetKeyValueW(HKEY_CURRENT_USER, settings_key, settings_value,
                      REG_DWORD, &value, sizeof(value)) != ERROR_SUCCESS) {
    MessageBoxW(dialog,
                labels.chinese ? L"无法保存旋转快捷键。"
                               : L"Could not save the hold-to-rotate shortcut.",
                L"Stylos Hold to Rotate", MB_OK | MB_ICONERROR);
    return FALSE;
  }
  trigger = value;
  return TRUE;
}

static HMENU rotation_menu(HMENU parent) {
  for (int i = 0; i < GetMenuItemCount(parent); ++i) {
    if (GetMenuItemID(parent, i) == NativeRotate90)
      return parent;
    HMENU child = GetSubMenu(parent, i);
    if (child) {
      HMENU menu = rotation_menu(child);
      if (menu)
        return menu;
    }
  }
  return NULL;
}

static Language menu_language(HMENU menu) {
  WCHAR text[96] = L"";
  GetMenuStringW(menu, NativeRotate90, text, ARRAYSIZE(text), MF_BYCOMMAND);
  Language labels = {.chinese = wcsstr(text, L"旋转") || wcsstr(text, L"旋轉")};
  if (!labels.chinese)
    labels.japanese = wcsstr(text, L"回転") != NULL;
  return labels;
}

static void ensure_rotation_menu(HWND frame) {
  if (shared_keys) {
    if (!shortcut_registered)
      shortcut_registered = shared_keys->link(RotateMenuCommand, shortcut_name);
    return;
  }
  if (!frame)
    return;
  HMENU menu = rotation_menu(GetMenu(frame));
  if (!menu)
    return;
  if (!shortcut_registered &&
      pointer_at(image, ShortcutLink) == image + LinkVtable) {
    typedef void(__thiscall * RegisterShortcut)(BYTE*, int, const char*);
    ((RegisterShortcut)(image + LinkCommand))(image + ShortcutLink,
                                              RotateMenuCommand, shortcut_name);
    shortcut_registered = TRUE;
  }
  if (GetMenuState(menu, RotateMenuCommand, MF_BYCOMMAND) == (UINT)-1) {
    Language l = menu_language(menu);
    const WCHAR* label = l.chinese    ? L"按住旋转画布…"
                         : l.japanese ? L"押しながらキャンバス回転…"
                                      : L"Hold to rotate canvas…";
    InsertMenuW(menu, GetMenuItemCount(menu), MF_BYPOSITION | MF_STRING,
                RotateMenuCommand, label);
  }
}

static BOOL selecting_rotation(HWND page) {
  HWND list = GetDlgItem(page, NativeCommands);
  LRESULT selection = SendMessageW(list, LB_GETCURSEL, 0, 0);
  return selection != LB_ERR &&
         SendMessageW(list, LB_GETITEMDATA, selection, 0) == RotateMenuCommand;
}

static DWORD decode_native_binding(WORD key, WORD modifiers) {
  if (!key || modifiers > 7)
    return TriggerOff;
  UINT vk = ((WORD(__cdecl*)(UINT))(image + KeyToVirtual))(key);
  DWORD binding = chord(vk, modifiers);
  return vk && valid_binding(binding) ? binding : TriggerOff;
}

static WORD encode_native_key(DWORD binding) {
  UINT vk = chord_key(binding);
  if (!vk)
    return 0;
  WORD key = ((WORD(__cdecl*)(UINT))(image + VirtualToKey))(vk);
  return decode_native_binding(key, chord_modifiers(binding)) == binding ? key
                                                                         : 0;
}

static BOOL read_saved_native_key(NativeBinding* entry) {
  static const WCHAR suffix[] =
      L"\\CELSYS\\RETAS STUDIO\\Stylos\\2.0\\Preference\\shortcut.rac";
  WCHAR path[MAX_PATH];
  DWORD length = GetEnvironmentVariableW(L"APPDATA", path, ARRAYSIZE(path));
  if (!length || length >= ARRAYSIZE(path) - ARRAYSIZE(suffix))
    return FALSE;
  wcscat(path, suffix);
  HANDLE file =
      CreateFileW(path, GENERIC_READ,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (file == INVALID_HANDLE_VALUE)
    return FALSE;
  DWORD size = GetFileSize(file, NULL), got;
  BYTE* data = size >= 22 && size <= 1024 * 1024
                   ? HeapAlloc(GetProcessHeap(), 0, size)
                   : NULL;
  BOOL found = FALSE;
  if (data && ReadFile(file, data, size, &got, NULL) && got == size &&
      !memcmp(data, "CARC", 4) && !memcmp(data + 10, "SLTS", 4)) {
    DWORD payload;
    memcpy(&payload, data + 14, sizeof(payload));
    if (payload >= 4 && payload <= size - 18) {
      DWORD end = 18 + payload;
      for (DWORD offset = 22; end - offset >= 10;) {
        DWORD bytes;
        WORD name_length;
        memcpy(&bytes, data + offset, sizeof(bytes));
        memcpy(&name_length, data + offset + 4, sizeof(name_length));
        if (bytes != name_length + 6u || bytes > end - offset - 4)
          break;
        if (name_length == sizeof(shortcut_name) - 1 &&
            !memcmp(data + offset + 6, shortcut_name, name_length)) {
          memcpy(&entry->key, data + offset + 6 + name_length,
                 sizeof(entry->key));
          memcpy(&entry->modifiers, data + offset + 8 + name_length,
                 sizeof(entry->modifiers));
          found = TRUE;
          break;
        }
        offset += 4 + bytes;
      }
    }
  }
  if (data)
    HeapFree(GetProcessHeap(), 0, data);
  CloseHandle(file);
  return found;
}

static const NativeBinding* find_native_binding(BYTE* settings) {
  typedef const NativeBinding*(__thiscall * FindBinding)(BYTE*, int);
  return ((FindBinding)(image + FindNativeBinding))(settings,
                                                    RotateMenuCommand);
}

static void restore_native_shortcut(void) {
  static BOOL restored;
  if (!shortcut_registered || restored)
    return;
  BYTE* app = pointer_at(image, Application);
  BYTE* settings = app ? pointer_at(app, AppShortcutSettings) : NULL;
  if (!settings || !pointer_at(app, AppTools) ||
      pointer_at(settings, 0) != image + ShortcutSettingsVtable)
    return;
  restored = TRUE;
  const NativeBinding* entry = find_native_binding(settings);
  NativeBinding saved = {RotateMenuCommand, 0, 0};
  DWORD binding = !entry && read_saved_native_key(&saved)
                      ? decode_native_binding(saved.key, saved.modifiers)
                      : TriggerOff;
  if (binding) {
    typedef const NativeBinding*(__thiscall * FindConflict)(BYTE*, WORD, WORD);
    BOOL available =
        checked_keys
            ? checked_keys->query(RETAS_KEYS_LIVE, RotateMenuCommand,
                                  binding & 0x7ff, NULL) == RETAS_KEY_FREE
            : !((FindConflict)(image + FindNativeConflict))(
                  settings, (WORD)chord_key(binding), saved.modifiers);
    if (available) {
      typedef void(__thiscall * AddBinding)(BYTE*, int, WORD, WORD);
      typedef void(__thiscall * RefreshBindings)(BYTE*);
      ((AddBinding)(image + AddNativeBinding))(settings, saved.command,
                                               saved.key, saved.modifiers);
      ((RefreshBindings)(image + RefreshNativeBindings))(settings);
      entry = find_native_binding(settings);
    }
  }
  if (entry)
    trigger = decode_native_binding(entry->key, entry->modifiers);
}

static BYTE* native_shortcut_settings(const ShortcutDraft* draft) {
  BYTE* owner = pointer_at(draft->native_page, MenuDraftOwner);
  BYTE* settings = owner ? pointer_at(owner, DraftShortcutSettings) : NULL;
  return settings && pointer_at(settings, 0) == image + ShortcutSettingsVtable
             ? settings
             : NULL;
}

static DWORD native_draft_binding(const ShortcutDraft* draft) {
  BYTE* settings = native_shortcut_settings(draft);
  if (!settings)
    return TriggerOff;
  const NativeBinding* entry = find_native_binding(settings);
  return entry ? decode_native_binding(entry->key, entry->modifiers)
               : TriggerOff;
}

static void write_native_candidate(ShortcutDraft* draft, WORD key,
                                   WORD modifiers) {
  *(WORD*)(draft->native_page + MenuNewKey) = key;
  *(WORD*)(draft->native_page + MenuNewModifiers) = modifiers;
}

static void show_menu_page(ShortcutDraft* draft) {
  HWND page = draft->page;
  if (!selecting_rotation(page))
    return;
  draft->editing = TRUE;
  WCHAR name[80];
  if (!draft->native_assignment) {
    binding_name(name, ARRAYSIZE(name), draft->draft, draft->labels);
    SetDlgItemTextW(page, NativeCurrent, draft->draft ? name : L"");
  }
  WORD native_key = *(const WORD*)(draft->native_page + MenuNewKey);
  WORD native_modifiers = *(const WORD*)(draft->native_page + MenuNewModifiers);
  if (draft->pending &&
      decode_native_binding(native_key, native_modifiers) != draft->pending) {
    binding_name(name, ARRAYSIZE(name), draft->pending, draft->labels);
    SetWindowTextW(draft->edit, name);
  }
  BOOL locked = space_reserved(draft->pending);
  if (locked || draft->space_hint) {
    HWND hint = GetDlgItem(page, NativeConflict);
    const WCHAR* label = draft->labels.chinese    ? L"空格已用于拖动画布。"
                         : draft->labels.japanese ? L"Space は手のひら用です。"
                                                  : L"Space pans the canvas.";
    if (locked) {
      SetWindowTextW(hint, label);
      ShowWindow(hint, SW_SHOWNA);
    } else {
      WCHAR current[64];
      if (GetWindowTextW(hint, current, ARRAYSIZE(current)) &&
          !lstrcmpW(current, label)) {
        SetWindowTextW(hint, L"");
        ShowWindow(hint, SW_HIDE);
      }
    }
    draft->space_hint = locked;
  }
  EnableWindow(GetDlgItem(page, NativeAssign), draft->pending && !locked);
  EnableWindow(GetDlgItem(page, NativeClear), draft->draft != TriggerOff);
}

static BOOL capture_assignment_message(const MSG* message, UINT key, BOOL up,
                                       BOOL repeat) {
  ShortcutDraft* draft = shortcut_draft;
  if (!draft || !draft->edit || GetFocus() != draft->edit ||
      message->hwnd != draft->edit || !selecting_rotation(draft->page))
    return FALSE;
  if (up) {
    if (key == draft->held_key)
      draft->held_key = 0;
    if (draft->pending)
      PostMessageW(draft->page, refresh_message, NativeNew, 0);
    return TRUE;
  }
  UINT bit = modifier_bit(key), modifiers = current_modifiers() | bit;
  if (!bit && !recordable_key(key, modifiers))
    return TRUE;
  if (!bit)
    draft->held_key = key;
  DWORD candidate = chord(bit ? draft->held_key : key, modifiers);
  if (!repeat && valid_binding(candidate)) {
    draft->pending = candidate;
    // Stylos handles the input first, including its usual conflict preview.
    PostMessageW(draft->page, refresh_message, NativeNew, 0);
  }
  return TRUE;
}

static void assign_preset(HWND edit, LPARAM position, ShortcutDraft* draft) {
  HMENU menu = CreatePopupMenu();
  if (!menu)
    return;
  AppendMenuW(menu, MF_STRING, 1, L"Ctrl");
  AppendMenuW(menu, MF_STRING, 2, L"Ctrl + Shift");
  AppendMenuW(menu, MF_STRING, 3,
              draft->labels.chinese ? L"Ctrl + 空格" : L"Ctrl + Space");
  POINT point = {(SHORT)LOWORD(position), (SHORT)HIWORD(position)};
  if (point.x == -1 && point.y == -1) {
    RECT rect;
    GetWindowRect(edit, &rect);
    point = (POINT){rect.left, rect.bottom};
  }
  UINT choice =
      TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                     point.x, point.y, 0, draft->page, NULL);
  DestroyMenu(menu);
  if (choice) {
    draft->pending = choice == 3
                         ? chord(VK_SPACE, ModCtrl)
                         : chord(0, choice == 2 ? ModCtrl | ModShift : ModCtrl);
    show_menu_page(draft);
  }
}

static LRESULT CALLBACK new_assignment_proc(HWND edit, UINT message, WPARAM wp,
                                            LPARAM lp, UINT_PTR id,
                                            DWORD_PTR data) {
  ShortcutDraft* draft = (ShortcutDraft*)data;
  if (message == WM_CONTEXTMENU && selecting_rotation(draft->page)) {
    assign_preset(edit, lp, draft);
    return 0;
  }
  if (message == WM_KILLFOCUS)
    draft->held_key = 0;
  if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN ||
      message == WM_KEYUP || message == WM_SYSKEYUP) {
    BOOL up = message == WM_KEYUP || message == WM_SYSKEYUP;
    UINT key = (UINT)wp;
    if (key < ARRAYSIZE(posted_keys) && tracked_key(key))
      posted_keys[side_of_modifier(key, lp)] = !up;
    const MSG input = {.hwnd = edit,
                       .message = message,
                       .wParam = wp,
                       .lParam = lp};
    capture_assignment_message(&input, key, up, (lp & (1L << 30)) != 0);
  }
  if (message == WM_NCDESTROY) {
    draft->edit = NULL;
    RemoveWindowSubclass(edit, new_assignment_proc, id);
  }
  return DefSubclassProc(edit, message, wp, lp);
}

static void reconcile_native_draft(ShortcutDraft* draft) {
  DWORD native = native_draft_binding(draft);
  if (native || draft->native_assignment) {
    draft->draft = native;
    draft->native_assignment = native != TriggerOff;
  }
}

static void clear_candidate(ShortcutDraft* draft) {
  draft->pending = TriggerOff;
  draft->held_key = 0;
  write_native_candidate(draft, 0, 0);
  SetWindowTextW(draft->edit, L"");
}

static LRESULT CALLBACK menu_page_proc(HWND page, UINT message, WPARAM wp,
                                       LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  ShortcutDraft* draft = (ShortcutDraft*)data;
  if (message == refresh_message && wp == NativeNew) {
    show_menu_page(draft);
    return 0;
  }
  if (message == WM_COMMAND) {
    UINT control = LOWORD(wp), notification = HIWORD(wp);
    if (selecting_rotation(page) && notification == BN_CLICKED) {
      if (control == NativeAssign) {
        DWORD pending = draft->pending;
        if (!pending || space_reserved(pending))
          return 0;
        WORD key = encode_native_key(pending);
        if (key && native_shortcut_settings(draft)) {
          write_native_candidate(draft, key, chord_modifiers(pending));
          LRESULT result = DefSubclassProc(page, message, wp, lp);
          reconcile_native_draft(draft);
          if (draft->draft == pending)
            clear_candidate(draft);
          show_menu_page(draft);
          return result;
        }
        // Stylos needs a primary key in its command table. Modifier-only
        // holds and keys outside its key table use the same inline field.
        if (native_draft_binding(draft))
          DefSubclassProc(page, WM_COMMAND, MAKEWPARAM(NativeClear, BN_CLICKED),
                          (LPARAM)GetDlgItem(page, NativeClear));
        draft->native_assignment = FALSE;
        draft->draft = pending;
        clear_candidate(draft);
        show_menu_page(draft);
        return 0;
      }
      if (control == NativeClear) {
        LRESULT result = DefSubclassProc(page, message, wp, lp);
        draft->draft = TriggerOff;
        draft->native_assignment = FALSE;
        clear_candidate(draft);
        show_menu_page(draft);
        return result;
      }
      if (control == NativeClearAll) {
        LRESULT result = DefSubclassProc(page, message, wp, lp);
        reconcile_native_draft(draft);
        show_menu_page(draft);
        return result;
      }
    }
    if (control == NativeCommands || control == NativeCategories) {
      if (draft->editing) {
        clear_candidate(draft);
        draft->editing = FALSE;
      }
      LRESULT result = DefSubclassProc(page, message, wp, lp);
      reconcile_native_draft(draft);
      show_menu_page(draft);
      return result;
    }
  }
  if (message == WM_NCDESTROY) {
    draft->page = NULL;
    RemoveWindowSubclass(page, menu_page_proc, id);
  }
  return DefSubclassProc(page, message, wp, lp);
}

static LRESULT CALLBACK shortcut_proc(HWND dialog, UINT message, WPARAM wp,
                                      LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  ShortcutDraft* draft = (ShortcutDraft*)data;
  if (message == WM_COMMAND && LOWORD(wp) == IDOK && HIWORD(wp) == BN_CLICKED) {
    reconcile_native_draft(draft);
    if (!save_binding(dialog, draft->labels, draft->draft))
      return 0;
  }
  if (message == WM_NCDESTROY) {
    if (draft->edit)
      RemoveWindowSubclass(draft->edit, new_assignment_proc,
                           NewAssignmentSubclass);
    if (draft->page)
      RemoveWindowSubclass(draft->page, menu_page_proc, MenuPageSubclass);
    if (shortcut_draft == draft)
      shortcut_draft = NULL;
    RemoveWindowSubclass(dialog, shortcut_proc, id);
    HeapFree(GetProcessHeap(), 0, draft);
  }
  return DefSubclassProc(dialog, message, wp, lp);
}

static void add_menu_settings(HWND dialog, BYTE* object, Language labels) {
  HWND page = (HWND)pointer_at(object, 4);
  HWND edit = page ? GetDlgItem(page, NativeNew) : NULL;
  if (!edit || !GetDlgItem(page, NativeCommands))
    return;
  ShortcutDraft* draft =
      HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*draft));
  if (!draft)
    return;
  *draft = (ShortcutDraft){.draft = trigger,
                           .labels = labels,
                           .page = page,
                           .edit = edit,
                           .native_page = object};
  if (!SetWindowSubclass(dialog, shortcut_proc, SettingsSubclass,
                         (DWORD_PTR)draft) ||
      !SetWindowSubclass(page, menu_page_proc, MenuPageSubclass,
                         (DWORD_PTR)draft) ||
      !SetWindowSubclass(edit, new_assignment_proc, NewAssignmentSubclass,
                         (DWORD_PTR)draft)) {
    RemoveWindowSubclass(page, menu_page_proc, MenuPageSubclass);
    RemoveWindowSubclass(dialog, shortcut_proc, SettingsSubclass);
    HeapFree(GetProcessHeap(), 0, draft);
    return;
  }
  reconcile_native_draft(draft);
  shortcut_draft = draft;
}

static int __fastcall init_shortcut_dialog(BYTE* dialog_object) {
  HWND dialog = (HWND)pointer_at(dialog_object, 4);
  HWND frame = dialog ? GetAncestor(dialog, GA_ROOTOWNER) : watched_frame;
  if (GetMenu(watched_frame))
    frame = watched_frame;
  ensure_rotation_menu(frame);
  int result = ((InitDialog)(image + ShortcutInit))(dialog_object);
  dialog = (HWND)pointer_at(dialog_object, 4);
  if (dialog)
    add_menu_settings(dialog, dialog_object + ShortcutMenuObject,
                      menu_language(rotation_menu(GetMenu(frame))));
  return result;
}

void hover_call(void);

typedef struct {
  DWORD rva;
  unsigned length;
  BYTE expected[6];
  const void* target;
  BOOL pointer;
} Patch;

static BOOL install_hooks(void) {
  const Patch patches[] = {
      {0x6a726, 6, {0xff, 0x92, 0x90, 0, 0, 0}, resolve_canvas_tool, FALSE},
      {0x6aae9, 6, {0xff, 0x92, 0x90, 0, 0, 0}, resolve_canvas_tool, FALSE},
      {0x6a73c, 5, {0xe8, 0x9f, 0xfa, 0xff, 0xff}, start_canvas_drag, FALSE},
      {0x6ab01, 5, {0xe8, 0x4a, 0xe3, 0xfe, 0xff}, read_canvas_hover, FALSE},
      {0x6ab2e, 5, {0x8b, 0xce, 0xff, 0x50, 0x38}, hover_call, FALSE},
      {0x155aac,
       6,
       {0xff, 0x15, 0x60, 0x02, 0x9d, 0},
       read_rotation_shift,
       FALSE},
      {0x5f3258, 4, {0x60, 0xa9, 0x70, 0}, init_shortcut_dialog, TRUE},
  };
  const BYTE manager_prolog[] = {0xe8, 0xcb, 0x3d, 0xfc, 0xff, 0x8b,
                                 0x80, 0x98, 0,    0,    0,    0xc3};
  const BYTE eraser_handoff[] = {0x8b, 0x44, 0x24, 0x04, 0x89,
                                 0x81, 0x6c, 0x04, 0,    0};
  const BYTE brush_prolog[] = {0x55, 0x8b, 0xec, 0x6a, 0xff,
                               0x68, 0xc0, 0x05, 0x77, 0};
  const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)image;
  if (image != (BYTE*)0x400000 || dos->e_magic != IMAGE_DOS_SIGNATURE ||
      dos->e_lfanew < (LONG)sizeof(*dos) || dos->e_lfanew > 4096)
    return FALSE;
  const IMAGE_NT_HEADERS32* nt =
      (const IMAGE_NT_HEADERS32*)(image + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
      nt->FileHeader.TimeDateStamp != 0x512adba1 ||
      nt->OptionalHeader.SizeOfImage < Application + sizeof(void*) ||
      memcmp(image + ViewManager, manager_prolog, sizeof(manager_prolog)) ||
      memcmp(image + HideBrushCursor, brush_prolog, sizeof(brush_prolog)) ||
      memcmp(image + TemporaryEraser, eraser_handoff, sizeof(eraser_handoff)))
    return FALSE;
  unsigned sites = ARRAYSIZE(patches) - (shared_keys ? 1 : 0);
  for (unsigned i = 0; i < sites; ++i) {
    const Patch* patch = &patches[i];
    if (memcmp(image + patch->rva, patch->expected, patch->length))
      return FALSE;
  }

  // Acquire access to every site before changing any of them. Restore in
  // reverse order so sites on the same page keep its original protection.
  DWORD protections[ARRAYSIZE(patches)], ignored;
  unsigned opened = 0;
  while (opened < sites) {
    const Patch* patch = &patches[opened];
    if (!VirtualProtect(image + patch->rva, patch->length,
                        PAGE_EXECUTE_READWRITE, &protections[opened]))
      break;
    ++opened;
  }
  BOOL installed = opened == sites;
  if (installed) {
    for (unsigned i = 0; i < sites; ++i) {
      const Patch* patch = &patches[i];
      BYTE* site = image + patch->rva;
      uint32_t target = (uint32_t)(uintptr_t)patch->target;
      if (patch->pointer) {
        memcpy(site, &target, sizeof(target));
      } else {
        uint32_t relative = target - (uint32_t)(uintptr_t)(site + 5);
        site[0] = 0xe8;
        memcpy(site + 1, &relative, sizeof(relative));
        if (patch->length == 6)
          site[5] = 0x90;
      }
      FlushInstructionCache(GetCurrentProcess(), site, patch->length);
    }
  }
  while (opened) {
    --opened;
    const Patch* patch = &patches[opened];
    VirtualProtect(image + patch->rva, patch->length, protections[opened],
                   &ignored);
  }
  return installed;
}

static DWORD WINAPI read_rotation_key(void) {
  return chord_key(trigger) && !space_reserved(trigger) ? trigger & 0x7ff : 0;
}
static BOOL WINAPI valid_rotation_key(DWORD value) {
  DWORD saved = value ? ChordFlag | value : 0;
  return (!value || chord_key(saved)) &&
         valid_binding(saved) && !space_reserved(saved);
}
static BOOL WINAPI save_rotation_key(DWORD value) {
  return save_binding(watched_frame, (Language){.chinese = TRUE},
                      value ? ChordFlag | value : 0);
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->abi != RETAS_PLUGIN_ABI || plugin->size < sizeof(*plugin))
    return FALSE;
  image = (BYTE*)GetModuleHandleW(NULL);
  modifier_manager = host->service(RETAS_MODIFIERS);
  space_modifier = (RetasSpaceEnabled)host->service(RETAS_SPACE_MODIFIER);
  if (!modifier_manager)
    return FALSE;
  refresh_message =
      RegisterWindowMessageW(L"RETAS Stylos Hold Rotate Refresh Cursor");
  checked_keys = host->service(RETAS_SHORTCUT_SERVICE_V2);
  shared_keys = checked_keys ? &checked_keys->registration
                             : host->service(RETAS_SHORTCUT_SERVICE);
  const RetasToolShortcut tool = {RotateMenuCommand, L"快速旋转",
                                  read_rotation_key, valid_rotation_key,
                                  save_rotation_key, 0};
  if (shared_keys && !shared_keys->tool(&tool))
    return FALSE;
  if (!image || !refresh_message || !install_hooks())
    return FALSE;
  load_trigger();
  keyboard_hook_installed =
      SetWindowsHookExW(WH_GETMESSAGE, keyboard_hook, NULL,
                        GetCurrentThreadId()) != NULL;
  plugin->message = app_message;
  modifier_manager->available(ModRotate);
  return TRUE;
}
