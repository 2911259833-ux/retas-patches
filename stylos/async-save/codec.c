// This entry runs after CRT/static initialization in StylosSaveWorker.exe.
// Its native rasterizer, tile allocator and vector scratch arrays belong
// exclusively to this one job. It never opens an editor or the target file.
#define UNICODE
#include "stylos/async-save/preview_ipc.h"

// shellapi.h uses Win32 types from preview_ipc.h.
#include <shellapi.h>
#include <xmmintrin.h>

typedef void(__thiscall* Method)(void*);
typedef void(__thiscall* ObjectArg)(void*, void*);
typedef void(__thiscall* PathCtor)(void*, const char*);
typedef void(__thiscall* Mode)(void*, DWORD);
typedef void(__thiscall* Block)(void*, void*, DWORD);
typedef void(__thiscall* Ctor)(void*, DWORD, DWORD);
typedef void(__thiscall* Add)(void*, void*, int);
typedef void(__thiscall* VmCreate)(void*, DWORD, void*);
typedef void*(__thiscall* Pointer)(void*);
typedef int(__thiscall* Size)(void*);
int try_native(void (*fn)(void*), void* ctx);

typedef struct {
  BYTE* base;
  const PreviewInput* input;
  HANDLE reply;
  BOOL success;
} Request;
static DWORD application[0xe48 / 4], drawing[4], save_prefs[0x170 / 4];
// Raster and vector planes both consult the Layer palette's single-plane
// display setting. Supply the saved value without constructing a window.
static DWORD layer_palette[0x1e0 / 4];
static void* palette_entries[] = {layer_palette};
static BYTE model[0x380] __attribute__((aligned(8)));

