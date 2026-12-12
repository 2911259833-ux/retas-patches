#ifndef STYLOS_ADVANCED_TIME_SHEET_NATIVE_LIGHTTABLE_H_
#define STYLOS_ADVANCED_TIME_SHEET_NATIVE_LIGHTTABLE_H_

/* Stylos 2.6 CN: use the same set and row routines as the native palette. */
static const ULONG_PTR light_add_message = 0x4154534c;   /* ATSL */
static const ULONG_PTR light_track_message = 0x41545352; /* ATSR */
static const ULONG_PTR light_begin_message = 0x41545342; /* ATSB */

enum {
  light_query_message = 0x4154534d,
  light_snapshot_message = 0x41545353,
  light_remove_message = 0x41545358,
  light_add_30_message = 0x41545333,
  light_add_50_message = 0x41545335
};

typedef BYTE*(__thiscall* LightSet)(BYTE*);
typedef BYTE*(__thiscall* LightInsert)(BYTE*, void*, int);
typedef void(__thiscall* LightRemove)(BYTE*, BYTE*);
typedef BOOL(__thiscall* LightReady)(BYTE*);
typedef void(__thiscall* LightRefresh)(BYTE*, int);
typedef void(__thiscall* LightLayout)(BYTE*, int, int);
typedef struct {
  DWORD slots[4];
} LightPath;
typedef void(__thiscall* LightPathLife)(LightPath*);
typedef void(__thiscall* LightPathRead)(const LightPath*, char*);
typedef void(__thiscall* LightRowPath)(BYTE*, LightPath*);

typedef struct LightSlot {
  HWND editor, canvas;
  BYTE *set, *row, *image;
  struct LightSlot* next;
  WCHAR score[MAX_PATH], path[MAX_PATH];
} LightSlot;

static LightSlot* tracked_lights;

static void clear_light_slots(void) {
  while (tracked_lights) {
    LightSlot* released = tracked_lights;
    tracked_lights = released->next;
    HeapFree(GetProcessHeap(), 0, released);
  }
}

enum { LightCanvasWatch = 0x6eb5, LightCanvasClosed = WM_APP + 0x41 };

static LRESULT CALLBACK light_canvas_proc(HWND canvas, UINT message, WPARAM wp,
                                          LPARAM lp, UINT_PTR id,
                                          DWORD_PTR data) {
  if (message == WM_NCDESTROY) {
    RemoveWindowSubclass(canvas, light_canvas_proc, id);
    for (LightSlot* slot = tracked_lights; slot; slot = slot->next) {
      if (slot->canvas != canvas)
        continue;
      slot->canvas = NULL;
      if (IsWindow(slot->editor))
        PostMessageW(slot->editor, LightCanvasClosed, (WPARAM)data, 0);
    }
  }
  return DefSubclassProc(canvas, message, wp, lp);
}

static BOOL light_entry(BYTE* code, const BYTE* expected, SIZE_T length) {
  BYTE bytes[12];
  SIZE_T copied;
  return length <= sizeof(bytes) &&
         ReadProcessMemory(GetCurrentProcess(), code, bytes, length, &copied) &&
         copied == length && !memcmp(bytes, expected, length);
}

static BOOL CALLBACK locate_light_palette(HWND window, LPARAM value) {
  HWND* pair = (HWND*)value;
  if (GetWindow(window, GW_OWNER) != pair[0] ||
      !class_is(window, L"CLightTablePalette"))
    return TRUE;
  pair[1] = window;
  return FALSE;
}

static int light_row_index(BYTE* set, BYTE* row) {
  BYTE** rows = *(BYTE***)(set + 0x1c);
  int count = *(int*)(set + 0x34);
  for (int i = 0; i < count; ++i)
    if (rows[i] == row)
      return i;
  return -1;
}

static BOOL read_light_path(BYTE* module, BYTE* row, WCHAR* name, int capacity,
                            LightPathLife destroy, LightPathRead get) {
  LightPath path;
  ((LightRowPath)(module + 0x1fe5e0))(row, &path);
  char text[8192] = {0};
  get(&path, text);
  destroy(&path);
  text[sizeof(text) - 1] = 0;
  return MultiByteToWideChar(CP_ACP, 0, text, -1, name, capacity) != 0;
}

static BOOL light_path_matches(BYTE* module, BYTE* row, const WCHAR* requested,
                               LightPathLife destroy, LightPathRead get) {
  WCHAR name[MAX_PATH];
  return read_light_path(module, row, name, ARRAYSIZE(name), destroy, get) &&
         !_wcsicmp(name, requested);
}

