// Serialize the editable archive on the native document's thread. Its sparse
// tile allocator is process-wide. Background tasks consume immutable bytes.
typedef void*(CELCALL* LayerAt)(void*, int);
enum {
  BaseInfoOffset = 0x80,
  LayersOffset = 0x230,
  LayerCount = 0x24,
  CurrentIndex = 0x28
};
typedef struct {
  DWORD archive[0xac / 4];
  Job* job;
  BYTE* model;
} Capture;
static void capture_records(void* arg) {
  Capture* e = arg;
  BYTE* model = e->model;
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
        (type & 0xf0000000) != 0x20000000 && type != 0x40001000) {
      e->job->cache_eligible = FALSE;
    }
    family(ar, type);
    ((Serialize)(*(void***)layer)[0x40 / 4])(layer, ar);
  }
  end(ar);
  flush(e->archive);
  int n = length(e->archive);
  if (n < 6) {
    return;
  }
  BYTE* bytes = lock_bytes(e->archive);
  if (!bytes) {
    return;
  }
  if ((!memcmp(bytes, "CCEL", 4) || !memcmp(bytes, "CDGA", 4)) && n >= 10 &&
      !memcmp(bytes + 6, "\0\0\0\0", 4)) {
    e->job->geometry = HeapAlloc(GetProcessHeap(), 0, n);
    if (e->job->geometry) {
      memcpy(e->job->geometry, bytes, n);
      e->job->geometry_size = n;
    }
  }
  unlock(ar);
}
static void capture_document(void* arg) {
  Capture* c = arg;
  construct(c->archive, ((Mode)cel[0x34 / 4])(c->model, 0) | 1, 512000);
  guarded_archive(c->archive, destroy, capture_records, c);
}
static BOOL capture_image(Job* job, void* doc) {
  Capture c = {.job = job, .model = doc};
  return try_native(capture_document, &c) && job->geometry;
}
static BOOL encode_image(Job* job) {
  LARGE_INTEGER start;
  QueryPerformanceCounter(&start);
  if (!preview_for_snapshot(job, job->geometry, job->geometry_size)) {
    // A complete editable drawing with an empty preview is recoverable.
    job->bytes = HeapAlloc(GetProcessHeap(), 0, job->geometry_size);
    if (job->bytes) {
      memcpy(job->bytes, job->geometry, job->geometry_size);
      job->length = job->geometry_size;
      job->missing_preview = TRUE;
    }
  }
  job->preview_us = elapsed_us(start);
  return job->bytes != NULL;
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
  if (!QueueUserWorkItem(release_retired, old, WT_EXECUTEDEFAULT)) {
    release_retired(old);
  }
}
