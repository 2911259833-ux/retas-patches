// Headless adaptation of the PolyVector Flow curve evolution (see THIRD-PARTY.txt).
#include "field_methods.inc"
#include <map>

namespace {
using Point = Eigen::Vector2d;
using Complex = std::complex<double>;
using Matrix = Eigen::SparseMatrix<Complex>;

struct GaussianGroup {
  Point origin, step_direction;
  double sigma2, cutoff2, step_length;
  int steps;
};

class StrokeGaussians {
  std::vector<GaussianGroup> groups;
  std::map<std::pair<int, int>, std::vector<size_t>> cells;
  bool indexed = false;

  static int cell(double v) { return int(std::floor(v / 8)); }

public:
  bool valid = true;
  StrokeGaussians(const MyPolyline& stroke, const std::vector<vertex_descriptor>& chain,
                  const G& graph) {
    indexed = stroke.size() > 16;
    for (size_t i = 0; i < stroke.size(); ++i) {
      double sigma = graph[chain[i]].solvedWidth / 6;
      if (!(sigma > 0) || !std::isfinite(sigma)) { valid = false; return; }
      GaussianGroup group{stroke[i], Point::Zero(), sigma * sigma, 16 * sigma * sigma, 0, 1};
      if (i + 1 < stroke.size()) {
        Point delta = stroke[i+1] - stroke[i];
        double length = delta.norm();
        if (length > sigma) {
          double steps = std::ceil(length / sigma);
          if (steps > INT_MAX) { valid = false; return; }
          group.steps = int(steps);
          group.step_length = length / steps;
          group.step_direction = delta / length;
        }
      }
      groups.push_back(group);
      if (sigma > 8) indexed = false;
    }
    if (!indexed) return;
    // Preserve the reference summation order in every bucket. All intermediate
    // samples in a group share the reference cutoff at its original vertex.
    for (size_t i = 0; i < groups.size(); ++i) {
      const auto& g = groups[i];
      double radius = std::sqrt(g.cutoff2) + 1.e-8;
      for (int y = cell(g.origin.y()-radius); y <= cell(g.origin.y()+radius); ++y)
        for (int x = cell(g.origin.x()-radius); x <= cell(g.origin.x()+radius); ++x)
          cells[{x,y}].push_back(i);
    }
  }

  Point gradient(Point p) const {
    double sum = 0;
    Point derivative = Point::Zero();
    auto visit = [&](const GaussianGroup& g) {
      if ((p - g.origin).squaredNorm() > g.cutoff2) return;
      double denominator = 2 * g.sigma2;
      for (int j = 0; j < g.steps; ++j) {
        Point center = g.origin;
        if (j) center += (j * g.step_length) * g.step_direction;
        Point d = p - center;
        double value = std::exp(-d.squaredNorm() / denominator);
        sum += value;
        if (sum >= 1) return;
        for (int k = 0; k < 2; ++k)
          derivative[k] += (-1.0 / denominator) * (2 * d[k]) * value;
      }
    };
    if (indexed) {
      auto it = cells.find({cell(p.x()), cell(p.y())});
      if (it != cells.end())
        for (size_t i : it->second) {
          visit(groups[i]);
          if (sum >= 1) return Point::Zero();
        }
    } else {
      for (const auto& g : groups) {
        visit(g);
        if (sum >= 1) return Point::Zero();
      }
    }
    return sum > 0 ? derivative : Point::Zero().eval();
  }
};
}  // namespace

