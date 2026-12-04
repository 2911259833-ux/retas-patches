#pragma once
#include "geometry.hpp"
namespace inbetween {
class Selection {
  const Graph& graph;
  Hit first, last, anchor;
  bool dragging = false, drawing = false, moved = false, initial_toggle = false;
  Point down{}, previous{};
  int expanded = -1;
  double direction = 0;
  std::vector<Range> pending;
  void append(Range r) {
    if (r.first == r.last)
      return;
    if (!pending.empty() && pending.back().line == r.line) {
      auto& old = pending.back();
      if (old.first == r.first && old.last == r.last)
        return;
      if (std::abs(old.last - r.first) < 1e-7 &&
          (r.last - r.first) * (old.last - old.first) >= 0) {
        old.last = r.last;
        return;
      }
      if (old.first == 0 && old.last == graph.lines[r.line].length.back())
        return;
    }
    pending.push_back(r);
  }
  void visit(Hit h, bool whole) {
    if (h.line < 0)
      return;
    if (last.line >= 0) {
      for (auto r : graph.between(last, h)) {
        if (r.first == r.last)
          continue;
        direction = r.last - r.first;
        if (whole)
          append(graph.whole(r.line));
        else if (expanded == r.line && !pending.empty() &&
                 pending.back().line == r.line) {
          // Release within the last expanded segment: keep its entry
          // end and resume precision control at the pen tip.
          pending.pop_back();
          append({r.line, direction > 0 ? 0 : graph.lines[r.line].length.back(),
                  r.last});
          expanded = -1;
        } else
          append(r);
      }
    }
    if (whole) {
      append(graph.whole(h.line));
      expanded = h.line;
    } else if (expanded != h.line)
      expanded = -1;
    last = h;
  }

 public:
  std::vector<Range> saved;
  bool inverted = false;
  explicit Selection(const Graph& graph) : graph(graph) {}
  auto& visible() const { return dragging && moved ? pending : saved; }
  Hit endpoint() const { return anchor; }
  void begin(Point p, double radius, bool toggle, bool draw) {
    drawing = draw;
    expanded = -1;
    direction = 0;
    first = last = graph.hit(p, radius);
    down = previous = p;
    dragging = true;
    moved = false;
    initial_toggle = toggle;
    pending.clear();
  }
  void motion(Point p, double radius, bool toggle, double threshold) {
    if (!dragging || !drawing)
      return;
    if (!moved && norm(p - down) < threshold)
      return;
    if (!moved) {
      moved = true;
      anchor = {};
      visit(first, inverted != initial_toggle);
    }
    // Sample long coalesced packets so narrow intermediate branches are
    // retained.
    int steps = std::clamp(
        int(std::ceil(norm(p - previous) / std::max(.5, radius * .5))), 1,
        2048);
    for (int i = 1; i <= steps; ++i)
      visit(graph.hit(previous + (p - previous) * (double(i) / steps), radius,
                      last.line),
            inverted != toggle);
    previous = p;
  }
  bool finish(Point p, double radius, bool toggle, double threshold) {
    if (!dragging)
      return false;
    motion(p, radius, toggle, threshold);
    dragging = false;
    if (moved) {
      saved = pending;
      return true;
    }
    if (drawing) {
      if (first.line < 0 || inverted == toggle)
        return false;
      anchor = {};
      saved = {graph.whole(first.line)};
      return true;
    }
    auto h = first;  // Point selection stays anchored to the pen-down hit.
    if (h.line < 0) {
      anchor = {};
      saved.clear();
      return true;
    }
    if (inverted == toggle) {
      anchor = {};
      saved = {graph.whole(h.line)};
      return true;
    }
    if (anchor.line < 0) {
      anchor = h;
      return false;
    }
    auto result = graph.between(anchor, h);
    if (result.empty()) {
      anchor = h;
      return false;
    }
    saved = std::move(result);
    anchor = {};
    return true;
  }
  void cancel() {
    dragging = moved = false;
    pending.clear();
    anchor = {};
  }
  std::vector<Path> paths() const {
    // Unite repeated visits to one segment. Join touching ends in gesture
    // order, reversing a segment when the pen traversed it backwards.
    std::map<int, std::vector<std::pair<double, double>>> spans;
    std::vector<int> order;
    for (auto r : saved) {
      if (!spans.count(r.line))
        order.push_back(r.line);
      spans[r.line].push_back(std::minmax(r.first, r.last));
    }
    std::vector<Path> out;
    for (int id : order) {
      auto& ranges = spans[id];
      std::sort(ranges.begin(), ranges.end());
      for (size_t i = 0; i < ranges.size();) {
        auto [a, b] = ranges[i++];
        while (i < ranges.size() && ranges[i].first <= b + 1e-8)
          b = std::max(b, ranges[i++].second);
        if (a == b)
          continue;
        auto p = graph.lines[id].slice(a, b);
        if (!out.empty()) {
          auto& prev = out.back();
          if (norm(prev.back() - p.back()) < 1e-6)
            std::reverse(p.begin(), p.end());
          if (norm(prev.front() - p.front()) < 1e-6 ||
              norm(prev.front() - p.back()) < 1e-6) {
            if (norm(prev.back() - p.front()) >= 1e-6)
              std::reverse(prev.begin(), prev.end());
            if (norm(prev.back() - p.back()) < 1e-6)
              std::reverse(p.begin(), p.end());
          }
          if (norm(prev.back() - p.front()) < 1e-6) {
            prev.insert(prev.end(), p.begin() + 1, p.end());
            continue;
          }
        }
        out.push_back(std::move(p));
      }
    }
    return out;
  }
};
}  // namespace inbetween
