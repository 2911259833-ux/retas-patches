#pragma once
#include "bitmap.h"

void gaussian_curves(Polylines& lines, const Bitmap& bitmap,
                     const std::filesystem::path& splats);

void brush_ink(Bitmap&, cv::Mat& crossings, const std::filesystem::path& root, int threads, bool gpu);

void reconstruct_topology(Polylines&, const Bitmap&, const cv::Mat& heat,
    const std::filesystem::path& root,const std::filesystem::path& report,bool features,int threads=1,bool gpu=false);
