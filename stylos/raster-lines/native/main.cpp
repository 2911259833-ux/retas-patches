#define WIN32_LEAN_AND_MEAN
#include <c_api.h>
#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <opencv2/imgproc.hpp>

#include "flow.h"
#ifdef _OPENMP
#include <omp.h>
#endif
namespace fs = std::filesystem;
namespace {
struct Bitmap {
  cv::Mat gray;
  int x = 0, y = 0;
};
Bitmap read_bitmap(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  BITMAPFILEHEADER file{};
  BITMAPINFOHEADER h{};
  f.read((char*)&file, sizeof(file));
  f.read((char*)&h, sizeof(h));
  if (!f || file.bfType != 0x4d42 || h.biSize < 40 || h.biPlanes != 1 ||
      h.biCompression != BI_RGB || (h.biBitCount != 24 && h.biBitCount != 32) ||
      h.biWidth <= 0 || h.biHeight == LONG_MIN || !h.biHeight ||
      int64_t(h.biWidth) * std::abs(h.biHeight) > 32000000)
    throw std::runtime_error("Unsupported layer BMP");
  int w = h.biWidth, height = std::abs(h.biHeight), bpp = h.biBitCount / 8;
  cv::Mat gray(height, w, CV_8UC1);
  std::vector<unsigned char> row((w * bpp + 3) & ~3);
  f.seekg(file.bfOffBits);
  int l = w, r = 0, t = height, b = 0;
  for (int j = 0; j < height; ++j) {
    if (!f.read((char*)row.data(), row.size()))
      throw std::runtime_error("Truncated bitmap");
    int y = h.biHeight < 0 ? j : height - 1 - j;
    auto dest = gray.ptr<unsigned char>(y);
    for (int x = 0; x < w; ++x) {
      auto p = &row[x * bpp];
      dest[x] = (29 * p[0] + 150 * p[1] + 77 * p[2] + 128) >> 8;
      if (dest[x] < 255) {
        l = std::min(l, x);
        r = std::max(r, x + 1);
        t = std::min(t, y);
        b = std::max(b, y + 1);
      }
    }
  }
  if (l >= r)
    return {};
  Bitmap result;
  result.x = l - 16;
  result.y = t - 16;
  result.gray = cv::Mat(std::max(64, b - t + 32), std::max(64, r - l + 32),
                        CV_8UC1, cv::Scalar(255));
  gray(cv::Rect(l, t, r - l, b - t))
      .copyTo(result.gray(cv::Rect(16, 16, r - l, b - t)));
  return result;
}
std::vector<unsigned char> model_bytes(const fs::path& p) {
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  auto n = f.tellg();
  if (n <= 0 || n > 64 * 1024 * 1024)
    throw std::runtime_error("Missing or invalid keypoint model");
  std::vector<unsigned char> buf(size_t(n) + 1);
  f.seekg(0);
  if (!f.read((char*)buf.data(), n))
    throw std::runtime_error("Truncated keypoint model");
  return buf;
}
struct Net {
  std::vector<unsigned char> param, weights;
  ncnn_net_t net = ncnn_net_create();
  bool uses_vulkan = false;
  ~Net() {
    ncnn_net_destroy(net);
    // Tear down the dedicated worker\'s Vulkan device while the Intel ICD is
    // still loaded.
    if (uses_vulkan) {
      using Destroy = void (*)();
      auto destroy = (Destroy)GetProcAddress(
          GetModuleHandleW(L"ncnn.dll"), "?destroy_gpu_instance@ncnn@@YAXXZ");
      if (destroy)
        destroy();
    }
  }
  void load(const fs::path& root, bool vulkan) {
    uses_vulkan = vulkan;
    auto opt = ncnn_net_get_option(net);
    ncnn_option_set_num_threads(opt, 2);
    ncnn_option_set_use_vulkan_compute(opt, vulkan);
    ncnn_option_set_use_fp16_packed(opt, 0);
    ncnn_option_set_use_fp16_storage(opt, 0);
    ncnn_option_set_use_fp16_arithmetic(opt, 0);
    param = model_bytes(root / L"keypoints.param");
    weights = model_bytes(root / L"keypoints.bin");
    if (ncnn_net_load_param_memory(net, (const char*)param.data()) ||
        !ncnn_net_load_model_memory(net, weights.data()))
      throw std::runtime_error("Cannot load PyramidalNet");
  }
};
void predict(FlowInputs& input, const fs::path& root, bool vulkan) {
  Net model;
  model.load(root, vulkan);
  auto& img = input.gray;
  std::array<int, 256> histogram{};
  for (int y = 0; y < img.rows; ++y)
    for (int x = 0; x < img.cols; ++x)
      ++histogram[255 - img.at<uchar>(y, x)];
  auto percentile = [&](double p) {
    double pos = p * (img.total() - 1);
    int n = 0;
    int a = -1;
    for (int i = 0; i < 256; ++i) {
      n += histogram[i];
      if (a < 0 && n > int(pos))
        a = i;
      if (n > int(std::ceil(pos)))
        return a + (i - a) * (pos - int(pos));
    }
    return 255.;
  };
  double lo = percentile(.02), hi = percentile(.98);
  // Evaluate overlapping tiles to bound feature-map allocation on integrated
  // GPUs.
  constexpr int tile = 256, context = 80;
  for (int top = 0; top < img.rows; top += tile)
    for (int left = 0; left < img.cols; left += tile) {
      int x0 = std::max(0, left - context), y0 = std::max(0, top - context);
      int x1 = std::min(img.cols, left + tile + context),
          y1 = std::min(img.rows, top + tile + context);
      int w = (x1 - x0 + 8) & ~7, h = (y1 - y0 + 8) & ~7;
      auto tensor = ncnn_mat_create_3d(w, h, 1, NULL);
      auto data = (float*)ncnn_mat_get_data(tensor);
      if (!data) {
        ncnn_mat_destroy(tensor);
        throw std::bad_alloc();
      }
      std::fill_n(data, w * h, 0.f);
      for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
          double val = 255 - img.at<uchar>(y, x);
          data[(y - y0) * w + x - x0] =
              float(hi > lo ? std::clamp((val - lo) / (hi - lo), 0., 1.)
                            : (val + 1) / 256.);
        }
      auto ex = ncnn_extractor_create(model.net);
      ncnn_mat_t out = nullptr;
      int status = ncnn_extractor_input(
          ex, ncnn_net_get_input_name(model.net, 0), tensor);
      if (!status)
        status = ncnn_extractor_extract(
            ex, ncnn_net_get_output_name(model.net, 0), &out);
      ncnn_extractor_destroy(ex);
      ncnn_mat_destroy(tensor);
      if (status || !out || ncnn_mat_get_w(out) != w ||
          ncnn_mat_get_h(out) != h || ncnn_mat_get_c(out) != 4) {
        if (out)
          ncnn_mat_destroy(out);
        throw std::runtime_error("Keypoint inference failed");
      }
      float* heat[4];
      for (int k = 0; k < 4; ++k)
        heat[k] = (float*)ncnn_mat_get_channel_data(out, k);
      for (int y = std::max(top, 1); y < std::min(img.rows - 1, top + tile);
           ++y)
        for (int x = std::max(left, 1); x < std::min(img.cols - 1, left + tile);
             ++x) {
          int i = (y - y0) * w + x - x0;
          float v = heat[0][i];
          if (v <= .5f)
            continue;
          bool peak = true;
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
              if (heat[0][i + dy * w + dx] > v)
                peak = false;
          if (!peak)
            continue;
          int k = 1;
          for (int j = 2; j < 4; ++j)
            if (heat[j][i] > heat[k][i])
              k = j;
          input.pts.emplace_back(y, x);
          input.pts_types.push_back(k == 1 ? 1 : k == 2 ? 5 : 3);
        }
      ncnn_mat_destroy(out);
    }
}
}  // namespace
int wmain(int argc, wchar_t** argv) {
  if (argc < 3 || argc > 4)
    return 2;
  try {
    cv::setNumThreads(1);
#ifdef _OPENMP
    omp_set_num_threads(2);
#endif
    auto bmp = read_bitmap(argv[1]);
    Polylines lines;
    if (!bmp.gray.empty()) {
      FlowInputs input;
      input.gray = bmp.gray;
      bool gpu = (argc < 4 || wcscmp(argv[3], L"--cpu")) &&
                 !(std::getenv("STYLOS_RASTER_DEVICE") &&
                   std::string(std::getenv("STYLOS_RASTER_DEVICE")) == "cpu");
      fs::path root = fs::absolute(argv[0]).parent_path();
      try {
        predict(input, root, gpu);
      } catch (...) {
        if (!gpu)
          throw;
        input.pts.clear();
        input.pts_types.clear();
        predict(input, root, false);
      }
      std::cerr << "keypoints " << input.pts.size() << "\n";
      if (!input.pts.empty())
        lines = vectorize_flow(input);
    }
    std::ofstream f(fs::path(argv[2]), std::ios::binary);
    auto word = [&](uint32_t n) { f.write((char*)&n, 4); };
    f.write("LSV1", 4);
    word(uint32_t(std::count_if(lines.begin(), lines.end(),
                                [](auto& s) { return s.size() >= 2; })));
    for (auto& line : lines)
      if (line.size() >= 2) {
        word(uint32_t(line.size()));
        for (auto p : line) {
          double xy[] = {p.x() + bmp.x + .5, p.y() + bmp.y + .5};
          f.write((char*)xy, sizeof(xy));
        }
      }
    f.close();
    return f ? 0 : 3;
  } catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    std::error_code ec;
    auto dir = fs::temp_directory_path(ec);
    if (!ec)
      std::ofstream(dir / "StylosRasterLines.log") << e.what() << "\n";
    return 1;
  }
}
