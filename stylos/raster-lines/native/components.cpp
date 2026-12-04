// Component-local width fits and fundamental cycles for the headless PVF graph.
// The reference equations and loop contractibility test are from PolyVector Flow.
#include "stdafx.h"
#include "components.h"
#include "IsLoopContractible.h"
#include "LSEquationsAndConstraints.h"
#include "WidthSolver.h"

#include <boost/graph/connected_components.hpp>
#include <boost/graph/dijkstra_shortest_paths.hpp>
#include <boost/graph/prim_minimum_spanning_tree.hpp>
#include <numeric>

namespace {
using Vertex = vertex_descriptor;
using EdgeId = edge_descriptor;

std::vector<std::vector<Vertex>> components(const G& graph) {
  std::vector<int> label(boost::num_vertices(graph));
  if (label.empty()) return {};
  std::vector<std::vector<Vertex>> groups(boost::connected_components(graph, label.data()));
  for (Vertex v = 0; v < label.size(); ++v) groups[label[v]].push_back(v);
  return groups;
}
}  // namespace

// This is the read-only, no-graph-distance variant used by optimizeTopology.
// Preserve the per-component, per-root nearest vertex and its mask test.
bool LineLiesInMask(Eigen::Vector2d, Eigen::Vector2d, const cv::Mat&, int);
std::vector<std::set<std::pair<int, int>>> nearby_active_points(
    const G& graph, const std::vector<cv::Point2d>& points, const cv::Mat& mask,
    int count, const std::vector<int>& component, const std::array<Eigen::MatrixXcd, 2>& roots) {
  constexpr double radius = 4.;  // Reference activePointDistanceThreshold in source pixels.
  auto cell = [](double x) { return int(std::floor(x / radius)); };
  std::map<std::pair<int, int>, std::vector<Vertex>> grid;
  for (Vertex v = 0; v < boost::num_vertices(graph); ++v) {
    const auto& p = graph[v].location;
    if (!p.allFinite() || p.x() < -radius || p.y() < -radius ||
        p.x() > mask.cols + radius || p.y() > mask.rows + radius) continue;
    grid[{cell(p.x()), cell(p.y())}].push_back(v);
  }
  std::vector<std::set<std::pair<int, int>>> active(count);
  for (size_t i = 0; i < points.size(); ++i) {
    Eigen::Vector2d xy(points[i].y, points[i].x);
    int row = int(std::round(xy.y())), col = int(std::round(xy.x()));
    auto r0 = _toEig(roots[0](row, col)).normalized();
    auto r1 = _toEig(roots[1](row, col)).normalized();
    if (r0.norm() < 1e-5) { r0 = Eigen::Vector2d(1,0); r1.setZero(); }
    std::map<std::pair<int,int>, std::pair<double,Vertex>> best;
    for (int y = cell(xy.y()-radius); y <= cell(xy.y()+radius); ++y)
      for (int x = cell(xy.x()-radius); x <= cell(xy.x()+radius); ++x) {
        auto bucket = grid.find({x,y});
        if (bucket == grid.end()) continue;
        for (Vertex v : bucket->second) {
          const auto& node = graph[v];
          double d = (node.location - xy).norm();
          if (!(d < radius)) continue;
          int root = std::abs(r0.dot(node.root)) > std::abs(r1.dot(node.root)) ? 0 : 1;
          auto key = std::make_pair(component[v], root);
          auto candidate = std::make_pair(d, v);
          auto old = best.find(key);
          // Equal distances follow the reference's ascending vertex traversal.
          if (old != best.end() && !(candidate < old->second)) continue;
          if (LineLiesInMask(node.location, xy, mask, 1)) best[key] = candidate;
        }
      }
    for (const auto& [key, nearest] : best)
      active[key.first].emplace(int(i), int(nearest.second));
  }
  return active;
}