static void run_codec(void* arg) {
  Request* r = arg;
  BYTE* base = r->base;
  const PreviewInput* settings = r->input;
  const BYTE* bytes = (const BYTE*)settings + preview_header(settings);
  HMODULE common = GetModuleHandleW(L"rcwCmn.dll");
#define COMMON(t, name) ((t)GetProcAddress(common, name))
#define IMPORT(t, rva) (*(t*)(base + (rva)))
#define VIRTUAL(t, object, offset) ((t)(*(void***)(object))[(offset) / 4])
  Ctor construct = COMMON(Ctor, "??0RCArchiveMem@@QAE@II@Z");
  Method destroy = COMMON(Method, "??1RCArchiveMem@@UAE@XZ");
  Method flush = COMMON(Method, "?DoFlush@RCArchive@@QAEXXZ");
  Pointer detach =
      COMMON(Pointer, "?Dettach@RCArchiveMem@@QAEPAURTHANDLE__@@XZ");
  Block attach = COMMON(Block, "?Attach@RCArchiveMem@@QAEXPAURTHANDLE__@@I@Z");
  Block write = COMMON(Block, "?Write@RCArchive@@QAEXPBXI@Z");
  Pointer lock = COMMON(Pointer, "?Lock@RCArchiveMem@@QAEPAXXZ");
  Method unlock = COMMON(Method, "?Unlock@RCArchiveMem@@QAEXXZ");
  Mode mode = COMMON(Mode, "?SetMode@RCArchiveMem@@QAEXH@Z");
  Size length = COMMON(Size, "?GetLength@RCArchive@@QBEHXZ");
  PathCtor path = COMMON(PathCtor, "??0RCFilePath@@QAE@QBD@Z");
  Method destroy_path = COMMON(Method, "??1RCFilePath@@UAE@XZ");
  typedef void*(__cdecl * GetVM)(void);
  GetVM vm = COMMON(GetVM, "?rcGetVirtualMemory@@YAPAVRCVirtualMemory@@XZ");
  VmCreate create_vm =
      COMMON(VmCreate, "?Create@RCVirtualMemory@@QAEXIPAVRCFilePath@@@Z");
  if (!construct || !destroy || !flush || !detach || !attach || !write ||
      !lock || !unlock || !mode || !length || !path || !destroy_path || !vm ||
      !create_vm)
    return;
  __asm__ volatile("fldcw %0" : : "m"(settings->fp_control));
  _mm_setcsr(settings->mxcsr & 0xffff);
  ((Method)(base + 0x124b0))(application);
  *(void**)(base + 0x7095c8) = application;
  ((Method)(base + 0x27400))(drawing);
  memcpy(drawing + 1, settings->drawing, sizeof(settings->drawing));
  *(void**)((BYTE*)application + 0x78) = drawing;
  *(void**)((BYTE*)application + 0x7c) = save_prefs;
  layer_palette[0x14 / 4] = 0x4c415950;  // LAYP
  layer_palette[0x1dc / 4] = settings->plane_mode;
  application[0xa8 / 4] = (DWORD)(UINT_PTR)palette_entries;
  application[0xc0 / 4] = 1;
  save_prefs[0x4c / 4] = settings->compression;
  save_prefs[0xa4 / 4] = settings->compatible;
  memcpy(save_prefs + 0x80 / 4, settings->render_flags,
         sizeof(settings->render_flags));
  memcpy(save_prefs + 0x128 / 4, settings->render_colors,
         sizeof(settings->render_colors));
  DWORD swap_path[4];
  char swap_directory[MAX_PATH];
  DWORD directory_size = GetCurrentDirectoryA(MAX_PATH, swap_directory);
  if (!directory_size || directory_size >= MAX_PATH)
    return;
  path(swap_path, swap_directory);
  create_vm(vm(), settings->vm_mib << 20, swap_path);
  destroy_path(swap_path);

  BOOL dga = !memcmp(bytes, "CDGA", 4);
  *(void***)model = (void**)(base + 0x5d85f4);
  path(model + 0x10, dga ? "snapshot.dga" : "snapshot.cel");
  ((Method)(base + 0x342c0))(model + 0x80);
  ((Method)(base + 0x212850))(model + 0x230);
  *(WORD*)(model + 0x48) = 0x100;
  *(DWORD*)(model + 0x58) = dga ? 0x43444741 : 0x4343454c;
  DWORD in[0xac / 4], out[0xac / 4];
  construct(in, 9, 512000);
  write(in, (void*)bytes, settings->size);
  flush(in);
  void* backing = detach(in);
  mode(in, 10);
  attach(in, backing, settings->size);
  // Match the native reader, leaving editor selection notifications out of
  // the headless layer stack.
  VIRTUAL(ObjectArg, model, 0x60)(model, in);
  IMPORT(Method, 0x5cf848)(in);  // skip empty preview in transport
  ((ObjectArg)(base + 0x34560))(model + 0x80, in);
  IMPORT(Method, 0x5cf928)(in);
  int count, current;
  IMPORT(ObjectArg, 0x5cfff4)(in, &count);
  IMPORT(ObjectArg, 0x5cfff4)(in, &current);
  if (count < 0 || (DWORD)count > settings->size / 8 || current < -1 ||
      current >= count)
    return;
  for (int i = 0; i < count; ++i) {
    DWORD family;
    IMPORT(ObjectArg, 0x5cffec)(in, &family);
    void* layer = ((void*(__cdecl*)(DWORD))(base + 0x20f1a0))(family);
    if (!layer)
      return;
    VIRTUAL(ObjectArg, layer, 0x40)(layer, in);
    if (settings->protocol == ReferenceProtocol) {
      // Match the native light-table loader before its first composite.
      if ((family >> 28) != 1 && (family >> 28) != 2 && family != 0x40001000)
        return;
      BYTE row[0xac] = {0};
      *(DWORD*)(row + 0xa8) = *(const DWORD*)(settings + 1);
      if (*(int*)((BYTE*)layer + 0x28))
        *(int*)((BYTE*)layer + 0x28) =
            ((int(__thiscall*)(void*, DWORD))(base + 0x1fcbe0))(row, family);
      if (family & 0x1000000)
        *(int*)((BYTE*)layer + 0x40) = 100;
    }
    VIRTUAL(Add, model, 0x78)(model, layer, -1);
  }
  *(int*)(model + 0x258) = current;
  IMPORT(Method, 0x5cfff0)(in);
  destroy(in);
  ((Method)(base + 0x40350))(model);  // rebuild layer remap links for preview
  construct(out, 9, 512000);
  // The preview portion of CCelDoc::Serialize, including its optional
  // compatibility composite. Editable layers have already been serialized.
  typedef struct {
    DWORD flags, padding;
    double scale_x, scale_y;
    DWORD options[3];
  } RenderRequest;
  RenderRequest render = {.flags = settings->compatible ? 0x361 : 0x61,
                          .scale_x = 1.0,
                          .scale_y = 1.0};
  typedef void*(__thiscall * Render)(void*, RenderRequest*);
  typedef void(__thiscall * Thumbnails)(void*, void*, void*);
  typedef void(__cdecl * StoreComposite)(void*, void*, int);
  typedef void(__thiscall * Release)(void*, int);
  BOOL reference = settings->protocol == ReferenceProtocol;
  if (reference)
    render.flags = settings->drawing[0] ? 0x200 : 0;
  void* composite = ((Render)(base + 0x40a10))(model, &render);
  if (!composite)
    return;
  IMPORT(Method, 0x5cf928)(out);
  if (reference) {
    IMPORT(StoreComposite, 0x5cf890)(out, composite, settings->compression);
  } else if (settings->compatible) {
    IMPORT(Mode, 0x5d0050)(out, 8);
    IMPORT(StoreComposite, 0x5cf890)(out, composite, settings->compression);
  }
  if (!reference)
    ((Thumbnails)(base + 0x3cb90))(model, out, composite);
  IMPORT(Method, 0x5cfff0)(out);
  VIRTUAL(Release, composite, 0)(composite, 1);
  flush(out);
  int size = length(out);
  if (size > 4) {
    BYTE* output = lock(out);
    if (output) {
      DWORD n;
      memcpy(&n, output, 4);
      if (_byteswap_ulong(n) == (DWORD)size - 4)
        r->success = transfer(r->reply, output, size, TRUE);
      unlock(out);
    }
  }
  destroy(out);
  ((Method)(base + 0x212870))(model + 0x230);
  destroy_path(model + 0x10);
}
int WINAPI CelWorkerMain(HINSTANCE instance, HINSTANCE previous, LPSTR command,
                         int show) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
               SEM_NOOPENFILEERRORBOX);
  int argc;
  WCHAR** args = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!args || argc != 3)
    return 2;
  HANDLE map = (HANDLE)(UINT_PTR)wcstoul(args[1], NULL, 10);
  HANDLE reply = (HANDLE)(UINT_PTR)wcstoul(args[2], NULL, 10);
  LocalFree(args);
  const PreviewInput* input = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
  MEMORY_BASIC_INFORMATION info;
  if (!input || GetFileType(reply) != FILE_TYPE_PIPE ||
      !VirtualQuery(input, &info, sizeof(info)) ||
      (input->protocol != SaveProtocol &&
       input->protocol != ReferenceProtocol) ||
      info.RegionSize < preview_header(input) || input->size < 18 ||
      input->size > info.RegionSize - preview_header(input) ||
      input->vm_mib < 8 || input->vm_mib > 128 ||
      (memcmp((const BYTE*)input + preview_header(input), "CDGA", 4) &&
       memcmp((const BYTE*)input + preview_header(input), "CCEL", 4)))
    return 2;
  Request r = {.base = (BYTE*)instance, .input = input, .reply = reply};
  BOOL ok = try_native(run_codec, &r);
  UnmapViewOfFile(input);
  CloseHandle(map);
  CloseHandle(reply);
  return ok && r.success ? 0 : 1;
}
