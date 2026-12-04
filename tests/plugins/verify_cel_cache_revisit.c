// Validate revisits without starting a native editor or rendering a drawing.
#include <assert.h>
#include "../../stylos/cel-cache/module.c"
const RetasMotionPreviewCache motion_native_previews = {0};
const RetasCelPreviewSource cel_preview_source = {0};
int main(void) {
  WCHAR folder[MAX_PATH], artifact[MAX_PATH];
  assert(GetTempPathW(MAX_PATH, folder) &&
         GetTempFileNameW(folder, L"cel", 0, artifact));
  PreparedCel* entry = &recent[0];
  const WCHAR* path = L"C:\\project\\Inbetween\\A\\A0001.dga";
  FileVersion source = {.low = 1234};
  wcscpy(entry->path, path);
  wcscpy(entry->artifact, artifact);
  entry->source = source;
  assert(file_version(artifact, &entry->output));
  assert(cached(path, &source));
  ++source.low;
  assert(!cached(path, &source));
  wcscpy(entry->path, path);
  entry->source = source;
  assert(DeleteFileW(artifact));
  assert(!cached(path, &source));
  wcscpy(entry->path, path);
  entry->artifact[0] = 0;
  entry->retry_at = GetTickCount64() + 30000;
  assert(cached(path, &source));
  entry->retry_at = GetTickCount64();
  assert(!cached(path, &source));
  return 0;
}
