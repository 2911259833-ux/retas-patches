#pragma once
#include <winioctl.h>

// A drawing is commonly held across many exposures. Reuse its hash only when
// the same file still has the same journal revision, with writers excluded.
typedef struct {
  DWORD volume;
  DWORD indexHigh, indexLow, sizeHigh, sizeLow;
  FILETIME writeTime;
  USN usn;
  BYTE digest[32];
} DrawingDigest;
#if defined(__cplusplus)
#define RETAS_DIGEST_LOCAL thread_local
#else
#define RETAS_DIGEST_LOCAL __thread
#endif
static RETAS_DIGEST_LOCAL DrawingDigest drawingDigests[512];
static RETAS_DIGEST_LOCAL unsigned nextDigest;
static BOOL journal_digest(HANDLE file, BYTE digest[32]) {
  BY_HANDLE_FILE_INFORMATION info;
  union {
    USN_RECORD record;
    BYTE buffer[4096];
  } data;
  DWORD got = 0;
  BOOL versioned = GetFileInformationByHandle(file, &info) &&
                   DeviceIoControl(file, FSCTL_READ_FILE_USN_DATA, NULL, 0,
                                   &data, sizeof(data), &got, NULL) &&
                   got >= FIELD_OFFSET(USN_RECORD, FileName) &&
                   data.record.MajorVersion == 2 && data.record.Usn > 0;
  if (versioned) {
    for (unsigned i = 0; i < ARRAYSIZE(drawingDigests); ++i) {
      const DrawingDigest* entry = &drawingDigests[i];
      if (entry->usn == data.record.Usn &&
          entry->volume == info.dwVolumeSerialNumber &&
          entry->indexHigh == info.nFileIndexHigh &&
          entry->indexLow == info.nFileIndexLow &&
          entry->sizeHigh == info.nFileSizeHigh &&
          entry->sizeLow == info.nFileSizeLow &&
          !CompareFileTime(&entry->writeTime, &info.ftLastWriteTime)) {
        memcpy(digest, entry->digest, 32);
        return TRUE;
      }
    }
  }
  BOOL ok = digest_handle(file, digest);
  if (ok && versioned) {
    DrawingDigest* entry =
        &drawingDigests[nextDigest++ % ARRAYSIZE(drawingDigests)];
    DrawingDigest next = {info.dwVolumeSerialNumber, info.nFileIndexHigh,
                          info.nFileIndexLow,        info.nFileSizeHigh,
                          info.nFileSizeLow,         info.ftLastWriteTime,
                          data.record.Usn,           {0}};
    *entry = next;
    memcpy(entry->digest, digest, 32);
  }
  return ok;
}

#undef RETAS_DIGEST_LOCAL
