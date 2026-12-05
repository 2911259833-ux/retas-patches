#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <opencv2/imgproc.hpp>

#include "light_lines.h"

namespace {
using P = cv::Point2f;
struct Curve {
  P a, b, c, d;
  float r0, r1, opacity;
  P at(float t) const {
    float u = 1 - t;
    return a * (u * u * u) + b * (3 * u * u * t) + c * (3 * u * t * t) +
           d * (t * t * t);
  }
  P tangent(float t) const {
    float u = 1 - t;
    return (b - a) * (u * u) + (c - b) * (2 * u * t) + (d - c) * (t * t);
  }
};

float sample(const cv::Mat& gray, P p) {
  int x = std::clamp(int(p.x), 0, gray.cols - 2);
  int y = std::clamp(int(p.y), 0, gray.rows - 2);
  float fx = std::clamp(p.x - x, 0.f, 1.f), fy = std::clamp(p.y - y, 0.f, 1.f);
  auto a = gray.ptr<uint8_t>(y) + x, b = gray.ptr<uint8_t>(y + 1) + x;
  return 1.f - ((1 - fy) * ((1 - fx) * a[0] + fx * a[1]) +
                fy * ((1 - fx) * b[0] + fx * b[1])) /
                   255.f;
}

// Three transverse rows, truncated isotropic splats, composited by
// transmission.
template <class Emit>
void splat(const Curve& c, Emit emit) {
  int steps = std::max(1, int(std::ceil(cv::norm(c.d - c.a))));
  for (int i = 0; i < steps; ++i) {
    float t = (i + .5f) / steps, r = (1 - t) * c.r0 + t * c.r1;
    P center = c.at(t), dir = c.tangent(t);
    P normal = P(-dir.y, dir.x) / std::max(float(cv::norm(dir)), .001f);
    for (float s : {-.66f, 0.f, .66f})
      emit(center + normal * (s * r), std::max(.45f, .38f * r), c.opacity);
  }
}

float loss(const Curve& c, const cv::Mat& gray, const cv::Rect& box) {
  cv::Mat1f trans(box.height, box.width, 1.f);
  splat(c, [&](P q, float sigma, float alpha) {
    q -= P(float(box.x), float(box.y));
    float reach = 3 * sigma, k = -.5f / (sigma * sigma);
    for (int y = std::max(0, int(std::ceil(q.y - reach)));
         y <= std::min(box.height - 1, int(q.y + reach)); ++y) {
      auto row = trans.ptr<float>(y);
      for (int x = std::max(0, int(std::ceil(q.x - reach)));
           x <= std::min(box.width - 1, int(q.x + reach)); ++x) {
        float dx = x - q.x, dy = y - q.y;
        row[x] *= 1 - alpha * std::exp((dx * dx + dy * dy) * k);
      }
    }
  });
  float total = 0;
  for (int y = 0; y < box.height; ++y) {
    auto target = gray.ptr<uint8_t>(box.y + y) + box.x;
    auto row = trans.ptr<float>(y);
    for (int x = 0; x < box.width; ++x) {
      float err = row[x] - target[x] / 255.f;
      total += err * err;
    }
  }
  return total;
}

Curve fit(P a, P d, const cv::Mat& gray) {
  P axis = d - a;
  float len = float(cv::norm(axis));
  P normal(-axis.y / len, axis.x / len);
  auto radius = [&](P p) {
    float cutoff = std::max(.045f, sample(gray, p) * .5f);
    float r = 0;
    for (int sign : {-1, 1})
      for (float s = .25f;
           s <= 5 && sample(gray, p + normal * (s * sign)) >= cutoff; s += .5f)
        r += .25f;
    return std::max(.45f, r);
  };
  float r0 = radius(a + axis * .2f), r1 = radius(d - axis * .2f);
  float r = .5f * (r0 + r1), sigma = std::max(.45f, .38f * r);
  // Calibrate per-splat alpha for overlapping transverse rows at 1px spacing.
  float rows = 1.f + 2.f * std::exp(-.5f * std::pow(.66f * r / sigma, 2.f));
  float mass = 2.506628f * sigma * rows * float(std::ceil(len)) / len;
  float darkness = std::min(.995f, sample(gray, a + .5f * axis));
  float alpha = 1.f - std::pow(1.f - darkness, 1.f / mass);
  Curve best{
      a, a + axis / 3, d - axis / 3, d, r0, r1, std::clamp(alpha, .005f, .98f)};
  if (len < 3)
    return best;
  cv::Point tl(int(std::floor(std::min(a.x, d.x))) - 8,
               int(std::floor(std::min(a.y, d.y))) - 8);
  cv::Point br(int(std::ceil(std::max(a.x, d.x))) + 9,
               int(std::ceil(std::max(a.y, d.y))) + 9);
  cv::Rect box = cv::Rect(tl, br) & cv::Rect(0, 0, gray.cols, gray.rows);
  float error = loss(best, gray, box);
  // Bounded coordinate descent. Anchors never move across adjacent spans.
  for (int param = 0; param < 3; ++param) {
    Curve origin = best;
    for (float sign : {-1.f, 1.f}) {
      Curve trial = origin;
      if (param == 0) {
        trial.b += normal * (sign * .75f);
        trial.c += normal * (sign * .75f);
      } else if (param == 1) {
        trial.r0 = std::clamp(trial.r0 + sign * .4f, .4f, 5.f);
        trial.r1 = std::clamp(trial.r1 + sign * .4f, .4f, 5.f);
      } else
        trial.opacity = std::clamp(trial.opacity + sign * .14f, .02f, .98f);
      float score = loss(trial, gray, box);
      if (score < error) {
        best = trial;
        error = score;
      }
    }
  }
  return best;
}
}  // namespace

