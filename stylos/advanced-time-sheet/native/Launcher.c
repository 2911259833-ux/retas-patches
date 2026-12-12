#define WIN32_LEAN_AND_MEAN
// clang-format off
#include <windows.h>  // Required before the dependent Windows headers.
// clang-format on

#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#include "plugin.h"  // NOLINT(build/include_subdir): DevKit include path.

enum {
  EditorCommand = 0x6eb1,
  DefaultCommand = 0x6eb2,
  ScoreButton = 0x6eb3,
  ChildDpiChanged = 0x02e3
};
static const WCHAR label[] = L"高级摄影表…";
static const WCHAR auto_label[] = L"默认打开高级摄影表";
static const WCHAR settings[] = L"Software\\RETAS\\AdvancedTimeSheet";
static const WCHAR hover_property[] = L"Retas.AdvancedTimeSheet.Button.Hover";
static const WCHAR seen_property[] = L"Retas.AdvancedTimeSheet.Seen.v2";
static HWND frame;
static HWND menu_score;
static BOOL auto_open;
static const ULONG_PTR open_drawing_message = 0x41545344;  /* ATSD */
static const ULONG_PTR open_project_message = 0x4154534a;  /* ATSJ */
static const ULONG_PTR open_original_message = 0x4154534b; /* ATSK */
static const WCHAR route_property[] = L"Retas.ATS.Route.v2";

typedef struct DrawingRequest {
  WCHAR score[MAX_PATH];
  WCHAR drawing[MAX_PATH]; /* Empty for a host-selection probe. */
} DrawingRequest;

static BOOL class_is(HWND window, LPCWSTR name) {
  WCHAR actual[40];
  return window && GetClassNameW(window, actual, ARRAYSIZE(actual)) &&
         !wcscmp(actual, name);
}

static HWND score_ancestor(HWND window) {
  for (; window && window != frame; window = GetParent(window))
    if (class_is(window, L"CScoreWindow"))
      return window;
  return NULL;
}

static HWND active_score(void) {
  HWND score = score_ancestor(GetFocus());
  if (score)
    return score;
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  return mdi ? score_ancestor((HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0))
             : NULL;
}

static BOOL read_pointer(const void* location, void** result) {
  SIZE_T count = 0;
  return ReadProcessMemory(GetCurrentProcess(), location, result,
                           sizeof(*result), &count) &&
         count == sizeof(*result);
}

