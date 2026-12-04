#pragma once
#include <bit>

#include "../raster-lines/cache.hpp"
#include "retas/cel_preview_decode.hpp"
#include "retas/archive.hpp"
#include "retas/cel_layer_record.hpp"
#include "retas/layer_plane.hpp"
#include "retas/legacy_text.hpp"
#include "scene.hpp"
namespace inbetween {
struct TraceColor {
  unsigned rgb;
  const char* name;
};
inline constexpr TraceColor trace_colors[] = {
    {0, "黑"},        {0xff0000, "红"}, {0x00ff00, "绿"},
    {0x0000ff, "蓝"}, {0xffff00, "黄"}, {0xff00ff, "品红"}};
inline uint64_t wire_color(unsigned rgb) {
  return 0xffff000000000000ull | uint64_t((rgb & 255) * 257) << 32 |
         uint64_t(((rgb >> 8) & 255) * 257) << 16 | uint64_t((rgb >> 16) * 257);
}
// Divide out white-paper coverage before comparing with the six drawing inks.
inline int stroke_color(const Frame& image, const Path& path) {
  double votes[6]{};
  for (size_t i = 1; i < path.size(); ++i) {
    Point delta = path[i] - path[i - 1];
    double length = norm(delta);
    int steps = std::max(1, int(std::ceil(length / 2)));
    for (int j = 0; j < steps; ++j) {
      Point p = path[i - 1] + delta * ((j + .5) / steps);
      int x = std::clamp(int(p.x), 0, image.w - 1),
          y = std::clamp(int(p.y), 0, image.h - 1);
      unsigned rgb = image.pixels[y * image.w + x];
      int r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
      int lo = std::min({r, g, b}), hi = std::max({r, g, b});
      int id = 0;
      if (hi - lo > 12 && (hi - lo) * 3 > 255 - lo) {
        double best = 1e20;
        for (int k = 1; k < 6; ++k) {
          unsigned c = trace_colors[k].rgb;
          double squared = 0;
          for (int shift : {16, 8, 0}) {
            double v = double(int((rgb >> shift) & 255) - lo) / (hi - lo) -
                       double((c >> shift) & 255) / 255;
            squared += v * v;
          }
          if (squared < best) {
            best = squared;
            id = k;
          }
        }
      }
      votes[id] += length / steps * (255 - lo);
    }
  }
  return int(std::max_element(votes, votes + 6) - votes);
}
inline retas::Bytes traced_layer(const retas::BaseInfo& base,
                                 const Frame& image,
                                 const std::vector<Path>& paths, double mm) {
  if (!std::isfinite(mm) || mm <= 0 || mm > 100 || !std::isfinite(base.dpi) ||
      base.dpi <= 0)
    throw std::runtime_error("Invalid trace width or DPI");
  retas::Layer layer;
  layer.family = 0x22100000;
  auto& common = layer.common;
  common.width = image.w;
  common.height = image.h;
  common.depth = 32;
  common.resolution = base.dpi;
  common.color = wire_color(0);
  common.position = {retas::Length{0, 0, base.dpi},
                     retas::Length{0, 0, base.dpi}};
  common.name = retas::encode_cp936("自动识别");
  std::array<std::vector<int>, 6> vertices, models, lines;
  retas::VectorLineArchive archive;
  float half = float(mm * base.dpi * 8 / 25.4);
  size_t sample_budget = 32000000;
  for (const auto& path : paths) {
    for (size_t j = 0; j < path.size(); ++j) {
      auto p = path[j];
      if (!std::isfinite(p.x) || !std::isfinite(p.y) ||
          std::abs(p.x) > 1000000 || std::abs(p.y) > 1000000)
        throw std::runtime_error("Invalid trace coordinate");
      if (j) {
        size_t steps =
            std::max(size_t(1), size_t(std::ceil(norm(p - path[j - 1]) / 2)));
        if (steps > sample_budget)
          throw std::runtime_error("Trace sampling exceeds page limit");
        sample_budget -= steps;
      }
    }
    int color = stroke_color(image, path);
    int model = int(archive.models.size()), line = int(archive.lines.size());
    std::vector<std::pair<int, int>> points;
    for (auto p : path) {
      auto xy =
          std::pair{int(std::lround(p.x * 16)), int(std::lround(p.y * 16))};
      if (points.empty() || points.back() != xy) points.push_back(xy);
    }
    if (points.size() < 2) continue;
    int first = int(archive.vertices.size()),
        s0 = int(archive.subcurves.size());
    retas::VectorModelCurve m{};
    m.flags = 3;
    m.line = line;
    m.targets = {-1, -1};
    m.crosspoints = {-1, -1};
    auto [left, top] = points.front();
    int right = left, bottom = top;
    for (size_t j = 0; j < points.size(); ++j) {
      auto [x, y] = points[j];
      left = std::min(left, x);
      right = std::max(right, x);
      top = std::min(top, y);
      bottom = std::max(bottom, y);
      int v = first + int(j), s = s0 + int(j);
      retas::VectorVertex vertex{x, y, {}};
      if (j) vertex.subcurves.push_back(s - 1);
      if (j + 1 < points.size()) {
        vertex.subcurves.push_back(s);
        archive.subcurves.push_back({s, {v, v + 1, x, y, model, {}}, {}});
        m.subcurves.push_back(s);
      }
      vertices[color].push_back(v);
      archive.vertices.push_back({v, std::move(vertex), {}});
    }
    ++right;
    ++bottom;
    int margin = int(std::ceil(half));
    retas::VectorBounds bounds{left - margin, top - margin, right + margin,
                               bottom + margin};
    m.scalars = {left,        top,        right,        bottom,
                 bounds.left, bounds.top, bounds.right, bounds.bottom};
    models[color].push_back(model);
    archive.models.push_back({model, std::move(m), {}});
    retas::VectorLine l{{{model, 1}},
                        std::bit_cast<uint32_t>(half),
                        wire_color(trace_colors[color].rgb),
                        bounds};
    lines[color].push_back(line);
    archive.lines.push_back({line, std::move(l), {}});
  }
  if (archive.lines.empty()) return {};
  archive.high_water = {
      int(archive.vertices.size()) - 1, -1, int(archive.subcurves.size()) - 1,
      int(archive.models.size()) - 1,   -1, int(archive.lines.size()) - 1};
  layer.specific = retas::encode_vector_line_archive(archive);
  auto list = [](retas::Writer& w, const std::vector<int>& ids) {
    w.i32(int(ids.size()));
    for (int i : ids) w.i32(i);
  };
  for (int k = 5; k >= 0; --k) {
    auto p = retas::make_plane(layer, k ? 0x21220001 : 0x21210001,
                               retas::encode_cp936(std::string("自动识别（") +
                                                   trace_colors[k].name + "）"),
                               wire_color(trace_colors[k].rgb));
    p.common.flags[2] = !k;
    retas::Writer t, l, b;
    list(t, vertices[k]);
    list(t, models[k]);
    list(l, lines[k]);
    b.section(t.data);
    b.section(l.data);
    p.specific = std::move(b.data);
    layer.planes.push_back(std::move(p));
  }
  layer.current_plane = 5;
  return retas::encode_cel_layer_record(layer);
}
inline int write_trace(const wchar_t* name, const wchar_t* out,
                       const wchar_t* method, const wchar_t* dir,
                       const wchar_t* width, const wchar_t* length) {
  size_t n = std::stoul(length);
  if (n < 10 || n > 256u * 1024 * 1024) return 2;
  HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
  if (!map) return 2;
  auto bytes = (const uint8_t*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, n);
  if (!bytes) {
    CloseHandle(map);
    return 2;
  }
  auto doc = retas::decode_cel_for_preview({bytes, n});
  UnmapViewOfFile(bytes);
  CloseHandle(map);
  auto& active = doc.layers.at(doc.current_layer);
  for (auto& l : doc.layers) l.common.flags[1] = &l == &active;
  active.common.opacity = 100;
  Frame image(doc);
  std::vector<Path> paths;
  if ((active.family >> 28) == 1) {
    paths = read_paths(cached_lines(image, method, dir));
  } else
    paths = vector_paths(active);
  auto record = traced_layer(doc.base, image, paths, std::stoul(width) / 1000.);
  if (record.empty()) return 4;
  if (record.size() > 128 * 1024 * 1024)
    throw std::runtime_error("Trace layer exceeds transfer limit");
  std::ofstream f(std::filesystem::path(out), std::ios::binary);
  f.write((const char*)record.data(), record.size());
  f.close();
  return f ? 0 : 3;
}
}  // namespace inbetween