void gaussian_curves(Polylines& lines, const Bitmap& bitmap,
                     const std::filesystem::path& output) {
  std::ofstream file;
  if (!output.empty()) {
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.open(output);
    file << std::setprecision(9);
  }
  size_t source_segments = 0;
  for (const auto& path : lines)
    if (!path.empty())
      source_segments += path.size() - 1;
  // The Stylos hit graph admits at most 500k segments. Reserve every source
  // edge before spending the remaining capacity on curved span tessellation.
  size_t extra = 500000 - std::min<size_t>(source_segments, 500000);
  for (auto& path : lines) {
    if (path.size() < 2)
      continue;
    std::vector<Eigen::Vector2d> fitted{path.front()};
    for (size_t i = 1; i < path.size(); ++i) {
      auto start = path[i - 1], delta = (path[i] - start).eval();
      if (delta.squaredNorm() < 1.e-8)
        continue;
      std::vector<P> samples{P(float(start.x()), float(start.y()))};
      const int spans = std::max(1, int(std::ceil(delta.norm() / 20.)));
      for (int j = 0; j < spans; ++j) {
        auto point = [&](int k) {
          Eigen::Vector2d p = start + delta * (double(k) / spans);
          return P(float(p.x()), float(p.y()));
        };
        auto c = fit(point(j), point(j + 1), bitmap.gray);
        for (int k = 1; k <= 4; ++k) {
          P p = c.at(k * .25f);
          samples.push_back(p);
        }
        if (file.is_open()) {
          for (P p : {c.a, c.b, c.c, c.d})
            file << p.x + bitmap.x + .5 << ' ' << p.y + bitmap.y + .5 << ' ';
          file << c.r0 << ' ' << c.r1 << ' ' << c.opacity << '\n';
        }
      }
      std::vector<P> simplified;
      cv::approxPolyDP(samples, simplified, .15, false);
      if (simplified.size() > 2 && simplified.size() - 2 <= extra) {
        extra -= simplified.size() - 2;
        for (size_t k = 1; k + 1 < simplified.size(); ++k)
          fitted.emplace_back(simplified[k].x, simplified[k].y);
      }
      fitted.push_back(path[i]);
    }
    path = std::move(fitted);
    if (file.is_open())
      file << '\n';
  }
  if (file.is_open())
    file.close();
}
