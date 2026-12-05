#define WIN32_LEAN_AND_MEAN
#ifdef _WIN32
#include <windows.h>
#else
#include <thread>
#endif
#include "light_lines.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <opencv2/imgproc.hpp>
#include <stdexcept>

#ifdef STYLOS_FINE
#include "narrow.h"
#endif
#include "bitmap.h"
#include "fast_mask.h"
#ifdef _OPENMP
#include <omp.h>
#endif

namespace {
using Clock = std::chrono::steady_clock;
using Byte = uint8_t;
using Path = std::vector<cv::Point2f>;
constexpr int tile = 64;
constexpr int dx[] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr int dy[] = {-1, -1, 0, 1, 1, 1, 0, -1};
int bits(unsigned v) {
  int count = 0;
  for (; v; v &= v - 1) ++count;
  return count;
}
struct Raster {
  int w, h;
  std::array<int, 8> offset;
  std::vector<Byte> mask;
  Raster(int width, int height) : w(width), h(height), mask(size_t(w) * h) {
    for (int d = 0; d < 8; ++d) offset[d] = dy[d] * w + dx[d];
  }
  unsigned neighbors(int p) const {
    unsigned m = 0;
    for (int d = 0; d < 8; ++d) m |= unsigned(mask[p + offset[d]]) << d;
    return m;
  }
  cv::Point2f point(int p) const { return {float(p % w), float(p / w)}; }
};

// Minimum pooling preserves one-pixel lines when selecting tiles. The
// local paper estimate removes broad fills and slow changes in illumination.
int classify_tiles(const cv::Mat& gray, Raster& r, ClassifyRow kernel,
                   cv::Mat* stroke_tone = nullptr) {
  const int cols = (r.w + tile - 1) / tile, rows = (r.h + tile - 1) / tile;
  // Closing estimates paper under narrow strokes, including flat colour fills.
  cv::Mat local_paper, detail;
  cv::morphologyEx(gray, local_paper, cv::MORPH_CLOSE,
                   cv::getStructuringElement(cv::MORPH_RECT, {15, 15}));
  cv::subtract(local_paper, gray, detail);
  cv::subtract(cv::Scalar::all(255), detail, detail);
  // Closing alone would erase the interior of a stroke wider than its window.
  // Keep the local ink contrast for brush fitting before adding wide-fill seeds.
  if (stroke_tone) detail.copyTo(*stroke_tone);
  cv::Mat deep_ink;
  // Scanned timing sheets can use blue paper. Anchor the wide-stroke
  // threshold to the paper tone so its entire textured surface is not ink.
  std::array<unsigned, 256> tones{};
  unsigned samples = 0;
  for (int y = 0; y < r.h; y += 8)
    for (int x = 0; x < r.w; x += 8) {
      ++tones[gray.ptr<Byte>(y)[x]];
      ++samples;
    }
  unsigned cumulative = 0;
  int paper = 0;
  while (paper < 255 && (cumulative += tones[paper]) * 100 < samples * 85)
    ++paper;
  cv::compare(gray, cv::Scalar(std::max(0, paper - 90)), deep_ink, cv::CMP_LT);
  gray.copyTo(detail, deep_ink);
  cv::Mat1b dark(rows, cols), local_min;
  for (int y = 0; y < rows; ++y)
    for (int x = 0; x < cols; ++x) {
      cv::Rect rect(x * tile, y * tile, std::min(tile, r.w - x * tile),
                    std::min(tile, r.h - y * tile));
      double low;
      cv::minMaxLoc(detail(rect), &low, nullptr);
      dark(y, x) = Byte(low);
    }
  cv::erode(detail, local_min, cv::Mat());
  int active = 0;
#pragma omp parallel for reduction(+ : active) if (rows * cols > 24)
  for (int i = 0; i < rows * cols; ++i) {
    int tx = i % cols, ty = i / cols;
    constexpr Byte bg = 255;
    if (int(bg) - dark(ty, tx) < weak_ink) continue;
    ++active;
    int x = tx * tile, width = std::min(tile, r.w - x);
    for (int y = ty * tile; y < std::min((ty + 1) * tile, r.h); ++y)
      kernel(detail.ptr<Byte>(y) + x, local_min.ptr<Byte>(y) + x,
             &r.mask[y * r.w + x], width, bg);
  }
  return active;
}

void retain_ink(Raster& r) {
  std::vector<int> component;
  for (int p = 0; p < int(r.mask.size()); ++p) {
    if (r.mask[p] != 1 && r.mask[p] != 2) continue;
    bool seeded = r.mask[p] == 2;
    int left = p % r.w, right = left, top = p / r.w, bottom = top;
    component.clear();
    component.push_back(p);
    r.mask[p] = 3;
    for (size_t k = 0; k < component.size(); ++k) {
      int v = component[k], x = v % r.w, y = v / r.w;
      left = std::min(left, x);
      right = std::max(right, x);
      top = std::min(top, y);
      bottom = std::max(bottom, y);
      for (int step : r.offset) {
        int u = v + step;
        if (r.mask[u] != 1 && r.mask[u] != 2) continue;
        seeded |= r.mask[u] == 2;
        component.push_back(u);
        r.mask[u] = 3;
      }
    }
    // A continuous pale stroke can survive even without a dark seed.
    bool keep = (seeded && component.size() >= 2) ||
                std::max(right - left, bottom - top) >= 18;
    for (int v : component) r.mask[v] = keep ? 4 : 0;
  }
  for (auto& v : r.mask) v = Byte(v != 0);
}

using ThinTable = std::array<std::array<Byte, 256>, 2>;
ThinTable thinning_rules() {
  ThinTable rule{};
  for (unsigned m = 0; m < 256; ++m) {
    int deg = bits(m), starts = bits(m & ~((m << 1) | (m >> 7)) & 255u);
    if (deg < 2 || deg > 6 || starts != 1) continue;
    bool n = m & 1, e = m & 4, s = m & 16, w = m & 64;
    rule[0][m] = !(n && e && s) && !(e && s && w);
    rule[1][m] = !(n && e && w) && !(n && s && w);
  }
  return rule;
}

// Evaluate both Zhang-Suen subiterations on the original pixel lattice.
// Keep the entire one-pixel neighborhood across tile boundaries; publish
// deletions together, then revisit only pixels whose neighborhood changed.
void thin(Raster& r) {
  const auto rules = thinning_rules();
  std::vector<Byte> scheduled(r.mask.size());
  std::array<std::vector<int>, 2> frontier;
  for (int p = 0; p < int(r.mask.size()); ++p)
    if (r.mask[p] && r.neighbors(p) != 255) {
      frontier[0].push_back(p);
      frontier[1].push_back(p);
      scheduled[p] = 3;
    }
  std::vector<Byte> remove;
  std::vector<int> current;
  while (!frontier[0].empty() || !frontier[1].empty())
    for (int phase : {0, 1}) {
      current.clear();
      current.swap(frontier[phase]);
      remove.resize(current.size());
#pragma omp parallel for if (current.size() > 16000)
      for (int i = 0; i < int(current.size()); ++i) {
        int p = current[i];
        remove[i] = r.mask[p] && rules[phase][r.neighbors(p)];
      }
      for (size_t i = 0; i < current.size(); ++i) {
        scheduled[current[i]] &= Byte(~(1 << phase));
        if (remove[i]) r.mask[current[i]] = 0;
      }
      for (size_t i = 0; i < current.size(); ++i)
        if (remove[i])
          for (int step : r.offset) {
            int u = current[i] + step;
            if (!r.mask[u]) continue;
            for (int next : {0, 1})
              if (!(scheduled[u] & (1 << next))) {
                scheduled[u] |= Byte(1 << next);
                frontier[next].push_back(u);
              }
          }
    }
}

std::vector<Path> trace(const Raster& r) {
  std::vector<Byte> links(r.mask.size()), remaining;
  std::vector<int> pixels, junction(r.mask.size(), -1);
  std::vector<cv::Point2f> centers;
  for (int p = 0; p < int(r.mask.size()); ++p)
    if (r.mask[p]) {
      unsigned n = r.neighbors(p), m = n;
      for (int d : {1, 3, 5, 7})
        if (n & ((1 << ((d + 7) % 8)) | (1 << ((d + 1) % 8)))) m &= ~(1u << d);
      links[p] = Byte(m);
      pixels.push_back(p);
    }
  std::vector<int> work;
  for (int p : pixels)
    if (bits(links[p]) > 2 && junction[p] < 0) {
      int id = int(centers.size());
      cv::Point2d sum{};
      work.clear();
      work.push_back(p);
      junction[p] = id;
      for (size_t i = 0; i < work.size(); ++i) {
        int v = work[i];
        sum += cv::Point2d(r.point(v));
        for (int d = 0; d < 8; ++d)
          if (links[v] & (1 << d)) {
            int u = v + r.offset[d];
            if (bits(links[u]) > 2 && junction[u] < 0) {
              junction[u] = id;
              work.push_back(u);
            }
          }
      }
      centers.emplace_back(sum * (1. / work.size()));
    }
  remaining = links;
  auto xy = [&](int p) {
    return junction[p] < 0 ? r.point(p) : centers[junction[p]];
  };
  std::vector<Path> paths;
  auto walk = [&](int start, int direction) {
    Path line{xy(start)};
    int p = start, next;
    do {
      next = p + r.offset[direction];
      remaining[p] &= Byte(~(1 << direction));
      remaining[next] &= Byte(~(1 << ((direction + 4) % 8)));
      if (p == start && junction[p] >= 0 && junction[p] == junction[next])
        return;
      p = next;
      line.push_back(xy(p));
      if (!remaining[p] || bits(links[p]) != 2 || p == start) break;
      direction = 0;
      while (!(remaining[p] & (1 << direction))) ++direction;
    } while (true);
    if (line.size() < 2 || (line.size() <= 3 && line.front() == line.back()))
      return;
    // Ignore very short terminal burrs on a thick pencil stroke.
    if (line.size() <= 3 && ((junction[start] >= 0 && bits(links[p]) == 1) ||
                             (junction[p] >= 0 && bits(links[start]) == 1)))
      return;
    paths.push_back(std::move(line));
  };
  for (bool cycles : {false, true})
    for (int p : pixels) {
      if (!cycles && bits(links[p]) == 2) continue;
      for (int d = 0; d < 8; ++d)
        if (remaining[p] & (1 << d)) walk(p, d);
    }
  return paths;
}

float darkness(const cv::Mat& gray, cv::Point2f p) {
  int x = int(p.x), y = int(p.y);
  float fx = p.x - x, fy = p.y - y;
  auto a = gray.ptr<Byte>(y) + x, b = gray.ptr<Byte>(y + 1) + x;
  return 255.f - ((1 - fy) * ((1 - fx) * a[0] + fx * a[1]) +
                  fy * ((1 - fx) * b[0] + fx * b[1]));
}

std::vector<Eigen::Vector2d> refine(const Path& line, const cv::Mat& gray) {
  Path refined = line;
  for (size_t i = 1; i + 1 < line.size(); ++i) {
    auto tangent =
        line[std::min(i + 2, line.size() - 1)] - line[i > 1 ? i - 2 : 0];
    float len = float(cv::norm(tangent));
    if (len < 1) continue;
    cv::Point2f normal(-tangent.y / len, tangent.x / len);
    float center = darkness(gray, line[i]), moment = 0, mass = center;
    for (int sign : {-1, 1})
      for (float s : {.5f, 1.f, 1.5f, 2.f}) {
        float value = darkness(gray, line[i] + normal * (sign * s));
        if (value < std::max(8.f, .28f * center)) break;
        moment += sign * s * value;
        mass += value;
      }
    if (mass > 0) refined[i] += normal * std::clamp(moment / mass, -.7f, .7f);
  }
  Path simplified;
  if (refined.front() == refined.back() && refined.size() > 3) {
    // Split the closed loop before simplification to preserve its junction
    // anchor.
    auto split = std::max_element(
        refined.begin() + 1, refined.end() - 1, [&](auto a, auto b) {
          return cv::norm(a - refined.front()) < cv::norm(b - refined.front());
        });
    Path second;
    cv::approxPolyDP(Path(refined.begin(), split + 1), simplified, .45, false);
    cv::approxPolyDP(Path(split, refined.end()), second, .45, false);
    simplified.insert(simplified.end(), second.begin() + 1, second.end());
  } else
    cv::approxPolyDP(refined, simplified, .45, false);
  std::vector<Eigen::Vector2d> result;
  for (auto p : simplified) result.emplace_back(p.x, p.y);
  return result;
}
}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
  namespace fs = std::filesystem;
  const bool cpu = argc == 4 && fs::path(argv[3]) == "--cpu";
