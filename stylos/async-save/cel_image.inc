// CCelDoc's archive projection in the CHS 2.6.0 host. Construct just the
// members read by the native CEL writer. A window, live undo manager and
// motion-check registration would tie a full document to its UI thread.
struct CelImage {
  BYTE model[0x380] __attribute__((aligned(8)));
  BOOL has_path, has_layers;
};
enum {
  FilePathOffset = 0x10,
  BaseInfoOffset = 0x80,
  BaseInfoSize = 0x1a8,
  LayersOffset = 0x230,
  LayerCount = 0x24,
  CurrentIndex = 0x28
};
typedef void*(__cdecl* NewLayer)(DWORD);
typedef void(CELCALL* CopyLayer)(void*, void*, int, int);
typedef void(CELCALL* AppendLayer)(void*, void*, int);
typedef void*(CELCALL* LayerAt)(void*, int);

static SIZE_T private_bytes(void) {
  PROCESS_MEMORY_COUNTERS_EX counters;
  return GetProcessMemoryInfo(GetCurrentProcess(),
                              (PROCESS_MEMORY_COUNTERS*)&counters,
                              sizeof(counters))
             ? counters.PrivateUsage
             : 0;
}
static void free_image(CelImage* image) {
  if (!image)
    return;
  if (image->has_layers)
    ((Method)(host_base + 0x212870))(image->model + LayersOffset);
  if (image->has_path)
    destroy_path(image->model + FilePathOffset);
  HeapFree(GetProcessHeap(), 0, image);
}
typedef struct {
  BYTE* dst;
  void* source;
  void* pending;
} LayerCopy;
static void copy_one_layer(void* arg) {
  LayerCopy* c = arg;
  void** methods = *(void***)c->pending;
  // Native Duplicate Layer uses this virtual for raster tiles, vector
  // pools and the family-specific child planes. Keep the original name.
  ((CopyLayer)methods[0x80 / 4])(c->pending, c->source, 0, 1);
  ((AppendLayer)cel[0x78 / 4])(c->dst, c->pending, -1);
  c->pending = NULL;
}
static void discard_partial_layer(void* arg) {
  void* layer = ((LayerCopy*)arg)->pending;
  if (layer)
    ((Delete)(*(void***)layer)[0])(layer, 1);
}
static BOOL copy_geometry(BYTE* dst, const BYTE* source) {
  // CCelBaseInfo contains numeric values and inline RCLength values.
  memcpy(dst + BaseInfoOffset, source + BaseInfoOffset, BaseInfoSize);
  int count = *(const int*)(source + LayersOffset + LayerCount);
  int current = *(const int*)(source + LayersOffset + CurrentIndex);
  if (count < 0 || current < -1 || current >= count)
    return FALSE;
  for (int i = 0; i < count; ++i) {
    void* src = ((LayerAt)cel[0x88 / 4])((void*)source, i);
    if (!src)
      return FALSE;
    DWORD family = ((Query)(*(void***)src)[0x50 / 4])(src);
    LayerCopy c = {dst, src, ((NewLayer)(host_base + 0x20f1a0))(family)};
    if (!c.pending)
      return FALSE;
    guarded_call(copy_one_layer, discard_partial_layer, &c);
  }
  *(int*)(dst + LayersOffset + CurrentIndex) = current;
  ((Method)(host_base + 0x40160))(
      dst);  // native persisted layer/plane ordinals
  return TRUE;
}
typedef struct {
  CelImage* image;
  const BYTE* source;
  BOOL complete;
} ImageCopy;
static void populate_image(void* arg) {
  ImageCopy* c = arg;
  BYTE* target = c->image->model;
  *(void***)target = cel;
  memcpy(target + 0x48, c->source + 0x48,
         0x18);  // version, mode, creator and magic
  copy_path(target + FilePathOffset, (void*)(c->source + FilePathOffset));
  c->image->has_path = TRUE;
  ((Method)(host_base + 0x212850))(target + LayersOffset);
  c->image->has_layers = TRUE;
  c->complete = copy_geometry(target, c->source);
}
static CelImage* clone_image(const BYTE* source) {
  ImageCopy c = {
      .source = source,
      .image = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(CelImage))};
  if (c.image && try_native(populate_image, &c) && c.complete)
    return c.image;
  free_image(c.image);
  return NULL;
}
typedef struct {
  DWORD archive[0xac / 4];
  Job* job;
  CelImage* scratch;
} Encode;
static void generate_archive(void* arg) {
  Encode* e = arg;
  BYTE* model = e->scratch->model;
  DWORD* ar = e->archive;
  Method begin = *(Method*)(host_base + 0x5cf928);
  Method end = *(Method*)(host_base + 0x5cfff0);
  Set integer = *(Set*)(host_base + 0x5d0048);
  Set family = *(Set*)(host_base + 0x5d0044);
  // Mirror the native CEL archive envelope but reserve the preview section
  // for the isolated renderer. All editable records use their native codec.
  ((Serialize)cel[0x64 / 4])(model, ar);
  begin(ar);
  end(ar);
  ((Serialize)(host_base + 0x34560))(model + BaseInfoOffset, ar);
  begin(ar);
  int count = *(int*)(model + LayersOffset + LayerCount);
  e->job->cache_eligible = TRUE;
  integer(ar, count);
  integer(ar, *(int*)(model + LayersOffset + CurrentIndex));
  for (int i = 0; i < count; ++i) {
    void* layer = ((LayerAt)cel[0x88 / 4])(model, i);
    DWORD type = *(DWORD*)((BYTE*)layer + 0x24);
    // Native raster and vector artwork and frame guides are self-contained.
    // Text and unclassified owners may depend on external resources (fonts).
    if ((type & 0xf0000000) != 0x10000000 &&
        (type & 0xf0000000) != 0x20000000 && type != 0x40001000)
      e->job->cache_eligible = FALSE;
    family(ar, type);
    ((Serialize)(*(void***)layer)[0x40 / 4])(layer, ar);
  }
  end(ar);
  flush(e->archive);
  int n = length(e->archive);
  if (n < 6)
    return;
  BYTE* bytes = lock_bytes(e->archive);
  if (!bytes)
    return;
  if ((!memcmp(bytes, "CCEL", 4) || !memcmp(bytes, "CDGA", 4)) && n >= 10 &&
      !memcmp(bytes + 6, "\0\0\0\0", 4)) {
    tasks->progress(e->job->ticket, 0, 1, L"生成内嵌预览");
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    if (!preview_for_snapshot(e->job, bytes, n)) {
      // The primary file must always include a fresh preview. Keep the
      // editable archive for recovery even if the isolated renderer exits.
      e->job->bytes = HeapAlloc(GetProcessHeap(), 0, n);
      if (e->job->bytes) {
        memcpy(e->job->bytes, bytes, n);
        e->job->length = n;
        e->job->missing_preview = TRUE;
      }
    }
    e->job->preview_us = elapsed_us(start);
  }
  unlock(e->archive);
}
static void encode_scratch(void* arg) {
  Encode* e = arg;
  construct(e->archive, ((Mode)cel[0x34 / 4])(e->scratch->model, 0) | 1,
            512000);
  guarded_archive(e->archive, destroy, generate_archive, e);
}
static BOOL encode_image(Job* job) {
  LARGE_INTEGER start;
  QueryPerformanceCounter(&start);
  // The native renderer can populate caches and the serializer normalizes
  // state. Keep the queued source intact for immediately reopening this cel.
  AcquireSRWLockExclusive(&job->image_lock);
  Encode e = {.job = job, .scratch = clone_image(job->image->model)};
  ReleaseSRWLockExclusive(&job->image_lock);
  if (!e.scratch)
    return FALSE;
  BOOL ok = try_native(encode_scratch, &e);
  free_image(e.scratch);
  job->encode_us = elapsed_us(start);
  return ok && job->bytes;
}
static DWORD WINAPI release_retired(void* arg) {
  drop(arg);
  AcquireSRWLockExclusive(&mutex);
  --cleaning;
  WakeAllConditionVariable(&changed);
  ReleaseSRWLockExclusive(&mutex);
  return 0;
}
static void retire_image(Job* old) {
  if (!QueueUserWorkItem(release_retired, old, WT_EXECUTEDEFAULT))
    release_retired(old);
}
