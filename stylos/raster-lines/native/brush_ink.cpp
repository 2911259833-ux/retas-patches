#include <c_api.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <opencv2/imgproc.hpp>

#include "light_lines.h"
#include "worker_gpu.h"

namespace {
using Net = std::unique_ptr<std::remove_pointer_t<ncnn_net_t>,
                            decltype(&ncnn_net_destroy)>;
using Mat = std::unique_ptr<std::remove_pointer_t<ncnn_mat_t>,
                            decltype(&ncnn_mat_destroy)>;
using Extractor = std::unique_ptr<std::remove_pointer_t<ncnn_extractor_t>,
                                  decltype(&ncnn_extractor_destroy)>;
uint8_t probability(float value) {
  return cv::saturate_cast<uint8_t>(255.f / (1.f + std::exp(-value)));
}
// Paper grain can activate the learned head even on blank yellow scans. A
// thin stroke leaves a local ridge in at least one colour channel. Opening
// and closing admit both a light line on dark paint and the reverse.
cv::Mat ridge_contrast(const cv::Mat& rgb) {
  cv::Mat strongest(rgb.size(), CV_8UC1, cv::Scalar(0));
  auto box = cv::getStructuringElement(cv::MORPH_RECT, {9, 9});
  cv::Mat channel, smooth, envelope, residual;
  for (int k = 0; k < 3; ++k) {
    cv::extractChannel(rgb, channel, k);
    cv::GaussianBlur(channel, smooth, {5, 5}, .7);
    for (int op : {cv::MORPH_OPEN, cv::MORPH_CLOSE}) {
      cv::morphologyEx(smooth, envelope, op, box);
      cv::absdiff(smooth, envelope, residual);
      cv::max(strongest, residual, strongest);
    }
  }
  return strongest;
}
}  // namespace
// RGB pixels use document order. The two returned byte planes contain paper
// brightness (white background) and junction confidence respectively.
void brush_ink(Bitmap& bitmap, cv::Mat& crossings,
               const std::filesystem::path& root, int threads, bool gpu) {
  WorkerGpu device{gpu};
  Net net(ncnn_net_create(), ncnn_net_destroy);
  auto opt = ncnn_net_get_option(net.get());
  ncnn_option_set_num_threads(opt, threads);
  ncnn_option_set_use_vulkan_compute(opt, gpu);
  ncnn_option_set_use_fp16_packed(opt, gpu);
  ncnn_option_set_use_fp16_storage(opt, gpu);
  const bool half_math = worker_fp16_arithmetic(gpu);
  ncnn_option_set_use_fp16_arithmetic(opt, half_math);
#ifdef _WIN32
  auto load_param = ncnn_net_load_param_w;
  auto load_model = ncnn_net_load_model_w;
#else
  auto load_param = ncnn_net_load_param;
  auto load_model = ncnn_net_load_model;
#endif
  if (load_param(net.get(), (root / "brush.param").c_str()) ||
      load_model(net.get(), (root / "brush.bin").c_str()))
    throw std::runtime_error("Cannot load Stylos brush model");
  if (gpu && !(ncnn_option_get_use_vulkan_compute(opt) &&
               ncnn_option_get_use_fp16_storage(opt) &&
               (!half_math || ncnn_option_get_use_fp16_arithmetic(opt))))
    throw std::runtime_error("Vulkan FP16 unavailable");
  const auto& rgb = bitmap.rgb;
  cv::Mat gray(rgb.size(), CV_8UC1, cv::Scalar(255));
  cv::Mat joints(rgb.size(), CV_8UC1, cv::Scalar(0));
  constexpr int tile = 256,
                halo = 18;  // Even origins keep the stride-two lattice aligned.
  int active = 0;
  for (int y = 0; y < rgb.rows; y += tile)
    for (int x = 0; x < rgb.cols; x += tile) {
      const int left = std::max(0, x - halo), top = std::max(0, y - halo);
      int w = std::min(rgb.cols, x + tile + halo) - left,
          h = std::min(rgb.rows, y + tile + halo) - top;
      auto roi = rgb(cv::Rect(left, top, w, h));
      auto first = roi.at<cv::Vec3b>(0, 0);
      bool flat = true;
      for (int j = 0; j < h && flat; ++j) {
        auto row = roi.ptr<cv::Vec3b>(j);
        flat = std::all_of(row, row + w,
                           [&](cv::Vec3b pixel) { return pixel == first; });
      }
      if (flat)
        continue;
      ++active;
      int padded_w = (w + 1) & ~1, padded_h = (h + 1) & ~1;
      Mat in(ncnn_mat_create_3d(padded_w, padded_h, 3, nullptr),
             ncnn_mat_destroy);
      if (!in || !ncnn_mat_get_data(in.get()))
        throw std::bad_alloc();
      for (int k = 0; k < 3; ++k) {
        auto channel =
            static_cast<float*>(ncnn_mat_get_channel_data(in.get(), k));
        std::fill_n(channel, padded_w * padded_h, 0.f);
        for (int j = 0; j < h; ++j) {
          auto src = roi.ptr<cv::Vec3b>(j);
          for (int i = 0; i < w; ++i)
            channel[j * padded_w + i] = (255 - src[i][k]) / 255.f;
        }
      }
      Extractor ex(ncnn_extractor_create(net.get()), ncnn_extractor_destroy);
      ncnn_mat_t raw = nullptr;
      int status = ncnn_extractor_input(ex.get(), "rgb", in.get());
      if (!status)
        status = ncnn_extractor_extract(ex.get(), "logits", &raw);
      Mat out(raw, ncnn_mat_destroy);
      if (status || !out || ncnn_mat_get_w(raw) != padded_w ||
          ncnn_mat_get_h(raw) != padded_h || ncnn_mat_get_c(raw) != 2 ||
          ncnn_mat_get_elempack(raw) != 1 || ncnn_mat_get_elemsize(raw) != 4)
        throw std::runtime_error("Invalid brush model output");
      auto ink = static_cast<const float*>(ncnn_mat_get_channel_data(raw, 0));
      auto joint = static_cast<const float*>(ncnn_mat_get_channel_data(raw, 1));
      const auto contrast = ridge_contrast(roi);
      for (int j = y; j < std::min(y + tile, rgb.rows); ++j)
        for (int i = x; i < std::min(x + tile, rgb.cols); ++i) {
          int q = (j - top) * padded_w + i - left;
          auto ridge = contrast.ptr<uint8_t>(j - top)[i - left];
          uint8_t coverage = probability(ink[q]);
          if (ridge < 8)
            coverage = 0;
          else if (ridge < 15)
            coverage = std::min<uint8_t>(coverage, 120);
          gray.ptr<uint8_t>(j)[i] = 255 - coverage;
          joints.ptr<uint8_t>(j)[i] = probability(joint[q]);
        }
    }
  if (std::getenv("STYLOS_FAST_PROFILE"))
    std::cerr << "brush tiles " << active << " using "
              << worker_precision(gpu) << "\n";
  bitmap.gray = std::move(gray);
  crossings = std::move(joints);
}