#ifdef STYLOS_FINE
  const bool features = argc == 5 && fs::path(argv[3]) == "--features";
  const bool topology = argc == 5 && fs::path(argv[3]) == "--topology";
  const bool patches = argc == 5 && fs::path(argv[3]) == "--narrow-samples";
  if (argc != 3 && !cpu && !features && !topology && !patches)
    return 2;
#elif defined(STYLOS_GAUSSIAN)
  const bool export_splats = argc == 5 && fs::path(argv[3]) == "--splats";
  if (!export_splats && argc != 3 && !cpu)
    return 2;
#else
if (argc != 3 && !cpu)
  return 2;
#endif
  try {
#ifdef STYLOS_FINE
    if ((features || topology || patches) &&
        (fs::weakly_canonical(argv[4]) == fs::weakly_canonical(argv[2]) ||
         fs::weakly_canonical(argv[4]) == fs::weakly_canonical(argv[1])))
      throw std::runtime_error("Graph report must have its own output path");
#endif
#ifdef _WIN32
    int threads =
        std::clamp(int(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)), 1, 4);
#else
    int threads = std::clamp(int(std::thread::hardware_concurrency()), 1, 4);
#endif
    if (auto grant = std::getenv("STYLOS_RASTER_THREADS"))
      threads = std::clamp(std::atoi(grant), 1, threads);
    cv::setNumThreads(1);
