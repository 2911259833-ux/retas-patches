#pragma once
#include <Eigen/Core>
#include <opencv2/core.hpp>
#include <vector>
struct FlowInputs {
  cv::Mat gray;
  std::vector<cv::Point2d> pts;  // row, column
  std::vector<int> pts_types;    // 1 endpoint, 3 junction, 5 corner
  int flowIterations = 1500;
};
using Polylines = std::vector<std::vector<Eigen::Vector2d>>;
Polylines vectorize_flow(const FlowInputs& input);