static void send_light_snapshot(HWND window, HWND sender, const WCHAR* score,
                                BYTE* module, BYTE* set, LightSlot* owned,
                                LightPathLife destroy, LightPathRead get) {
  int count = set ? *(int*)(set + 0x34) : 0;
  SIZE_T capacity = MAX_PATH + (count * (MAX_PATH + 2)) + 2;
  WCHAR* text = HeapAlloc(GetProcessHeap(), 0, capacity * sizeof(WCHAR));
  if (!text)
    return;
  WCHAR* next = text;
  wcscpy(next, score);
  next += wcslen(next);
  BYTE** rows = set ? *(BYTE***)(set + 0x1c) : NULL;
  for (int i = 0; i < count; ++i) {
    BYTE* row = rows[i];
    if (!read_light_path(module, row, next + 3, MAX_PATH, destroy, get) ||
        !next[3])
      continue;
    next[0] = L'\n';
    next[1] = owned && row == owned->row ? L'T' : L'M';
    next[2] = L'|';
    next += 3 + wcslen(next + 3);
  }
  *next = 0;
  COPYDATASTRUCT packet = {light_snapshot_message,
                           (DWORD)((next - text) * sizeof(WCHAR)), text};
  DWORD_PTR result;
  SendMessageTimeoutW(sender, WM_COPYDATA, (WPARAM)window, (LPARAM)&packet,
                      SMTO_ABORTIFHUNG | SMTO_BLOCK, 250, &result);
  HeapFree(GetProcessHeap(), 0, text);
}

/* 1 applied, 2 no ready target, 3 source refused, 4 another session/group owns
 * the slot. */
