// Launch the codec with exactly two inherited handles. The worker can read
// the snapshot and return a preview. Only the parent has the destination.
static WCHAR codec_exe[MAX_PATH];
static BOOL preview_process(Job* job, const BYTE* geometry, DWORD size) {
  HANDLE map = NULL, shared = NULL, reader = NULL, sender = NULL;
  void* view = NULL;
  STARTUPINFOEXW si = {.StartupInfo.cb = sizeof(si)};
  PROCESS_INFORMATION process = {0};
  SECURITY_ATTRIBUTES inheritable = {sizeof(inheritable), NULL, TRUE};
  BOOL list_ready = FALSE, ok = FALSE, made_directory = FALSE;
  BYTE* final = NULL;
  WCHAR directory[MAX_PATH], temp[MAX_PATH];
  SIZE_T list_size = 0;
  SIZE_T header = preview_header(&job->settings);
  if (size < 10 || size > MAXDWORD - header)
    goto done;
  map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                           size + header, NULL);
  if (!map || !(view = MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, 0)))
    goto done;
  PreviewInput input = job->settings;
  input.size = size;
  memcpy(view, &input, sizeof(input));
  if (input.protocol == ReferenceProtocol)
    memcpy((BYTE*)view + sizeof(input), &job->reference_layers, sizeof(DWORD));
  memcpy((BYTE*)view + header, geometry, size);
  UnmapViewOfFile(view);
  view = NULL;
  if (!DuplicateHandle(GetCurrentProcess(), map, GetCurrentProcess(), &shared,
                       FILE_MAP_READ, TRUE, 0) ||
      !CreatePipe(&reader, &sender, &inheritable, 0) ||
      !SetHandleInformation(reader, HANDLE_FLAG_INHERIT, 0))
    goto done;
  HANDLE handles[] = {shared, sender};
  InitializeProcThreadAttributeList(NULL, 1, 0, &list_size);
  si.lpAttributeList = HeapAlloc(GetProcessHeap(), 0, list_size);
  if (!si.lpAttributeList ||
      !InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &list_size))
    goto done;
  list_ready = TRUE;
  if (!UpdateProcThreadAttribute(si.lpAttributeList, 0,
                                 PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                 sizeof(handles), NULL, NULL))
    goto done;
  // rcwCmn may use a scratch file for virtual tiles. Give each save its own
  // empty directory, independent of the editor and other Stylos instances.
  GUID id;
  WCHAR token[40];
  DWORD n = GetTempPathW(MAX_PATH, temp);
  if (!n || n >= MAX_PATH || FAILED(CoCreateGuid(&id)) ||
      !StringFromGUID2(&id, token, 40) ||
      swprintf(directory, MAX_PATH, L"%lsStylosSave-%ls", temp, token) < 0 ||
      !CreateDirectoryW(directory, NULL))
    goto done;
  made_directory = TRUE;
  WCHAR cmd[MAX_PATH + 64];
  swprintf(cmd, ARRAYSIZE(cmd), L"\"%ls\" %lu %lu", codec_exe,
           (DWORD)(UINT_PTR)shared, (DWORD)(UINT_PTR)sender);
  si.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
  si.StartupInfo.wShowWindow = SW_HIDE;
  if (!CreateProcessW(codec_exe, cmd, NULL, NULL, TRUE,
                      EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, NULL,
                      directory, &si.StartupInfo, &process))
    goto done;
  CloseHandle(sender);
  sender = NULL;
  DWORD network_length;
  if (!transfer(reader, &network_length, 4, FALSE))
    goto done;
  DWORD preview_size = _byteswap_ulong(network_length);
  if (!preview_size || preview_size > INT_MAX - size)
    goto done;
  BOOL reference = job->settings.protocol == ReferenceProtocol;
  final = HeapAlloc(GetProcessHeap(), 0,
                    reference ? preview_size : size + preview_size);
  if (!final ||
      !transfer(reader, reference ? final : final + 10, preview_size, FALSE))
    goto done;
  DWORD status;
  if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 ||
      !GetExitCodeProcess(process.hProcess, &status) || status)
    goto done;
  if (!reference) {
    memcpy(final, geometry, 6);
    memcpy(final + 6, &network_length, 4);
    memcpy(final + 10 + preview_size, geometry + 10, size - 10);
  }
  job->bytes = final;
  job->length = reference ? preview_size : size + preview_size;
  final = NULL;
  ok = TRUE;
done:
  if (reader)
    CloseHandle(reader);
  if (sender)
    CloseHandle(sender);
  if (process.hProcess) {
    // Closing the read end also releases a worker stuck writing after a
    // parent allocation failure. Reap before releasing its scratch space.
    WaitForSingleObject(process.hProcess, INFINITE);
    CloseHandle(process.hProcess);
    CloseHandle(process.hThread);
  }
  if (made_directory)
    RemoveDirectoryW(directory);
  if (list_ready)
    DeleteProcThreadAttributeList(si.lpAttributeList);
  if (si.lpAttributeList)
    HeapFree(GetProcessHeap(), 0, si.lpAttributeList);
  if (final)
    HeapFree(GetProcessHeap(), 0, final);
  if (view)
    UnmapViewOfFile(view);
  if (shared)
    CloseHandle(shared);
  if (map)
    CloseHandle(map);
  return ok;
}