static BOOL absolute_sxf(const WCHAR* path) {
  if (!((path[0] && path[1] == L':' && path[2] == L'\\') ||
        (path[0] == L'\\' && path[1] == L'\\')))
    return FALSE;
  const WCHAR* ext = wcsrchr(path, L'.');
  if (!ext || _wcsicmp(ext, L".sxf"))
    return FALSE;
  DWORD attrs = GetFileAttributesW(path);
  return attrs != INVALID_FILE_ATTRIBUTES &&
         !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL score_path(HWND score, WCHAR path[MAX_PATH]) {
  // Stylos 2.6.0 score-window and score-document classes, pinned to the
  // supported image. Verify both vtables before consulting its path adapter.
  BYTE* image = (BYTE*)GetModuleHandleW(NULL);
  BYTE* window = (BYTE*)GetWindowLongPtrW(score, GWLP_USERDATA);
  void* window_type = NULL;
  void* doc = NULL;
  void* doc_type = NULL;
  void* adapter = NULL;
  if (!window || !read_pointer(window, &window_type) ||
      window_type != image + 0x5d287c || !read_pointer(window + 0x98, &doc) ||
      !doc || !read_pointer(doc, &doc_type) || doc_type != image + 0x5dc9cc ||
      !read_pointer(image + 0x5cfe94, &adapter) || !adapter)
    return FALSE;
  MEMORY_BASIC_INFORMATION region;
  if (!VirtualQuery(adapter, &region, sizeof(region)) ||
      region.State != MEM_COMMIT ||
      !(region.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                          PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
    return FALSE;
  typedef void(__thiscall * PathText)(void*, char*);
  char raw[8192] = {0};
  ((PathText)adapter)((BYTE*)doc + 0x10, raw);
  raw[sizeof(raw) - 1] = 0;
  return raw[0] && MultiByteToWideChar(CP_ACP, 0, raw, -1, path, MAX_PATH) &&
         absolute_sxf(path);
}

typedef struct SeekDocument {
  const WCHAR* path;
  HWND window;
} SeekDocument;

static BOOL CALLBACK find_score(HWND window, LPARAM value) {
  SeekDocument* seek = (SeekDocument*)value;
  WCHAR actual[MAX_PATH];
  if (class_is(window, L"CScoreWindow") && score_path(window, actual) &&
      !_wcsicmp(actual, seek->path)) {
    seek->window = window;
    return FALSE;
  }
  return TRUE;
}

static BYTE* drawing_path(HWND window, WCHAR actual[MAX_PATH]) {
  if (!class_is(window, L"CCelWindow"))
    return NULL;
  BYTE* image = (BYTE*)GetModuleHandleW(NULL);
  BYTE* object = (BYTE*)GetWindowLongPtrW(window, GWLP_USERDATA);
  void *window_type = NULL, *document = NULL, *document_type = NULL;
  if (!object || !read_pointer(object, &window_type) ||
      window_type != image + 0x5d279c ||
      !read_pointer(object + 0x98, &document) || !document ||
      !read_pointer(document, &document_type) ||
      document_type != image + 0x5d85f4)
    return NULL;
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
  typedef void(__thiscall * PathText)(const void*, char*);
  PathText path_text = common
                           ? (PathText)GetProcAddress(
                                 common, "?GetNativePath@RCFilePath@@QBEXQAD@Z")
                           : NULL;
  if (!path_text)
    return NULL;
  char raw[8192] = {0};
  path_text((BYTE*)document + 0x10, raw);
  raw[sizeof(raw) - 1] = 0;
  return raw[0] && MultiByteToWideChar(CP_ACP, 0, raw, -1, actual, MAX_PATH)
             ? object
             : NULL;
}

static BOOL CALLBACK find_drawing(HWND window, LPARAM value) {
  SeekDocument* seek = (SeekDocument*)value;
  WCHAR actual[MAX_PATH];
  if (!drawing_path(window, actual) || _wcsicmp(actual, seek->path))
    return TRUE;
  seek->window = window;
  return FALSE;
}

static BOOL switch_drawing(HWND window, const WCHAR* requested) {
  typedef struct {
    DWORD slots[4];
  } NativePath;
  typedef void(__thiscall * PathLife)(NativePath*);
  typedef void(__thiscall * PathSet)(NativePath*, char*);
  typedef int(__thiscall * Switch)(BYTE*, NativePath*, int, int, int);
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
  if (!common)
    return FALSE;
  PathLife init = (PathLife)GetProcAddress(common, "??0RCFilePath@@QAE@XZ");
  PathLife destroy = (PathLife)GetProcAddress(common, "??1RCFilePath@@UAE@XZ");
  PathSet set =
      (PathSet)GetProcAddress(common, "?SetNativePath@RCFilePath@@QAEXQAD@Z");
  char path[2 * MAX_PATH];
  BOOL substituted = FALSE;
  WCHAR actual[MAX_PATH];
  BYTE* object = drawing_path(window, actual);
  BYTE* entry = (BYTE*)GetModuleHandleW(NULL) + 0x6f3a0;
  static const BYTE prologue[] = {0x55, 0x8b, 0xec, 0x6a, 0xff, 0x68};
  BYTE observed[sizeof(prologue)];
  SIZE_T bytes = 0;
  if (!object || !init || !destroy || !set ||
      !ReadProcessMemory(GetCurrentProcess(), entry, observed, sizeof(observed),
                         &bytes) ||
      bytes != sizeof(observed) ||
      memcmp(observed, prologue, sizeof(observed)) ||
      !WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, requested, -1, path,
                           sizeof(path), NULL, &substituted) ||
      substituted)
    return FALSE;
  NativePath target;
  init(&target);
  set(&target, path);
  /* Keep the native save/cancel dialog enabled when switching dirty artwork. */
  BOOL result = ((Switch)entry)(object, &target, 1, 1, 0);
  destroy(&target);
  return result && drawing_path(window, actual) && !_wcsicmp(actual, requested);
}

static BOOL drawing_in_shot(const WCHAR* score, const WCHAR* drawing) {
  if (!absolute_sxf(score))
    return FALSE;
  const WCHAR* slash = wcsrchr(score, L'\\');
  if (!slash)
    return FALSE;
  size_t root_length = (size_t)(slash - score) + 1;
  WCHAR normalized[MAX_PATH];
  DWORD length = GetFullPathNameW(drawing, MAX_PATH, normalized, NULL);
  if (!length || length >= MAX_PATH || _wcsicmp(normalized, drawing) ||
      _wcsnicmp(score, drawing, root_length))
    return FALSE;
  const WCHAR* extension = wcsrchr(drawing, L'.');
  const WCHAR* allowed[] = {L".dga", L".cel",  L".jpg", L".jpeg", L".png",
                            L".tif", L".tiff", L".bmp", L".tga",  L".cpg"};
  BOOL supported = FALSE;
  for (size_t i = 0; extension && i < ARRAYSIZE(allowed); ++i)
    if (!_wcsicmp(extension, allowed[i])) {
      supported = TRUE;
      break;
    }
  DWORD attrs = GetFileAttributesW(drawing);
  return supported && attrs != INVALID_FILE_ATTRIBUTES &&
         !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

enum { CompleteButton = 0x6eb4, RotateLeftButton = 0x6e40 };
static const WCHAR editor_property[] = L"Retas.ATS.ProjectEditor.v1";
static DWORD last_canvas_check;
static WCHAR previous_drawing[MAX_PATH];
static HWND previous_editor;
static DWORD_PTR previous_follow_mode;
static BOOL native_request;

typedef struct DrawingContext {
  DrawingRequest request;
  HWND editor;
  DWORD_PTR state;
  int scores, editors;
  BOOL attached;
} DrawingContext;

static BOOL CALLBACK canvas_score(HWND child, LPARAM value) {
  DrawingContext* context = (DrawingContext*)value;
  WCHAR score[MAX_PATH];
  if (class_is(child, L"CScoreWindow") && score_path(child, score) &&
      drawing_in_shot(score, context->request.drawing)) {
    ++context->scores;
    wcscpy(context->request.score, score);
  }
  return context->scores < 2;
}

static BOOL CALLBACK canvas_editor(HWND window, LPARAM value) {
  DrawingContext* context = (DrawingContext*)value;
  HWND owner = (HWND)GetPropW(window, L"Retas.ATS.Host.v1");
  if (!owner)
    owner = GetWindow(window, GW_OWNER); /* Older editors. */
  if (!GetPropW(window, editor_property) ||
      (context->attached ? owner != frame : owner && owner != frame))
    return TRUE;
  COPYDATASTRUCT packet = {0x41545351, sizeof(context->request),
                           &context->request};
  DWORD_PTR result = 0;
  if (SendMessageTimeoutW(window, WM_COPYDATA, (WPARAM)frame, (LPARAM)&packet,
                          SMTO_ABORTIFHUNG, 150, &result) &&
      ((result & 3) == 1 || (result & 3) == 2)) {
    ++context->editors;
    context->editor = window;
    context->state = result;
  }
  return context->editors < 2;
}

static BOOL current_canvas(HWND canvas, DrawingContext* context) {
  if (!drawing_path(canvas, context->request.drawing))
    return FALSE;
  EnumChildWindows(frame, canvas_score, (LPARAM)context);
  /* An open score is useful corroboration. With it closed, the editor
     validates the actual canvas file against its own registered bank. */
  if (context->scores > 1)
    return FALSE;
  context->attached = TRUE;
  EnumWindows(canvas_editor, (LPARAM)context);
  if (!context->editors) {
    context->attached = FALSE;
    EnumWindows(canvas_editor, (LPARAM)context);
  }
  return context->editors == 1;
}

static void canvas_command(const DrawingContext* context, ULONG_PTR kind) {
  COPYDATASTRUCT packet = {kind, sizeof(context->request),
                           (void*)&context->request};
  DWORD_PTR result;
  SendMessageTimeoutW(context->editor, WM_COPYDATA, (WPARAM)frame,
                      (LPARAM)&packet, SMTO_ABORTIFHUNG, 200, &result);
}

static void place_complete(HWND canvas, HWND button) {
  HWND rotate = GetDlgItem(canvas, RotateLeftButton);
  RECT rect;
  if (!rotate || !IsWindowVisible(rotate) || !GetWindowRect(rotate, &rect)) {
    ShowWindow(button, SW_HIDE);
    return;
  }
  MapWindowPoints(NULL, canvas, (POINT*)&rect, 2);
  int height = rect.bottom - rect.top;
  int width = 4 * height;
  int left = rect.left - width - height / 4;
  if (height <= 0 || left < 466) {
    ShowWindow(button, SW_HIDE);
    return;
  }
  SetWindowPos(button, NULL, left, rect.top, width, height,
               SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
}

static LRESULT CALLBACK canvas_proc(HWND window, UINT message, WPARAM wp,
                                    LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  HWND button = (HWND)data;
  if (message == WM_COMMAND && LOWORD(wp) == CompleteButton &&
      (HWND)lp == button && !native_request) {
    DrawingContext context = {0};
    native_request = TRUE;
    if (current_canvas(window, &context)) {
      canvas_command(&context, 0x41545354);
      last_canvas_check = GetTickCount() - 750;
    }
    native_request = FALSE;
    return 0;
  }
  if (message == WM_NCDESTROY)
    RemoveWindowSubclass(window, canvas_proc, id);
  LRESULT result = DefSubclassProc(window, message, wp, lp);
  if (message == WM_SIZE)
    place_complete(window, button);
  return result;
}

static void check_canvas(void) {
  if (native_request || GetTickCount() - last_canvas_check < 750)
    return;
  last_canvas_check = GetTickCount();
  HWND mdi = FindWindowExW(frame, NULL, L"MDIClient", NULL);
  HWND canvas = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  if (!class_is(canvas, L"CCelWindow")) {
    previous_drawing[0] = 0;
    previous_editor = NULL;
    return;
  }
  HWND button = GetDlgItem(canvas, CompleteButton);
  if (!button && GetDlgItem(canvas, RotateLeftButton)) {
    button = CreateWindowExW(
        0, L"BUTTON", L"标记完成", WS_CHILD | BS_PUSHBUTTON, 0, 0, 0, 0, canvas,
        (HMENU)(UINT_PTR)CompleteButton, GetModuleHandleW(NULL), NULL);
    if (button && !SetWindowSubclass(canvas, canvas_proc, CompleteButton,
                                     (DWORD_PTR)button)) {
      DestroyWindow(button);
      button = NULL;
    }
    if (button)
      SendMessageW(button, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT),
                   FALSE);
  }
  DrawingContext context = {0};
  native_request = TRUE;
  BOOL available = current_canvas(canvas, &context);
  if (button) {
    place_complete(canvas, button);
    EnableWindow(button, available);
    SetWindowTextW(button, available && (context.state & 3) == 2 ? L"取消完成"
                                                                 : L"标记完成");
  }
  DWORD_PTR follow_mode = available ? context.state & 12 : 0;
  if (follow_mode && (follow_mode != previous_follow_mode ||
                      context.editor != previous_editor ||
                      _wcsicmp(previous_drawing, context.request.drawing))) {
    previous_editor = context.editor;
    wcscpy(previous_drawing, context.request.drawing);
    canvas_command(&context, 0x41545346);
  }
  previous_follow_mode = follow_mode;
  native_request = FALSE;
}

static BOOL drop_document(HWND window, const WCHAR* path) {
  if (!(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_ACCEPTFILES))
    return FALSE;
  size_t path_bytes = (wcslen(path) + 1) * sizeof(WCHAR);
  HGLOBAL drop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT,
                             sizeof(DROPFILES) + path_bytes + sizeof(WCHAR));
  if (!drop)
    return FALSE;
  DROPFILES* payload = (DROPFILES*)GlobalLock(drop);
  if (!payload) {
    GlobalFree(drop);
    return FALSE;
  }
  payload->pFiles = sizeof(DROPFILES);
  payload->fWide = TRUE;
  memcpy((BYTE*)payload + sizeof(DROPFILES), path, path_bytes);
  GlobalUnlock(drop);
  SendMessageW(window, WM_DROPFILES, (WPARAM)drop, 0);
  return TRUE;
}

static BOOL original_bank(const WCHAR* score, const WCHAR* path) {
  const WCHAR* root = wcsrchr(score, L'\\');
  if (!root || !drawing_in_shot(score, path))
    return FALSE;
  const WCHAR* bank = path + (root - score) + 1;
  const WCHAR* end = wcschr(bank, L'\\');
  if (!end)
    return FALSE;
  const WCHAR* names[] = {L"Key Animation", L"原画", L"原畫", L"原"};
  for (size_t i = 0; i < ARRAYSIZE(names); ++i)
    if ((size_t)(end - bank) == wcslen(names[i]) &&
        !_wcsnicmp(bank, names[i], end - bank))
      return TRUE;
  return FALSE;
}

#include "LightTable.h"

static LRESULT open_drawing(HWND window, HWND sender,
                            const COPYDATASTRUCT* packet) {
  if (!packet || packet->cbData != sizeof(DrawingRequest) || !packet->lpData)
    return 0;
  const DrawingRequest* request = (const DrawingRequest*)packet->lpData;
  if (!wmemchr(request->score, 0, MAX_PATH) ||
      !wmemchr(request->drawing, 0, MAX_PATH) || !absolute_sxf(request->score))
    return 0;
  SeekDocument score = {request->score, NULL};
  EnumChildWindows(window, find_score, (LPARAM)&score);
  if (packet->dwData == open_project_message) {
    if (!sender || !GetPropW(sender, editor_property) ||
        !drawing_in_shot(request->score, request->drawing) ||
        !IsWindowEnabled(window))
      return 0;
    if (score.window)
      return 1;
    /* Use the ordinary native document opener; it owns any save/cancel
       prompts and does not receive an instruction to close other documents. */
    return drop_document(window, request->score) ? 2 : 0;
  }
  if (!score.window)
    return 0;
  if (!request->drawing[0])
    return 1;
  if (!drawing_in_shot(request->score, request->drawing) ||
      !IsWindowEnabled(window))
    return 0;
  SeekDocument drawing = {request->drawing, NULL};
  EnumChildWindows(window, find_drawing, (LPARAM)&drawing);
  HWND mdi = FindWindowExW(window, NULL, L"MDIClient", NULL);
  if (drawing.window && mdi) {
    SendMessageW(mdi, WM_MDIACTIVATE, (WPARAM)drawing.window, 0);
    return 1;
  }
  if (mdi) {
    HWND active = (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0);
    WCHAR actual[MAX_PATH];
    BOOL original = packet->dwData == open_original_message;
    HWND usable = NULL;
    if (original) {
      if (original_bank(request->score, request->drawing)) {
        for (HWND child = GetWindow(mdi, GW_CHILD); child;
             child = GetWindow(child, GW_HWNDNEXT)) {
          if (!drawing_path(child, actual) ||
              !original_bank(request->score, actual))
            continue;
          usable = child;
          if (child == active)
            break;
        }
      }
    } else {
      usable = drawing_path(active, actual) &&
                       drawing_in_shot(request->score, actual)
                   ? active
                   : NULL;
      for (HWND child = GetWindow(mdi, GW_CHILD); !usable && child;
           child = GetWindow(child, GW_HWNDNEXT))
        if (drawing_path(child, actual) &&
            drawing_in_shot(request->score, actual))
          usable = child;
    }
    if (usable) {
      SendMessageW(mdi, WM_MDIACTIVATE, (WPARAM)usable, 0);
      return switch_drawing(usable, request->drawing) ? 1 : 3;
    }
  }
  // Stylos 2.6's DrawFrameWnd handles WM_DROPFILES using its normal document
  // opener and calls DragFinish. Construct the drop locally on its UI thread.
  if (!drop_document(window, request->drawing))
    return 0;
  EnumChildWindows(window, find_drawing, (LPARAM)&drawing);
  return drawing.window
             ? 1
             : 2; /* Native request delivered; window not confirmed. */
}

static void launch(HWND score, BOOL automatic) {
  WCHAR file[MAX_PATH], path[MAX_PATH] = L"", argument[MAX_PATH + 64];
  if (!score_path(score, path)) {
    if (automatic)
      return;
    path[0] = L'\0';
  }
  DWORD length = GetModuleFileNameW(NULL, file, ARRAYSIZE(file));
  if (!length || length >= ARRAYSIZE(file))
    return;
  WCHAR* leaf = wcsrchr(file, L'\\');
  if (!leaf ||
      ARRAYSIZE(file) - (leaf - file) < ARRAYSIZE(L"\\AdvancedTimeSheet.exe"))
    return;
  wcscpy(leaf, L"\\AdvancedTimeSheet.exe");
  int n = swprintf(argument, ARRAYSIZE(argument), L"--host-score %u \"%ls\"",
                   (unsigned int)(UINT_PTR)frame, path);
  if (n < 0 || n >= (int)ARRAYSIZE(argument))
    return;
  if ((INT_PTR)ShellExecuteW(frame, L"open", file, argument, NULL,
                             SW_SHOWNORMAL) <= 32 &&
      !automatic)
    MessageBoxW(frame, L"无法打开高级摄影表。请核对插件管理器中的安装。", label,
                MB_ICONWARNING);
}

static void place_button(HWND score, HWND button) {
  if (!button)
    return;
  RECT client;
  if (!GetClientRect(score, &client))
    return;
  typedef UINT(WINAPI * DpiForWindow)(HWND);
  DpiForWindow query = (DpiForWindow)GetProcAddress(
      GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
  UINT dpi = query ? query(score) : 96;
  if (!dpi)
    dpi = 96;
  int width = MulDiv(107, dpi, 96);
  BOOL fits = client.right >= MulDiv(385, dpi, 96);
  if (fits)
    SetWindowPos(button, HWND_TOP, client.right - width - MulDiv(6, dpi, 96),
                 MulDiv(2, dpi, 96), width, MulDiv(23, dpi, 96),
                 SWP_NOACTIVATE);
  ShowWindow(button, fits ? SW_SHOWNOACTIVATE : SW_HIDE);
}

/* Aqua's five-stop gel, mirrored in GDI for the existing native child button.
 * Only this child is owner-drawn. The parent retains the stock controls. */
static COLORREF blend(COLORREF a, COLORREF b, int weight) {
  return RGB((GetRValue(a) * (256 - weight) + GetRValue(b) * weight) / 256,
             (GetGValue(a) * (256 - weight) + GetGValue(b) * weight) / 256,
             (GetBValue(a) * (256 - weight) + GetBValue(b) * weight) / 256);
}

static LRESULT CALLBACK gel_hover(HWND window, UINT message, WPARAM wp,
                                  LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  (void)data;
  if (message == WM_MOUSEMOVE && !GetPropW(window, hover_property)) {
    TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
    TrackMouseEvent(&track);
    SetPropW(window, hover_property, (HANDLE)(UINT_PTR)1);
    InvalidateRect(window, NULL, FALSE);
  }
  if (message == WM_MOUSELEAVE) {
    RemovePropW(window, hover_property);
    InvalidateRect(window, NULL, FALSE);
  }
  if (message == WM_NCDESTROY) {
    RemovePropW(window, hover_property);
    RemoveWindowSubclass(window, gel_hover, id);
  }
  return DefSubclassProc(window, message, wp, lp);
}

/* A capsule sampled at four-by-four subpixels. Using the same silhouette
 * for the rim, body, highlights and shadow keeps every layer antialiased.
 * The gradient and highlight proportions follow Aqua's button component. */
enum { subpixels = 8, sample_count = 16 };

static int capsule_coverage(int x, int y, RECT box) {
  int left = box.left * subpixels, right = box.right * subpixels;
  int top = box.top * subpixels, bottom = box.bottom * subpixels;
  int radius = (bottom - top) / 2, middle = top + radius;
  if (radius <= 0 || right - left < 2 * radius)
    return 0;
  int count = 0;
  for (int sy = 1; sy < subpixels; sy += 2) {
    int dy = y * subpixels + sy - middle;
    for (int sx = 1; sx < subpixels; sx += 2) {
      int position = x * subpixels + sx, dx = 0;
      if (position < left + radius)
        dx = position - left - radius;
      else if (position > right - radius)
        dx = position - right + radius;
      if (dx * (int64_t)dx + dy * (int64_t)dy < radius * (int64_t)radius)
        ++count;
    }
  }
  return count;
}

static DWORD dib_pixel(COLORREF color) {
  return ((DWORD)GetRValue(color) << 16) | ((DWORD)GetGValue(color) << 8) |
         GetBValue(color);
}

static void paint_gel(DWORD* pixels, int width, int height, BOOL pressed,
                      BOOL enabled, BOOL hover) {
  const int unit = height / 23 > 0 ? height / 23 : 1;
  const int top = (pressed ? 2 : 1) * unit, bottom = height - 2 * unit;
  RECT body = {2 * unit, top, width - 2 * unit, bottom};
  RECT core = body, shadow = body;
  InflateRect(&core, -unit, -unit);
  OffsetRect(&shadow, 0, unit);
  InflateRect(&shadow, unit, unit);
  RECT cap = {width * 7 / 100 + 2 * unit, top + 2 * unit,
              width - width * 7 / 100 - 2 * unit,
              top + (bottom - top) * 48 / 100};
  const int stops[] = {0, 42, 51, 78, 100};
  const COLORREF gel[] = {RGB(197, 251, 254), RGB(90, 217, 233),
                          RGB(26, 151, 180), RGB(75, 199, 219),
                          RGB(177, 246, 248)};
  COLORREF background = GetSysColor(COLOR_BTNFACE);
  COLORREF rim = enabled ? RGB(46, 140, 161) : RGB(143, 156, 158);
  for (int y = 0; y < height; ++y) {
    int relative = 100 * (y - top) / (bottom - top - 1);
    if (relative < 0)
      relative = 0;
    if (relative > 100)
      relative = 100;
    int i = 0;
    while (i < 3 && relative > stops[i + 1])
      ++i;
    COLORREF face =
        blend(gel[i], gel[i + 1],
              256 * (relative - stops[i]) / (stops[i + 1] - stops[i]));
    if (pressed)
      face = blend(face, RGB(17, 103, 125), 41);
    else if (hover)
      face = blend(face, RGB(235, 255, 255), 36);
    if (!enabled)
      face = blend(face, RGB(201, 203, 203), 166);
    int light =
        cap.bottom > cap.top && y >= cap.top && y < cap.bottom
            ? (enabled ? 215 : 130) * (cap.bottom - y) / (cap.bottom - cap.top)
            : 0;
    for (int x = 0; x < width; ++x) {
      COLORREF pixel =
          blend(background, RGB(86, 117, 123),
                capsule_coverage(x, y, shadow) * 56 / sample_count);
      int outer = capsule_coverage(x, y, body);
      if (outer) {
        int inner = capsule_coverage(x, y, core);
        COLORREF color = blend(rim, face, 256 * inner / outer);
        if (light)
          color = blend(color, RGB(255, 255, 255),
                        light * capsule_coverage(x, y, cap) / sample_count);
        pixel = blend(pixel, color, 256 * outer / sample_count);
      }
      pixels[y * width + x] = dib_pixel(pixel);
    }
  }
}

static void native_button(const DRAWITEMSTRUCT* item) {
  const int width = item->rcItem.right - item->rcItem.left,
            height = item->rcItem.bottom - item->rcItem.top;
  if (width < 12 || height < 10)
    return;
  HDC dc = CreateCompatibleDC(item->hDC);
  if (!dc)
    return;
  BITMAPINFO info = {
      {sizeof(info.bmiHeader), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0},
      {{0}}};
  void* pixels = NULL;
  HBITMAP bitmap =
      CreateDIBSection(item->hDC, &info, DIB_RGB_COLORS, &pixels, NULL, 0);
  if (!bitmap) {
    DeleteDC(dc);
    return;
  }
  HGDIOBJ previous = SelectObject(dc, bitmap);
  BOOL pressed = (item->itemState & ODS_SELECTED) != 0;
  BOOL enabled = (item->itemState & ODS_DISABLED) == 0;
  BOOL hover = GetPropW(item->hwndItem, hover_property) != NULL;
  paint_gel(pixels, width, height, pressed, enabled, hover);

  LOGFONTW font = {0};
  GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(font), &font);
  font.lfHeight = -(height * 54 / 100);
  font.lfWeight = FW_BOLD;
  font.lfQuality = CLEARTYPE_QUALITY;
  HFONT face = CreateFontIndirectW(&font);
  HGDIOBJ old_font = face ? SelectObject(dc, face) : NULL;
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, enabled ? RGB(0, 0, 0) : RGB(82, 89, 89));
  RECT area = {2, pressed ? 2 : 1, width - 2, height - 2};
  DrawTextW(dc, L"高级摄影表", -1, &area,
            DT_VCENTER | DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
  if (item->itemState & ODS_FOCUS) {
    InflateRect(&area, -8, -2);
    DrawFocusRect(dc, &area);
  }
  if (face) {
    SelectObject(dc, old_font);
    DeleteObject(face);
  }
  BitBlt(item->hDC, item->rcItem.left, item->rcItem.top, width, height, dc, 0,
         0, SRCCOPY);
  SelectObject(dc, previous);
  DeleteObject(bitmap);
  DeleteDC(dc);
}

static LRESULT CALLBACK score_proc(HWND window, UINT message, WPARAM wp,
                                   LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  HWND button = (HWND)data;
  if (message == WM_DRAWITEM && wp == ScoreButton && lp &&
      ((const DRAWITEMSTRUCT*)lp)->hwndItem == button) {
    native_button((const DRAWITEMSTRUCT*)lp);
    return TRUE;
  }
  if (message == WM_COMMAND && LOWORD(wp) == ScoreButton &&
      (HWND)lp == button) {
    launch(window, FALSE);
    return 0;
  }
  if (message == WM_NCDESTROY) {
    RemovePropW(window, seen_property);
    RemoveWindowSubclass(window, score_proc, id);
  }
  LRESULT result = DefSubclassProc(window, message, wp, lp);
  if (message == WM_SIZE || message == ChildDpiChanged)
    place_button(window, button);
  return result;
}

static void attach_score(HWND score) {
  if (!score || GetDlgItem(score, ScoreButton))
    return;
  HWND button = CreateWindowExW(
      0, L"BUTTON", L"高级摄影表", WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, score,
      (HMENU)(UINT_PTR)ScoreButton, GetModuleHandleW(NULL), NULL);
  if (!button)
    return;
  SendMessageW(button, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT),
               FALSE);
  if (!SetWindowSubclass(score, score_proc, ScoreButton, (DWORD_PTR)button)) {
    DestroyWindow(button);
    return;
  }
  SetWindowSubclass(button, gel_hover, ScoreButton, 0);
  place_button(score, button);
}

static HMENU score_menu(HWND window) {
  HMENU menu = GetMenu(window);
  for (int i = 0; i < GetMenuItemCount(menu); ++i) {
    WCHAR title[96];
    if (!GetMenuStringW(menu, i, title, ARRAYSIZE(title), MF_BYPOSITION))
      continue;
    if (wcsstr(title, L"摄影表") || wcsstr(title, L"攝影表") ||
        wcsstr(title, L"タイムシート") || wcsstr(title, L"Time Sheet"))
      return GetSubMenu(menu, i);
  }
  return NULL;
}

static void update_menu(HWND window) {
  HMENU menu = score_menu(window);
  if (!menu)
    return;
  if (GetMenuState(menu, EditorCommand, MF_BYCOMMAND) == (UINT)-1) {
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, EditorCommand, label);
    AppendMenuW(menu, MF_STRING, DefaultCommand, auto_label);
  }
  EnableMenuItem(menu, EditorCommand,
                 MF_BYCOMMAND | (active_score() ? MF_ENABLED : MF_GRAYED));
  CheckMenuItem(menu, DefaultCommand,
                MF_BYCOMMAND | (auto_open ? MF_CHECKED : MF_UNCHECKED));
}

