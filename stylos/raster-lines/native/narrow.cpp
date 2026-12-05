#include "narrow.h"

#include <c_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <opencv2/imgproc.hpp>

#include "worker_gpu.h"

namespace {
using P = Eigen::Vector2d;
using Path = Polylines::value_type;
constexpr int side = 96;
struct Crop {
  P center, u, v;
  double scale;
  cv::Mat patch;
  P original(double x, double y) const {
    return center + scale * (u * (x - 47.5) + v * (y - 47.5));
  }
};

bool crop_component(const Polylines& lines, const std::vector<int>& ids,
                    const Bitmap& bitmap, Crop& c, bool protect_loops) {
  if (ids.empty() || ids.size() > 32)
    return false;
  std::vector<P> cloud;
  for (int id : ids) {
    const auto& path = lines[id];
    if (path.size() < 2)
      return false;
    if (protect_loops && path.front() == path.back()) {
      double twice_area = 0, arc = 0;
      for (size_t j = 1; j < path.size(); ++j) {
        twice_area +=
            path[j - 1].x() * path[j].y() - path[j].x() * path[j - 1].y();
        arc += (path[j] - path[j - 1]).norm();
      }
      if (std::abs(twice_area) > 60 &&
          2 * 3.14159265 * std::abs(twice_area) > .37 * arc * arc)
        return false;
    }
    for (size_t i = 1; i < path.size(); ++i) {
      P delta = path[i] - path[i - 1];
      int n = std::max(1, int(std::ceil(delta.norm())));
      if (cloud.size() + n > 1100)
        return false;
      for (int j = 0; j < n; ++j)
        cloud.push_back(path[i - 1] + delta * ((j + .5) / n));
    }
    cloud.push_back(path.front());
    cloud.push_back(path.back());
  }
  P mean = P::Zero();
  for (P p : cloud)
    mean += p;
  mean /= cloud.size();
  double xx = 0, xy = 0, yy = 0;
  for (P p : cloud) {
    P d = p - mean;
    xx += d.x() * d.x();
    xy += d.x() * d.y();
    yy += d.y() * d.y();
  }
  double theta = .5 * std::atan2(2 * xy, xx - yy);
  c.u = {std::cos(theta), std::sin(theta)};
  c.v = {-c.u.y(), c.u.x()};
  P lo(1e30, 1e30), hi = -lo;
  for (P p : cloud) {
    P local(c.u.dot(p - mean), c.v.dot(p - mean));
    lo = lo.cwiseMin(local);
    hi = hi.cwiseMax(local);
  }
  double span = (hi - lo).maxCoeff();
  if (span < 32 || span > 144)
    return false;
  P mid = (lo + hi) * .5;
  c.center = mean + c.u * mid.x() + c.v * mid.y();
  c.scale = span / 78.;
  auto tl = c.original(0, 0);
  cv::Matx23d affine(c.u.x() * c.scale, c.v.x() * c.scale, tl.x(),
                     c.u.y() * c.scale, c.v.y() * c.scale, tl.y());
  cv::Mat rgb, gray;
  cv::warpAffine(bitmap.rgb, rgb, affine, {side, side},
                 cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT,
                 cv::Scalar::all(255));
  cv::warpAffine(bitmap.gray, gray, affine, {side, side},
                 cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT,
                 cv::Scalar(255));
  std::vector<cv::Mat> planes;
  cv::split(rgb, planes);
  planes.push_back(gray);
  c.patch.create(4, side * side, CV_8UC1);
  for (int k = 0; k < 4; ++k)
    cv::bitwise_not(planes[k].reshape(1, 1), c.patch.row(k));
  return true;
}

using Net = std::unique_ptr<std::remove_pointer_t<ncnn_net_t>,
                            decltype(&ncnn_net_destroy)>;
using Mat = std::unique_ptr<std::remove_pointer_t<ncnn_mat_t>,
                            decltype(&ncnn_mat_destroy)>;
using Extractor = std::unique_ptr<std::remove_pointer_t<ncnn_extractor_t>,
                                  decltype(&ncnn_extractor_destroy)>;
struct Predictor {
  WorkerGpu device;
  Net net{ncnn_net_create(), ncnn_net_destroy};
  Predictor(const std::filesystem::path& root, int threads, bool gpu)
      : device{gpu} {
    auto opt = ncnn_net_get_option(net.get());
    ncnn_option_set_num_threads(opt, threads);
    ncnn_option_set_use_vulkan_compute(opt, gpu);
    ncnn_option_set_use_fp16_storage(opt, gpu);
    ncnn_option_set_use_fp16_packed(opt, gpu);
    const bool half_math = worker_fp16_arithmetic(gpu);
    ncnn_option_set_use_fp16_arithmetic(opt, half_math);
#ifdef _WIN32
    auto param = ncnn_net_load_param_w;
    auto model = ncnn_net_load_model_w;
#else
    auto param = ncnn_net_load_param;
    auto model = ncnn_net_load_model;
#endif
    if (param(net.get(), (root / "narrow.param").c_str()) ||
        model(net.get(), (root / "narrow.bin").c_str()))
      throw std::runtime_error("Cannot load narrow-junction model");
    if (gpu && !(ncnn_option_get_use_vulkan_compute(opt) &&
                 (!half_math || ncnn_option_get_use_fp16_arithmetic(opt)) &&
                 ncnn_option_get_use_fp16_storage(opt)))
      throw std::runtime_error("Narrow-junction Vulkan FP16 unavailable");
  }
  std::array<float, 60> run(const Crop& c) {
    Mat in(ncnn_mat_create_3d(side, side, 4, nullptr), ncnn_mat_destroy);
    if (!in || !ncnn_mat_get_data(in.get()))
      throw std::bad_alloc();
    for (int k = 0; k < 4; ++k) {
      auto out = static_cast<float*>(ncnn_mat_get_channel_data(in.get(), k));
      auto row = c.patch.ptr<uint8_t>(k);
      for (int i = 0; i < side * side; ++i)
        out[i] = row[i] / 255.f;
    }
    Extractor ex(ncnn_extractor_create(net.get()), ncnn_extractor_destroy);
    ncnn_mat_t raw = nullptr;
    int status = ncnn_extractor_input(ex.get(), "patch", in.get());
    if (!status)
      status = ncnn_extractor_extract(ex.get(), "proposal", &raw);
    Mat output(raw, ncnn_mat_destroy);
    if (status || !output || ncnn_mat_get_w(raw) != 60 ||
        ncnn_mat_get_h(raw) != 1 || ncnn_mat_get_c(raw) != 1 ||
        ncnn_mat_get_elemsize(raw) != 4 || ncnn_mat_get_elempack(raw) != 1)
      throw std::runtime_error("Invalid narrow-junction output");
    std::array<float, 60> result;
    std::copy_n(static_cast<const float*>(ncnn_mat_get_data(raw)), 60,
                result.begin());
    return result;
  }
};

struct Sample {
  P point;
  double ink;
};

double segment_distance2(P p, P a, P b) {
  P d = b - a;
  double t =
      std::clamp((p - a).dot(d) / std::max(1.e-10, d.squaredNorm()), 0., 1.);
  return (p - a - t * d).squaredNorm();
}
double distance2(P p, const Path& line) {
  double d = 1e20;
  for (size_t i = 1; i < line.size(); ++i)
    d = std::min(d, segment_distance2(p, line[i - 1], line[i]));
  return d;
}
std::vector<Sample> support(const Crop& c, const cv::Mat1i& labels, int group) {
  cv::Mat ink = c.patch.row(3).reshape(1, side).clone(), residual, opened;
  for (int k = 0; k < 3; ++k) {
    auto absorption = c.patch.row(k).reshape(1, side);
    cv::morphologyEx(absorption, opened, cv::MORPH_OPEN,
                     cv::getStructuringElement(cv::MORPH_RECT, {7, 7}));
    cv::subtract(absorption, opened, residual);
    residual.convertTo(residual, CV_8U, 1.35);
    cv::max(ink, residual, ink);
  }
  std::vector<Sample> result;
  for (int y = 1; y < side - 1; ++y)
    for (int x = 1; x < side - 1; ++x) {
      auto v = ink.at<uint8_t>(y, x);
      if (v < 38)
        continue;
      P p = c.original(x, y);
      int ix = cvRound(p.x()), iy = cvRound(p.y());
      if (ix >= 0 && iy >= 0 && ix < labels.cols && iy < labels.rows &&
          labels(iy, ix) == group)
        result.push_back({P(x, y), v / 255.});
    }
  return result;
}

// Refine an already classified proposal using soft ink support, with a shared
// crossing position. Each arm retains both its direction and its finite extent.
void fit_crossing(Path& path, const std::vector<Sample>& pixels,
                  double tip_step) {
  if (pixels.size() < 12)
    return;
  P center = path[4], axis = path[8] - path[0];
  if (axis.norm() < 1.e-5)
    return;
  axis.normalize();
  P normal(-axis.y(), axis.x());
  double lo = (path[0] - center).dot(axis), hi = (path[8] - center).dot(axis);
  // Fit normal displacement as a smooth quadratic whose origin is the junction.
  double aa = .01, ab = 0, bb = .2, at = 0, bt = 0;
  std::vector<double> negatives, positives;
  for (const auto& sample : pixels) {
    P d = sample.point - center;
    double s = d.dot(axis), y = d.dot(normal), t = s / 36., q = t * t;
    if (s < lo - 11 || s > hi + 11)
      continue;
    double w = sample.ink;
    aa += w * t * t;
    ab += w * t * q;
    bb += w * q * q;
    at += w * t * y;
    bt += w * q * y;
    if (w >= .30)
      (s < 0 ? negatives : positives).push_back(s);
  }
  double det = aa * bb - ab * ab;
  double slope = (at * bb - ab * bt) / det, bend = (aa * bt - ab * at) / det;
  auto limit = [&](std::vector<double>& values, bool upper, double prior) {
    if (values.size() < 4)
      return prior;
    std::sort(values.begin(), values.end());
    size_t trim = std::min<size_t>(2, values.size() / 100);
    double tip =
        upper ? values[values.size() - 1 - trim] - .35 : values[trim] + .35;
    return std::clamp(tip, prior - tip_step, prior + tip_step);
  };
  lo = limit(negatives, false, lo);
  hi = limit(positives, true, hi);
  for (int j = 0; j < 9; ++j) {
    double s = j <= 4 ? lo * (4 - j) / 4. : hi * (j - 4) / 4., t = s / 36.;
    path[j] = center + s * axis + normal * (slope * t + bend * t * t);
  }
}

void fit_lane(Path& path, const std::vector<Sample>& pixels) {
  // Parallel proposals are monotone along the PCA axis. Local transverse
  // centroids retain bends which a single straight-line fit would erase.
  for (auto j = 1; j < 9; ++j)
    if (path[j].x() <= path[j - 1].x() + .25)
      return;
  if (pixels.size() < 12)
    return;
  Path old = path;
  for (int j = 0; j < 9; ++j) {
    std::vector<double> tips;
    double wsum = .15, moment = 0;
    for (const auto& sample : pixels) {
      double x = sample.point.x();
      if (j == 0 && x < old[1].x() && sample.ink > .3)
        tips.push_back(x);
      if (j == 8 && x > old[7].x() && sample.ink > .3)
        tips.push_back(x);
      if (std::abs(x - old[j].x()) > 6)
        continue;
      int i = 0;
      while (i < 7 && old[i + 1].x() < x)
        ++i;
      double u = (x - old[i].x()) / (old[i + 1].x() - old[i].x());
      double y = old[i].y() + (old[i + 1].y() - old[i].y()) * u;
      double weight = sample.ink * std::exp(-.09 * std::pow(x - old[j].x(), 2));
      moment += (sample.point.y() - y) * weight;
      wsum += weight;
    }
    path[j].y() += std::clamp(moment / wsum, -2., 2.);
    if (tips.size() >= 4) {
      auto mm = std::minmax_element(tips.begin(), tips.end());
      double x = j == 0 ? *mm.first + .4 : *mm.second - .4;
      int neighbor = j == 0 ? 1 : 7;
      x = std::clamp(x, old[j].x() - .4, old[j].x() + .4);
      if ((j == 0 && x < old[neighbor].x() - 1) ||
          (j == 8 && x > old[neighbor].x() + 1)) {
        path[j].y() += (x - old[j].x()) * (old[neighbor].y() - old[j].y()) /
                       (old[neighbor].x() - old[j].x());
        path[j].x() = x;
      }
    }
  }
}
bool disjoint_lanes(Polylines& lines) {
  for (const auto& path : lines)
    for (size_t i = 1; i < path.size(); ++i)
      if (path[i].x() < path[i - 1].x() + .15)
        return false;
  auto y = [](const Path& path, double x) {
    size_t i = 0;
    while (i + 2 < path.size() && path[i + 1].x() < x)
      ++i;
    double t =
        std::clamp((x - path[i].x()) / (path[i + 1].x() - path[i].x()), 0., 1.);
    return path[i].y() + t * (path[i + 1].y() - path[i].y());
  };
  std::vector<double> xs;
  for (const auto& path : lines)
    for (P p : path)
      xs.push_back(p.x());
  std::sort(xs.begin(), xs.end());
  xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
  double sign = y(lines[1], 47.5) >= y(lines[0], 47.5) ? 1. : -1.;
  Polylines result(2);
  for (double x : xs) {
    bool l = x >= lines[0].front().x() && x <= lines[0].back().x();
    bool r = x >= lines[1].front().x() && x <= lines[1].back().x();
    double a = y(lines[0], x), b = y(lines[1], x);
    if (l && r && sign * (b - a) < 1.25) {
      double mid = (a + b) * .5;
      a = mid - sign * .625;
      b = mid + sign * .625;
    }
    if (l)
      result[0].emplace_back(x, a);
    if (r)
      result[1].emplace_back(x, b);
  }
  lines = std::move(result);
  return true;
}

bool supported(const Crop& c, const Polylines& curves,
               const std::vector<Sample>& pixels, const Polylines& input,
               const std::vector<int>& ids) {
  for (const auto& curve : curves)
    for (auto end : {curve.front(), curve.back()}) {
      double d = 1e20;
      for (const auto& p : pixels)
        d = std::min(d, (end - p.point).squaredNorm());
      if (d > 12.25)
        return false;
    }
  // Evidence in both directions prevents replacing unrelated local linework
  // by a well-formed but unsupported two- or three-curve template.
  int good = 0, total = 0;
  for (const auto& line : curves)
    for (size_t j = 1; j < line.size(); ++j) {
      P delta = line[j] - line[j - 1];
      int steps = std::max(1, int(std::ceil(delta.norm() / 1.5)));
      for (int i = 0; i <= steps; ++i) {
        P pos = line[j - 1] + delta * (double(i) / steps);
        double best = 1e20;
        for (auto& p : pixels)
          best = std::min(best, (pos - p.point).squaredNorm());
        ++total;
        good += best <= 4.;
      }
    }
  if (good < .92 * total)
    return false;
  int covered = 0, actual = 0;
  std::map<std::pair<double, double>, int> degree;
  for (int id : ids)
    for (P p : {input[id].front(), input[id].back()})
      ++degree[{p.x(), p.y()}];
  auto local = [&](P pt) {
    P p = pt - c.center;
    return P(47.5 + p.dot(c.u) / c.scale, 47.5 + p.dot(c.v) / c.scale);
  };
  std::vector<int> standalone(curves.size());
  for (int id : ids) {
    const auto& raw = input[id];
    P a = raw.front(), b = raw.back();
    // Aggregate overlap cannot protect a short attached stem. Require every
    // free end to lie on a locally compatible proposed segment, including
    // the free end of an arm whose other end is a junction.
    for (int reverse : {0, 1}) {
      P tip = reverse ? b : a;
      if (degree[{tip.x(), tip.y()}] != 1)
        continue;
      P next = tip;
      for (size_t j = 1; j < raw.size(); ++j) {
        next = raw[reverse ? raw.size() - 1 - j : j];
        if ((next - tip).norm() >= 3.)
          break;
      }
      P t = local(tip), v = local(next) - t;
      bool supported = false;
      for (const auto& curve : curves)
        for (size_t j = 1; j < curve.size(); ++j) {
          P axis = curve[j] - curve[j - 1];
          if (segment_distance2(t, curve[j - 1], curve[j]) * c.scale *
                      c.scale <=
                  3.0625 &&
              std::abs(v.dot(axis)) >= .70 * v.norm() * axis.norm())
            supported = true;
        }
      if (!supported)
        for (const auto& curve : curves)
          for (int end : {0, 1}) {
            P p = end ? curve.back() : curve.front(),
              next = end ? curve[curve.size() - 2] : curve[1];
            P axis = next - p;
            if ((p - t).norm() * c.scale < 3. &&
                v.dot(axis) > .8 * v.norm() * axis.norm())
              supported = true;
          }
      if (!supported)
        return false;
    }
    if (degree[{a.x(), a.y()}] == 1 && degree[{b.x(), b.y()}] == 1) {
      // A short detached mark must not disappear into a neighbouring long
      // lane. Every independent full path must own a distinct proposed lane.
      size_t nearest = 0;
      double best = 1e20;
      for (size_t k = 0; k < curves.size(); ++k) {
        P l = curves[k].front(), r = curves[k].back();
        double d =
            std::min(std::max((local(a) - l).norm(), (local(b) - r).norm()),
                     std::max((local(a) - r).norm(), (local(b) - l).norm()));
        if (d < best) {
          best = d;
          nearest = k;
        }
      }
      if (best * c.scale > 5. || standalone[nearest]++)
        return false;
    }
    int path_samples = 0, path_hits = 0;
    for (size_t j = 1; j < raw.size(); ++j) {
      P d = raw[j] - raw[j - 1];
      int steps = std::max(1, int(std::ceil(d.norm() / 2.)));
      for (int i = 0; i < steps; ++i) {
        P loc = local(raw[j - 1] + d * ((i + .5) / steps));
        double best = 1e20;
        for (const auto& curve : curves)
          best = std::min(best, distance2(loc, curve));
        ++path_samples;
        path_hits += best <= 8.;
      }
    }
    if (path_hits < .7 * path_samples)
      return false;
    actual += path_samples;
    covered += path_hits;
  }
  return actual > 0 && covered >= .91 * actual;
}

bool refine(const Crop& c, Polylines& curves, int kind, const Polylines& input,
            const std::vector<int>& ids, const cv::Mat1i& labels, int group) {
  auto pixels = support(c, labels, group);
  if (pixels.size() < 25)
    return false;
  for (int it = 0; it < 4; ++it) {
    std::vector<std::vector<Sample>> assigned(curves.size());
    for (const auto& p : pixels) {
      size_t nearest = 0;
      double best = 1e20;
      for (size_t k = 0; k < curves.size(); ++k) {
        double d = distance2(p.point, curves[k]);
        // Extend each proposal's end caps to locate ink missed by the
        // regressor.
        for (int j : {0, 8}) {
          P end = curves[k][j], dir = end - curves[k][j == 0 ? 1 : 7];
          if (dir.norm() > 1)
            d = std::min(d, segment_distance2(p.point, end,
                                              end + dir.normalized() * 8.) +
                                .25);
        }
        if (d < best) {
          best = d;
          nearest = k;
        }
      }
      if (best < (it == 0 ? 30. : 12.))
        assigned[nearest].push_back(p);
    }
    for (size_t k = 0; k < curves.size(); ++k)
      if (kind == 3)
        fit_lane(curves[k], assigned[k]);
      else
        fit_crossing(curves[k], assigned[k], kind == 2 ? 7. : .4);
  }
  if (kind == 3 && !disjoint_lanes(curves))
    return false;
  return supported(c, curves, pixels, input, ids);
}
bool decode(const std::array<float, 60>& z, Polylines& curves, int& kind) {
  kind = int(std::max_element(z.begin(), z.begin() + 4) - z.begin());
  double mass = 0;
  for (int i = 0; i < 4; ++i)
    mass += std::exp(z[i] - z[kind]);
  if (!kind || !(mass < 1 / .82))
    return false;
  int count = kind == 2 ? 3 : 2;
  auto local = [&](int at) {
    return P(47.5 + 48. * z[at], 47.5 + 48. * z[at + 1]);
  };
  P junction = local(4);
  for (int k = 0; k < count; ++k) {
    auto& path = curves.emplace_back();
    for (int j = 0; j < 9; ++j) {
      P p = kind != 3 && j == 4 ? junction : local(6 + k * 18 + j * 2);
      if (!p.allFinite() || p.minCoeff() < 1 || p.maxCoeff() > 94)
        return false;
      path.push_back(p);
    }
  }
  return true;
}
}  // namespace

