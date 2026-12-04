#pragma once
#include <filesystem>

#include "flow.h"

struct Bitmap {
  cv::Mat gray;
  int x = 0, y = 0;
};
Bitmap read_bitmap(const std::filesystem::path& path);
int write_lines(const std::filesystem::path& output, const Bitmap& bmp,
                const Polylines& lines);
