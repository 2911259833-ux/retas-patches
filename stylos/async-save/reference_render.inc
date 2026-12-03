typedef struct {
  Job job;
  HANDLE file;
  DWORD size;
  FILETIME stamp;
  volatile LONG done;
} ReferenceJob;

static SRWLOCK reference_codec = SRWLOCK_INIT;
static DWORD WINAPI render_saved_reference(void* arg) {
  ReferenceJob* r = arg;
  DWORD n = r->size, got;
  AcquireSRWLockExclusive(&reference_codec);
  if (InterlockedCompareExchange(&r->job.refs, 0, 0) > 1) {
    BYTE* bytes = HeapAlloc(GetProcessHeap(), 0, n);
    if (bytes && ReadFile(r->file, bytes, n, &got, NULL) && got == n)
      preview_process(&r->job, bytes, n);
    if (bytes)
      HeapFree(GetProcessHeap(), 0, bytes);
  }
  ReleaseSRWLockExclusive(&reference_codec);
  CloseHandle(r->file);
  InterlockedExchange(&r->done, 1);
  drop(&r->job);
  return 0;
}

static BOOL reference_on_disk(const WCHAR* path) {
  AcquireSRWLockShared(&mutex);
  BOOL saved = !newest_locked(path);
  ReleaseSRWLockShared(&mutex);
  return saved;
}

static void* WINAPI begin_reference(const WCHAR* path, DWORD mask) {
  if (!reference_on_disk(path))
    return NULL;
  ReferenceJob* r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
  if (!r)
    return NULL;
  r->file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                        NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
  r->job.refs = 2;
  wcscpy(r->job.path, path);
  snapshot_settings(&r->job.settings);
  r->job.settings.mxcsr &= ~0x3fu;
  r->job.settings.protocol = ReferenceProtocol;
  r->job.reference_layers = mask;
  HANDLE thread = NULL;
  LARGE_INTEGER size;
  // Starting a codec process costs more than opening small cels inline.
  if (r->file != INVALID_HANDLE_VALUE && GetFileSizeEx(r->file, &size) &&
      size.QuadPart >= 256 * 1024 && size.QuadPart <= QueueLimit &&
      GetFileTime(r->file, NULL, NULL, &r->stamp)) {
    r->size = (DWORD)size.QuadPart;
    thread = CreateThread(NULL, 0, render_saved_reference, r, 0, NULL);
  }
  if (thread) {
    CloseHandle(thread);
    return r;
  }
  if (r->file != INVALID_HANDLE_VALUE)
    CloseHandle(r->file);
  HeapFree(GetProcessHeap(), 0, r);
  return NULL;
}

typedef struct {
  DWORD archive[0xac / 4];
  Job* job;
  void* surface;
} ReferenceRead;
static void read_surface(void* arg) {
  ReferenceRead* r = arg;
  write_archive(r->archive, r->job->bytes, r->job->length);
  flush(r->archive);
  void* buffer = detach_archive(r->archive);
  archive_mode(r->archive, 10);
  attach_archive(r->archive, buffer, r->job->length);
  r->surface = (*(void*(__cdecl**)(void*))(host_base + 0x5cf84c))(r->archive);
}
static void decode_surface(void* arg) {
  ReferenceRead* r = arg;
  construct(r->archive, 9, 512000);
  guarded_archive(r->archive, destroy, read_surface, r);
}
static BOOL WINAPI poll_reference(void* request, void** surface) {
  ReferenceJob* r = request;
  *surface = NULL;
  if (!InterlockedCompareExchange(&r->done, 0, 0))
    return FALSE;
  WIN32_FILE_ATTRIBUTE_DATA attrs;
  PreviewInput current = {0};
  snapshot_settings(&current);
  current.protocol = ReferenceProtocol;
  current.mxcsr &= ~0x3fu;
  if (r->job.bytes && !memcmp(&current, &r->job.settings, sizeof(current)) &&
      GetFileAttributesExW(r->job.path, GetFileExInfoStandard, &attrs) &&
      !CompareFileTime(&r->stamp, &attrs.ftLastWriteTime) &&
      reference_on_disk(r->job.path)) {
    ReferenceRead reader = {.job = &r->job};
    if (try_native(decode_surface, &reader))
      *surface = reader.surface;
  }
  return TRUE;
}
static void WINAPI release_reference(void* request) {
  drop(&((ReferenceJob*)request)->job);
}
static const RetasReferenceRender reference_render = {
    begin_reference, poll_reference, release_reference};