#ifdef _OPENMP
    omp_set_num_threads(threads);
#endif
#ifndef STYLOS_FINE
    auto kernel = select_mask_kernel();
#endif
    auto start = Clock::now();
    auto stamp = [&](const char* name) {
      auto now = Clock::now();
      if (std::getenv("STYLOS_FAST_PROFILE"))
        std::cerr
            << name << " "
            << std::chrono::duration<double, std::milli>(now - start).count()
            << " ms\n";
      start = now;
    };
#ifdef STYLOS_FINE
    Bitmap bitmap = read_bitmap(argv[1], true);
#else
    Bitmap bitmap = read_bitmap(argv[1]);
#endif
    cv::Mat crossings;
    stamp("decode");
#ifdef STYLOS_GAUSSIAN
    Bitmap ink;
    ink.x = bitmap.x;
    ink.y = bitmap.y;
    cv::Mat* stroke_tone = &ink.gray;
#elif !defined(STYLOS_FINE)
    cv::Mat* stroke_tone = nullptr;
#endif
    Polylines lines;
    if (!bitmap.gray.empty()) {
      Raster raster(bitmap.gray.cols, bitmap.gray.rows);
#ifdef STYLOS_FINE
      const char* pref = std::getenv("STYLOS_RASTER_DEVICE");
      bool gpu = !cpu && pref && std::string(pref) == "vulkan";
      auto root = fs::absolute(argv[0]).parent_path();
      brush_ink(bitmap, crossings, root, threads, gpu);
      stamp("brush");
      for (int y = 3; y < raster.h - 3; ++y)
        for (int x = 3; x < raster.w - 3; ++x) {
          int ink = 255 - bitmap.gray.ptr<Byte>(y)[x];
          raster.mask[y * raster.w + x] = Byte((ink >= 72) + (ink >= 128));
        }
#else
      int occupied =
          classify_tiles(bitmap.gray, raster, kernel.classify, stroke_tone);
      if (std::getenv("STYLOS_FAST_PROFILE"))
        std::cerr << kernel.name << " threads " << threads << " active "
                  << occupied << "/"
                  << ((raster.w + tile - 1) / tile) *
                         ((raster.h + tile - 1) / tile)
                  << " tiles\n";
#endif
      stamp("classify");
      retain_ink(raster);
      stamp("hysteresis");
      thin(raster);
      stamp("thin");
      auto paths = trace(raster);
      stamp("trace");
      lines.resize(paths.size());
      std::exception_ptr failure;
#pragma omp parallel for schedule(dynamic, 16) if (paths.size() > 128)
      for (int i = 0; i < int(paths.size()); ++i) {
        try {
          lines[i] = refine(paths[i], bitmap.gray);
        } catch (...) {
#pragma omp critical(fast_refine_error)
          {
            if (!failure)
              failure = std::current_exception();
          }
        }
      }
      if (failure)
        std::rethrow_exception(failure);
      stamp("refine");
    }
#ifdef STYLOS_FINE
    if (patches) {
      narrow_refine(lines, bitmap, {}, threads, false, argv[4]);
      return write_lines(argv[2], bitmap, lines);
    }
    reconstruct_topology(
        lines, bitmap, crossings, fs::absolute(argv[0]).parent_path(),
        features || topology ? fs::path(argv[4]) : fs::path{}, features,
        threads,
        !cpu && std::getenv("STYLOS_RASTER_DEVICE") &&
            std::string(std::getenv("STYLOS_RASTER_DEVICE")) == "vulkan");
    stamp("topology");
#elif defined(STYLOS_GAUSSIAN)
    gaussian_curves(lines, ink, export_splats ? fs::path(argv[4]) : fs::path{});
    stamp("gaussian");
#endif
    int status = write_lines(argv[2], bitmap, lines);
    stamp("write");
    return status;
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