static LRESULT CALLBACK frame_proc(HWND window, UINT message, WPARAM wp,
                                   LPARAM lp, UINT_PTR id, DWORD_PTR data) {
  (void)data;
  if (message == WM_COPYDATA && lp) {
    const COPYDATASTRUCT* packet = (const COPYDATASTRUCT*)lp;
    if (packet->dwData == light_add_message ||
        packet->dwData == light_track_message ||
        packet->dwData == light_begin_message ||
        packet->dwData == light_query_message ||
        packet->dwData == light_remove_message ||
        packet->dwData == light_add_30_message ||
        packet->dwData == light_add_50_message)
      return light_table(window, (HWND)wp, packet);
    if (packet->dwData == open_drawing_message ||
        packet->dwData == open_project_message ||
        packet->dwData == open_original_message)
      return open_drawing(window, (HWND)wp, packet);
  }
  if (message == WM_COMMAND && !lp) {
    if (LOWORD(wp) == EditorCommand) {
      HWND score = active_score();
      if (score)
        launch(score, FALSE);
      return 0;
    }
    if (LOWORD(wp) == DefaultCommand) {
      DWORD enabled = !auto_open;
      if (RegSetKeyValueW(HKEY_CURRENT_USER, settings, L"AutoOpen", REG_DWORD,
                          &enabled, sizeof(enabled)) == ERROR_SUCCESS)
        auto_open = enabled;
      update_menu(window);
      return 0;
    }
  }
  if (message == WM_NCDESTROY) {
    RemovePropW(window, route_property);
    clear_light_slots();
    RemoveWindowSubclass(window, frame_proc, id);
    frame = menu_score = NULL;
  }
  LRESULT result = DefSubclassProc(window, message, wp, lp);
  if (message == WM_INITMENU || message == WM_INITMENUPOPUP)
    update_menu(window);
  return result;
}

static void WINAPI observe(MSG* message) {
  if (!frame) {
    HWND root = GetAncestor(message->hwnd, GA_ROOT);
    if (!class_is(root, L"DrawFrameWnd") ||
        !SetWindowSubclass(root, frame_proc, EditorCommand, 0))
      return;
    frame = root;
    SetPropW(frame, route_property, (HANDLE)(UINT_PTR)1);
    update_menu(frame);
  }
  check_canvas();
  HWND active = active_score();
  if (active == menu_score)
    return;
  menu_score = active;
  update_menu(frame);
  attach_score(active);
  if (active && !GetPropW(active, seen_property) &&
      SetPropW(active, seen_property, (HANDLE)(UINT_PTR)1) && auto_open)
    launch(active, TRUE);
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  if (!host || !plugin || host->abi != RETAS_PLUGIN_ABI ||
      plugin->size < sizeof(*plugin))
    return FALSE;
  DWORD enabled = 0, size = sizeof(enabled);
  if (RegGetValueW(HKEY_CURRENT_USER, settings, L"AutoOpen", RRF_RT_REG_DWORD,
                   NULL, &enabled, &size) == ERROR_SUCCESS)
    auto_open = enabled != 0;
  plugin->message = observe;
  return TRUE;
}
