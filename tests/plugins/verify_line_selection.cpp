#include <cassert>

#include "../../stylos/line-selection/gesture.hpp"
using namespace inbetween;
static double length(const Selection& s) {
  double n = 0;
  for (const auto& p : s.paths())
    for (size_t i = 1; i < p.size(); ++i)
      n += norm(p[i] - p[i - 1]);
  return n;
}
int main() {
  Graph graph(
      {{{0, 0}, {10, 0}}, {{10.1, 0}, {20, 0}, {20, 10}}, {{15, -5}, {15, 5}}});
  assert(graph.lines.size() == 5);
  auto a = graph.hit({3, .5}, 2), b = graph.hit({14, -.3}, 1),
       c = graph.hit({19, 0}, .5);
  assert(a.line == b.line && a.line != c.line);
  Selection s(graph);
  s.begin({3, 0}, 1, false, false);
  assert(s.finish({3, 0}, 1, false, 2));
  assert(std::abs(length(s) - 15) < .01);
  s.begin({3, 0}, 1, true, false);
  assert(!s.finish({3, 0}, 1, true, 2));
  s.begin({18, 0}, 1, true, false);
  assert(s.finish({18, 0}, 1, true, 2));
  assert(s.paths().size() == 1 && std::abs(length(s) - 15) < .01);
  s.begin({3, 0}, 1, false, true);
  s.motion({10, 0}, 1, false, 2);
  s.finish({19, 0}, 1, false, 2);
  assert(std::abs(length(s) - 16) < .01);
  s.begin({3, 0}, 1, false, true);
  s.motion({8, 0}, 1, false, 2);
  s.motion({17, 0}, 1, true, 2);
  s.finish({19, 0}, 1, false, 2);
  assert(std::abs(length(s) - 19) < .01);
  s.inverted = true;
  s.begin({2, 0}, 1, false, false);
  assert(!s.finish({2, 0}, 1, false, 2));
  s.cancel();
  s.begin({3, 0}, 1, true, false);
  s.finish({3, 0}, 1, true, 2);
  assert(std::abs(length(s) - 15) < .01);
  s.inverted = false;
  s.begin({3, 0}, 1, false, false);
  s.motion({19, 0}, 1, false, 2);
  s.finish({19, 0}, 1, false, 2);
  assert(std::abs(length(s) - 15) < .01); // Moving in point mode keeps the initial hit.
  Path ink;
  for (int i = 0; i <= 400; ++i)
    ink.push_back({i * .25, (i % 2 ? .14 : -.14) + .001 * i * i / 16});
  Graph freehand({ink, {{50, -10}, {50, 30}}}, true);
  auto head = freehand.hit(ink[15], 1);
  assert(head.line == freehand.hit(ink[190], 1).line);
  assert(head.line != freehand.hit(ink[300], 1).line);
  assert(freehand.lines[head.line].points.size() > 180);
  Graph loop({{{0, 0}, {10, 0}, {10, 10}, {0, 10}, {0, 0}}});
  assert(loop.lines.size() == 4 &&
         loop.between(loop.hit({1, 0}, 1), loop.hit({0, 1}, 1)).size() == 2);
  Graph disjoint({{{0, 0}, {10, 0}}, {{0, 3}, {10, 3}}});
  assert(disjoint.between(disjoint.hit({2, 0}, .5), disjoint.hit({2, 3}, .5))
             .empty());
}
