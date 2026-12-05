#include "bitmap.h"

#include <array>
#include <climits>
#include <fstream>

namespace fs = std::filesystem;
Bitmap read_bitmap(const fs::path& path, bool keep_rgb) {
  std::ifstream f(path, std::ios::binary);
  std::array<uint8_t, 54> header{};
  f.read(reinterpret_cast<char*>(header.data()), header.size());
  auto u16 = [&](int at) { return header[at] | (header[at + 1] << 8); };
  auto u32 = [&](int at) {
    return uint32_t(u16(at)) | (uint32_t(u16(at + 2)) << 16);
  };
  int32_t w = int32_t(u32(18)), signed_height = int32_t(u32(22));
  int bpp = u16(28) / 8;
  if (!f || u16(0) != 0x4d42 || u32(14) < 40 || u16(26) != 1 || u32(30) ||
      (u16(28) != 24 && u16(28) != 32) || w <= 0 ||
      signed_height == INT32_MIN || !signed_height ||
      int64_t(w) * std::abs(signed_height) > 32000000)
    throw std::runtime_error("Unsupported layer BMP");
  int height = std::abs(signed_height);
  cv::Mat gray(height, w, CV_8UC1);
  cv::Mat rgb;
  if (keep_rgb) rgb.create(height,w,CV_8UC3);
  std::vector<unsigned char> row((w * bpp + 3) & ~3);
  f.seekg(u32(10));
  int l = w, r = 0, t = height, b = 0;
  for (int j = 0; j < height; ++j) {
    if (!f.read((char*)row.data(), row.size()))
      throw std::runtime_error("Truncated bitmap");
    int y = signed_height < 0 ? j : height - 1 - j;
    auto dest = gray.ptr<unsigned char>(y);
    for (int x = 0; x < w; ++x) {
      auto p = &row[x * bpp];
      if (keep_rgb) rgb.ptr<cv::Vec3b>(y)[x] = cv::Vec3b(p[2],p[1],p[0]);
      dest[x] = (29 * p[0] + 150 * p[1] + 77 * p[2] + 128) >> 8;
      if (dest[x] < 255) {
        l = std::min(l, x);
        r = std::max(r, x + 1);
        t = std::min(t, y);
        b = std::max(b, y + 1);
      }
    }
  }
  if (l >= r)
    return {};
  Bitmap result;
  result.x = l - 16;
  result.y = t - 16;
  result.gray = cv::Mat(std::max(64, b - t + 32), std::max(64, r - l + 32),
                        CV_8UC1, cv::Scalar(255));
  gray(cv::Rect(l, t, r - l, b - t))
      .copyTo(result.gray(cv::Rect(16, 16, r - l, b - t)));
  if (keep_rgb) {
    result.rgb = cv::Mat(result.gray.size(), CV_8UC3, cv::Scalar::all(255));
    rgb(cv::Rect(l,t,r-l,b-t)).copyTo(result.rgb(cv::Rect(16,16,r-l,b-t)));
  }
  return result;
}
int write_lines(const fs::path& output, const Bitmap& bmp,
                const Polylines& lines) {
  std::ofstream f(output, std::ios::binary);
  auto word = [&](uint32_t n) { f.write((char*)&n, 4); };
  f.write("LSV1", 4);
  word(uint32_t(std::count_if(lines.begin(), lines.end(),
                              [](auto& s) { return s.size() >= 2; })));
  for (auto& line : lines)
    if (line.size() >= 2) {
      word(uint32_t(line.size()));
      for (auto p : line) {
        double xy[] = {p.x() + bmp.x + .5, p.y() + bmp.y + .5};
        f.write((char*)xy, sizeof(xy));
      }
    }
  f.close();
  return f ? 0 : 3;
}
