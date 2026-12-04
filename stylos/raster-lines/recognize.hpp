#pragma once
#include <objbase.h>
#include <windows.h>

#include <filesystem>
#include <fstream>

#include "frame.hpp"
namespace inbetween {
namespace fs = std::filesystem;
inline std::string recognize(const Frame& image, const WCHAR* executable,
                             const fs::path& cache) {
  // The directory is private to this recognition request. The host job also
  // owns the recognizer and its inference subprocesses.
  GUID guid;
  if (FAILED(CoCreateGuid(&guid)))
    throw std::runtime_error("Cannot allocate recognition workspace");
  WCHAR token[40];
  StringFromGUID2(guid, token, 40);
  fs::path dir = cache / token;
  if (!fs::create_directory(dir))
    throw std::runtime_error("Cannot create recognition workspace");
  struct Cleanup {
    fs::path p;
    ~Cleanup() {
      std::error_code ec;
      fs::remove_all(p, ec);
    }
  } cleanup{dir};
  auto input = dir / L"layer.bmp", output = dir / L"lines.bin";
  BITMAPINFOHEADER info{};
  info.biSize = sizeof(info);
  info.biWidth = image.w;
  info.biHeight = -image.h;
  info.biPlanes = 1;
  info.biBitCount = 32;
  BITMAPFILEHEADER file{};
  file.bfType = 0x4d42;
  file.bfOffBits = sizeof(file) + sizeof(info);
  file.bfSize = file.bfOffBits + DWORD(image.pixels.size() * 4);
  std::ofstream bitmap(input, std::ios::binary);
  bitmap.write((char*)&file, sizeof(file));
  bitmap.write((char*)&info, sizeof(info));
  bitmap.write((char*)image.pixels.data(), image.pixels.size() * 4);
  bitmap.close();
  if (!bitmap)
    throw std::runtime_error("Cannot write recognition input");
  std::wstring command = L"\"" + std::wstring(executable) + L"\" \"" +
                         input.wstring() + L"\" \"" + output.wstring() + L"\"";
  auto run = [&](std::wstring args) {
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(executable, args.data(), NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
      throw std::runtime_error("Raster recognition executable is unavailable");
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD status = 1;
    GetExitCodeProcess(pi.hProcess, &status);
    CloseHandle(pi.hProcess);
    return status;
  };
  DWORD status = run(command);
  // A driver fault is process-local. Retry the same trained model on CPU.
  if ((status & 0x80000000u) &&
      fs::path(executable).filename() == L"StylosPolyvectorFlow64.exe")
    status = run(command + L" --cpu");
  if (status)
    throw std::runtime_error(
        "Raster recognition failed. See the backend settings and "
        "StylosRasterLines.log in TEMP.");
  auto length = fs::file_size(output);
  if (length < 8 || length > 32 * 1024 * 1024)
    throw std::runtime_error("Invalid recognition payload");
  std::string bytes(size_t(length), 0);
  std::ifstream f(output, std::ios::binary);
  if (!f.read(bytes.data(), bytes.size()) || bytes.compare(0, 4, "LSV1"))
    throw std::runtime_error("Incomplete recognition payload");
  return bytes;
}
}  // namespace inbetween
