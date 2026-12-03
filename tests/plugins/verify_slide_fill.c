#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <stdint.h>
#include <stdio.h>
#include <windows.h>

#include "../../retas-devkit/plugin.h"

// Acceptance probe loaded only in the disposable Stylos process. Exercise the
// installed bucket's dispatch slots with the same 48-byte packets as the view.
typedef BYTE Obj;
typedef struct {
  double x, y;
} Point;
typedef struct {
  Point screen;
  DWORD rest[8];
} Packet;
#define FIELD(type, obj, offset) (*(type*)((Obj*)(obj) + (offset)))
#define PTR(obj, offset) FIELD(Obj*, obj, offset)
#define SLOT(type, obj, offset) ((type)PTR(PTR(obj, 0), offset))
typedef Obj*(__thiscall* Get)(Obj*);
typedef Obj*(__thiscall* Find)(Obj*, DWORD);
typedef void(__thiscall* Down)(Obj*, Obj*, Packet*, int);
typedef void(__thiscall* Motion)(Obj*, Obj*, Packet*);
typedef void(__thiscall* ConvertPacket)(Obj*, Obj*, Packet*, Point*);
typedef Point*(__thiscall* Convert)(Obj*, Point*, Point);
typedef Point*(__thiscall* Relative)(Obj*, Point*, Point, Obj*);
typedef void(__thiscall* Lock)(void*, Obj*, int, int, int);
typedef void(__thiscall* Unlock)(void*);
typedef DWORD(__thiscall* Pixel)(Obj*);
static Obj *image, *tool, *view, *plane, *layer;
static UINT run_probe;

static Point at(double x, double y) {
  Packet p = {.screen = {x, y}};
  Point client, viewport, owner, result;
  ((ConvertPacket)(image + 0x131370))(tool, view, &p, &client);
  ((Convert)(image + 0x54a10))(view, &viewport, client);
  ((Relative)(image + 0x56980))(view, &owner, viewport, layer);
  ((Relative)(image + 0x20d840))(layer, &result, owner, plane);
  return result;
}

static Packet packet_at(double x, double y) {
  Point o = at(0, 0), a = at(1, 0), b = at(0, 1);
  a.x -= o.x;
  a.y -= o.y;
  b.x -= o.x;
  b.y -= o.y;
  x -= o.x;
  y -= o.y;
  double det = a.x * b.y - a.y * b.x;
  Packet packet = {0};
  packet.screen.x = (x * b.y - y * b.x) / det;
  packet.screen.y = (a.x * y - a.y * x) / det;
  return packet;
}

static DWORD pixel(Obj* bitmap, int x, int y) {
  DWORD lock[6];
  ((Lock)PTR(image, 0x5cf88c))(lock, bitmap, x, y, 0);
  DWORD color = SLOT(Pixel, bitmap, 0x68)(bitmap);
  ((Unlock)PTR(image, 0x5cf880))(lock);
  return color;
}

enum RowState { Initial, Filled, Cleared };
static BOOL check_row(enum RowState state, BOOL cover) {
  Obj* bitmap = PTR(plane, 0xa0);
  for (int x = 0; x < 64; x++) {
    BOOL line = x == 63 || x == 56 || x == 22 || (x <= 50 && x % 10 == 0);
    DWORD actual = pixel(bitmap, x, 12);
    if ((x > 30 && x < 40 && (!cover || state == Initial)) ||
        (x > 56 && x < 63)) {
      if (actual != 0xff00ff00)
        return FALSE;
    } else if (x == 48 || x == 49) {
      if (actual != 0xff0000fe)
        return FALSE;
    } else if (state == Filled && !line && x < 50) {
      if (actual != 0xff0000ff)
        return FALSE;
    } else if (actual >> 24) {
      return FALSE;
    }
  }
  return pixel(bitmap, 3, 4) == 0xff0000ff;
}

