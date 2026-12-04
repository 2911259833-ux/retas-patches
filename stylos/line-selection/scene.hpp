#pragma once
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string_view>

#include "../raster-lines/frame.hpp"
#include "geometry.hpp"
#include "retas/vector_color_metadata.hpp"
#include "retas/vector_geometry.hpp"
namespace inbetween {
inline std::vector<Path> vector_paths(const retas::Layer& layer) {
  auto archive = retas::decode_vector_line_archive(layer);
  std::map<int, retas::VectorVertex*> vertices;
  std::map<int, retas::VectorSubcurve*> curves;
  std::map<int, retas::VectorModelCurve*> models;
  std::map<int, retas::VectorLine*> lines;
  for (auto& r : archive.vertices)
    vertices[r.index] = &r.value;
  for (auto& r : archive.subcurves)
    curves[r.index] = &r.value;
  for (auto& r : archive.models)
    models[r.index] = &r.value;
  for (auto& r : archive.lines)
    lines[r.index] = &r.value;
  Point origin{double(layer.common.x), double(layer.common.y)};
  std::vector<Path> paths;
  for (size_t i = 0; i < layer.planes.size(); ++i) {
    auto& plane = layer.planes[i];
    if (!plane.common.flags[1] || !(plane.family & 0x20000000))
      continue;
    for (int id : retas::validated_vector_plane_line_references(layer, i)) {
      Path stroke;
      int tail = -1;
      for (auto m : lines.at(id)->members) {
        auto& model = *models.at(m.model);
        bool reverse = !m.selector;
        for (size_t k = 0; k < model.subcurves.size(); ++k) {
          int sub = model.subcurves[reverse ? model.subcurves.size() - 1 - k : k];
          auto& c = *curves.at(sub);
          auto& va = *vertices.at(c.vertex_a);
          auto& vb = *vertices.at(c.vertex_b);
          Point a = origin + Point{va.x / 16., va.y / 16.},
                b = origin + Point{vb.x / 16., vb.y / 16.};
          Point control = origin + Point{c.control_x / 16., c.control_y / 16.};
          // Quadratic interpolation error is |a-2c+b| / (4*n*n).
          int n = (model.flags & 1)
                      ? 1
                      : std::max(1, int(std::ceil(std::sqrt(
                                        norm(a - control * 2 + b) / .5))));
          if (n > 8192)
            throw std::runtime_error("Invalid quadratic");
          int start = c.vertex_a, end = c.vertex_b;
          if (reverse) {
            std::swap(start, end);
            std::swap(a, b);
          }
          if (tail != start || stroke.empty()) {
            if (!stroke.empty()) paths.push_back(std::move(stroke));
            stroke = {a};
          }
          tail = end;
          for (int j = 1; j <= n; ++j) {
            double t = double(j) / n, u = 1 - t;
            stroke.push_back(
                n == 1 ? b : a * (u * u) + control * (2 * t * u) + b * (t * t));
          }
        }
      }
      if (!stroke.empty()) paths.push_back(std::move(stroke));
    }
  }
  return paths;
}
inline std::vector<Path> read_paths(std::string_view bytes) {
  auto read = [&](void* out, size_t n) {
    if (n > bytes.size()) throw std::runtime_error("Incomplete line stream");
    std::memcpy(out, bytes.data(), n);
    bytes.remove_prefix(n);
  };
  uint32_t magic, count;
  read(&magic, 4);
  read(&count, 4);
  if (magic != 0x3156534c || count > 500000)
    throw std::runtime_error("Invalid line stream");
  std::vector<Path> paths;
  if (count > bytes.size() / (sizeof(uint32_t) + 2 * sizeof(Point)))
    throw std::runtime_error("Incomplete stroke directory");
  paths.reserve(count);
  size_t total = 0;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t n;
    read(&n, 4);
    total += n;
    if (n < 2 || total > 1000000)
      throw std::runtime_error("Invalid stroke length");
    Path p(n);
    read(p.data(), n * sizeof(Point));
    paths.push_back(std::move(p));
  }
  if (!bytes.empty()) throw std::runtime_error("Trailing stroke data");
  return paths;
}
inline void write_paths(std::ostream& f, const std::vector<Path>& paths) {
  auto word = [&](uint32_t n) { f.write((char*)&n, 4); };
  f.write("LSV1", 4);
  word(uint32_t(paths.size()));
  for (auto& p : paths) {
    word(uint32_t(p.size()));
    f.write((const char*)p.data(), p.size() * sizeof(Point));
  }
}
}  // namespace inbetween
