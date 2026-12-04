#pragma once
#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace inbetween {
struct Point {
  double x{}, y{};
};
inline Point operator+(Point a, Point b) {
  return {a.x + b.x, a.y + b.y};
}
inline Point operator-(Point a, Point b) {
  return {a.x - b.x, a.y - b.y};
}
inline Point operator*(Point a, double f) {
  return {a.x * f, a.y * f};
}
inline double dot(Point a, Point b) {
  return a.x * b.x + a.y * b.y;
}
inline double cross(Point a, Point b) {
  return a.x * b.y - a.y * b.x;
}
inline double norm(Point a) {
  return std::hypot(a.x, a.y);
}
using Path = std::vector<Point>;
struct Hit {
  int line = -1;
  double position{};
};
struct Range {
  int line;
  double first, last;
};
struct Line {
  Path points;
  std::vector<double> length;
  int ends[2];
  Point at(double t) const {
    auto i = std::upper_bound(length.begin(), length.end(), t) - length.begin();
    if (!i)
      return points.front();
    if (size_t(i) == length.size())
      return points.back();
    return points[i - 1] +
           (points[i] - points[i - 1]) *
               ((t - length[i - 1]) / (length[i] - length[i - 1]));
  }
  Path slice(double a, double b) const {
    if (a > b) {
      auto p = slice(b, a);
      std::reverse(p.begin(), p.end());
      return p;
    }
    Path p{at(a)};
    for (auto i = std::upper_bound(length.begin(), length.end(), a);
         i != length.end() && *i < b; ++i)
      p.push_back(points[i - length.begin()]);
    p.push_back(at(b));
    return p;
  }
};
class Graph {
  using Cell = std::pair<int, int>;
  using Index = std::map<Cell, std::vector<int>>;
  struct Piece {
    Point a, b;
    const Path* source;
    size_t first, last;
    std::vector<double> cuts{0, 1};
  };
  struct Edge {
    int a, b;
    Path detail;
  };
  struct Sample {
    int line;
    size_t i;
  };
  std::vector<Point> nodes;
  std::vector<std::vector<int>> incident;
  std::vector<Sample> samples;
  Index search;
  static Cell cell(Point p, double size) {
    return {int(std::floor(p.x / size)), int(std::floor(p.y / size))};
  }
  // A grid walk limits diagonal storage to the length of a stroke.
  template <class F>
  static void visit(Point a, Point b, F f) {
    int steps = std::max(1, int(std::ceil(norm(b - a) / 8)));
    Cell prev{INT_MIN, INT_MIN};
    for (int i = 0; i <= steps; ++i) {
      Cell c = cell(a + (b - a) * (double(i) / steps), 16);
      if (c != prev) {
        f(c);
        prev = c;
      }
    }
  }
  // Use a subpixel guide for topology. A hand-drawn native stroke may have
  // thousands of short, jittery spans. Keep their original coordinates on
  // the final edges for hit-testing and vector output.
  static std::vector<size_t> guide(const Path& p, bool denoise) {
    std::vector<size_t> indices;
    if (!denoise || p.size() < 3) {
      for (size_t i = 0; i < p.size(); ++i) indices.push_back(i);
      return indices;
    }
    struct Interval { size_t lo, hi; unsigned depth; };
    std::vector<Interval> stack{{0, p.size() - 1, 0}};
    while (!stack.empty()) {
      auto [lo, hi, depth] = stack.back();
      stack.pop_back();
      Point v = p[hi] - p[lo];
      double vv = dot(v, v), worst = .8 * .8;
      size_t split = lo;
      for (size_t i = lo + 1; i < hi; ++i) {
        Point w = p[i] - p[lo];
        double t = vv ? std::clamp(dot(w, v) / vv, 0., 1.) : 0.;
        Point error = w - v * t;
        double d = dot(error, error);
        if (d > worst) { worst = d; split = i; }
      }
      if (split == lo) {
        indices.push_back(lo);
      } else {
        if (depth >= 20) split = lo + (hi - lo) / 2;
        stack.push_back({split, hi, depth + 1});
        stack.push_back({lo, split, depth + 1});
      }
    }
    indices.push_back(p.size() - 1);
    return indices;
  }
  static void cut(Piece& a, Piece& b) {
    Point u = a.b - a.a, v = b.b - b.a, d = b.a - a.a;
    double det = cross(u, v);
    if (std::abs(det) > 1e-9) {
      double t = cross(d, v) / det, s = cross(d, u) / det;
      if (t >= 0 && t <= 1 && s >= 0 && s <= 1) {
        a.cuts.push_back(t);
        b.cuts.push_back(s);
      }
    }
    // Snap an endpoint ending just short of the interior of another line.
    auto snap = [](Piece& p, Point x) {
      Point v = p.b - p.a;
      double t = dot(x - p.a, v) / dot(v, v);
      if (t > 0 && t < 1 && norm(x - (p.a + v * t)) <= 0.35)
        p.cuts.push_back(t);
    };
    snap(a, b.a);
    snap(a, b.b);
    snap(b, a.a);
    snap(b, a.b);
  }

