// Compare a published LSH2 selection index against scalar projection on the
// same LSV1 geometry and 24/32-bit uncompressed BMP. Build as a standalone
// C++17 test.
#include <cstdint>
#include <fstream>
#include <iostream>

#include "../../stylos/line-selection/geometry.hpp"
using namespace inbetween;
template <class T>
T read(std::istream& stream) {
  T value{};
  if (!stream.read(reinterpret_cast<char*>(&value), sizeof(value)))
    throw std::runtime_error("Truncated test fixture");
  return value;
}
int main(int argc, char** argv) {
  if (argc != 4) return 2;
  std::ifstream ls(argv[1], std::ios::binary), index(argv[2], std::ios::binary),
      bmp(argv[3], std::ios::binary);
  if (read<uint32_t>(ls) != 0x3156534c || read<uint32_t>(index) != 0x3248534c ||
      read<uint16_t>(bmp) != 0x4d42)
    return 2;
  std::vector<Path> paths(read<uint32_t>(ls));
  for (auto& path : paths) {
    path.resize(read<uint32_t>(ls));
    if (!ls.read((char*)path.data(), path.size() * sizeof(Point))) return 2;
  }
  Graph graph(paths);
  int width = read<int>(index), height = read<int>(index);
  if (read<uint32_t>(index) != graph.lines.size()) return 2;
  unsigned records = read<uint32_t>(index), covered = read<uint32_t>(index);
  bmp.seekg(10);
  auto offset = read<uint32_t>(bmp);
  bmp.seekg(18);
  if (read<int>(bmp) != width) return 2;
  int h = read<int>(bmp);
  if (std::abs(h) != height) return 2;
  bmp.seekg(28);
  int bits = read<uint16_t>(bmp);
  if (bits != 24 && bits != 32) return 2;
  struct Record {
    int pixel, line;
    double position;
  };
  Record next{};
  unsigned i = 0, pixels = 0;
  int errors = 0;
  double max_error = 0;
  auto advance = [&]() {
    next = i < records ? read<Record>(index) : Record{INT_MAX, -1, 0};
    ++i;
  };
  advance();
  std::vector<uint8_t> row((width * (bits / 8) + 3) & ~3);
  for (int y = 0; y < height; ++y) {
    bmp.seekg(offset + size_t(h < 0 ? y : height - y - 1) * row.size());
    if (!bmp.read((char*)row.data(), row.size())) return 2;
    for (int x = 0; x < width; x += 16) {
      unsigned mask = 0;
      Hit batched[16];
      for (int k = 0; k < std::min(16, width - x); ++k) {
        auto p = &row[(x + k) * (bits / 8)];
        if (p[0] != 255 || p[1] != 255 || p[2] != 255) mask |= 1u << k;
      }
      if (!mask) continue;
      graph.pixel_hits(x, y, mask, batched);
      for (int k = 0; k < 16; ++k)
        if (mask & (1u << k)) {
          int pixel = y * width + x + k;
          Point point{x + k + .5, y + .5};
          Hit expected = graph.hit(point, 8);
          if (expected.line < 0) expected = graph.hit(point, 32);
          auto check = [&](Hit value) {
            if (expected.line != value.line) ++errors;
            max_error = std::max(max_error,
                                 std::abs(expected.position - value.position));
          };
          check(batched[k]);
          if (uint32_t(pixel) < covered) {
            Hit cached;
            if (next.pixel == pixel) {
              cached = {next.line, next.position};
              advance();
            }
            check(cached);
          }
          ++pixels;
        }
    }
  }
  std::cout << pixels << " ink pixels, " << records << " cached hits, "
            << errors << " line mismatches, maximum arc error " << max_error
            << "\n";
  return errors || max_error > 1e-8 || i != records + 1;
}
