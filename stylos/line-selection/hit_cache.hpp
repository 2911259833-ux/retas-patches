#pragma once
#include "scene.hpp"

// Pixel centers and arc lengths stay in document coordinates at every zoom.
// The cache is disposable. One flat record stream is shared by both workers.
namespace inbetween {
struct PixelHit {
  int32_t pixel, line;
  double position;
};
static_assert(sizeof(PixelHit) == 16);
struct HitHeader {
  uint32_t magic, width, height, lines, count, covered;
};
constexpr uint32_t hit_version = 0x3248534c;
constexpr size_t max_cached_pixels = 4 * 1024 * 1024;
inline std::filesystem::path hit_file(std::filesystem::path file) {
  return file.replace_extension(L".lsh");
}

inline bool read_hits(const std::filesystem::path& file, const Graph& g, int w,
                      int h, std::vector<PixelHit>& result, uint32_t& covered) {
  std::ifstream in(hit_file(file), std::ios::binary | std::ios::ate);
  if (!in) return false;
  auto size = in.tellg();
  in.seekg(0);
  HitHeader head{};
  if (!in.read((char*)&head, sizeof(head)) || head.magic != hit_version ||
      head.width != uint32_t(w) || head.height != uint32_t(h) ||
      head.lines != g.lines.size() || head.count > max_cached_pixels ||
      head.covered > uint64_t(w) * h || head.count > head.covered ||
      size != std::streamoff(sizeof(head) + sizeof(PixelHit) * head.count))
    return false;
  std::vector<PixelHit> rows(head.count);
  if (!in.read((char*)rows.data(), rows.size() * sizeof(PixelHit)))
    return false;
  int prev = -1;
  for (const auto& p : rows) {
    if (p.pixel <= prev || uint32_t(p.pixel) >= head.covered || p.line < -1 ||
        (p.line >= 0 &&
         (size_t(p.line) >= g.lines.size() || !std::isfinite(p.position) ||
          p.position < 0 || p.position > g.lines[p.line].length.back())))
      return false;
    prev = p.pixel;
  }
  covered = head.covered;
  result = std::move(rows);
  return true;
}
inline void prepare_hits(const Frame& frame, const std::filesystem::path& file,
                         const std::string& bytes) {
  Graph graph(read_paths(bytes));
  std::vector<PixelHit> records;
  uint32_t covered = 0;
  if (read_hits(file, graph, frame.w, frame.h, records, covered)) return;
  // Sweep each segment's 32-pixel neighborhood once. Distant paper and flat
  // fills have no candidates. A scan band bounds the transient distance field.
  constexpr int radius = 32, band_height = 16;
  struct Segment {
    int line;
    size_t end;
  };
  std::vector<std::vector<Segment>> bands((frame.h + band_height - 1) /
                                          band_height);
  for (int id = 0; id < int(graph.lines.size()); ++id) {
    const auto& line = graph.lines[id];
    for (size_t i = 1; i < line.points.size(); ++i) {
      auto a = line.points[i - 1], b = line.points[i];
      int lo = std::max(0, int(std::floor(std::min(a.y, b.y) - radius))),
          hi = std::min(frame.h - 1,
                        int(std::ceil(std::max(a.y, b.y) + radius)));
      for (int y = lo / band_height; lo <= hi && y <= hi / band_height; ++y)
        bands[y].push_back({id, i});
    }
  }
  struct Nearest {
    double squared = radius * radius;
    Hit hit;
    bool tie = false;
  };
  std::vector<Nearest> field;
  for (int band = 0; band < int(bands.size()); ++band) {
    int top = band * band_height, bottom = std::min(frame.h, top + band_height);
    field.assign(size_t(bottom - top) * frame.w, Nearest{});
    for (auto segment : bands[band]) {
      const auto& line = graph.lines[segment.line];
      auto i = segment.end;
      Point a = line.points[i - 1], b = line.points[i], v = b - a;
      double length2 = dot(v, v);
      int y0 = std::max(top, int(std::ceil(std::min(a.y, b.y) - radius - .5))),
          y1 = std::min(bottom - 1,
                        int(std::floor(std::max(a.y, b.y) + radius - .5)));
      for (int y = y0; y <= y1; ++y) {
        double dy = y + .5 - a.y, t0 = 0, t1 = 1;
        if (v.y != 0) {
          double tmin = (dy - radius) / v.y, tmax = (dy + radius) / v.y;
          t0 = std::clamp(std::min(tmin, tmax), 0., 1.);
          t1 = std::clamp(std::max(tmin, tmax), 0., 1.);
        }
        double x0 = a.x + t0 * v.x, x1 = a.x + t1 * v.x;
        int begin = std::max(0, int(std::ceil(std::min(x0, x1) - radius - .5))),
            end = std::min(frame.w - 1,
                           int(std::floor(std::max(x0, x1) + radius - .5)));
        for (int x = begin; x <= end; ++x) {
          if (frame.pixels[y * frame.w + x] == 0xffffffffu) continue;
          Point p{x + .5, y + .5};
          double t = std::clamp(dot(p - a, v) / length2, 0., 1.);
          Point delta = p - (a + v * t);
          double d = dot(delta, delta);
          auto& best = field[(y - top) * frame.w + x];
          if (d > best.squared) continue;
          double pos =
              line.length[i - 1] + t * (line.length[i] - line.length[i - 1]);
          if (d < best.squared)
            best = {d, {segment.line, pos}, false};
          else if (best.hit.line >= 0 &&
                   (best.hit.line != segment.line || best.hit.position != pos))
            best.tie = true;
        }
      }
    }
    for (int y = top; y < bottom && !covered; ++y)
      for (int x = 0; x < frame.w; ++x) {
        int pixel = y * frame.w + x;
        if (frame.pixels[pixel] == 0xffffffffu) continue;
        auto& best = field[(y - top) * frame.w + x];
        if (best.tie) {
          Point p{x + .5, y + .5};
          best.hit = graph.hit(p, 8);
          if (best.hit.line < 0) best.hit = graph.hit(p, 32);
        }
        if (best.hit.line < 0) continue;
        records.push_back({pixel, best.hit.line, best.hit.position});
        if (records.size() == max_cached_pixels) {
          covered = pixel + 1;
          break;
        }
      }
    if (covered) break;
  }
  HitHeader header{hit_version,
                   uint32_t(frame.w),
                   uint32_t(frame.h),
                   uint32_t(graph.lines.size()),
                   uint32_t(records.size()),
                   covered ? covered : uint32_t(frame.w * frame.h)};
  auto target = hit_file(file);
  auto temp = target;
  temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".new";
  std::ofstream out(temp, std::ios::binary | std::ios::trunc);
  out.write((char*)&header, sizeof(header));
  out.write((char*)records.data(), records.size() * sizeof(PixelHit));
  out.close();
  if (!out ||
      !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING))
    DeleteFileW(temp.c_str());
}
}  // namespace inbetween