 public:
  std::vector<Line> lines;
  explicit Graph(const std::vector<Path>& paths, bool denoise = false) {
    std::vector<Piece> pieces;
    Index grid;
    size_t effort = 0;
    for (const auto& p : paths) {
      for (Point v : p)
        if (!std::isfinite(v.x) || !std::isfinite(v.y) ||
            std::abs(v.x) > 1000000 || std::abs(v.y) > 1000000)
          throw std::runtime_error("Invalid drawing coordinate");
      auto indices = guide(p, denoise);
      for (size_t i = 1; i < indices.size(); ++i) {
        size_t first = indices[i - 1], last = indices[i];
        Point a = p[first], b = p[last];
        if (norm(b - a) < 1e-5)
          continue;
        if (pieces.size() >= 500000)
          throw std::runtime_error("Too many line segments");
        Piece piece{a, b, &p, first, last};
        std::set<int> candidates;
        visit(a, b, [&](Cell c) {
          for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
              auto it = grid.find({c.first + x, c.second + y});
              if (it != grid.end()) {
                effort += it->second.size();
                if (effort > 50000000)
                  throw std::runtime_error("Line intersection work limit");
                candidates.insert(it->second.begin(), it->second.end());
              }
            }
        });
        for (int candidate : candidates)
          cut(piece, pieces[candidate]);
        visit(a, b, [&](Cell c) { grid[c].push_back(int(pieces.size())); });
        pieces.push_back(std::move(piece));
      }
    }
    Index buckets;
    auto node = [&](Point p) {
      Cell c = cell(p, 1);
      int best = -1;
      double distance = .35000001;
      for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
          auto it = buckets.find({c.first + x, c.second + y});
          if (it == buckets.end())
            continue;
          for (int n : it->second)
            if (double d = norm(nodes[n] - p); d < distance) {
              best = n;
              distance = d;
            }
        }
      if (best >= 0)
        return best;
      int id = int(nodes.size());
      nodes.push_back(p);
      buckets[c].push_back(id);
      return id;
    };
    std::vector<Edge> edges;
    std::set<Cell> unique;
    for (auto& p : pieces) {
      std::sort(p.cuts.begin(), p.cuts.end());
      int a = node(p.a);
      Point v = p.b - p.a;
      size_t j = p.first + 1;
      for (double t : p.cuts) {
        int b = node(p.a + v * t);
        if (a == b) continue;
        Path detail;
        while (j < p.last && (t == 1 || dot((*p.source)[j] - p.a, v) <= t * dot(v, v)))
          detail.push_back((*p.source)[j++]);
        if (unique.insert(std::minmax(a, b)).second)
          edges.push_back({a, b, std::move(detail)});
        a = b;
      }
    }
    std::vector<std::vector<int>> adj(nodes.size());
    for (size_t i = 0; i < edges.size(); ++i) {
      adj[edges[i].a].push_back(int(i));
      adj[edges[i].b].push_back(int(i));
    }
    auto other = [&](int edge, int n) {
      return edges[edge].a == n ? edges[edge].b : edges[edge].a;
    };
    auto stop = [&](int n) {
      if (adj[n].size() != 2)
        return true;
      auto a = nodes[other(adj[n][0], n)] - nodes[n],
           b = nodes[other(adj[n][1], n)] - nodes[n];
      return dot(a, b) > -.70710678118 * norm(a) * norm(b);
    };
    std::vector<bool> used(edges.size());
    incident.resize(nodes.size());
    auto trace = [&](int n, int edge) {
      Line line;
      line.ends[0] = n;
      line.points.push_back(nodes[n]);
      line.length.push_back(0);
      while (!used[edge]) {
        used[edge] = true;
        const Edge& e = edges[edge];
        auto append = [&](Point p) {
          double d = norm(p - line.points.back());
          if (d > 1e-8) {
            line.length.push_back(line.length.back() + d);
            line.points.push_back(p);
          }
        };
        if (n == e.a)
          for (Point p : e.detail) append(p);
        else
          for (auto it = e.detail.rbegin(); it != e.detail.rend(); ++it) append(*it);
        n = other(edge, n);
        append(nodes[n]);
        if (stop(n))
          break;
        edge = adj[n][0] == edge ? adj[n][1] : adj[n][0];
      }
      line.ends[1] = n;
      int id = int(lines.size());
      for (int end : line.ends)
        incident[end].push_back(id);
      for (size_t i = 1; i < line.points.size(); ++i) {
        visit(line.points[i - 1], line.points[i],
              [&](Cell c) { search[c].push_back(int(samples.size())); });
        samples.push_back({id, i});
      }
      lines.push_back(std::move(line));
    };
    for (size_t n = 0; n < nodes.size(); ++n)
      if (stop(int(n)))
        for (int e : adj[n])
          if (!used[e])
            trace(int(n), e);
    for (size_t i = 0; i < edges.size(); ++i)
      if (!used[i])
        trace(edges[i].a, int(i));
  }
  Hit hit(Point p, double radius, int prefer = -1) const {
    Hit result;
    double best = radius;
    auto lo = cell({p.x - radius, p.y - radius}, 16),
         hi = cell({p.x + radius, p.y + radius}, 16);
    for (int y = lo.second - 1; y <= hi.second + 1; ++y)
      for (int x = lo.first - 1; x <= hi.first + 1; ++x) {
        auto it = search.find({x, y});
        if (it == search.end())
          continue;
        for (int index : it->second) {
          auto [id, i] = samples[index];
          const auto& l = lines[id];
          Point a = l.points[i - 1], v = l.points[i] - a;
          double t = std::clamp(dot(p - a, v) / dot(v, v), 0., 1.),
                 d = norm(p - (a + v * t));
          if (d < best || (d == best && id == prefer)) {
            best = d;
            result = {id,
                      l.length[i - 1] + t * (l.length[i] - l.length[i - 1])};
          }
        }
      }
    return result;
  }
  // All 16 adjacent pixel centers share candidate cells. Only segments whose
  // expanded bounds meet this scanline can improve a lane's current distance.
  void pixel_hits(int x, int y, unsigned wanted, Hit (&hits)[16]) const {
    for (int radius : {8, 32}) {
      if (!wanted) return;
      double best[16];
      unsigned ambiguous = 0;
      std::fill_n(best, 16, double(radius * radius));
      Cell lo = cell({x + .5 - radius, y + .5 - radius}, 16),
           hi = cell({x + 15.5 + radius, y + .5 + radius}, 16);
      for (int cy = lo.second - 1; cy <= hi.second + 1; ++cy)
        for (int cx = lo.first - 1; cx <= hi.first + 1; ++cx) {
          auto it = search.find({cx, cy});
          if (it == search.end()) continue;
          for (int index : it->second) {
            auto [id, i] = samples[index];
            const auto& line = lines[id];
            Point a = line.points[i - 1], b = line.points[i], v = b - a;
            if (y + .5 < std::min(a.y, b.y) - radius ||
                y + .5 > std::max(a.y, b.y) + radius)
              continue;
            int begin = std::max(
                0, int(std::ceil(std::min(a.x, b.x) - radius - x - .5)));
            int end = std::min(
                15, int(std::floor(std::max(a.x, b.x) + radius - x - .5)));
            if (begin > end) continue;
            double vv = dot(v, v);
            for (int lane = begin; lane <= end; ++lane) {
              unsigned bit = 1u << lane;
              if (!(wanted & bit)) continue;
              Point p{x + lane + .5, y + .5};
              double t = std::clamp(dot(p - a, v) / vv, 0., 1.);
              Point delta = p - (a + v * t);
              double d = dot(delta, delta);
              double pos = line.length[i - 1] +
                           t * (line.length[i] - line.length[i - 1]);
              if (d < best[lane]) {
                best[lane] = d;
                hits[lane] = {id, pos};
                ambiguous &= ~bit;
              } else if (d == best[lane] && hits[lane].line >= 0 &&
                         (hits[lane].line != id || hits[lane].position != pos))
                ambiguous |= bit;
            }
          }
        }
      for (int i = 0; i < 16; ++i) {
        if (ambiguous & (1u << i)) hits[i] = hit({x + i + .5, y + .5}, radius);
        if (hits[i].line >= 0) wanted &= ~(1u << i);
      }
    }
  }
  Range whole(int i) const { return {i, 0, lines[i].length.back()}; }
  // Shortest connected interval between projected endpoints, including cycles.
  std::vector<Range> between(Hit a, Hit b) const {
    if (a.line < 0 || b.line < 0)
      return {};
    auto& start = lines[a.line];
    auto& end = lines[b.line];
    double limit = a.line == b.line ? std::abs(a.position - b.position)
                                    : std::numeric_limits<double>::infinity();
    if (a.line == b.line &&
        limit <= std::min(a.position, start.length.back() - a.position) +
                     std::min(b.position, end.length.back() - b.position))
      return {{a.line, a.position, b.position}};
    std::vector<Range> result;
    if (a.line == b.line)
      result.push_back({a.line, a.position, b.position});
    struct Step {
      int prev = -1;
      Range span{};
    };
    std::vector<double> distance(nodes.size(),
                                 std::numeric_limits<double>::infinity());
    std::vector<Step> parent(nodes.size());
    using Item = std::pair<double, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
    for (int k : {0, 1}) {
      int n = start.ends[k];
      double t = k ? start.length.back() : 0, d = std::abs(t - a.position);
      if (d < distance[n]) {
        distance[n] = d;
        parent[n] = {-1, {a.line, a.position, t}};
        queue.push({d, n});
      }
    }
    while (!queue.empty()) {
      auto [d, n] = queue.top();
      queue.pop();
      if (d >= limit)
        break;
      if (d != distance[n])
        continue;
      for (int k : {0, 1})
        if (n == end.ends[k]) {
          double t = k ? end.length.back() : 0,
                 cost = d + std::abs(t - b.position);
          if (cost < limit) {
            limit = cost;
            result = {{b.line, t, b.position}};
            for (int v = n; v != -1; v = parent[v].prev)
              result.push_back(parent[v].span);
            std::reverse(result.begin(), result.end());
          }
        }
      for (int id : incident[n]) {
        auto& l = lines[id];
        int k = l.ends[0] == n ? 0 : 1, next = l.ends[1 - k];
        double len = l.length.back();
        if (d + len < distance[next]) {
          distance[next] = d + len;
          parent[next] = {n, {id, k ? len : 0, k ? 0 : len}};
          queue.push({d + len, next});
        }
      }
    }
    return result;
  }
};
}  // namespace inbetween