std::vector<int> narrow_refine(Polylines& lines, const Bitmap& bitmap,
                               const std::filesystem::path& root, int threads,
                               bool gpu, const std::filesystem::path& samples) {
  std::ofstream file;
  uint32_t count = 0;
  if (!samples.empty()) {
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(samples, std::ios::binary);
    file.write("NCP1", 4);
    file.write(reinterpret_cast<const char*>(&count), 4);
  }
  std::vector<int> fixed;
  if (lines.empty()) {
    if (file.is_open())
      file.close();
    return fixed;
  }
  cv::Mat1b touched(bitmap.gray.size(), uint8_t(0));
  for (const auto& line : lines)
    for (size_t k = 1; k < line.size(); ++k) {
      auto cvpoint = [](P p) {
        return cv::Point(cvRound(p.x()), cvRound(p.y()));
      };
      cv::line(touched, cvpoint(line[k - 1]), cvpoint(line[k]), 255, 9);
    }
  cv::Mat1i label;
  int components = cv::connectedComponents(touched, label, 8, CV_32S);
  std::vector<std::vector<int>> groups(components);
  for (int i = 0; i < int(lines.size()); ++i)
    if (lines[i].size() >= 2) {
      auto p = lines[i].front();
      groups[label(cvRound(p.y()), cvRound(p.x()))].push_back(i);
    }
  std::unique_ptr<Predictor> model;
  std::vector<bool> replaced(lines.size());
  Polylines additions;
  std::vector<std::pair<int, int>> pairs;
  int tried = 0;
  std::array<int, 4> accepted{};
  for (int group = 1; group < components; ++group) {
    Crop c;
    if (!crop_component(lines, groups[group], bitmap, c, !file.is_open()))
      continue;
    if (file.is_open()) {
      float frame[] = {float(c.center.x() + bitmap.x + .5),
                       float(c.center.y() + bitmap.y + .5), float(c.u.x()),
                       float(c.u.y()), float(c.scale)};
      file.write(reinterpret_cast<char*>(frame), sizeof(frame));
      file.write(reinterpret_cast<const char*>(c.patch.data), 4 * side * side);
      ++count;
      continue;
    }
    if (!model)
      model = std::make_unique<Predictor>(root, threads, gpu);
    ++tried;
    Polylines proposal;
    int kind;
    if (!decode(model->run(c), proposal, kind))
      continue;
    if (!refine(c, proposal, kind, lines, groups[group], label, group))
      continue;
    ++accepted[kind];
    for (auto& path : proposal)
      for (P& p : path)
        p = c.original(p.x(), p.y());
    for (int i : groups[group])
      replaced[i] = true;
    for (auto& curve : proposal) {
      if (kind == 3)
        additions.push_back(std::move(curve));
      else {
        int edge = int(additions.size());
        additions.emplace_back(curve.begin(), curve.begin() + 5);
        additions.emplace_back(curve.begin() + 4, curve.end());
        pairs.emplace_back(2 * edge + 1, 2 * edge + 2);
      }
    }
  }
  if (file.is_open()) {
    file.seekp(4);
    file.write(reinterpret_cast<char*>(&count), 4);
    file.close();
    return fixed;
  }
  if (std::getenv("STYLOS_FAST_PROFILE"))
    std::cerr << "narrow crops " << tried << " accepted X " << accepted[1]
              << " six " << accepted[2] << " parallel " << accepted[3]
              << " using " << worker_precision(gpu) << "\n";
  if (additions.empty())
    return fixed;
  size_t kept = std::count(replaced.begin(), replaced.end(), false);
  size_t offset = 2 * kept;
  Polylines result;
  result.reserve(kept + additions.size());
  fixed.assign(2 * (kept + additions.size()), -1);
  std::fill(fixed.begin() + offset, fixed.end(), -2);
  for (auto [a, b] : pairs) {
    fixed[offset + a] = int(offset) + b;
    fixed[offset + b] = int(offset) + a;
  }
  for (size_t i = 0; i < lines.size(); ++i)
    if (!replaced[i])
      result.push_back(std::move(lines[i]));
  for (auto& path : additions)
    result.push_back(std::move(path));
  lines.swap(result);
  return fixed;
}
