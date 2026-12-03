// A disposable integration-test plugin. Set RETAS_CEL_QA to an output file
// and open A0017.dga from a disposable sequence with A0008 missing.
#define UNICODE
#include <stdint.h>
#include <stdio.h>

#include "../../retas-devkit/cel_canvas.h"
#include "../../retas-devkit/modifiers.h"
#include "../../retas-devkit/plugin.h"
#include "../../stylos/canvas-light-table/light_table.h"
#include <commctrl.h>
static const RetasCanvasLightTable* light;
static const RetasShortcutsV2* test_keys;
static BOOL original_light_visibility;
static RetasInspectionModifiers held_mask;
static const RetasCelCanvas* api;
static HWND frame;
static WCHAR log_path[MAX_PATH], first[MAX_PATH], other[MAX_PATH];
static int stage, tries;
static DWORD previous_canvas, closing;
static BYTE saved_keys[256];
static int target_cursor;
static DWORD before_stroke;
static WCHAR focused[MAX_PATH];
static void record(const char*, int);
static UINT_PTR popup_timer;
static DWORD newest;
static BOOL paging_checked, numbers_checked, zero_checked;
static WCHAR ordinal_ten[MAX_PATH];
static WCHAR extended_ref[MAX_PATH];
static int original_zoom;
static BOOL browser_popup, film_popup;
static WCHAR second_ref[MAX_PATH];
static DWORD rendered_pixels(BYTE* surface) {
  if (!surface) {
    return 0;
  }
  DWORD hash = 2166136261u;
  HMODULE cmn = GetModuleHandleW(L"rcwCmn.dll");
  typedef void(CELCALL * Move)(void*, int, int);
  Move move = (Move)GetProcAddress(cmn, "?MoveCursor@RCVOffscreen@@QAEXHH@Z");
  ((void(CELCALL*)(void*, int, int, int))GetProcAddress(
      cmn, "?Lock@RCVOffscreen@@QAEXHHH@Z"))(surface, 0, 0, 0);
  int width = *(int*)(surface + 12), height = *(int*)(surface + 16);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; x += 256) {
      move(surface, x, y);
      const DWORD* line = *(DWORD**)(surface + 0x6c);
      for (int i = 0; i < min(256, width - x); ++i) {
        hash = (hash ^ (line ? line[i] : 0)) * 16777619u;
      }
    }
  }
  ((void(CELCALL*)(void*))GetProcAddress(cmn, "?Unlock@RCVOffscreen@@QAEXXZ"))(
      surface);
  ((void(CELCALL*)(void*, int))(*(void***)surface)[0])(surface, 1);
  return hash;
}
static DWORD source_pixels(DWORD id, const WCHAR* path) {
  return rendered_pixels(api->render(id, path));
}
static DWORD reopened_pixels(const WCHAR* filename) {
  NativePath path;
  if (!make_path(filename, &path)) {
    return 0;
  }
  BYTE* doc = ((void*(__cdecl*)(size_t))(image + 0x35ab0a))(0x380);
  if (doc) {
    doc = ((BYTE * (CELCALL*)(void*, int))(image + 0x3d0e0))(doc, 1);
  }
  DWORD hash = 0;
  if (doc && ((int(CELCALL*)(void*, NativePath*))(*(void***)doc)[0x4c / 4])(
                 doc, &path)) {
    struct {
      DWORD flags, pad;
      double sx, sy;
      DWORD options[3];
    } req = {1, 0, 1, 1};
    hash = rendered_pixels(
        ((void*(CELCALL*)(void*, void*))(image + 0x40a10))(doc, &req));
  }
  if (doc) {
    ((void(CELCALL*)(void*, int))(*(void***)doc)[0])(doc, 1);
  }
  path_destroy(&path);
  return hash;
}
static HWND film_window(void) {
  return FindWindowW(NULL, L"胶片图层");
}
static RECT film_rect(HWND w, int index) {
  BYTE* pal = (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA);
  RECT list = {0}, bounds[4] = {0}, parts[5] = {0};
  if (!pal) {
    return list;
  }
  ((void(CELCALL*)(void*, RECT*))(image + 0xd6170))(pal, &list);
  ((void(CELCALL*)(void*, RECT*, int))(image + 0xdaa70))(pal, bounds, 1);
  ((void(CELCALL*)(void*, RECT*, RECT*, int, int))(image + 0xd6d70))(
      pal, parts, bounds, 1, index);
  OffsetRect(parts, list.left, list.top);
  return parts[0];
}
static LPARAM film_position(HWND w, int x, int legacy_y) {
  RECT row = film_rect(w, legacy_y / 42);
  return MAKELPARAM(x,
                    row.top + MulDiv(legacy_y % 42, row.bottom - row.top, 42));
}
static void film_command(HWND w, int id, int event) {
  BYTE* pal = (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA);
  BYTE* ctrl = ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(pal, id);
  ((void(CELCALL*)(void*, void*, int, void*))(*(void***)pal)[0x78 / 4])(
      pal, ctrl, event, NULL);
}
static void click_film_button(HWND w, int id) {
  BYTE* pal = (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA);
  BYTE* ctrl = ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(pal, id);
  RECT rect = *(RECT*)(ctrl + 0x10);
  LPARAM point = MAKELPARAM((rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2);
  SendMessageW(w, WM_LBUTTONDOWN, MK_LBUTTON, point);
  SendMessageW(w, WM_LBUTTONUP, 0, point);
}
enum { WaitForColdReference = 110, WaitForWarmReference };
static LONGLONG drag_clock_us(void) {
  LARGE_INTEGER ticks, frequency;
  QueryPerformanceCounter(&ticks);
  QueryPerformanceFrequency(&frequency);
  return ticks.QuadPart / frequency.QuadPart * 1000000 +
         ticks.QuadPart % frequency.QuadPart * 1000000 / frequency.QuadPart;
}
static void drag_panel_row(HWND panel, int from, int to, BOOL cancel) {
  SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON,
               film_position(panel, 175, from));
  SendMessageW(panel, WM_MOUSEMOVE, MK_LBUTTON, film_position(panel, 175, to));
  if (cancel) {
    SendMessageW(panel, WM_KEYDOWN, VK_ESCAPE, 0);
  }
  SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, to));
}
static void CALLBACK close_popup(HWND w, UINT msg, UINT_PTR timer, DWORD now) {
  HWND popup = FindWindowW(L"#32768", NULL);
  if (!popup) {
    return;
  }
  HMENU menu = (HMENU)SendMessageW(popup, 0x1e1, 0, 0);
  if (!menu) {
    return;
  }
  KillTimer(NULL, popup_timer);
  if (film_popup) {
    record("native_film_display_menu",
           GetMenuItemCount(menu) > 8 &&
               GetMenuState(menu, 0x74a0, MF_BYCOMMAND) != (UINT)-1 &&
               GetMenuState(menu, 0x74a3, MF_BYCOMMAND) != (UINT)-1);
    EndMenu();
    return;
  }
  if (browser_popup) {
    BOOL found = FALSE;
    GUITHREADINFO gui = {.cbSize = sizeof(gui)};
    GetGUIThreadInfo(GetCurrentThreadId(), &gui);
    for (int i = 0; i < GetMenuItemCount(menu); ++i) {
      HMENU sub = GetSubMenu(menu, i);
      if (!sub || GetMenuItemID(sub, 0) != 0x7802) {
        continue;
      }
      if (gui.hwndMenuOwner) {
        SendMessageW(gui.hwndMenuOwner, WM_INITMENUPOPUP, (WPARAM)sub,
                     MAKELPARAM(i, 0));
      }
      found = GetMenuItemCount(sub) == 2;
      for (int j = 0; j < GetMenuItemCount(sub); ++j) {
        found &=
            !(GetMenuState(sub, j, MF_BYPOSITION) & (MF_GRAYED | MF_DISABLED));
      }
    }
    record("browser_can_target_both_canvases", found);
    EndMenu();
    return;
  }
  UINT flags = GetMenuState(menu, 0x650, MF_BYCOMMAND);
  record("native_popup_open", flags != (UINT)-1 && !(flags & MF_GRAYED));
  BOOL self_disabled = FALSE;
  for (int i = 0; i < GetMenuItemCount(menu); ++i) {
    HMENU sub = GetSubMenu(menu, i);
    if (sub && GetMenuItemID(sub, 0) >= 0x7802 &&
        GetMenuItemID(sub, 0) < 0x8000) {
      self_disabled = !!(GetMenuState(sub, 0, MF_BYPOSITION) & MF_GRAYED);
    }
  }
  record("no_self_append", self_disabled);
  EndMenu();
}
static void record(const char* label, int result) {
  FILE* f = _wfopen(log_path, L"a");
  if (f) {
    fprintf(f, "%s %d\n", label, result);
    fclose(f);
  }
}
// Preserve the native module and offset if a disposable host faults.
static LONG CALLBACK trace_fault(EXCEPTION_POINTERS* fault) {
  if (fault->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  WCHAR file[MAX_PATH];
  if (!GetEnvironmentVariableW(L"RETAS_CEL_QA_FAULT", file, MAX_PATH)) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  FILE* trace = _wfopen(file, L"a");
  if (!trace) {
    return EXCEPTION_CONTINUE_SEARCH;
  }
  MEMORY_BASIC_INFORMATION mem;
  CONTEXT* ctx = fault->ContextRecord;
  fprintf(
      trace,
      "stage %d fault %lx target %lx eip %lx regs %lx %lx %lx %lx %lx %lx\n",
      stage, fault->ExceptionRecord->ExceptionInformation[0],
      fault->ExceptionRecord->ExceptionInformation[1], ctx->Eip, ctx->Eax,
      ctx->Ebx, ctx->Ecx, ctx->Edx, ctx->Esi, ctx->Edi);
  DWORD* stack = (DWORD*)ctx->Esp;
  if (VirtualQuery(stack, &mem, sizeof(mem))) {
    size_t n = min(
        64,
        ((uintptr_t)mem.BaseAddress + mem.RegionSize - (uintptr_t)stack) / 4);
    for (size_t i = 0; i <= n; ++i) {
      DWORD pc = i ? stack[i - 1] : ctx->Eip;
      if (!VirtualQuery((void*)pc, &mem, sizeof(mem)) ||
          mem.Type != MEM_IMAGE ||
          !(mem.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) {
        continue;
      }
      char name[MAX_PATH] = {0};
      GetModuleFileNameA(mem.AllocationBase, name, MAX_PATH);
      char* base = strrchr(name, '\\');
      fprintf(trace, " %s+%lx", base ? base + 1 : name,
              pc - (DWORD)mem.AllocationBase);
    }
  }
  fprintf(trace, "\n");
  fclose(trace);
  return EXCEPTION_CONTINUE_SEARCH;
}
static BOOL CALLBACK get_frame(HWND w, LPARAM ignored) {
  WCHAR name[32];
  GetClassNameW(w, name, 32);
  if (!wcscmp(name, L"DrawFrameWnd")) {
    frame = w;
    return FALSE;
  }
  return TRUE;
}
static unsigned colored_pixels;
static DWORD canvas_pixels(HWND w) {
  BYTE* window = cel_window(w);
  BYTE* view = window ? *(BYTE**)(window + 0xa0) : NULL;
  BYTE* bitmap = view ? *(BYTE**)(view + 0x310) : NULL;
  if (!bitmap || *(int*)(bitmap + 24) != 32) {
    return 0;
  }
  BYTE* pixels = *(BYTE**)(bitmap + 12);
  int width = *(int*)(bitmap + 16), height = *(int*)(bitmap + 20),
      pitch = *(int*)(bitmap + 28);
  if (!pixels || width < 1 || height < 1 || pitch < 4 * width) {
    return 0;
  }
  DWORD digest = 2166136261u;
  colored_pixels = 0;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      BYTE* px = pixels + (size_t)y * pitch + 4 * x;
      if (max(px[0], max(px[1], px[2])) - min(px[0], min(px[1], px[2])) > 4) {
        ++colored_pixels;
      }
      digest =
          (digest ^ (((DWORD*)(pixels + (size_t)y * pitch))[x] & 0xffffff)) *
          16777619u;
    }
  }
  return digest;
}
static DWORD plain;
static void toggle_reference(DWORD id, const WCHAR* path) {
  HWND w = film_window();
  RetasCanvasRow r;
  int index = 0;
  for (unsigned i = 0; api->row(id, i, &r); ++i) {
    if (r.source & CelLightTable) {
      continue;
    }
    if (!_wcsicmp(r.path, path)) {
      break;
    }
    ++index;
  }
  BYTE* pal = (BYTE*)GetWindowLongPtrW(w, GWLP_USERDATA);
  if (!pal) {
    return;
  }
  RECT row = film_rect(w, index);
  *(int*)(pal + 0x130) += row.top - 141;
  if (*(int*)(pal + 0x130) < 0) {
    *(int*)(pal + 0x130) = 0;
  }
  InvalidateRect(w, NULL, FALSE);
  UpdateWindow(w);
  row = film_rect(w, index);
  int x = row.left + 16, y = (row.top + row.bottom) / 2;
  SendMessageW(w, WM_LBUTTONDOWN, 0, MAKELPARAM(x, y));
}
// Exercise two separate drops with a full idle preview and a paint in between.
// Include the edit target itself and keep both rows registered through redraw.
static void pair_drop_probe(RetasCanvasInfo* info, UINT_PTR timer,
                            const WCHAR* last) {
  static WCHAR editor[MAX_PATH];
  HWND film = film_window();
  BYTE* set = current_set(info->window);
  if (!film || !set) {
    return;
  }
  if (!stage) {
    wcscpy(editor, info->active);
  }
  RedrawWindow(film, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
  if (stage == 3) {
    // An entire additional message-loop turn and the destruction of both
    // placeholder rows must complete with the extended native layout.
    HWND stock = *(HWND*)(light_palette() + 4);
    record("pair_palette_released", DestroyWindow(film) && IsWindow(stock));
    record("finished", 1);
    KillTimer(NULL, timer);
    return;
  }
  if (stage && *(int*)(set + 0x34) != stage) {
    return;
  }
  if (stage) {
    BYTE* prior = (*(BYTE***)(set + 0x1c))[stage - 1];
    if (!*(BYTE**)(prior + 0xc) || !*(BYTE**)(prior + 0x10)) {
      return;
    }
  }
  if (stage == 2) {
    record("both_previews_ready", 1);
    record("pair_keeps_editor", !_wcsicmp(info->active, editor));
    film_command(film, 100, 1);
    RedrawWindow(film, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    record("pair_window_still_responds", IsWindowVisible(film));
    ++stage;
    return;
  }
  unsigned rows = 0;
  int target = -1;
  RetasCanvasRow item;
  for (unsigned i = 0; api->row(info->id, i, &item); ++i) {
    if (item.source & CelLightTable) {
      continue;
    }
    const WCHAR* name = wcsrchr(item.path, L'\\');
    if (stage ? !_wcsicmp(item.path, editor)
              : name && !_wcsicmp(name + 1, last)) {
      target = rows;
    }
    ++rows;
  }
  if (rows != 12u - stage || target < 0) {
    return;
  }
  BYTE* pal = (BYTE*)GetWindowLongPtrW(film, GWLP_USERDATA);
  RECT list;
  ((void(CELCALL*)(void*, RECT*))(image + 0xd6170))(pal, &list);
  RECT dest = film_rect(film, rows);
  *(int*)(pal + 0x130) =
      max(0, *(int*)(pal + 0x130) + dest.bottom - list.bottom + 2);
  RedrawWindow(film, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
  drag_panel_row(film, target * 42 + 15, rows * 42 + 15, FALSE);
  record(stage ? "second_drop_registered" : "first_drop_registered",
         *(int*)(set + 0x34) == stage + 1);
  ++stage;
}
static BOOL CALLBACK find_browser_tree(HWND w, LPARAM arg) {
  WCHAR cls[32];
  if (GetClassNameW(w, cls, ARRAYSIZE(cls)) && !wcscmp(cls, WC_TREEVIEWW) &&
      GetClassNameW(GetParent(w), cls, ARRAYSIZE(cls)) &&
      !wcscmp(cls, L"CBrowseWindow")) {
    *(HWND*)arg = w;
    return FALSE;
  }
  return TRUE;
}
static HTREEITEM child_named(HWND tree, HTREEITEM parent, const WCHAR* name) {
  HTREEITEM child = TreeView_GetChild(tree, parent);
  for (; child; child = TreeView_GetNextSibling(tree, child)) {
    WCHAR label[MAX_PATH];
    TVITEMW item = {.mask = TVIF_TEXT,
                    .hItem = child,
                    .pszText = label,
                    .cchTextMax = MAX_PATH};
    if (SendMessageW(tree, TVM_GETITEMW, 0, (LPARAM)&item) &&
        !_wcsicmp(label, name))
      return child;
  }
  return NULL;
}
static void browser_probe(HWND frame, const WCHAR* cut) {
  HWND tree = NULL;
  LONGLONG start = drag_clock_us();
  EnumChildWindows(frame, find_browser_tree, (LPARAM)&tree);
  if (!tree) {
    SendMessageW(frame, WM_COMMAND, 0x9cfa, 0);
    EnumChildWindows(frame, find_browser_tree, (LPARAM)&tree);
  }
  record("open_browser_us", (int)(drag_clock_us() - start));
  BYTE* window =
      tree ? (BYTE*)GetWindowLongPtrW(GetParent(tree), GWLP_USERDATA) : NULL;
  BYTE* view = window ? *(BYTE**)(window + 0x24) : NULL;
  if (!view || *(HWND*)(view + 0x220) != tree) {
    record("browser_found", 0);
    return;
  }
  NativePath path;
  if (!make_path(cut, &path)) {
    record("cut_path", 0);
    return;
  }
  start = drag_clock_us();
  ((void(CELCALL*)(BYTE*, NativePath*))(image + 0xbf650))(view, &path);
  RedrawWindow(GetParent(tree), NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
  record("open_cut_us", (int)(drag_clock_us() - start));
  path_destroy(&path);
  HTREEITEM root = TreeView_GetSelection(tree);
  TreeView_Expand(tree, root, TVE_COLLAPSE | TVE_COLLAPSERESET);
  start = drag_clock_us();
  TreeView_Expand(tree, root, TVE_EXPAND);
  RedrawWindow(GetParent(tree), NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
  record("expand_cut_us", (int)(drag_clock_us() - start));
  WCHAR name[MAX_PATH];
  GetEnvironmentVariableW(L"RETAS_QA_BROWSER_CATEGORY", name, MAX_PATH);
  HTREEITEM category = child_named(tree, root, name);
  if (!category) {
    record("category_found", 0);
    return;
  }
  start = drag_clock_us();
  TreeView_Expand(tree, category, TVE_EXPAND);
  RedrawWindow(GetParent(tree), NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
  record("expand_category_us", (int)(drag_clock_us() - start));
  GetEnvironmentVariableW(L"RETAS_QA_BROWSER_TRACK", name, MAX_PATH);
  HTREEITEM track = child_named(tree, category, name);
  start = drag_clock_us();
  if (track)
    TreeView_SelectItem(tree, track);
  RedrawWindow(GetParent(tree), NULL, NULL, RDW_UPDATENOW | RDW_ALLCHILDREN);
  record("open_track_us", (int)(drag_clock_us() - start));
  record("selected_track", track && TreeView_GetSelection(tree) == track);
}
static void check_plane(HWND canvas, UINT digit, const char* label) {
  BYTE* view = *(BYTE**)(cel_window(canvas) + 0x24);
  BYTE* doc = cel_doc(cel_window(canvas));
  BYTE* layer = ((BYTE * (CELCALL*)(void*))(image + 0x212af0))(doc + 0x230);
  typedef int(CELCALL * Digit)(BYTE*, UINT);
  // Set a different colour first. Exercise the exact native key entry even
  // when no message is available for the paging hook to consume.
  ((Digit)(image + 0x65580))(view, digit);
  int native_choice = *(int*)(layer + 0x9c + 0x28);
  ((Digit)(image + 0x65580))(view, '5');
  int before = *(int*)(layer + 0x9c + 0x28);
  ((Digit)(image + 0x6c7a0))(view, digit);
  BYTE* after = cel_doc(cel_window(canvas));
  record(label, doc == after && before != native_choice &&
                    before == *(int*)(layer + 0x9c + 0x28));
}
static void neighbor_probe(RetasCanvasInfo* info, UINT_PTR timer,
                           const WCHAR* path) {
  static DWORD registered_at;
  BYTE* set = current_set(info->window);
  HWND film = film_window();
  if (!set || !film)
    return;
  if (!registered_at) {
    NativePath file;
    if (!make_path(path, &file))
      return;
    BYTE* row =
        ((BYTE * (CELCALL*)(void*, NativePath*, int))(image + 0x202210))(
            set, &file, -1);
    path_destroy(&file);
    if (row) {
      BYTE* call = image + 0xdd58f;
      ((int(CELCALL*)(BYTE*))(call + 5 + *(int32_t*)(call + 1)))(row);
      record("preview_registration_defers_document", !*(BYTE**)(row + 0xc));
      registered_at = GetTickCount();
    }
    return;
  }
  if (GetTickCount() - registered_at < 2000)
    return;
  WCHAR mode_text[2];
  GetEnvironmentVariableW(L"RETAS_QA_NEIGHBOR_MODE", mode_text, 2);
  int mode = mode_text[0] - L'0', refs = 0, ordinary = 0;
  RetasCanvasRow row;
  for (unsigned i = 0; api->row(info->id, i, &row); ++i) {
    if (wcsstr(row.path, L"NeighborTrack")) {
      if (row.source & CelLightTable)
        ++refs;
      else
        ++ordinary;
    }
  }
  int n = *(int*)(set + 0x34);
  if (refs < (mode == LightNeighbors ? 3 : 1) ||
      ordinary < (mode == FilmNeighbors ? 2 : 0))
    return;
  record("neighbor_destination",
         refs == (mode == LightNeighbors ? 3 : 1) &&
             ordinary == (mode == FilmNeighbors ? 2 : 0) && n == refs);
  static DWORD scrolled;
  BYTE* palette = (BYTE*)GetWindowLongPtrW(film, GWLP_USERDATA);
  if (!scrolled) {
    BYTE** items = *(BYTE***)(set + 0x1c);
    for (int i = 0; i < n; ++i)
      *(int*)(items[i] + 0x54) = i == 0;
    BYTE* combo =
        ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(palette, 100);
    *(int*)(combo + 0x58) = 1;
    film_command(film, 100, 1);
    SendMessageW(film, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
    scrolled = GetTickCount();
    return;
  }
  if (GetTickCount() - scrolled < 500)
    return;
  if (mode == FilmNeighbors) {
    ((void(CELCALL*)(BYTE*, int))(image + 0xd91a0))(light_palette(), 0);
    BYTE* button =
        ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(palette, 110);
    record("reference_delete_button_enabled", !!(*(DWORD*)(button + 8) & 2));
    RedrawWindow(film, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    BYTE* open =
        ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(palette, 109);
    RECT rect = *(RECT*)(open + 0x10);

    HDC dc = GetDC(film);
    unsigned colored = 0;
    for (int y = rect.top; y < rect.bottom; y++)
      for (int x = rect.left; x < rect.right; x++) {
        COLORREF px = GetPixel(dc, x, y);
        if (px != CLR_INVALID && GetRValue(px) > GetBValue(px) + 60)
          ++colored;
      }
    ReleaseDC(film, dc);
    record("folder_icon_has_colour", colored > 4);
    SendMessageW(film, WM_MOUSEMOVE, 0,
                 MAKELPARAM(rect.left + 4, rect.top + 4));
    record("folder_hover_is_arrow",
           GetCursor() == LoadCursorW(NULL, IDC_ARROW));
    click_film_button(film, 110);
    record("toolbar_removes_native_reference", *(int*)(set + 0x34) == n - 1);
  } else {
    SendMessageW(film, WM_KEYDOWN, VK_DELETE, 0);
    record("delete_native_reference", *(int*)(set + 0x34) == n - 1);
  }
  record("finished", 1);
  KillTimer(NULL, timer);
}
static void CALLBACK run(HWND w, UINT m, UINT_PTR id, DWORD now) {
  RetasCanvasInfo info;
  if (++tries > 400) {
    record("timeout", 1);
    KillTimer(NULL, id);
    return;
  }
  if (!api->active(&info)) {
    return;
  }
  WCHAR last[MAX_PATH];
  if (GetEnvironmentVariableW(L"RETAS_QA_BROWSER_CUT", last, MAX_PATH)) {
    KillTimer(NULL, id);
    browser_probe(GetAncestor(info.window, GA_ROOT), last);
    record("finished", 1);
    return;
  }
  if (GetEnvironmentVariableW(L"RETAS_QA_NEIGHBOR_PATH", last, MAX_PATH)) {
    neighbor_probe(&info, id, last);
    return;
  }
  if (GetEnvironmentVariableW(L"RETAS_CEL_QA_DROP_PAIR", last, MAX_PATH)) {
    pair_drop_probe(&info, id, last);
    return;
  }
  unsigned count;
  ULONGLONG bytes;
  api->usage(info.id, &count, &bytes);
  if (!stage && GetEnvironmentVariableW(L"RETAS_CEL_QA_WHOLE", NULL, 0)) {
    if (count < 32) {
      return;
    }
    record("whole_count", count);
    record("finished", 1);
    KillTimer(NULL, id);
    return;
  }
  if (stage == 70 || stage == 71 || stage == 72) {
    HWND film = FindWindowW(NULL, L"胶片图层");
    HWND native = *(HWND*)(light_palette() + 4);
    if (stage == 70) {
      record("F6_hides_only_film", film && !IsWindowVisible(film) &&
             IsWindowVisible(native) == original_light_visibility);
      record("window_shortcut_reassign",
             test_keys->assign(RETAS_KEYS_LIVE, 0x73f0, VK_F24, NULL) == RETAS_ASSIGN_OK);
      PostMessageW(info.window, WM_KEYDOWN, VK_F24, 1);
      PostMessageW(info.window, WM_KEYUP, VK_F24, 0xc0000001);
      stage = 71;
    } else if (stage == 71) {
      record("custom_key_shows_film", film && IsWindowVisible(film));
      record("restore_F6", test_keys->assign(RETAS_KEYS_LIVE, 0x73f0, VK_F6, NULL) == RETAS_ASSIGN_OK);
      stage = 72;
    } else {
      stage = GetEnvironmentVariableW(L"RETAS_CEL_QA_OVERLAY", NULL, 0) ? -3 : 1;
    }
    return;
  }
  if (!stage) {
    if (count < 21) {
      return;
    }
    record("preloaded", count);
    record("has_archives", bytes > 0);
    wcscpy(first, info.active);
    wcscpy(other, first);
    wcscpy(wcsrchr(other, L'\\') + 1, L"A0018.dga");
    DWORD a = api->add(info.id, other, CelManual),
          b = api->add(info.id, other, CelManual);
    record("deduplicate", a && a == b);
    HWND frame = GetAncestor(info.window, GA_ROOT);
    HMENU top = GetMenu(frame), sub = NULL;
    int mi = 0;
    for (; mi < GetMenuItemCount(top); ++mi) {
      HMENU candidate = GetSubMenu(top, mi);
      if (candidate && GetMenuState(candidate, 0x9cf5, MF_BYCOMMAND) != (UINT)-1) {
        sub = candidate;
        break;
      }
    }
    if (sub) {
      SendMessageW(frame, WM_INITMENUPOPUP, (WPARAM)sub, mi);
      UINT flags = GetMenuState(sub, 0x73f0, MF_BYCOMMAND);
      record("window_menu_enabled_checked", flags != (UINT)-1 &&
             !(flags & (MF_GRAYED | MF_DISABLED)) && (flags & MF_CHECKED));
      SendMessageW(frame, WM_COMMAND, 0x73f0, 0);
      SendMessageW(frame, WM_INITMENUPOPUP, (WPARAM)sub, mi);
      record("window_menu_hidden_unchecked", !(GetMenuState(sub, 0x73f0, MF_BYCOMMAND) & MF_CHECKED));
      SendMessageW(frame, WM_COMMAND, 0x73f0, 0);
    } else {
      record("window_menu_found", 0);
    }
    original_light_visibility = IsWindowVisible(*(HWND*)(light_palette() + 4));
    SetActiveWindow(frame);
    SetFocus(info.window);
    PostMessageW(info.window, WM_KEYDOWN, VK_F6, 1);
    PostMessageW(info.window, WM_KEYUP, VK_F6, 0xc0000001);
    stage = 70;
    return;
  }
  if (stage == -3) {
    static DWORD prior;
    static unsigned stable;
    DWORD snapshot = canvas_pixels(info.window);
    stable = snapshot == prior ? stable + 1 : 0;
    prior = snapshot;
    if (!snapshot || stable < 4) {
      return;
    }
    record("baseline_ready", 1);
    plain = snapshot;
    toggle_reference(info.id, other);
    stage = -1;
    return;
  }
  if (stage == -1) {
    if (canvas_pixels(info.window) == plain) {
      return;
    }
    record("eye_changes_native_pixels", 1);
    toggle_reference(info.id, other);
    stage = -2;
    return;
  }
  if (stage == -2) {
    if (canvas_pixels(info.window) != plain) {
      return;
    }
    record("eye_restores_native_pixels", 1);
    toggle_reference(info.id, first);
    stage = -4;
    return;
  }
  if (stage == -4) {
    DWORD empty = canvas_pixels(info.window);
    record("hidden_primary_clears_colored_ink",
           empty && empty != plain && !colored_pixels);
    toggle_reference(info.id, first);
    stage = -5;
    return;
  }
  if (stage == -5) {
    if (canvas_pixels(info.window) != plain) {
      return;
    }
    record("primary_restores_after_hide", 1);
    stage = 1;
    return;
  }
  if (stage == 1) {
    ++stage;
    record("next", api->step(info.id, 1));
    api->info(info.id, &info);
    record("next_document", !_wcsicmp(info.active, other));
    return;
  }
  if (stage == 2) {
    if (count < 22) {
      return;
    }
    record("incremental", count);
    ++stage;
    record("previous", api->step(info.id, -1));
    return;
  }
  if (stage == 3) {
    ++stage;
    record("restore", !_wcsicmp(info.active, first));
    EnumThreadWindows(GetCurrentThreadId(), get_frame, 0);
    SendMessageW(frame, WM_COMMAND, 0x9d24, 0);
    api->info(info.id, &info);
    record("palette_next", !_wcsicmp(info.active, other));
    SendMessageW(frame, WM_COMMAND, 0x9d23, 0);
    api->info(info.id, &info);
    record("palette_previous", !_wcsicmp(info.active, first));
    BYTE* window = cel_window(info.window);
    BYTE* set = current_set(info.window);
    record("native_group", set != NULL);
    NativePath target;
    if (!set || !make_path(other, &target)) {
      KillTimer(NULL, id);
      return;
    }
    wcscpy(second_ref, other);
    wcscpy(wcsrchr(second_ref, L'\\') + 1, L"A0019.dga");
    NativePath second;
    if (make_path(second_ref, &second)) {
      ((BYTE * (CELCALL*)(void*, NativePath*, int))(image + 0x202210))(
          set, &second, 0);
      path_destroy(&second);
    }
    BYTE* row =
        ((BYTE * (CELCALL*)(void*, NativePath*, int))(image + 0x202210))(
            set, &target, 0);
    path_destroy(&target);
    record("registered", row != NULL);
    if (row) {
      ((int(CELCALL*)(void*))(image + 0x1fece0))(row);
      *(int*)(row + 0x58) = 37;
      *(int*)(set + 0x60) = 55;
      *(int*)(row + 0x98) = 125;
      *(int*)(row + 0x9c) = 25;
      typedef void(CELCALL * SetLength)(void*, double, int, double);
      SetLength set_length = (SetLength)GetProcAddress(
          GetModuleHandleW(L"rcwCmn.dll"), "?Set@RCLength@@QAEXNHN@Z");
      set_length(row + 0x68, 0.25, 1, 0);
      ((void(CELCALL*)(void*))(image + 0x1fd3a0))(row);
    }
    return;
  }
  if (stage == 4) {
    RetasLightCel row = {0};
    if (!light || !light->row(info.id, 0, &row)) {
      return;
    }
    unsigned group_count = 0;
    RetasCanvasRow list_row;
    for (unsigned i = 0; api->row(info.id, i, &list_row); ++i) {
      group_count += !!(list_row.source & CelLightTable);
    }
    if (group_count < 2) {
      return;
    }
    BYTE* real_set = current_set(info.window);
    BYTE* test_row = (*(BYTE***)(real_set + 0x1c))[0];
    HWND film = film_window();
    BYTE* fp = (BYTE*)GetWindowLongPtrW(film, GWLP_USERDATA);
    record("separate_native_palette",
           fp && fp != light_palette() && GetDlgItem(film, 104) != NULL);
    // Scroll the boundary into view, leaving both ordinary and reference rows
    // visible. Exercise the bottom group's native eye without changing groups.
    int ordinary_count = 0;
    for (unsigned i = 0; api->row(info.id, i, &list_row); ++i) {
      if (!(list_row.source & CelLightTable)) ++ordinary_count;
    }
    int old_scroll = *(int*)(fp + 0x130);
    RECT boundary = film_rect(film, ordinary_count);
    RECT area;
    ((void(CELCALL*)(void*, RECT*))(image + 0xd6170))(fp, &area);
    RECT last = film_rect(film, ordinary_count + group_count);
    int last_scroll = max(0, old_scroll + last.bottom - area.bottom + 2);
    *(int*)(fp + 0x130) = min(last_scroll,
                             max(0, old_scroll + boundary.top - (area.top + area.bottom) / 2));
    RedrawWindow(film, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    RECT above = film_rect(film, ordinary_count - 1);
    RECT below = film_rect(film, ordinary_count + 1);
    int prior_eye = *(int*)(test_row + 0x50);
    LPARAM eye = MAKELPARAM(below.left + 15, (below.top + below.bottom) / 2);
    SendMessageW(film, WM_LBUTTONDOWN, 0, eye);
    record("stacked_reference_eye", above.top >= area.top && below.bottom <= area.bottom &&
           *(int*)(test_row + 0x50) == !prior_eye);
    RedrawWindow(film, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    below = film_rect(film, ordinary_count + 1);
    eye = MAKELPARAM(below.left + 15, (below.top + below.bottom) / 2);
    SendMessageW(film, WM_LBUTTONDOWN, 0, eye);
    record("stacked_reference_eye_restored", *(int*)(test_row + 0x50) == prior_eye);
    *(int*)(fp + 0x130) = old_scroll;
    RedrawWindow(film, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    *(int*)(test_row + 0x54) = 1;
    BYTE* combo = ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(fp, 128);
    ((void(CELCALL*)(void*, int, int))(image + 0x12cfa0))(combo, 2, 1);
    film_command(film, 128, 1);
    record("native_halftone", (*(int*)(test_row + 0xa4) & 12) == 8);
    ((void(CELCALL*)(void*, int, int))(image + 0x12cfa0))(combo, 0, 1);
    film_command(film, 128, 1);
    int flips = *(int*)(test_row + 0xa4) & 3;
    click_film_button(film, 123);
    record("native_horizontal_flip",
           (*(int*)(test_row + 0xa4) & 3) == (flips ^ 1));
    click_film_button(film, 124);
    record("native_vertical_flip",
           (*(int*)(test_row + 0xa4) & 3) == (flips ^ 3));
    click_film_button(film, 123);
    click_film_button(film, 124);
    film_command(film, 103, 0);
    SetWindowTextW(GetDlgItem(film, 104), L"63");
    SendMessageW(film, WM_COMMAND, MAKEWPARAM(104, EN_KILLFOCUS),
                 (LPARAM)GetDlgItem(film, 104));
    record("native_group_opacity", *(int*)(real_set + 0x60) == 63);
    *(int*)(real_set + 0x60) = 55;
    int zoom_before =
        *(int*)(*(BYTE**)(cel_window(info.window) + 0xa0) + 0x290);
    BOOL switched = api->select(info.id, other);
    record("regular_and_reference_zoom_match",
           switched &&
               zoom_before ==
                   *(int*)(*(BYTE**)(cel_window(info.window) + 0xa0) + 0x290));
    api->select(info.id, first);
    record("group_path", !_wcsicmp(row.path, other));
    BOOL skipped = api->step(info.id, 1);
    RetasCanvasInfo next;
    api->info(info.id, &next);
    record("navigation_skips_light_group",
           skipped && !_wcsicmp(wcsrchr(next.active, L'\\') + 1, L"A0020.dga"));
    api->step(info.id, -1);
    ++stage;
    BYTE *window = cel_window(info.window), *view = *(BYTE**)(window + 0xa0);
    BYTE* call = image + 0x6c7d5;
    int displacement;
    memcpy(&displacement, call + 1, 4);
    void(CELCALL * inspect)(void*, int) = (void*)(call + 5 + displacement);
    record("edit_hook", inspect != (void*)(image + 0x6bb00));
    BYTE held[256];
    GetKeyboardState(saved_keys);
    memcpy(held, saved_keys, sizeof(held));
    held['2'] |= 0x80;
    held[VK_MENU] |= 0x80;
    SetKeyboardState(held);
    original_zoom = *(int*)(view + 0x290);
    PostMessageW(info.window, WM_SYSKEYDOWN, '2', (1UL << 29) | 1);
    stage = 40;
    return;
  }
  if (stage == 40) {
    BYTE* window = cel_window(info.window);
    stage = 99;
    api->info(info.id, &info);
    record("aligned_zoom_preserves_requested_scale",
           abs(*(int*)(*(BYTE**)(window + 0xa0) + 0x290) -
               MulDiv(original_zoom, 125, 100)) <= 2);
    record("edit_target", !_wcsicmp(info.active, other));
    if (!_wcsicmp(info.active, other)) {
      BYTE* doc = cel_doc(window);
      BYTE* history = *(BYTE**)(doc + 0x2a4);
      target_cursor = history ? *(int*)(history + 0x28) : 0;
      // Exercise the original editable document through normal commands while
      // the transformed reference is bound. Only disposable fixture cels are
      // used.
      SendMessageW(frame, WM_COMMAND, 0x9d49, 0);  // Cel > Duplicate Layer
      int edited = history ? *(int*)(history + 0x28) : 0;
      record("reference_native_edit", edited != target_cursor);
      SendMessageW(frame, WM_COMMAND, 0x9c47, 0);
      record("reference_undo", history && *(int*)(history + 0x28) < edited);
      SendMessageW(frame, WM_COMMAND, 0x9c46, 0);
      record("target_dirty_before_return",
             ((int(CELCALL*)(void*))(*(void***)doc)[14])(doc));
      target_cursor = history ? *(int*)(history + 0x28) : 0;
      // Drive Stylos' native pen packet handlers on the document bound by the
      // real queued Alt+digit chord. The private desktop has no physical pen.
      BYTE* view = *(BYTE**)(window + 0xa0);
      record("inspection_owns_alt", held_mask && (held_mask(view) & 4));
      BYTE* manager = *(BYTE**)(*(BYTE**)(image + 0x7095c8) + 0x98);
      BYTE* pen = ((BYTE * (CELCALL*)(void*, DWORD))(image + 0x131e40))(
          manager, 0x50454e20);
      struct Packet {
        double x, y, pressure, azimuth, altitude;
        DWORD kind, reserved;
      };
      struct Packet packet = {0};
      before_stroke = source_pixels(info.id, other);
      ((void*(__cdecl*)(struct Packet*, void*))(image + 0x1312e0))(&packet,
                                                                   view);
      RECT client;
      GetClientRect(info.window, &client);
      POINT center = {client.right / 2, client.bottom / 2};
      ClientToScreen(info.window, &center);
      packet.x = center.x;
      packet.y = center.y;
      packet.pressure = 1;
      if (pen) {
        typedef void(CELCALL * PointEvent)(void*, void*, struct Packet*);
        void** methods = *(void***)pen;
        ((PointEvent)(image + 0x131920))(pen, view, &packet);
        ((PointEvent)methods[0x38 / 4])(pen, view, &packet);
        record("pen_cursor_ready", *(int*)(pen + 0x48) == 2);
        if (*(int*)(pen + 0x48) != 2) {
          BYTE* layer =
              ((BYTE * (CELCALL*)(void*))(image + 0x212af0))(doc + 0x230);
          record("selected_layer_type", layer ? *(DWORD*)(layer + 0x24) : 0);
          record("pen_cursor_mode", *(int*)(pen + 0x48));
        }
        ((void(CELCALL*)(void*, void*, struct Packet*,
                         DWORD))methods[0x1c / 4])(pen, view, &packet,
                                                   MK_LBUTTON);
        record("native_pen_drag_started", *(int*)(pen + 0x404) != 0);
        for (int i = 0; i < 5; ++i) {
          packet.x += 4;
          packet.y += 2;
          ((PointEvent)methods[0x20 / 4])(pen, view, &packet);
        }
        packet.pressure = 0;
        ((PointEvent)methods[0x24 / 4])(pen, view, &packet);
      }
    }
    stage = 5;
    return;
  }
  if (stage == 5) {
    if (!_wcsicmp(info.active, other)) {
      BYTE* doc = cel_doc(cel_window(info.window));
      BYTE* history = doc ? *(BYTE**)(doc + 0x2a4) : NULL;
      DWORD ink = source_pixels(info.id, other);
      record("stroke_while_chord_held", ink && ink != before_stroke);
      if (ink == before_stroke) {
        record("history_before_pen", target_cursor);
        record("history_after_pen", history ? *(int*)(history + 0x28) : -1);
      }
      if (GetEnvironmentVariableW(L"RETAS_CEL_QA_SAVE", NULL, 0)) {
        record("edited_reference_save_accepted",
               ((int(CELCALL*)(void*, void*))(*(void***)doc)[0x50 / 4])(doc,
                                                                        NULL));
        record("pending_snapshot_reopens_with_stroke",
               ink && reopened_pixels(other) == ink);
      }
      PostMessageW(info.window, WM_SYSKEYDOWN, '3', (1UL << 29) | 1);
      stage = 45;
      return;
    }
  }
  if (stage == 45) {
    record("overlap_shows_latest", !_wcsicmp(info.active, second_ref));
    PostMessageW(info.window, WM_SYSKEYUP, '2', (1UL << 31) | (1UL << 30) | 1);
    stage = 46;
    return;
  }
  if (stage == 46) {
    record("older_release_preserves_latest",
           !_wcsicmp(info.active, second_ref));
    SetKeyboardState(saved_keys);
    PostMessageW(info.window, WM_SYSKEYUP, '3', (1UL << 31) | (1UL << 30) | 1);
    PostMessageW(info.window, WM_SYSKEYUP, VK_MENU,
                 (1UL << 31) | (1UL << 30) | 1);
    stage = 47;
    return;
  }
  if (stage == 80) {
    check_plane(info.window, '2', "native_page_digit_preserves_swatch");
    record("digits_stay_on_reference", !_wcsicmp(info.active, other));
    PostMessageW(info.window, WM_SYSKEYDOWN, '3', (1UL << 29) | 1);
    stage = 82;
    return;
  }
  if (stage == 82) {
    record("modifier_chord_over_fixed_page",
           !_wcsicmp(info.active, second_ref));
    PostMessageW(info.window, WM_SYSKEYUP, '3', 0xe0000001);
    PostMessageW(info.window, WM_SYSKEYUP, VK_MENU, 0xc0000001);
    stage = 83;
    return;
  }
  if (stage == 83) {
    if (_wcsicmp(info.active, other)) {
      return;
    }
    record("modifier_release_returns_to_fixed_page", 1);
    PostMessageW(info.window, WM_KEYDOWN, '0', 1);
    PostMessageW(info.window, WM_KEYUP, '0', 0xc0000001);
    stage = 84;
    return;
  }
  if (stage == 84) {
    record("zero_selects_ninth_reference",
           !_wcsicmp(wcsrchr(info.active, L'\\') + 1, L"A0013.dga"));
    PostMessageW(info.window, WM_KEYDOWN, VK_NEXT, 1);
    PostMessageW(info.window, WM_KEYUP, VK_NEXT, 0xc0000001);
    stage = 85;
    return;
  }
  if (stage == 85) {
    record("tenth_reference", !_wcsicmp(info.active, extended_ref));
    PostMessageW(info.window, WM_KEYDOWN, '1', 1);
    PostMessageW(info.window, WM_KEYUP, '1', 0xc0000001);
    stage = 81;
    return;
  }
  if (stage == 81) {
    record("digit_one_returns_to_owner", !_wcsicmp(info.active, first));
    PostMessageW(info.window, WM_KEYDOWN, 'F', 1);
    PostMessageW(info.window, WM_KEYUP, 'F', 0xc0000001);
    stage = 47;
    return;
  }
  if (stage == 87) {
    record("zero_selects_tenth_ordinary", !_wcsicmp(info.active, ordinal_ten));
    api->select(info.id, first);
    stage = 47;
    return;
  }
  if (stage == 47) {
    if (_wcsicmp(info.active, first)) {
      return;
    }
    if (!zero_checked &&
        GetEnvironmentVariableW(L"RETAS_CEL_QA_PAGING", NULL, 0)) {
      unsigned ordinal = 0;
      RetasCanvasRow row;
      for (unsigned i = 0; api->row(info.id, i, &row); ++i) {
        if (!(row.source & CelLightTable) && ++ordinal == 10) {
          wcscpy(ordinal_ten, row.path);
          break;
        }
      }
      zero_checked = TRUE;
      SetActiveWindow(GetAncestor(info.window, GA_ROOT));
      HWND palette = film_window();
      SetFocus(palette);
      PostMessageW(palette, WM_KEYDOWN, '0', 1);
      PostMessageW(palette, WM_KEYUP, '0', 0xc0000001);
      stage = 87;
      return;
    }
    if (!paging_checked &&
        GetEnvironmentVariableW(L"RETAS_CEL_QA_PAGING", NULL, 0)) {
      paging_checked = TRUE;
      BYTE* set = current_set(info.window);
      int extra[] = {6, 7, 9, 10, 11, 12, 13, 14};
      for (unsigned i = 0; i < 8; ++i) {
        wcscpy(extended_ref, first);
        swprintf(wcsrchr(extended_ref, L'\\') + 1, 14, L"A%04d.dga", extra[i]);
        NativePath path;
        if (!make_path(extended_ref, &path)) {
          return;
        }
        BYTE* r =
            ((BYTE * (CELCALL*)(void*, NativePath*, int))(image + 0x202210))(
                set, &path, -1);
        path_destroy(&path);
        if (r) {
          *(int*)(r + 0x50) = 0;
        }
      }
      SetActiveWindow(GetAncestor(info.window, GA_ROOT));
      SetFocus(info.window);
      PostMessageW(info.window, WM_KEYDOWN, 'F', 1);
      PostMessageW(info.window, WM_KEYUP, 'F', 0xc0000001);
      PostMessageW(info.window, WM_KEYDOWN, '2', 1);
      PostMessageW(info.window, WM_KEYUP, '2', 0xc0000001);
      stage = 80;
      return;
    }
    record("inspection_restored", 1);
    record("alt_released_to_tools",
           held_mask && !held_mask(*(BYTE**)(cel_window(info.window) + 0xa0)));
    BYTE* set = current_set(info.window);
    BYTE* reference =
        set && *(int*)(set + 0x34) > 0 ? (*(BYTE***)(set + 0x1c))[0] : NULL;
    record("group_visibility_settings_retained",
           reference && *(int*)(reference + 0x58) == 37 &&
               *(int*)(set + 0x60) == 55);
    if (paging_checked) {
      while (*(int*)(set + 0x34) > 2) {
        ((void(CELCALL*)(void*, int))(image + 0x200950))(
            set, *(int*)(set + 0x34) - 1);
      }
    }
    if (reference) {
      ((void(CELCALL*)(void*, int))(image + 0x200950))(set, 0);
    }
    stage = 6;
    WCHAR project[MAX_PATH];
    if (!GetEnvironmentVariableW(L"RETAS_CEL_QA_REFERENCE", project,
                                 MAX_PATH)) {
      KillTimer(NULL, id);
      record("finished", 1);
      return;
    }
    api->add(info.id, project, CelManual);
    WCHAR foreign[MAX_PATH];
    if (GetEnvironmentVariableW(L"RETAS_CEL_QA_FOREIGN", foreign, MAX_PATH)) {
      record("foreign_track_added", api->add(info.id, foreign, CelManual) != 0);
      record("foreign_track_editable", api->select(info.id, foreign));
    }
    BOOL mixed = TRUE;
    const WCHAR* categories[] = {L"RETAS_CEL_QA_BG", L"RETAS_CEL_QA_LAYOUT"};
    for (unsigned i = 0; i < 2; ++i) {
      if (!GetEnvironmentVariableW(categories[i], foreign, MAX_PATH) ||
          !api->add(info.id, foreign, CelManual) ||
          !api->select(info.id, foreign)) {
        mixed = FALSE;
      }
    }
    record("layout_and_background_same_canvas", mixed);
    record("project_cel", api->select(info.id, project));
    return;
  }
  if (stage == 6) {
    stage = 98;
    HWND panel = FindWindowW(NULL, L"胶片图层");
    SendMessageW(panel, WM_KEYDOWN, VK_RETURN, 0);
    popup_timer = SetTimer(NULL, 0, 150, close_popup);
    SendMessageW(panel, WM_CONTEXTMENU, (WPARAM)panel, -1);
    KillTimer(NULL, popup_timer);
    record("menu_returned", 1);
    // Extend the actual previewer's selection, then invoke its real New Window
    // action.
    BYTE* app = *(BYTE**)(image + 0x7095c8);
    BYTE* palette =
        ((BYTE * (CELCALL*)(void*, DWORD))(image + 0x20eb0))(app, 0x46505250);
    BYTE* ctrl = *(BYTE**)(palette + 0xdc);
    int group_index = *(int*)(ctrl + 0xac);
    if (group_index < 0) {
      record("browser_focus", 0);
      KillTimer(NULL, id);
      return;
    }
    BYTE* group = *(BYTE**)((*(BYTE***)(ctrl + 0x1a0))[group_index] + 4);
    int selected = ((int(CELCALL*)(void*, int))(image + 0xc6bc0))(group, -1);
    int extra = selected ? 0 : 1;
    ((void(CELCALL*)(void*, int, int))(image + 0xc6c40))(group, extra, 1);
    *(int*)(ctrl + 0xb0) = group_index;
    *(int*)(ctrl + 0xb4) = selected;
    api->info(info.id, &info);
    previous_canvas = info.id;
    wcscpy(focused, info.active);
    record("browser_selected_two", *(int*)(group + 0x6c) == 2);
    SendMessageW(frame, WM_COMMAND, 0x641, 0);
    stage = 7;

    return;
  }
  if (stage == 7) {
    if (info.id == previous_canvas) {
      return;
    }
    record("new_canvas", 1);
    record("fixed_selection", info.fixed);
    record("focus_item", !_wcsicmp(info.active, focused));
    BOOL moved = api->step(info.id, -1) || api->step(info.id, 1);
    record("second_selected_cel", moved);
    RetasCanvasInfo start;
    api->info(info.id, &start);
    BOOL cycle = api->step(info.id, 1) && api->step(info.id, 1);
    api->info(info.id, &info);
    record("navigation_wrap", cycle && !_wcsicmp(start.active, info.active));
    unsigned selections = 0;
    RetasCanvasRow candidate;
    for (unsigned i = 0; api->row(info.id, i, &candidate); ++i) {
      selections += !!candidate.selected;
    }
    record("navigation_single_selection", selections == 1);
    LARGE_INTEGER freq, begin, end;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&begin);
    for (int i = 0; i < 8; ++i) {
      api->step(info.id, 1);
    }
    QueryPerformanceCounter(&end);
    record("warm_switch_mean_us",
           (int)((end.QuadPart - begin.QuadPart) * 125000 / freq.QuadPart));
    DWORD fixed = info.id;
    record("original_canvas_alive", api->info(previous_canvas, &info));
    newest = fixed;
    SendMessageW(GetParent(info.window), WM_MDIACTIVATE, (WPARAM)info.window,
                 0);
    ++stage;
    return;
  }
  if (stage == 8) {
    BYTE* app = *(BYTE**)(image + 0x7095c8);
    BYTE* palette =
        ((BYTE * (CELCALL*)(void*, DWORD))(image + 0x20eb0))(app, 0x46505250);
    BYTE* ctrl = *(BYTE**)(palette + 0xdc);
    HWND pal = *(HWND*)(palette + 4);
    RECT rc;
    GetClientRect(pal, &rc);
    for (int y = 3; y < rc.bottom; y += 6) {
      for (int x = 3; x < rc.right; x += 6) {
        DWORD hit[9] = {0};
        ((void(CELCALL*)(BYTE*, int, int, DWORD*))(image + 0x937c0))(ctrl, x, y,
                                                                     hit);
        if (!(hit[0] & 0x10) || hit[1] != 0 || *(int*)(ctrl + 0x1b8) < 2 ||
            hit[3] != 1) {
          continue;
        }
        BYTE* group = *(BYTE**)((*(BYTE***)(ctrl + 0x1a0))[hit[1]] + 4);
        ((void(CELCALL*)(BYTE*, int))(image + 0xc6d20))(group, 0);
        ((void(CELCALL*)(BYTE*, int, int))(image + 0xc6c40))(group, 1, 1);
        BYTE* second = *(BYTE**)((*(BYTE***)(ctrl + 0x1a0))[1] + 4);
        ((void(CELCALL*)(BYTE*, int))(image + 0xc6d20))(second, 0);
        ((void(CELCALL*)(BYTE*, int, int))(image + 0xc6c40))(second, 0, 1);
        *(int*)(ctrl + 0xac) = hit[1];
        stage = 99;
        browser_popup = TRUE;
        popup_timer = SetTimer(NULL, 0, 150, close_popup);
        ((int(CELCALL*)(void*, int, int))(image + 0x8e040))(ctrl, x, y);
        KillTimer(NULL, popup_timer);
        browser_popup = FALSE;
        stage = 9;
        PostMessageW(pal, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
        PostMessageW(pal, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
        PostMessageW(pal, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(x, y));
        PostMessageW(pal, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
        return;
      }
    }
    record("browser_hit_test", 0);
    KillTimer(NULL, id);
    return;
  }
  if (stage == 9) {
    RetasCanvasRow third;
    if (!api->row(newest, 2, &third)) {
      return;
    }
    record("double_click_latest", api->active(NULL) == previous_canvas);
    RetasCanvasRow fourth;
    BOOL have_foreign = api->row(newest, 3, &fourth);
    record("multi_double_click_across_tracks",
           have_foreign &&
               !_wcsicmp(wcsrchr(fourth.path, L'\\') + 1, L"B0001.dga"));
    record("append_once", !api->row(newest, 4, &fourth));
    record("appended_file",
           !_wcsicmp(wcsrchr(third.path, L'\\') + 1, L"A0002.dga"));
    api->info(newest, &info);
    SendMessageW(GetParent(info.window), WM_MDIACTIVATE, (WPARAM)info.window,
                 0);
    ++stage;
    return;
  }
  if (stage == 86) {
    RetasCanvasRow third;
    check_plane(info.window, '3', "native_ordinary_digit_preserves_swatch");
    record("ordinary_digits_select_by_panel_order",
           api->row(info.id, 2, &third) && !_wcsicmp(info.active, third.path));
    stage = 10;
  }
  if (stage == 10 || stage == WaitForColdReference ||
      stage == WaitForWarmReference) {
    DWORD fixed = newest;
    HWND panel = FindWindowW(NULL, L"胶片图层");
    RetasCanvasRow original[4], current;
    for (unsigned i = 0; i < 4; ++i) {
      if (!api->row(fixed, i, original + i)) {
        return;
      }
    }
    static BYTE* registered_reference;
    static WCHAR edit_before[MAX_PATH];
    if (stage == 10) {
      if (!numbers_checked &&
          GetEnvironmentVariableW(L"RETAS_CEL_QA_PAGING", NULL, 0)) {
        numbers_checked = TRUE;
        SetActiveWindow(GetAncestor(info.window, GA_ROOT));
        SetFocus(info.window);
        PostMessageW(info.window, WM_KEYDOWN, '3', 1);
        PostMessageW(info.window, WM_KEYUP, '3', 0xc0000001);
        stage = 86;
        return;
      }
      if (GetEnvironmentVariableW(L"RETAS_CEL_QA_OVERLAY", NULL, 0)) {
        api->select(fixed, original[0].path);
        SendMessageW(panel, WM_COMMAND, 0x74a0, 0);
        BOOL all = TRUE;
        for (unsigned j = 0; j < 4; ++j) {
          api->row(fixed, j, &current);
          all &= current.visible;
        }
        record("bulk_show_all", all);
        api->select(fixed, original[1].path);
        api->select(fixed, original[2].path);
        api->row(fixed, 1, &current);
        record("bulk_show_is_not_manual", !current.visible);
        toggle_reference(fixed, original[1].path);
        api->select(fixed, original[1].path);
        api->select(fixed, original[2].path);
        api->row(fixed, 1, &current);
        record("manual_eye_stays_visible", current.visible);
        toggle_reference(fixed, original[1].path);
        api->select(fixed, original[1].path);
        api->row(fixed, 1, &current);
        record("hidden_target_shown_when_edited", current.visible);
        SendMessageW(panel, WM_COMMAND, 0x74a1, 0);
        all = TRUE;
        for (unsigned j = 0; j < 4; ++j) {
          api->row(fixed, j, &current);
          all &= (!!current.visible == (j == 1));
        }
        record("hide_other_eyes", all);
      }
      stage = 98;
      film_popup = TRUE;
      popup_timer = SetTimer(NULL, 0, 150, close_popup);
      film_command(panel, 107, 0);
      KillTimer(NULL, popup_timer);
      film_popup = FALSE;
      stage = 10;
      // Drop an unselected ordinary cel on the native registration control.
      BYTE* pal = (BYTE*)GetWindowLongPtrW(panel, GWLP_USERDATA);
      BYTE* add = ((BYTE * (CELCALL*)(void*, int))(image + 0x2f420))(pal, 113);
      RECT target = *(RECT*)(add + 0x10);
      LPARAM drop = MAKELPARAM((target.left + target.right) / 2,
                               (target.top + target.bottom) / 2);
      BYTE* set = current_set(info.window);
      int before = *(int*)(set + 0x34);
      for (int j = 0; j < 2; ++j) {
        SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON,
                     film_position(panel, 175, 138));
        SendMessageW(panel, WM_MOUSEMOVE, MK_LBUTTON, drop);
        LONGLONG start_drop = drag_clock_us();
        SendMessageW(panel, WM_LBUTTONUP, 0, drop);
        record(j ? "duplicate_drop_us" : "register_drop_us",
               (int)(drag_clock_us() - start_drop));
      }
      record("drag_registers_once", *(int*)(set + 0x34) == before + 1);
      RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
      drag_panel_row(panel, 4 * 42 + 12, 2 * 42 + 36, FALSE);
      record("return_before_preview_ready", *(int*)(set + 0x34) == before);
      RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
      HWND native_palette = *(HWND*)(light_palette() + 4);
      RECT old_pos;
      GetWindowRect(native_palette, &old_pos);
      BOOL was_visible = IsWindowVisible(native_palette);
      SetWindowPos(native_palette, HWND_TOP, 10, 35, 0, 0,
                   SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
      POINT native_target = {22, 90};
      ClientToScreen(native_palette, &native_target);
      ScreenToClient(panel, &native_target);
      LPARAM native_drop = MAKELPARAM(native_target.x, native_target.y);
      SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON,
                   film_position(panel, 175, 138));
      SendMessageW(panel, WM_MOUSEMOVE, MK_LBUTTON, native_drop);
      SendMessageW(panel, WM_LBUTTONUP, 0, native_drop);
      record("drop_on_original_light_palette",
             *(int*)(set + 0x34) == before + 1);
      SetWindowPos(native_palette, NULL, old_pos.left, old_pos.top, 0, 0,
                   SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
      if (!was_visible) {
        ShowWindow(native_palette, SW_HIDE);
      }
      api->info(fixed, &info);
      wcscpy(edit_before, info.active);
      stage = WaitForColdReference;
      return;
    }
    BYTE* set = current_set(info.window);
    if (*(int*)(set + 0x34) != 1 || !(original[3].source & CelLightTable)) {
      return;
    }
    BYTE* ref = (*(BYTE***)(set + 0x1c))[0];
    if (!*(BYTE**)(ref + 0xc) || !*(BYTE**)(ref + 0x10)) {
      return;
    }
    RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    if (stage == WaitForColdReference) {
      registered_reference = ref;
    } else {
      record("repeat_registration_reuses_native_document",
             registered_reference == ref);
    }
    HWND source_panel = panel;
    LPARAM source_point = film_position(panel, 175, 4 * 42 + 12);
    BOOL restore_hidden = FALSE;
    if (stage == WaitForWarmReference) {
      source_panel = *(HWND*)(light_palette() + 4);
      restore_hidden = !IsWindowVisible(source_panel);
      ShowWindow(source_panel, SW_SHOWNOACTIVATE);
      SetWindowPos(panel, HWND_TOP, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
      source_point = film_position(source_panel, 170, 12);
    }
    SendMessageW(source_panel, WM_LBUTTONDOWN, MK_LBUTTON, source_point);
    api->info(fixed, &info);
    record("reference_drag_does_not_bind_on_press",
           !_wcsicmp(edit_before, info.active));
    LPARAM back = film_position(panel, 175, 2 * 42 + 35);
    POINT target = {(short)LOWORD(back), (short)HIWORD(back)};
    MapWindowPoints(panel, source_panel, &target, 1);
    back = MAKELPARAM(target.x, target.y);
    SendMessageW(source_panel, WM_MOUSEMOVE, MK_LBUTTON, back);
    LONGLONG start_return = drag_clock_us();
    SendMessageW(source_panel, WM_LBUTTONUP, 0, back);
    record(source_panel == panel ? "return_drop_us" : "native_return_drop_us",
           (int)(drag_clock_us() - start_return));
    if (restore_hidden) {
      ShowWindow(source_panel, SW_HIDE);
    }
    api->info(fixed, &info);
    record(source_panel == panel ? "return_keeps_editor_and_row"
                                 : "native_return_keeps_editor_and_row",
           !*(int*)(set + 0x34) && api->row(fixed, 3, &current) &&
               current.cookie == original[3].cookie &&
               (current.source & CelManual) &&
               !(current.source & CelLightTable) &&
               !_wcsicmp(info.active, edit_before));
    if (stage == WaitForColdReference) {
      RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
      LPARAM heading = film_position(panel, 175, 4 * 42 + 12);
      SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON,
                   film_position(panel, 175, 3 * 42 + 12));
      SendMessageW(panel, WM_MOUSEMOVE, MK_LBUTTON, heading);
      LONGLONG start_repeat = drag_clock_us();
      SendMessageW(panel, WM_LBUTTONUP, 0, heading);
      record("repeat_drop_us", (int)(drag_clock_us() - start_repeat));
      stage = WaitForWarmReference;
      return;
    }
    // Move two selected cels and return them before idle preparation runs.
    RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON,
                 film_position(panel, 175, 12));
    SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, 12));
    SendMessageW(panel, WM_LBUTTONDOWN, MK_CONTROL,
                 film_position(panel, 175, 54));
    SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, 54));
    film_command(panel, 113, 0);
    record("batch_registration", *(int*)(set + 0x34) == 2);
    RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    drag_panel_row(panel, 3 * 42 + 12, 4, FALSE);
    BOOL returned = *(int*)(set + 0x34) == 0;
    for (unsigned i = 0; i < 4; ++i) {
      returned &=
          api->row(fixed, i, &current) && current.cookie == original[i].cookie;
    }
    record("batch_return_keeps_order_and_editor",
           returned && api->info(fixed, &info) &&
               !_wcsicmp(info.active, original[0].path));
    SendMessageW(panel, WM_LBUTTONDOWN, MK_LBUTTON,
                 film_position(panel, 175, 12));
    SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, 12));
    SendMessageW(panel, WM_LBUTTONDOWN, MK_CONTROL,
                 film_position(panel, 175, 96));
    SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, 96));
    RedrawWindow(panel, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
    HDC dc = GetDC(panel);
    RECT editing = film_rect(panel, 0), secondary = film_rect(panel, 2);
    int x = editing.right - 26;
    COLORREF other_blue = GetPixel(dc, x, (secondary.top + secondary.bottom) / 2);
    COLORREF edit_blue = GetPixel(dc, x, (editing.top + editing.bottom) / 2);
    record("secondary_selection_light_blue", other_blue == RGB(195, 222, 248));
    record("editing_selection_dark_blue", edit_blue != CLR_INVALID &&
           GetBValue(edit_blue) > GetRValue(edit_blue) + 50 &&
           GetRValue(edit_blue) < GetRValue(other_blue));
    ReleaseDC(panel, dc);
    drag_panel_row(panel, 12, 165, FALSE);
    const unsigned order[] = {1, 3, 0, 2};
    BOOL block = TRUE;
    for (unsigned i = 0; i < 4; ++i) {
      block &= api->row(fixed, i, &current) &&
               current.cookie == original[order[i]].cookie &&
               !!current.selected == (i >= 2);
    }
    api->info(fixed, &info);
    record("drag_selected_rows_in_order",
           block && !_wcsicmp(info.active, original[0].path));
    BOOL next = api->step(fixed, 1) && api->info(fixed, &info) &&
                !_wcsicmp(info.active, original[2].path);
    record("navigation_after_drag", next);
    drag_panel_row(panel, 55, 2, FALSE);
    record("drag_unselected_row_keeps_editor",
           api->row(fixed, 0, &current) &&
               current.cookie == original[3].cookie &&
               api->info(fixed, &info) &&
               !_wcsicmp(info.active, original[2].path));
    drag_panel_row(panel, 12, 165, TRUE);
    record("cancel_drag_preserves_order",
           api->row(fixed, 0, &current) &&
               current.cookie == original[3].cookie && GetCapture() != panel);
    SendMessageW(panel, WM_LBUTTONDOWN, 0, film_position(panel, 175, 138));
    SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, 138));
    film_command(panel, 110, 0);
    RetasCanvasRow button_removed;
    record("trash_removes_selected", !api->row(fixed, 3, &button_removed));
    SendMessageW(panel, WM_LBUTTONDOWN, 0, film_position(panel, 175, 96));
    SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, 96));
    record("panel_has_keyboard_focus", GetFocus() == panel);
    PostMessageW(GetFocus(), WM_KEYDOWN, VK_DELETE, 1);
    stage = 42;
    return;
  }
  if (stage == 42) {
    DWORD fixed = newest;
    HWND panel = FindWindowW(NULL, L"胶片图层");
    // Single-select the second row, remove it and try a stale preload
    // completion.
    RetasCanvasRow old = {0};
    api->row(fixed, 1, &old);
    SendMessageW(panel, WM_LBUTTONDOWN, 0, film_position(panel, 175, 54));
    SendMessageW(panel, WM_LBUTTONUP, 0, film_position(panel, 175, 54));
    SendMessageW(panel, WM_KEYDOWN, VK_DELETE, 0);
    RetasCanvasRow survivor;
    BOOL remains = api->row(fixed, 0, &survivor);
    record("remove_one", remains && !api->row(fixed, 1, &survivor));
    record("removed_stays_removed", api->add(fixed, old.path, CelPreload) == 0);
    DWORD restored = api->add(fixed, old.path, CelManual);
    record("explicit_readd", restored && restored != old.cookie);
    SendMessageW(panel, WM_LBUTTONDOWN, MK_CONTROL,
                 film_position(panel, 175, 54));
    SendMessageW(panel, WM_KEYDOWN, VK_DELETE, 0);
    closing = fixed;
    stage = 11;
    return;
  }
  if (stage == 11) {
    if (api->info(closing, &info)) {
      return;
    }
    record("remove_all_closes_only_target", api->info(previous_canvas, &info));
    HWND original_palette = *(HWND*)(light_palette() + 4);
    record("close_native_copy",
           DestroyWindow(film_window()) && IsWindow(original_palette));
    KillTimer(NULL, id);
    record("finished", 1);
  }
}
BOOL WINAPI RetasPluginInit(const RetasHost* h, RetasPlugin* p) {
  native_init();
  AddVectoredExceptionHandler(1, trace_fault);
  test_keys = h->service(RETAS_SHORTCUT_SERVICE_V2);
  light = h->service(RETAS_CANVAS_LIGHT_TABLE);
  held_mask = h->service(RETAS_INSPECTION_MODIFIERS);
  api = h->service(RETAS_CEL_CANVAS);
  return api && GetEnvironmentVariableW(L"RETAS_CEL_QA", log_path, MAX_PATH) &&
         SetTimer(NULL, 0, 150, run);
}
