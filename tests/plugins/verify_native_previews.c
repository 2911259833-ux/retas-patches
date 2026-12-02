// Pass an empty, disposable directory. Link with advapi32 and user32.
#include <assert.h>
#include <stdio.h>

#include "../../stylos/cel-cache/native_previews.c"  // NOLINT(build/include)
#include "../../stylos/cel-cache/thumbnail.c"

int wmain(int argc, wchar_t** argv) {
  assert(argc == 2);
  HKEY isolated;
  WCHAR key_name[96];
  swprintf(key_name, 96, L"Software\\RetasPreviewTest%lu",
           GetCurrentProcessId());
  assert(RegCreateKeyExW(HKEY_CURRENT_USER, key_name, 0, NULL,
                         REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &isolated,
                         NULL) == ERROR_SUCCESS);
  assert(RegOverridePredefKey(HKEY_CURRENT_USER, isolated) == ERROR_SUCCESS);
  assert(SetEnvironmentVariableW(L"LOCALAPPDATA", argv[1]));
  RenderSettings settings = render_settings();
  WCHAR dir[MAX_PATH], path[MAX_PATH];
  assert(ensure_render_cache(&settings, dir));
  BYTE cel[] = {'C', 'D', 'G', 'A', 1,  0, 0, 0, 0, 14, 0, 1,
                0,   0,   0,   1,   42, 0, 2, 0, 0, 0,  1, 24};
  BYTE key[32], alternate[32], digest[32], *bytes = NULL;
  DWORD size = 0;
  assert(preview_key("layers", 6, "recipe", 6, key));
  warm_native_preview(dir, cel, sizeof(cel), 128);
  assert(!lookup_preview(
      key, &bytes, &size));  // exposure alone cannot establish the save recipe
  publish_preview(key, cel + 6, sizeof(cel) - 6);
  assert(lookup_preview(key, &bytes, &size));
  assert(size == sizeof(cel) - 6 && !memcmp(bytes, cel + 6, size));
  HeapFree(GetProcessHeap(), 0, bytes);
  assert(preview_key("layers!", 7, "recipe", 6, alternate) &&
         !lookup_preview(alternate, &bytes, &size));
  assert(preview_key("layers", 6, "v5 mode", 7, alternate) &&
         !lookup_preview(alternate, &bytes, &size));
  assert(sha(cel + 6, sizeof(cel) - 6, digest) &&
         native_cache_path(dir, digest, FALSE, path));
  assert(DeleteFileW(path) && !lookup_preview(key, &bytes, &size));
  warm_native_preview(dir, cel, sizeof(cel),
                      128);  // repopulated by the prerender source read
  assert(lookup_preview(key, &bytes, &size));
  HeapFree(GetProcessHeap(), 0, bytes);
  HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
  DWORD written;
  assert(f != INVALID_HANDLE_VALUE && WriteFile(f, "!", 1, &written, NULL));
  CloseHandle(f);
  assert(!lookup_preview(key, &bytes, &size));
  assert(DeleteFileW(path) && native_cache_path(dir, key, TRUE, path) &&
         DeleteFileW(path));
  assert(RemoveDirectoryW(dir));
  RegOverridePredefKey(HKEY_CURRENT_USER, NULL);
  RegCloseKey(isolated);
  RegDeleteTreeW(HKEY_CURRENT_USER, key_name);
  puts(
      "PASS certified single-cel cache, source warming, settings/content "
      "misses, eviction and corruption");
  return 0;
}
