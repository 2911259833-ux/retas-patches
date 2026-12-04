// Headless PolyVector Flow pipeline from polyvec 0.1.0. See THIRD-PARTY.txt.
// Build the reference algorithm in its own process; GUI and file-based main
// are unused. The standalone worker supplies keypoints and the layer pixels.
#include "flow.h"
#include <exception>

#include <QtCore/QCoreApplication>
static PolyvecHeadlessApp a;
#include "flow_helpers.inc"
#include "components.h"

// FrameFieldFlow owns its constructor argument. Its attraction term only
// reads solvedWidth by vertex descriptor; the traced clusters may be huge.
static G width_snapshot(const G& graph) {
  G widths(boost::num_vertices(graph));
  for (size_t v = 0; v < boost::num_vertices(graph); ++v)
    widths[v].solvedWidth = graph[v].solvedWidth;
  return widths;
}

Polylines vectorize_flow(const FlowInputs& in) {
  using namespace cv;

  std::vector<cv::Point2d> pts = in.pts;
  std::vector<int> pts_types = in.pts_types;
  int flowIterations = in.flowIterations;

  // main(): imread(FILE, IMREAD_COLOR) + cvtColor(BGR2GRAY) == the gray image.
  bwImg = Scalar(255) - in.gray;
  m = bwImg.rows;
  n = bwImg.cols;  // m: height, n: width

  // fill in the mask
  cv::Mat actualMask;
  threshold(bwImg, actualMask, BACKGROUND_FOREGROUND_THRESHOLD, 255,
            THRESH_BINARY);

  for (int i = 0; i < 3; ++i)
    repairMask(actualMask);

  origMask = actualMask;

  calculateGradient();
  calculateWeight();
  int nnz = 0;
  auto indices = calculateIndices(origMask, nnz);

  std::cout << "Optimizing...";
  Eigen::VectorXcd X = optimizeByLinearSolve(
      bwImg, weight, tau, FRAME_FIELD_SMOOTHNESS_WEIGHT, origMask, indices);

  std::cout << "Finding roots.. ";
  auto roots = findRoots(X, origMask);

  auto singularities = findSingularities(roots, X, indices, origMask);
  bool improved;
  int totalNSingularities = 0;
  do {
    int origSingularityCount = singularities.size();

    bool somethingNew = false;
    for (auto s : singularities) {
      if (weight(s[0], s[1]) > 1e-5) {
        somethingNew = true;
        weight(s[0], s[1]) = 0;
        totalNSingularities++;
      }
    }
    if (!somethingNew)
      break;

    X = optimizeByLinearSolve(bwImg, weight, tau, FRAME_FIELD_SMOOTHNESS_WEIGHT,
                              origMask, indices);
    roots = findRoots(X, origMask);
    singularities = findSingularities(roots, X, indices, origMask);

    std::cout << "done (" << origSingularityCount - (int)singularities.size()
              << " singularities removed" << std::endl;
    improved = origSingularityCount - singularities.size() > 0;
  } while (improved);

  // now trace
  std::cout << "Tracing... ";
  std::map<std::array<int, 2>, std::vector<PixelInfo>> pixelInfo;
  std::vector<std::array<bool, 2>> endedWithASingularity;
  auto polys = traceAll(bwImg, actualMask, actualMask, roots, X, indices,
                        pixelInfo, endedWithASingularity);

  auto reebGraph =
      computeAlmostReebGraph(origMask, roots, polys, pixelInfo, singularities,
                             indices, X, endedWithASingularity);
  pixelInfo.clear();
  fit_component_widths(reebGraph);

  contractSingularityBranches(reebGraph);
  simpleThresholds(reebGraph);
  edge_iter eit, eend;
  for (std::tie(eit, eend) = boost::edges(reebGraph); eit != eend; ++eit) {
    reebGraph[*eit].weight = 1;
  }
  contract_unit_weight_loops(reebGraph, origMask, polys);
  polys.clear();

  // (main() reads the keypoints from FILE.pts here; they arrive in `in`.)

  // make sure the edge weights are correct
  for (auto [eit, eend] = boost::edges(reebGraph); eit != eend; ++eit) {
    reebGraph[*eit].weight =
        (reebGraph[eit->m_target].location - reebGraph[eit->m_source].location)
            .norm() +
        1e-9;
  }

  std::map<vertex_descriptor, bool> covered;

  // extend the frame field to the rest of the image
  cv::Mat fullImageMask = cv::Mat::ones(m, n, CV_8U);
  const double dilation_size = 5.0;
  cv::Mat element = getStructuringElement(
      cv::MORPH_ELLIPSE, Size(2 * dilation_size + 1, 2 * dilation_size + 1),
      Point(dilation_size, dilation_size));
  dilate(origMask, fullImageMask, element);

  int newNnz;
  auto newIndices = calculateIndices(fullImageMask, newNnz);
  auto Xextended = optimizeByLinearSolve_holdingSomeFixed(
      bwImg, weight, tau, FRAME_FIELD_SMOOTHNESS_WEIGHT, fullImageMask,
      origMask, newIndices, indices, X);

  Eigen::MatrixXcd c0(m, n), c2(m, n);

  int idx = 0;
  for (int j = 0; j < n; ++j) {
    for (int i = 0; i < m; ++i) {
      if (fullImageMask.at<uchar>(i, j) != 0) {
        c0(i, j) = Xextended(idx);
        c2(i, j) = Xextended(idx + newNnz);
        idx++;
      } else {
        c0(i, j) = 0;
        c2(i, j) = 0;
      }
    }
  }

  Xextended.resize(0);
  newIndices.resize(0, 0);
  X.resize(0);
  indices.resize(0, 0);

  // set to true if you want to scale the framefield outside the original mask
  bool scale_ff = true;
  if (scale_ff) {
    Mat inverse_origMask;
    Mat dist;
    cv::bitwise_not(origMask, inverse_origMask);
    cv::distanceTransform(inverse_origMask, dist, DIST_L1, 3, CV_8U);
    for (int j = 0; j < n; ++j) {
      for (int i = 0; i < m; ++i) {
        if ((fullImageMask.at<uchar>(i, j) != 0) &&
            (origMask.at<uchar>(i, j) == 0)) {
          c0(i, j) = c0(i, j) * 2.0 * static_cast<double>(dist.at<uchar>(i, j));
          c2(i, j) = c2(i, j) * 2.0 * static_cast<double>(dist.at<uchar>(i, j));
        }
      }
    }
  }

  fullImageMask.release();
  FrameFieldFlow fff(c0, c2, width_snapshot(reebGraph));
  std::vector<cv::Point2d> newlyAddedIntersections;
  std::vector<std::vector<vertex_descriptor>> finalchains, allowedChains;
  std::map<int, int> keypointToValenceMap;
  std::vector<std::pair<int, int>> allowedChainToLabeledPointPair;

  std::vector<MyPolyline>
      initialPolys;  // rough polylines extracted from the graph
  initialPolys =
      optimizeTopology(reebGraph, pts, bwImg, origMask, covered, fff, roots,
                       newlyAddedIntersections, finalchains, allowedChains,
                       keypointToValenceMap, allowedChainToLabeledPointPair);
  auto distPerVertex =
      computeGraphDistancesPerPoly(reebGraph, initialPolys, allowedChains);

  for (size_t i = 0; i < pts.size(); ++i) {
    std::cout << "Labeled point " << i << " has type " << pts_types[i]
              << "; computed valence is " << keypointToValenceMap[i] << "\n";
  }

  // now run flow on them
  std::vector<MyPolyline> smoothedCurves(
      initialPolys.size());  // initialPolys after polyvector smoothing

  std::cout << "Starting FLOW in parallel with " << flowIterations
            << " iterations" << std::endl;
  FrameFieldFlow smoothing_field(c0, c2, width_snapshot(reebGraph));
  std::exception_ptr smoothing_error;
#pragma omp parallel for schedule(dynamic, 1)
  for (int i = 0; i < initialPolys.size(); ++i) {
    try {
      MyPolyline pp;
      pp.reserve(initialPolys[i].size());
      for (auto point : initialPolys[i])
        pp.emplace_back(point.y(), point.x());
      auto result = smoothing_field.flow(pp, distPerVertex[i], flowIterations, finalchains[i]);
      smoothedCurves[i] = std::move(result.back());
    } catch (...) {
#pragma omp critical
      {
        if (!smoothing_error) smoothing_error = std::current_exception();
      }
    }
  }
  if (smoothing_error) std::rethrow_exception(smoothing_error);
  std::cout << "Done parallel flow \n";

  for (int i = 0; i < smoothedCurves.size(); ++i)
    for (int j = 0; j < smoothedCurves[i].size(); ++j)
      smoothedCurves[i][j] =
          Eigen::Vector2d(smoothedCurves[i][j].y(), smoothedCurves[i][j].x());

  contractAllButChainEnds(reebGraph, allowedChains);

  std::map<std::pair<int, int>, std::vector<size_t>> pixelToChainCoveringMap =
      buildPixelToChainsCoveringMap(reebGraph, allowedChains, origMask);
  std::vector<bool> selection;

  std::vector<MyPolyline> selectedPolys;  // smooth polylines selected
  selectedPolys =
      selectBestPolylines(reebGraph, smoothedCurves, initialPolys, finalchains,
                          fff, allowedChainToLabeledPointPair, pts_types,
                          pixelToChainCoveringMap, selection);

  // main() goes on to chop/simplify a copy of these (finalCurves) but writes
  // selectedPolys to OUT.svg; return what it writes.
  return selectedPolys;
}
