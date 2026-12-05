#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <map>
#include <stdexcept>

#include "light_lines.h"
#include "narrow.h"

namespace {
using P = Eigen::Vector2d;
using Key = std::pair<double, double>;
using Feature = std::array<float, 24>;
using Path = Polylines::value_type;
using Groups = std::map<Key, std::vector<int>>;
Key key(P p) {
  return {p.x(), p.y()};
}
double bounded(double x) {
  return std::clamp(x, 0., 1.);
}
P unit(P d) {
  double n = d.norm();
  return n > 1e-6 ? P(d / n) : P::Zero();
}

struct Arm {
  P origin;
  std::array<P, 4> probe, dir;
  std::array<Eigen::Vector3d, 2> color;
  double length = 0, ink = 0, width = 0;
};
struct Graph {
  Groups groups;
  std::vector<Arm> arms;
  Graph(const Polylines& lines, const Bitmap& image) : arms(2 * lines.size()) {
    for (size_t id = 0; id < arms.size(); ++id) {
      const Path& path = lines[id / 2];
      if (path.size() < 2)
        continue;
      auto point = [&](size_t k) {
        return path[id % 2 ? path.size() - 1 - k : k];
      };
      Arm& a = arms[id];
      a.origin = point(0);
      groups[key(a.origin)].push_back(int(id));
      constexpr double radii[] = {3, 7, 13, 22};
      size_t k = 0;
      P prev = a.origin;
      for (size_t i = 1; i < path.size(); ++i) {
        P cur = point(i), d = cur - prev;
        double len = d.norm();
        while (k < 4 && a.length + len >= radii[k]) {
          a.probe[k] =
              prev + d * ((radii[k] - a.length) / std::max(len, 1.e-9));
          ++k;
        }
        a.length += len;
        prev = cur;
      }
      while (k < 4)
        a.probe[k++] = prev;
      for (int j = 0; j < 4; ++j)
        a.dir[j] = unit(a.probe[j] - a.origin);
      for (int j = 0; j < 2; ++j) {
        // Sample ink-colour at two geodesic distances on each arm.
        P pos = a.probe[j + 1], v = a.dir[j + 1], normal(-v.y(), v.x());
        auto sample = [&](P q) {
          return cv::Point(
              std::clamp(int(std::lround(q.x())), 0, image.gray.cols - 1),
              std::clamp(int(std::lround(q.y())), 0, image.gray.rows - 1));
        };
        auto at = sample(pos);
        for (double s : {-.8, .8}) {
          auto next = sample(pos + s * normal);
          if (image.gray.at<uint8_t>(next) < image.gray.at<uint8_t>(at))
            at = next;
        }
        auto rgb = image.rgb.at<cv::Vec3b>(at);
        a.color[j] = Eigen::Vector3d(rgb[0], rgb[1], rgb[2]) / 255.;
        a.ink += (255 - image.gray.at<uint8_t>(at)) / 510.;
        for (int s = -4; s <= 4; ++s)
          if (image.gray.at<uint8_t>(sample(pos + s * normal)) < 155)
            a.width += .5;
      }
    }
  }
  const std::vector<int>& node(int arm) const {
    return groups.at(key(arms[arm].origin));
  }
};
float heat_at(const cv::Mat& heat, P p) {
  return heat.at<uint8_t>(
             std::clamp(int(std::lround(p.y())), 0, heat.rows - 1),
             std::clamp(int(std::lround(p.x())), 0, heat.cols - 1)) /
         255.f;
}

double pigment_distance(const Arm& a, const Arm& b) {
  double d = 0;
  for (int k = 0; k < 2; ++k)
    d += (a.color[k] - b.color[k]).cwiseAbs().maxCoeff();
  return .5 * d;
}
bool distinct_pigments(const Arm& a, const Arm& b) {
  // Alpha on white can change RGB distance without changing pigment. Require
  // two consistently saturated, distinct hues at both sampling distances.
  for (auto ca : a.color)
    for (auto cb : b.color) {
      ca.array() -= ca.mean();
      cb.array() -= cb.mean();
      if (std::min(ca.norm(), cb.norm()) < .12 ||
          ca.normalized().dot(cb.normalized()) > .65)
        return false;
    }
  return true;
}

double hermite_turn(const Arm& a, const Arm& b) {
  P p = a.probe[1], q = b.probe[1], d = q - p;
  double length = d.norm();
  if (length < 1.)
    return 1.;
  P s = -unit(a.probe[2] - a.probe[0]) * (length / 3.);
  P e = unit(b.probe[2] - b.probe[0]) * (length / 3.);
  P c = 3 * d - 2 * s - e, k = -2 * d + s + e;
  double radius = std::clamp((a.width + b.width) * .25, .5, 4.);
  double peak = 0.;
  for (int i = 0; i <= 8; ++i) {
    double t = i / 8.;
    P v = s + 2 * t * c + 3 * t * t * k, acc = 2 * c + 6 * t * k;
    double speed = v.norm();
    if (speed < 1.e-4)
      return 1.;
    double curvature =
        std::abs(v.x() * acc.y() - v.y() * acc.x()) / (speed * speed * speed);
    peak = std::max(peak, 2 * std::asin(bounded(radius * curvature * .5)) /
                              3.141592653589793);
  }
  return peak;
}

Feature pair_features(const Graph& g, int i, int j, const cv::Mat& heat,
                      bool across) {
  const auto& a = g.arms[i];
  const auto& b = g.arms[j];
  Feature f{};
  for (int k = 0; k < 4; ++k)
    f[k] = a.dir[k].dot(b.dir[k]);
  for (int k = 0; k < 3; ++k) {
    P u = unit(a.probe[k + 1] - a.probe[k]),
      v = unit(b.probe[k + 1] - b.probe[k]);
    f[4 + k] = u.dot(v);
    f[7 + k] = std::min(a.dir[k].dot(a.dir[k + 1]), b.dir[k].dot(b.dir[k + 1]));
  }
  for (int k = 0; k < 2; ++k) {
    auto d = (a.color[k] - b.color[k]).cwiseAbs();
    f[10 + k] = d.maxCoeff();
    f[12 + k] = d.mean();
  }
  f[14] = std::abs(a.width - b.width) / 9;
  f[15] = std::abs(a.ink - b.ink);
  f[16] = bounded(std::min(a.length, b.length) / 32);
  double current = pigment_distance(a, b);
  auto advantage = [&](int arm, int partner) {
    double alt = 1.;
    bool found = false;
    for (int v : g.node(across ? partner : arm))
      if (v != arm && v != partner) {
        if (across && (g.arms[v ^ 1].origin - g.arms[arm].origin).norm() < .01)
          continue;
        alt = std::min(alt, pigment_distance(g.arms[arm], g.arms[v]));
        found = true;
      }
    return found ? alt - current : 0.;
  };
  f[17] = std::min(advantage(i, j), advantage(j, i));
  f[18] = bounded((b.origin - a.origin).norm() / 48);
  f[19] = across;
  f[20] = std::min(1., g.node(i).size() / 6.);
  f[21] = (heat_at(heat, a.origin) + heat_at(heat, b.origin)) * .5;
  // The chord should align with both inward/outward Hermite tangents.
  P chord = unit(b.probe[2] - a.probe[2]);
  f[22] = std::min(-chord.dot(a.dir[2]), chord.dot(b.dir[2]));
  f[23] = hermite_turn(a, b);
  return f;
}
std::vector<int> outer(const Graph& g, int arm) {
  std::vector<int> v;
  for (int j : g.node(arm))
    if (j / 2 != arm / 2)
      v.push_back(j);
  return v;
}
Feature edge_features(const Graph& g, int e, const cv::Mat& heat) {
  int i = 2 * e, j = i + 1;
  const auto& a = g.arms[i];
  const auto& b = g.arms[j];
  auto l = outer(g, i), r = outer(g, j);
  P d = b.origin - a.origin;
  double n = d.norm();
  P axis = unit(d);
  Feature f{};
  f[0] = bounded(a.length / 64);
  f[1] = bounded(n / 64);
  f[2] = n / std::max(1., a.length);
  f[3] = std::min(6., double(std::min(l.size(), r.size()))) / 6;
  f[4] = std::min(6., double(std::max(l.size(), r.size()))) / 6;
  if (l.size() > 6 || r.size() > 6)
    return f;
  for (int k = 0; k < 3; ++k) {
    auto fan = [&](const std::vector<int>& v, P away) {
      double dot = 1, along = 1;
      for (int u : v) {
        along = std::min(along, away.dot(g.arms[u].dir[k]));
        for (int w : v)
          if (w > u)
            dot = std::min(dot, g.arms[u].dir[k].dot(g.arms[w].dir[k]));
      }
      return std::pair<double, double>(dot, along);
    };
    auto [dl, al] = fan(l, -axis);
    auto [dr, ar] = fan(r, axis);
    f[5 + k] = std::min(dl, dr);
    f[8 + k] = std::max(dl, dr);
    f[11 + k] = std::min(al, ar);
  }
  const float h1 = heat_at(heat, a.origin), h2 = heat_at(heat, b.origin);
  f[14] = std::min(h1, h2);
  f[15] = std::max(h1, h2);
  for (int k = 1; k < 8; ++k) {
    float h = heat_at(heat, a.origin + d * (k / 8.));
    f[16] = std::max(f[16], h);
    f[17] += h / 7;
  }
  f[18] = (a.width + b.width) / 18;
  f[19] = (a.ink + b.ink) / 2;
  auto color_gap = [&](const std::vector<int>& v) {
    double result = 0;
    for (int u : v)
      for (int w : v)
        if (w > u)
          result = std::max(
              result,
              (g.arms[u].color[0] - g.arms[w].color[0]).cwiseAbs().maxCoeff());
    return result;
  };
  double cl = color_gap(l), cr = color_gap(r);
  f[20] = std::min(cl, cr);
  f[21] = std::max(cl, cr);
  f[22] = a.dir[1].dot(-b.dir[1]);
  f[23] = std::abs(a.width - b.width) / 9;
  return f;
}
template <size_t N>
struct Head {
  std::array<Feature, 32> w;
  std::array<float, 32> bias;
  std::array<std::array<float, 32>, N> output;
  std::array<float, N> base;
  std::array<float, N> operator()(const Feature& f) const {
    auto z = base;
    for (int i = 0; i < 32; ++i) {
      float v = bias[i];
      for (int j = 0; j < 24; ++j)
        v += w[i][j] * f[j];
      v = std::max(0.f, v);
      for (size_t k = 0; k < N; ++k)
        z[k] += v * output[k][i];
    }
    return z;
  }
  void read(std::istream& in) {
    auto get = [&](auto& v) {
      in.read(reinterpret_cast<char*>(v.data()), sizeof(v));
    };
    get(w);
    get(bias);
    get(output);
    get(base);
  }
};
struct Model {
  Head<4> edge{};
  Head<1> pair{};
  void load(const std::filesystem::path& root) {
    std::ifstream in(root / "topology.bin", std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    char version[4];
    in.read(version, 4);
    if (std::string(version, 4) != "TPG2")
      throw std::runtime_error("Invalid topology model");
    edge.read(in);
    pair.read(in);
  }
};
template <size_t N>
double prob(const std::array<float, N>& logits, int k) {
  float m = *std::max_element(logits.begin(), logits.end());
  double s = 0;
  for (float x : logits)
    s += std::exp(x - m);
  return std::exp(logits[k] - m) / s;
}
void feature_row(std::ostream& out, char type, int edge, int i, int j,
                 const Feature& f) {
  out << type << ' ' << edge << ' ' << i << ' ' << j;
  for (float x : f)
    out << ' ' << x;
  out << '\n';
}
bool fork_edge(const Graph& g, int e) {
  return (g.arms[2 * e].origin - g.arms[2 * e + 1].origin).norm() >= 1 &&
         g.node(2 * e).size() == 3 && g.node(2 * e + 1).size() == 3 &&
         g.arms[2 * e].length <= 80 && outer(g, 2 * e).size() == 2 &&
         outer(g, 2 * e + 1).size() == 2;
}
bool between_junctions(const Graph& g, int e) {
  auto a = g.node(2 * e).size(), b = g.node(2 * e + 1).size();
  return a >= 3 && a <= 6 && b >= 3 && b <= 6 && g.arms[2 * e].length <= 80 &&
         (g.arms[2 * e].origin - g.arms[2 * e + 1].origin).norm() > .01;
}

// Contract an entire predicted junction tree at once. A loop or a protected
// shared edge inside the component prevents contraction.
void contract_trees(Polylines& lines, const Graph& g, const cv::Mat& heat,
                    const std::vector<bool>& internal,
                    const std::vector<bool>& shared,
                    std::vector<bool>& removed) {
  std::map<Key, int> index;
  std::vector<int> parent;
  for (const auto& [p, arms] : g.groups) {
    int n = int(parent.size());
    index[p] = n;
    parent.push_back(n);
  }
  auto root = [&](int n) {
    while (parent[n] != n) {
      parent[n] = parent[parent[n]];
      n = parent[n];
    }
    return n;
  };
  auto endpoint = [&](int arm) { return index.at(key(g.arms[arm].origin)); };
  for (int e = 0; e < int(lines.size()); ++e)
    if (internal[e])
      parent[root(endpoint(2 * e))] = root(endpoint(2 * e + 1));
  struct Tree {
    std::vector<int> inside, arms;
    std::vector<P> nodes;
  };
  std::map<int, Tree> trees;
  for (int e = 0; e < int(lines.size()); ++e)
    if (internal[e])
      trees.try_emplace(root(endpoint(2 * e)));
  for (const auto& [p, n] : index) {
    auto it = trees.find(root(n));
    if (it != trees.end())
      it->second.nodes.emplace_back(p.first, p.second);
  }
  for (int e = 0; e < int(lines.size()); ++e)
    if (lines[e].size() >= 2) {
      int l = root(endpoint(2 * e)), r = root(endpoint(2 * e + 1));
      if (l == r) {
        if (trees.count(l))
          trees[l].inside.push_back(e);
      } else {
        if (trees.count(l))
          trees[l].arms.push_back(2 * e);
        if (trees.count(r))
          trees[r].arms.push_back(2 * e + 1);
      }
    }
  for (auto& entry : trees) {
    auto& t = entry.second;
    if (t.nodes.size() > 12 || t.inside.size() + 1 != t.nodes.size() ||
        t.arms.size() < 3 || t.arms.size() > 6)
      continue;
    if (std::any_of(t.inside.begin(), t.inside.end(),
                    [&](int e) { return shared[e] || !internal[e]; }))
      continue;
    P lo = t.nodes.front(), hi = lo, center = P::Zero();
    double mass = 0;
    for (P p : t.nodes) {
      lo = lo.cwiseMin(p);
      hi = hi.cwiseMax(p);
      double w = .1 + heat_at(heat, p);
      center += w * p;
      mass += w;
    }
    if ((hi - lo).norm() > 32)
      continue;
    center /= mass;
    // Fit the intersection of outward tangents, with a weak position prior
    // for nearly parallel arms. Keep it within the original junction window.
    Eigen::Matrix2d m = .12 * Eigen::Matrix2d::Identity();
    P rhs = .12 * center;
    for (int arm : t.arms) {
      const auto& a = g.arms[arm];
      if (a.length < 4)
        continue;
      P d = unit(a.probe[2] - a.probe[0]);
      if (d.squaredNorm() < .9)
        continue;
      Eigen::Matrix2d normal = Eigen::Matrix2d::Identity() - d * d.transpose();
      m += normal;
      rhs += normal * a.probe[1];
    }
    double det = m(0, 0) * m(1, 1) - m(0, 1) * m(1, 0);
    P fit((m(1, 1) * rhs.x() - m(0, 1) * rhs.y()) / det,
          (-m(1, 0) * rhs.x() + m(0, 0) * rhs.y()) / det);
    center = fit.cwiseMax(lo - P::Ones()).cwiseMin(hi + P::Ones());
    // Distinct nearby junctions on a curved drawing can also form a short tree.
    // Require the external tangents to admit a common center before deleting
    // it.
    double error = 0;
    int reliable = 0;
    for (int arm : t.arms) {
      const auto& a = g.arms[arm];
      if (a.length < 5)
        continue;
      P tangent = unit(a.probe[2] - a.probe[0]), offset = center - a.probe[1];
      double residual =
          std::abs(tangent.x() * offset.y() - tangent.y() * offset.x());
      error += residual * residual;
      ++reliable;
    }
    if ((hi - lo).norm() > 5 && (reliable < 3 || error > 7. * reliable))
      continue;
    for (int e : t.inside) {
      removed[e] = true;
      lines[e].clear();
    }
    for (int arm : t.arms)
      (arm % 2 ? lines[arm / 2].back() : lines[arm / 2].front()) = center;
  }
}
struct Pair {
  int a, b;
  double score;
};
// Exact local non-perfect matching. Leaving an arm unpaired has gain zero.
void match(const std::vector<Pair>& candidates, std::vector<int>& mates) {
  std::vector<int> ids;
  for (auto p : candidates) {
    ids.push_back(p.a);
    ids.push_back(p.b);
  }
  std::sort(ids.begin(), ids.end());
  ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
  if (ids.size() > 6)
    return;
  double best = 0;
  std::vector<Pair> chosen, result;
  auto visit = [&](auto&& self, unsigned used, double score) -> void {
    size_t n = 0;
    while (n < ids.size() && (used & (1u << n)))
      ++n;
    if (n == ids.size()) {
      if (score > best) {
        best = score;
        result = chosen;
      }
      return;
    }
    used |= 1u << n;
    self(self, used, score);
    for (auto p : candidates)
      if (p.score > 0 && (p.a == ids[n] || p.b == ids[n])) {
        int other = p.a == ids[n] ? p.b : p.a;
        auto bit = 1u << (std::lower_bound(ids.begin(), ids.end(), other) -
                          ids.begin());
        if (used & bit)
          continue;
        chosen.push_back(p);
        self(self, used | bit, score + p.score);
        chosen.pop_back();
      }
  };
  visit(visit, 0, 0);
  for (auto p : result) {
    mates[p.a] = p.b;
    mates[p.b] = p.a;
  }
}
}  // namespace

void reconstruct_topology(Polylines& lines, const Bitmap& image,
                          const cv::Mat& heat,
                          const std::filesystem::path& root,
                          const std::filesystem::path& report, bool features,
                          int threads, bool gpu) {
  Model model;
  lines.erase(std::remove_if(lines.begin(), lines.end(),
                             [](const Path& p) {
                               return p.size() < 2 ||
                                      std::all_of(
                                          p.begin() + 1, p.end(),
                                          [&](P x) { return x == p.front(); });
                             }),
              lines.end());
  std::vector<int> fixed;
  if (!features && !lines.empty())
    fixed = narrow_refine(lines, image, root, threads, gpu);
  if (!features && !lines.empty())
    model.load(root);
  std::ofstream out;
  if (!report.empty()) {
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(report);
    out << std::setprecision(9);
  }
  std::vector<bool> shared(lines.size()), removed(lines.size()),
      internal(lines.size());
  std::vector<double> shared_score(lines.size(), -1.);
  {
    Graph raw(lines, image);
    std::map<Key, std::vector<std::pair<double, int>>> spurs;
    for (int e = 0; e < int(lines.size()); ++e) {
      if ((!fixed.empty() && fixed[2 * e] != -1) || lines[e].size() < 2)
        continue;
      if (features) {
        feature_row(out, 'E', e, -1, -1, edge_features(raw, e, heat));
        if (fork_edge(raw, e))
          for (int a : outer(raw, 2 * e))
            for (int b : outer(raw, 2 * e + 1))
              if (a / 2 != b / 2)
                feature_row(out, 'O', e, a, b,
                            pair_features(raw, a, b, heat, true));
      } else if (between_junctions(raw, e)) {
        auto z = model.edge(edge_features(raw, e, heat));
        shared_score[e] = prob(z, 1);
        shared[e] = shared_score[e] >= .5;
        internal[e] =
            !shared[e] && raw.arms[2 * e].length <= 30 && prob(z, 2) >= .70;
      } else if (raw.arms[2 * e].length <= 12) {
        for (int arm : {2 * e, 2 * e + 1}) {
          if (raw.node(arm).size() != 1 || raw.node(arm ^ 1).size() < 3 ||
              raw.node(arm ^ 1).size() > 6)
            continue;
          auto confidence = prob(model.edge(edge_features(raw, e, heat)), 3);
          if (confidence > .80)
            spurs[key(raw.arms[arm ^ 1].origin)].push_back({confidence, e});
        }
      }
    }
    if (!features) {
      contract_trees(lines, raw, heat, internal, shared, removed);
      for (auto& [center, list] : spurs) {
        auto degree = raw.groups.at(center).size();
        std::sort(list.rbegin(), list.rend());
        for (size_t k = 0; k < std::min(list.size(), degree - 2); ++k) {
          int e = list[k].second;
          removed[e] = true;
          lines[e].clear();
        }
      }
    }
  }
  Graph graph(lines, image);
  std::vector<int> mate(2 * lines.size(), -1);
  if (!fixed.empty())
    for (size_t i = 0; i < fixed.size(); ++i)
      mate[i] = std::max(-1, fixed[i]);
  if (!features && out.is_open()) {
    out << "{\"version\":1,\"edges\":[";
    bool first = true;
    for (int e = 0; e < int(lines.size()); ++e)
      if (!removed[e]) {
        if (!first)
          out << ',';
        first = false;
        out << "{\"id\":" << e
            << ",\"shared_corridor\":" << (shared[e] ? "true" : "false");
        if (shared_score[e] >= 0)
          out << ",\"shared_score\":" << shared_score[e];
        out << ",\"points\":[";
        for (size_t k = 0; k < lines[e].size(); ++k) {
          if (k)
            out << ',';
          auto p = lines[e][k];
          out << '[' << p.x() + image.x + .5 << ',' << p.y() + image.y + .5
              << ']';
        }
        out << "]}";
      }
    out << "],\"nodes\":[";
    first = true;
    for (const auto& [xy, arms] : graph.groups) {
      if (!first)
        out << ',';
      first = false;
      out << "{\"at\":[" << xy.first + image.x + .5 << ','
          << xy.second + image.y + .5 << "],\"arms\":[";
      for (size_t k = 0; k < arms.size(); ++k) {
        if (k)
          out << ',';
        out << arms[k];
      }
      out << "]}";
    }
    out << "],\"across_corridor\":[";
    first = true;
    for (int e = 0; e < int(lines.size()); ++e)
      if (shared[e]) {
        auto l = outer(graph, 2 * e), r = outer(graph, 2 * e + 1);
        if (l.size() != 2 || r.size() != 2)
          continue;
        double s[2][2];
        for (int a = 0; a < 2; ++a)
          for (int b = 0; b < 2; ++b)
            s[a][b] =
                model.pair(pair_features(graph, l[a], r[b], heat, true))[0];
        double margin = s[0][0] + s[1][1] - s[0][1] - s[1][0];
        int flip = margin < 0;
        bool identifiable =
            std::abs(margin) > 2 && s[0][flip] > .5 && s[1][1 - flip] > .5 &&
            distinct_pigments(graph.arms[l[0]], graph.arms[l[1]]) &&
            distinct_pigments(graph.arms[r[0]], graph.arms[r[1]]) &&
            pigment_distance(graph.arms[l[0]], graph.arms[r[flip]]) < .18 &&
            pigment_distance(graph.arms[l[1]], graph.arms[r[1 - flip]]) < .18;
        if (!first)
          out << ',';
        first = false;
        out << "{\"edge\":" << e << ",\"preferred_pairs\":[";
        if (identifiable)
          out << '[' << l[0] << ',' << r[flip] << "],[" << l[1] << ','
              << r[1 - flip] << ']';
        out << "]}";
      }
    out << "],\"routing\":[";
  }
  for (const auto& [xy, arms] : graph.groups) {
    if (arms.size() < 2 || arms.size() > 6)
      continue;
    bool protect = false;
    for (int a : arms)
      protect |= (!fixed.empty() && fixed[a] != -1) || shared[a / 2] ||
                 lines[a / 2].front() == lines[a / 2].back();
    if (protect)
      continue;
    std::vector<Pair> scores;
    for (int a : arms)
      for (int b : arms)
        if (a < b) {
          auto f = pair_features(graph, a, b, heat, false);
          if (features)
            feature_row(out, 'P', -1, a, b, f);
          else
            scores.push_back({a, b, model.pair(f)[0] - .15});
        }
    if (!features)
      match(scores, mate);
  }
  if (features) {
    out.close();
    return;
  }
  if (out.is_open()) {
    bool first = true;
    for (int a = 0; a < int(mate.size()); ++a)
      if (mate[a] > a) {
        if (!first)
          out << ',';
        first = false;
        out << '[' << a << ',' << mate[a] << ']';
      }
    out << "]}\n";
    out.close();
  }
  Polylines joined;
  std::vector<bool> seen = removed;
  for (bool cycles : {false, true})
    for (int arm = 0; arm < int(mate.size()); ++arm) {
      if (seen[arm / 2] || (!cycles && mate[arm] >= 0))
        continue;
      auto& path = joined.emplace_back();
      int i = arm;
      while (i >= 0 && !seen[i / 2]) {
        seen[i / 2] = true;
        const auto& edge = lines[i / 2];
        for (size_t k = path.empty() ? 0 : 1; k < edge.size(); ++k)
          path.push_back(edge[i % 2 ? edge.size() - 1 - k : k]);
        i = mate[i ^ 1];
      }
    }
  lines = std::move(joined);
}