std::vector<MyPolyline> FrameFieldFlow::flow(const MyPolyline& initial,
    std::vector<double> dist, const int iterations, std::vector<vertex_descriptor> chain) {
  if (initial.size() <= 2) return {initial};
  MyPolyline curve = resample(initial, int(dist.size()));
  const int n = int(curve.size());
  const double mean_length = total_edge_length(curve) / (n - 1);
  StrokeGaussians attraction(initial, chain, reebGraph);
  MyPolyline next(n), mid(n), tangent(n), normal(n);
  std::vector<Eigen::Vector2cd> dg_dn(n), dg_dx(n);
  std::vector<double> q(n), time_factor(n);
  for (int j = 0; j < n; ++j) {
    double distance_weight = dist[j] < 15 ? 2 : std::max(.1, 30 / dist[j]);
    time_factor[j] = 1.0 / (2 * alpha * distance_weight);
  }
  Eigen::VectorXcd x(n), g(n), force(n), rhs(n-2), solution(n-2);
  Matrix matrix(n-2,n-2);
  // Each interior point couples only to itself and its two neighbors.
  // Create the column-major tridiagonal structure once for all iterations.
  for (int col = 0; col < n-2; ++col) {
    matrix.startVec(col);
    for (int row = std::max(0,col-1); row <= std::min(n-3,col+1); ++row)
      matrix.insertBack(row,col) = 1.;
  }
  matrix.finalize();
  Eigen::SparseLU<Matrix> solver;
  solver.analyzePattern(matrix);
  for (int step = 0; step < iterations; ++step) {
    bool resampled = max_edge_length(curve) > 2.0 * mean_length;
    if (resampled) curve = resample(curve,n);
    mid[0] = curve[0];
    for (int j = 1; j < n; ++j) {
      mid[j] = .5 * (curve[j] + curve[j-1]);
      tangent[j] = curve[j] - curve[j-1];
    }
    tangent[0] = tangent[1];
    for (int j = 0; j < n; ++j) {
      q[j] = std::sqrt(tangent[j].squaredNorm() + lengthRegularizer);
      normal[j] = Point(-tangent[j].y(), tangent[j].x()) / q[j];
      x[j] = Complex(curve[j].x(), -curve[j].y());
    }
    const auto energy = f(normal, mid, dg_dn, dg_dx);
    for (int j = 0; j < n; ++j) {
      dg_dx[j].real() -= attraction.valid ? attraction.gradient(mid[j]) :
          d_sum_gaussian_at_pt_wr2pt(mid[j],initial,chain);
      if (j == n-1) dg_dx[j].setZero();
      Complex tau(tangent[j].x(), -tangent[j].y());
      Complex gamma = dg_dn[j].x() - Complex(0,1) * dg_dn[j].y();
      g[j] = energy[j] + Complex(0,1) * (std::conj(tau)*gamma/q[j]).real() + wReg;
      force[j] = dg_dx[j].dot(normal[j]);
    }
    for (int j = 1; j < n-1; ++j) {
      Complex left = -g[j]/q[j] + Complex(0,.5)*force[j];
      Complex right = -g[j+1]/q[j+1] - Complex(0,.5)*force[j+1];
      matrix.coeffRef(j-1,j-1) = time_factor[j]*(q[j]+q[j+1]) + g[j]/q[j] +
          g[j+1]/q[j+1] - Complex(0,.5)*force[j] + Complex(0,.5)*force[j+1];
      rhs[j-1] = time_factor[j]*x[j]*(q[j]+q[j+1]);
      if (j > 1) matrix.coeffRef(j-1,j-2) = left;
      else rhs[j-1] -= x[0]*left;
      if (j < n-2) matrix.coeffRef(j-1,j) = right;
      else rhs[j-1] -= x[n-1]*right;
    }
    solver.factorize(matrix);
    if (solver.info() != Eigen::Success) throw std::runtime_error("Curve factorization failed");
    solution = solver.solve(rhs);
    next.front() = initial.front();
    next.back() = initial.back();
    for (int j = 1; j < n-1; ++j) next[j] = Point(solution[j-1].real(),-solution[j-1].imag());
    // An exact fixed point will repeat every remaining deterministic step.
    if (!resampled && next == curve) break;
    curve.swap(next);
  }
  return {std::move(curve)};
}
