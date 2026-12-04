#pragma once
#include "graph_typedefs.h"

std::vector<std::set<std::pair<int, int>>> nearby_active_points(
    const G& graph, const std::vector<cv::Point2d>& points, const cv::Mat& mask,
    int count, const std::vector<int>& component, const std::array<Eigen::MatrixXcd, 2>& roots);
void fit_component_widths(G& graph);
std::vector<edge_descriptor> contract_unit_weight_loops(
    G& graph, const cv::Mat& mask, const std::vector<MyPolyline>& traces);
