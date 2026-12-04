#include "cel_snapshot.inc"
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