void fit_component_widths(G& graph) {
  // On small graphs the setup for the original single solve is cheaper.
  const size_t n = boost::num_vertices(graph);
  if (n < 8192) { if (n) findWidths(graph); return; }
  double bound = 0;
  for (Vertex v = 0; v < n; ++v) bound = std::max(bound, graph[v].width);
  std::vector<int> index(n);
  for (const auto& group : components(graph)) {
    if (group.size() == 1) {
      auto& cluster = graph[group.front()];
      cluster.solvedWidth = std::clamp(cluster.width, -bound, bound);
      continue;
    }
    for (size_t i = 0; i < group.size(); ++i) index[group[i]] = int(i);
    LSEquationsAndConstraints fit;
    auto ls = LSEquationsAndConstraints::LeastSquares;
    for (Vertex v : group) {
      fit.addLHS(index[v], -double(boost::degree(v, graph)), ls);
      auto [neighbor, end] = boost::adjacent_vertices(v, graph);
      for (; neighbor != end; ++neighbor) fit.addLHS(index[*neighbor], 1., ls);
      fit.addRHSAndFinishEquation(0., ls);
      fit.addLHS(index[v], 1., ls);
      fit.addRHSAndFinishEquation(graph[v].width, ls);
    }
    // No Laplacian row couples disconnected components. The original box
    // bound is global, so pass the same bound to every independent solve.
    auto widths = fit.solve(int(group.size()), bound);
    for (size_t i = 0; i < group.size(); ++i) graph[group[i]].solvedWidth = widths.at(i);
  }
}

std::vector<EdgeId> contract_unit_weight_loops(G& graph, const cv::Mat& mask,
                                              const std::vector<MyPolyline>& traces) {
  const size_t n = boost::num_vertices(graph);
  std::vector<Vertex> parent(n), scratch(n);
  std::iota(parent.begin(), parent.end(), Vertex(0));
  std::vector<bool> covered(n);
  std::set<EdgeId> tree;
  bool visited_isolate = false;
  for (Vertex root = 0; root < n; ++root) {
    if (covered[root]) continue;
    covered[root] = true;
    if (boost::degree(root, graph) == 0) {
      // Prim on an isolate returns the identity predecessor map. Preserve
      // the reference's treatment of self-loops, without a solve per isolate.
      if (!visited_isolate) {
        visited_isolate = true;
        for (Vertex v = 0; v < n; ++v) {
          auto [edge, exists] = boost::edge(v, v, graph);
          if (exists) { tree.insert(edge); covered[v] = true; }
        }
      }
      continue;
    }
    boost::prim_minimum_spanning_tree(graph, scratch.data(),
        boost::root_vertex(root).weight_map(boost::get(&Edge::weight, graph)));
    for (Vertex v = 0; v < n; ++v) {
      Vertex previous = scratch[v];
      auto [edge, exists] = boost::edge(v, previous, graph);
      if (!exists) continue;
      tree.insert(edge);
      if (previous != v) parent[v] = previous;
      covered[v] = covered[previous] = true;
    }
  }

  std::vector<int> depth(n, -1);
  std::vector<Vertex> forest(n), pending;
  for (Vertex v = 0; v < n; ++v) {
    Vertex p = v;
    while (depth[p] < 0 && p != parent[p]) {
      pending.push_back(p);
      p = parent[p];
    }
    if (depth[p] < 0) { depth[p] = 0; forest[p] = p; }
    for (auto it = pending.rbegin(); it != pending.rend(); ++it) {
      depth[*it] = depth[parent[*it]] + 1;
      forest[*it] = forest[p];
    }
    pending.clear();
  }
  auto [first, last] = boost::edges(graph);
  for (auto it = first; it != last; ++it)
    if (!tree.count(*it)) graph[*it].weight = 1e10;
  std::vector<std::vector<EdgeId>> loops;
  for (auto it = first; it != last; ++it) {
    if (tree.count(*it)) continue;
    Vertex a = boost::target(*it, graph), b = boost::source(*it, graph);
    std::vector<EdgeId> loop, suffix;
    if (forest[a] == forest[b]) {
      // The worker sets tree weights to one. The unique tree path is
      // strictly shorter than any route using a 1e10 non-tree edge.
      while (a != b) {
        if (depth[a] >= depth[b]) {
          loop.push_back(boost::edge(a, parent[a], graph).first);
          a = parent[a];
        } else {
          suffix.push_back(boost::edge(parent[b], b, graph).first);
          b = parent[b];
        }
      }
      loop.insert(loop.end(), suffix.rbegin(), suffix.rend());
    } else {
      // Self-loop-only coverage in the original forest can leave a component
      // without a rooted tree. Use the original shortest-path rule there.
      boost::dijkstra_shortest_paths(graph, b, boost::predecessor_map(scratch.data())
          .weight_map(boost::get(&Edge::weight, graph)));
      while (a != b) {
        loop.push_back(boost::edge(a, scratch[a], graph).first);
        a = scratch[a];
      }
    }
    loop.push_back(*it);
    std::vector<cv::Point2f> outline;
    if (isLoopContractible(loop, mask, graph, traces, outline)) loops.push_back(std::move(loop));
  }
  auto removed = contract_edges(loops, graph);
  return {removed.begin(), removed.end()};
}
