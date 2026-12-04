#pragma once
#include <bcrypt.h>

#include <array>
#include <sstream>

#include "recognize.hpp"
namespace inbetween {
inline std::wstring raster_key(const Frame& image, const std::wstring& method) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  std::array<BYTE, 32> digest{};
  bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL,
                                        0) >= 0 &&
            BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) >= 0;
  auto add = [&](const void* data, size_t size) {
    if (ok)
      ok = BCryptHashData(hash, (PUCHAR)data, ULONG(size), 0) >= 0;
  };
  add(&image.w, sizeof(image.w));
  add(&image.h, sizeof(image.h));
  add(method.data(), method.size() * sizeof(wchar_t));
  add(image.pixels.data(), image.pixels.size() * 4);
  if (ok)
    ok = BCryptFinishHash(hash, digest.data(), digest.size(), 0) >= 0;
  if (hash)
    BCryptDestroyHash(hash);
  if (alg)
    BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok)
    throw std::runtime_error("Cannot fingerprint raster layer");
  std::wstring id;
  for (BYTE byte : digest) {
    const wchar_t* hex = L"0123456789abcdef";
    id += hex[byte >> 4];
    id += hex[byte & 15];
  }
  return id;
}
inline void trim_cache(const fs::path& session) {
  // Only revisit directories created by this plugin. Do not follow reparse
  // points or remove files belonging to a live Stylos process.
  if (session.parent_path().filename() != L"StylosRasterLines")
    return;
  std::error_code ec;
  for (auto& row : fs::directory_iterator(session.parent_path(), ec)) {
    auto name = row.path().filename().wstring();
    if (row.path() == session ||
        name.find_first_not_of(L"0123456789-") != name.npos)
      continue;
    auto dash = name.find(L'-');
    if (dash == 0 || dash == name.npos)
      continue;
    if (GetFileAttributesW(row.path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
      continue;
    DWORD pid = wcstoul(name.c_str(), nullptr, 10);
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (process) {
      CloseHandle(process);
      continue;
    }
    if (GetLastError() == ERROR_INVALID_PARAMETER)
      fs::remove_all(row.path(), ec);
  }
  std::vector<std::pair<fs::file_time_type, fs::path>> entries;
  uintmax_t total = 0;
  for (auto& row : fs::directory_iterator(session, ec))
    if (row.path().extension() == L".lsv" ||
        row.path().extension() == L".lsh") {
      auto size = row.file_size(ec);
      if (ec)
        continue;
      total += size;
      entries.emplace_back(row.last_write_time(ec), row.path());
    }
  if (total <= 256ull * 1024 * 1024)
    return;
  std::sort(entries.begin(), entries.end());
  for (auto& [time, path] : entries) {
    auto size = fs::file_size(path, ec);
    if (!ec && fs::remove(path, ec))
      total -= size;
    if (total <= 192ull * 1024 * 1024)
      break;
  }
}
inline std::string cached_lines(const Frame& frame, const std::wstring& method,
                                const fs::path& dir, fs::path* entry = nullptr,
                                bool only_cached = false) {
  auto id = raster_key(frame, method);
  fs::create_directories(dir);
  auto file = dir / (id + L".lsv");
  if (entry) *entry = file;
  HANDLE lock =
      CreateMutexW(NULL, FALSE, (L"Local\\StylosRaster-" + id).c_str());
  if (!lock)
    throw std::runtime_error("Cannot lock recognition cache");
  struct Guard {
    HANDLE h;
    ~Guard() {
      ReleaseMutex(h);
      CloseHandle(h);
    }
  } guard{lock};
  DWORD wait = WaitForSingleObject(lock, INFINITE);
  if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
    throw std::runtime_error("Cache lock failed");
  std::error_code error;
  auto n = fs::file_size(file, error);
  if (!error && n >= 8 && n <= 32 * 1024 * 1024) {
    std::string s(size_t(n), 0);
    std::ifstream f(file, std::ios::binary);
    if (f.read(s.data(), s.size()) && !s.compare(0, 4, "LSV1"))
      return s;
  }
  if (only_cached)
    throw std::runtime_error("Edited layer has no prepared cache");
  auto bytes = recognize(frame, method.c_str(), dir);
  auto temp = file;
  temp += L".new";
  std::ofstream out(temp, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), bytes.size());
  out.close();
  if (out)
    MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
  trim_cache(dir);
  return bytes;
}
}  // namespace inbetween
