#define WIN32_LEAN_AND_MEAN
#include "bitmap.h"

#include <windows.h>

#include <climits>
#include <fstream>

namespace fs = std::filesystem;
Bitmap read_bitmap(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  BITMAPFILEHEADER file{};
  BITMAPINFOHEADER h{};
  f.read((char*)&file, sizeof(file));
  f.read((char*)&h, sizeof(h));
  if (!f || file.bfType != 0x4d42 || h.biSize < 40 || h.biPlanes != 1 ||
      h.biCompression != BI_RGB || (h.biBitCount != 24 && h.biBitCount != 32) ||
      h.biWidth <= 0 || h.biHeight == LONG_MIN || !h.biHeight ||
      int64_t(h.biWidth) * std::abs(h.biHeight) > 32000000)
    throw std::runtime_error("Unsupported layer BMP");
  int w = h.biWidth, height = std::abs(h.biHeight), bpp = h.biBitCount / 8;
  cv::Mat gray(height, w, CV_8UC1);
  std::vector<unsigned char> row((w * bpp + 3) & ~3);
  f.seekg(file.bfOffBits);
  int l = w, r = 0, t = height, b = 0;
  for (int j = 0; j < height; ++j) {
    if (!f.read((char*)row.data(), row.size()))
      throw std::runtime_error("Truncated bitmap");
    int y = h.biHeight < 0 ? j : height - 1 - j;
    auto dest = gray.ptr<unsigned char>(y);
    for (int x = 0; x < w; ++x) {
      auto p = &row[x * bpp];
      dest[x] = (29 * p[0] + 150 * p[1] + 77 * p[2] + 128) >> 8;
      if (dest[x] < 255) {
        l = std::min(l, x);
        r = std::max(r, x + 1);
        t = std::min(t, y);
        b = std::max(b, y + 1);
      }
    }
  }
  if (l >= r) return {};
  Bitmap result;
  result.x = l - 16;
  result.y = t - 16;
  result.gray = cv::Mat(std::max(64, b - t + 32), std::max(64, r - l + 32),
                        CV_8UC1, cv::Scalar(255));
  gray(cv::Rect(l, t, r - l, b - t))
      .copyTo(result.gray(cv::Rect(16, 16, r - l, b - t)));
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
