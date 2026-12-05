#pragma once
#include <Eigen/Core>
#include <opencv2/core.hpp>

#include <filesystem>
#include <vector>

using Polylines = std::vector<std::vector<Eigen::Vector2d>>;

struct Bitmap {
  cv::Mat gray;
  int x = 0, y = 0;
  cv::Mat rgb;
};
Bitmap read_bitmap(const std::filesystem::path& path, bool keep_rgb = false);
int write_lines(const std::filesystem::path& output, const Bitmap& bmp,
                const Polylines& lines);