static LRESULT light_table(HWND window, HWND sender,
                           const COPYDATASTRUCT* packet) {
  if (!sender || !GetPropW(sender, editor_property) || !packet->lpData ||
      packet->cbData != sizeof(DrawingRequest) || !IsWindowEnabled(window))
    return 2;
  const DrawingRequest* request = (const DrawingRequest*)packet->lpData;
  BOOL query = packet->dwData == light_query_message;
  if (!wmemchr(request->score, 0, MAX_PATH) ||
      !wmemchr(request->drawing, 0, MAX_PATH) ||
      (!query && !drawing_in_shot(request->score, request->drawing)))
    return 3;
  HWND mdi = FindWindowExW(window, NULL, L"MDIClient", NULL);
  HWND canvas = mdi ? (HWND)SendMessageW(mdi, WM_MDIGETACTIVE, 0, 0) : NULL;
  WCHAR actual[MAX_PATH];
  if (!drawing_path(canvas, actual) ||
      !drawing_in_shot(request->score, actual)) {
    if (query)
      send_light_snapshot(window, sender, request->score, NULL, NULL, NULL,
                          NULL, NULL);
    return 2;
  }

  HWND palette_window[2] = {window, NULL};
  EnumThreadWindows(GetCurrentThreadId(), locate_light_palette,
                    (LPARAM)palette_window);
  BYTE* module = (BYTE*)GetModuleHandleW(NULL);
  BYTE* palette = (BYTE*)GetWindowLongPtrW(palette_window[1], GWLP_USERDATA);
  void* palette_type = NULL;
  const BYTE get_signature[] = {0x56, 0x6a, 0x64, 0x8b, 0xf1,
                                0xe8, 0x06, 0x75, 0xf5, 0xff};
  const BYTE insert_signature[] = {0x6a, 0xff, 0x68, 0x3d,
                                   0xc2, 0x78, 0x00, 0x64};
  const BYTE remove_signature[] = {0x56, 0x8b, 0xf1, 0x8b,
                                   0x56, 0x34, 0x33, 0xc0};
  const BYTE ready_signature[] = {0x55, 0x8b, 0xec, 0x6a,
                                  0xff, 0x68, 0x11, 0xbf};
  const BYTE refresh_signature[] = {0x56, 0x57, 0x8b, 0xf9,
                                    0xe8, 0x27, 0x47, 0xf4};
  const BYTE layout_signature[] = {0x8b, 0x44, 0x24, 0x08,
                                   0x56, 0x57, 0x8b, 0x7c};
  const BYTE path_signature[] = {0x6a, 0xff, 0x68, 0xc5,
                                 0xbe, 0x78, 0x00, 0x64};
  if (!palette || !read_pointer(palette, &palette_type) ||
      palette_type != module + 0x5d2c24 ||
      !light_entry(module + 0xd7f10, get_signature, sizeof(get_signature)) ||
      !light_entry(module + 0x202210, insert_signature,
                   sizeof(insert_signature)) ||
      !light_entry(module + 0x2009a0, remove_signature,
                   sizeof(remove_signature)) ||
      !light_entry(module + 0x1fece0, ready_signature,
                   sizeof(ready_signature)) ||
      !light_entry(module + 0xd91a0, refresh_signature,
                   sizeof(refresh_signature)) ||
      !light_entry(module + 0xe1a20, layout_signature,
                   sizeof(layout_signature)) ||
      !light_entry(module + 0x1fe5e0, path_signature, sizeof(path_signature)))
    return 2;

  BYTE* set = ((LightSet)(module + 0xd7f10))(palette);
  int count = set ? *(int*)(set + 0x34) : -1;
  if (count < 0 || count > 4096 || (count && !*(BYTE***)(set + 0x1c)))
    return 2;
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
  typedef void(__thiscall * PathSet)(LightPath*, char*);
  LightPathLife init =
      common ? (LightPathLife)GetProcAddress(common, "??0RCFilePath@@QAE@XZ")
             : NULL;
  LightPathLife destroy =
      common ? (LightPathLife)GetProcAddress(common, "??1RCFilePath@@UAE@XZ")
             : NULL;
  LightPathRead get_path =
      common ? (LightPathRead)GetProcAddress(
                   common, "?GetNativePath@RCFilePath@@QBEXQAD@Z")
             : NULL;
  PathSet set_path = common
                         ? (PathSet)GetProcAddress(
                               common, "?SetNativePath@RCFilePath@@QAEXQAD@Z")
                         : NULL;
  BOOL initialize = packet->dwData == light_begin_message;
  BOOL tracking = initialize || packet->dwData == light_track_message;
  int position = -1;
  BYTE* replace = NULL;
  LightSlot* slot = NULL;
  if (!get_path || !destroy || !init || !set_path)
    return 2;
  for (slot = tracked_lights; slot && slot->set != set; slot = slot->next) {
  }
  BOOL owns =
      slot && slot->editor == sender && slot->canvas &&
      !_wcsicmp(slot->score, request->score) &&
      light_row_index(set, slot->row) >= 0 &&
      *(BYTE**)(slot->row + 0x1c) == slot->image &&
      light_path_matches(module, slot->row, slot->path, destroy, get_path);
  if (query) {
    send_light_snapshot(window, sender, request->score, module, set,
                        owns ? slot : NULL, destroy, get_path);
    return 1;
  }
  LightRemove remove = (LightRemove)(module + 0x2009a0);
  if (packet->dwData == light_remove_message) {
    if (!owns || _wcsicmp(slot->path, request->drawing))
      return 4;
    remove(set, slot->row);
    slot->canvas = NULL;
    slot->row = NULL;
    goto refresh;
  }
  if (!tracking) {
    BYTE** rows = *(BYTE***)(set + 0x1c);
    for (int i = 0; i < count; ++i)
      if (light_path_matches(module, rows[i], request->drawing, destroy,
                             get_path))
        return 1;
  }
  if (tracking) {
    if (!initialize && (!slot || !slot->canvas))
      return 4;
    if (!SetWindowSubclass(canvas, light_canvas_proc, LightCanvasWatch,
                           (DWORD_PTR)window))
      return 2;
    if (slot) {
      position = light_row_index(set, slot->row);
      if (position >= 0 && (*(BYTE**)(slot->row + 0x1c) != slot->image ||
                            !light_path_matches(module, slot->row, slot->path,
                                                destroy, get_path)))
        position = -1;
      if (position >= 0) {
        if (_wcsicmp(slot->score, request->score) ||
            (slot->editor != sender && IsWindow(slot->editor)))
          return 4;
        if (!_wcsicmp(slot->path, request->drawing)) {
          slot->editor = sender;
          slot->canvas = canvas;
          return 1;
        }
        replace = slot->row;
      }
    }
    if (!replace && !initialize)
      return 4;
  }
  char filename[2 * MAX_PATH];
  BOOL substituted = FALSE;
  if (!WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, request->drawing, -1,
                           filename, sizeof(filename), NULL, &substituted) ||
      substituted)
    return 3;

  LightSlot* new_slot =
      tracking && !slot
          ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*slot))
          : NULL;
  if (tracking && !slot && !new_slot)
    return 2;

  LightPath path;
  init(&path);
  set_path(&path, filename);
  BYTE* row = ((LightInsert)(module + 0x202210))(set, &path, position);
  destroy(&path);
  if (!row || !((LightReady)(module + 0x1fece0))(row) ||
      !light_path_matches(module, row, request->drawing, destroy, get_path)) {
    if (row)
      remove(set, row);
    if (new_slot)
      HeapFree(GetProcessHeap(), 0, new_slot);
    return 3;
  }
  if (packet->dwData == light_add_30_message)
    *(int*)(row + 0x58) = 30;
  if (packet->dwData == light_add_50_message)
    *(int*)(row + 0x58) = 50;
  if (replace) {
    memcpy(row + 0x50, replace + 0x50,
           12); /* Visibility, selection, and opacity. */
    remove(set, replace);
  }
  if (tracking) {
    if (new_slot) {
      new_slot->next = tracked_lights;
      tracked_lights = slot = new_slot;
    }
    slot->editor = sender;
    slot->canvas = canvas;
    slot->set = set;
    slot->row = row;
    slot->image = *(BYTE**)(row + 0x1c);
    wcscpy(slot->score, request->score);
    wcscpy(slot->path, request->drawing);
  }
refresh:
  /* The native Add/Delete handlers rebuild the palette rows before updating the
   * canvas. */
  ((LightLayout)(module + 0xe1a20))(palette, 0, 0);
  ((LightRefresh)(module + 0xd91a0))(palette, 0);
  RedrawWindow(palette_window[1], NULL, NULL,
               RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
  RedrawWindow(canvas, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
  return 1;
}

#endif  // STYLOS_ADVANCED_TIME_SHEET_NATIVE_LIGHTTABLE_H_
