#include <map>
#include <queue>
#include <set>

#include "distanceGraph.h"

// Distance from each polyline vertex to the nearest endpoint or junction.
// Use the graph's dense vertex descriptors. Cluster IDs can outlive
// contraction.
std::vector<std::vector<double>> computeGraphDistancesPerPoly(
    const G& graph, std::vector<MyPolyline> curves,
    const std::vector<std::vector<vertex_descriptor>>& chains) {
  using Position = std::pair<double, double>;
  std::map<Position, unsigned> visits;
  for (const auto& curve : curves) {
    std::set<Position> distinct;
    for (auto p : curve)
      distinct.emplace(p.x(), p.y());
    for (auto p : distinct)
      ++visits[p];
  }
  size_t count = boost::num_vertices(graph);
  std::vector<double> dist(count, std::numeric_limits<double>::infinity());
  using Item = std::pair<double, size_t>;
  std::priority_queue<Item, std::vector<Item>, std::greater<Item>> queue;
  auto source = [&](size_t i) {
    if (i >= count)
      throw std::runtime_error("Invalid vertex");
    if (dist[i] != 0) {
      dist[i] = 0;
      queue.emplace(0, i);
    }
  };
  for (size_t i = 0; i < count; ++i) {
    auto p = graph[i].location;
    if (boost::degree(i, graph) >= 3 && visits[{p.x(), p.y()}] >= 2)
      source(i);
  }
  for (auto& chain : chains)
    if (!chain.empty()) {
      source(chain.front());
      source(chain.back());
    }
  if (queue.empty())
    std::fill(dist.begin(), dist.end(), .1);
  while (!queue.empty()) {
    auto [d, i] = queue.top();
    queue.pop();
    if (d != dist[i])
      continue;
    auto [it, end] = boost::out_edges(i, graph);
    for (; it != end; ++it) {
      size_t n = boost::target(*it, graph);
      double next = d + graph[*it].weight;
      if (next < dist[n]) {
        dist[n] = next;
        queue.emplace(next, n);
      }
    }
  }
  std::map<Position, double> by_position;
  for (size_t i = 0; i < count; ++i) {
    auto p = graph[i].location;
    auto [it, inserted] = by_position.emplace(Position{p.x(), p.y()}, dist[i]);
    if (!inserted)
      it->second = std::min(it->second, dist[i]);
  }
  std::vector<std::vector<double>> result;
  for (auto& curve : curves) {
    auto& out = result.emplace_back();
    out.reserve(curve.size());
    for (auto p : curve)
      out.push_back(by_position.at({p.x(), p.y()}));
  }
  return result;
}