static BOOL exercise(HWND canvas, BOOL cover) {
  Obj* win = (Obj*)GetWindowLongPtrW(canvas, GWLP_USERDATA);
  if (!win || PTR(win, 0) != image + 0x5d279c)
    return FALSE;
  view = PTR(win, 0x24);
  Obj* doc = PTR(view, 0xac);
  layer = ((Get)(image + 0x212af0))(doc + 0x230);
  plane = ((Get)(image + 0x229cb0))(layer + 0x9c);
  if (!plane || FIELD(DWORD, plane, 0x24) != 0x12400001 ||
      !check_row(Initial, cover))
    return FALSE;
  Obj* app = PTR(image, 0x7095c8);
  tool = ((Find)(image + 0x131e40))(PTR(app, 0x98), 0x424b5420);
  if (!tool || PTR(PTR(tool, 0), 0x1c) == image + 0x146150)
    return FALSE;
  // Explicit ordinary Bucket bank, red ink, and the native eligible state.
  Obj* settings = PTR(tool, 0xc);
  ZeroMemory(settings + 0x18 + 0x68 * FIELD(int, settings, 0x80) + 8, 0x60);
  FIELD(uint64_t, PTR(app, 0x74), 0) = UINT64_C(0xffff00000000ffff);
  FIELD(int, tool, 0x48) = 2;
  Packet start = packet_at(10.25, 12.25), across = packet_at(45.25, 12.25),
         back = packet_at(3.25, 12.25), green = packet_at(60.25, 12.25);
  Obj* history = PTR(doc, 0x2a4);
  int before = FIELD(int, history, 0x28);
  Down down = SLOT(Down, tool, 0x1c);
  Motion bucket_move = SLOT(Motion, tool, 0x20), up = SLOT(Motion, tool, 0x24);
  down(tool, view, &start, 0);
  if (!check_row(Initial, cover))
    return FALSE;
  bucket_move(tool, view, &across);
  if (pixel(PTR(plane, 0xa0), 45, 12) != 0xff0000ff)
    return FALSE;
  up(tool, view, &back);
  int cursor = FIELD(int, history, 0x28);
  if (!check_row(Filled, cover) || cursor != before + 1)
    return FALSE;
  Obj* undo = FIELD(Obj**, history, 0xc)[cursor - 1];
  SLOT(Get, undo, 8)(undo);
  if (!check_row(Initial, cover))
    return FALSE;
  SLOT(Get, undo, 12)(undo);
  if (!check_row(Filled, cover))
    return FALSE;
  Obj* bank = settings + 0x18 + 0x68 * FIELD(int, settings, 0x80);
  FIELD(int, bank, 0x54) = 16;     // Near-red neighbour must survive.
  FIELD(int, bank, 0x64) = cover;  // Also exercise the separated preset.
  down(tool, view, &across, 0);
  if (pixel(PTR(plane, 0xa0), 45, 12) >> 24)
    return FALSE;
  bucket_move(tool, view, &green);
  bucket_move(tool, view, &back);
  up(tool, view, &across);  // Retrace through cleared cells.
  if (!check_row(Cleared, cover) || FIELD(int, history, 0x28) != cursor + 1)
    return FALSE;
  undo = FIELD(Obj**, history, 0xc)[cursor];
  SLOT(Get, undo, 8)(undo);
  if (!check_row(Filled, cover))
    return FALSE;
  SLOT(Get, undo, 12)(undo);
  if (!check_row(Cleared, cover))
    return FALSE;
  FIELD(int, bank, 0x64) = 0;
  down(tool, view, &back, 0);
  up(tool, view, &back);
  return pixel(PTR(plane, 0xa0), 3, 12) == 0xff0000ff;
}

static void WINAPI observe(MSG* msg) {
  if (msg->message != run_probe)
    return;
  BOOL ok = exercise((HWND)msg->lParam, msg->wParam != 0);
  WCHAR path[MAX_PATH];
  if (!GetEnvironmentVariableW(L"RETAS_FILL_RESULT", path, MAX_PATH))
    return;
  FILE* result = _wfopen(path, L"w");
  if (result) {
    fputs(ok ? "PASS" : "FAIL", result);
    fclose(result);
  }
}

BOOL WINAPI RetasPluginInit(const RetasHost* host, RetasPlugin* plugin) {
  WCHAR path[160];
  HKEY root, settings;
  if (!GetEnvironmentVariableW(L"RETAS_FILL_TEST_KEY", path, 160) ||
      RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, REG_OPTION_VOLATILE,
                      KEY_ALL_ACCESS, NULL, &root, NULL) != ERROR_SUCCESS)
    return FALSE;
  // Precreate the volatile descendant, then isolate all plugin preferences.
  if (RegCreateKeyExW(root, L"Software\\RETAS\\Stylos\\SlideFill", 0, NULL,
                      REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &settings,
                      NULL) != ERROR_SUCCESS ||
      RegOverridePredefKey(HKEY_CURRENT_USER, root) != ERROR_SUCCESS)
    return FALSE;
  RegCloseKey(settings);
  run_probe = RegisterWindowMessageW(L"RETAS.Test.SlideFill");
  image = (Obj*)GetModuleHandleW(NULL);
  plugin->message = observe;
  return TRUE;
}
