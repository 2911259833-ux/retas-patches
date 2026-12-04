#define WIN32_LEAN_AND_MEAN
#include <c_api.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <set>
#include <type_traits>
#include <opencv2/imgproc.hpp>

#include "flow.h"
#ifdef _OPENMP
#include <omp.h>
#endif
namespace fs = std::filesystem;
namespace {
int compute_threads() {
  // The scheduler supplies its grant to a background process. Leave cores
  // available for the UI even when the foreground worker runs on its own.
  int available = std::clamp(int(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)), 1, 4);
  const char* grant = std::getenv("STYLOS_RASTER_THREADS");
  return grant ? std::clamp(std::atoi(grant), 1, available) : available;
}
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
    ncnn_option_set_num_threads(opt, compute_threads());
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
using Mat = std::unique_ptr<std::remove_pointer_t<ncnn_mat_t>, decltype(&ncnn_mat_destroy)>;
Mat infer(Net& model, ncnn_mat_t tensor, int w, int h) {
  auto ex = ncnn_extractor_create(model.net);
  ncnn_mat_t raw = nullptr;
  int status = ncnn_extractor_input(ex, ncnn_net_get_input_name(model.net, 0), tensor);
  if (!status)
    status = ncnn_extractor_extract(ex, ncnn_net_get_output_name(model.net, 0), &raw);
  ncnn_extractor_destroy(ex);
  Mat out(raw, ncnn_mat_destroy);
  if (status || !out || ncnn_mat_get_w(raw) != w || ncnn_mat_get_h(raw) != h ||
      ncnn_mat_get_c(raw) != 4)
    throw std::runtime_error("Keypoint inference failed");
  return out;
}
void predict(FlowInputs& input, const fs::path& root, bool vulkan, bool auto_device) {
  auto model = std::make_unique<Net>();
  model->load(root, vulkan);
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
  bool compare_devices = vulkan && auto_device &&
      ((img.cols + tile - 1) / tile) * ((img.rows + tile - 1) / tile) >= 4;
  float normalized[256];
  for (int i = 0; i < 256; ++i) {
    double val = 255 - i;
    normalized[i] = float(hi > lo ? std::clamp((val - lo) / (hi - lo), 0., 1.)
                                  : (val + 1) / 256.);
  }
  std::set<std::array<int, 8>> empty_paper_tiles;
  for (int top = 0; top < img.rows; top += tile)
    for (int left = 0; left < img.cols; left += tile) {
      int x0 = std::max(0, left - context), y0 = std::max(0, top - context);
      int x1 = std::min(img.cols, left + tile + context),
          y1 = std::min(img.rows, top + tile + context);
      int w = (x1 - x0 + 8) & ~7, h = (y1 - y0 + 8) & ~7;
      const int top_core = std::max(top, 1), bottom_core = std::min(img.rows - 1, top + tile);
      const int left_core = std::max(left, 1), right_core = std::min(img.cols - 1, left + tile);
      double darkest;
      cv::minMaxLoc(img(cv::Rect(x0, y0, x1-x0, y1-y0)), &darkest, nullptr);
      bool paper = normalized[int(darkest)] == normalized[255];
      // Only reuse an empty prediction after evaluating an identical tensor
      // and inspecting the same output window, including its one-pixel halo.
      std::array<int, 8> shape{w, h, normalized[255] ? x1-x0 : 0, normalized[255] ? y1-y0 : 0,
                               left_core-x0, top_core-y0, right_core-x0, bottom_core-y0};
      if (paper && empty_paper_tiles.count(shape)) continue;
      size_t before = input.pts.size();
      Mat tensor(ncnn_mat_create_3d(w, h, 1, NULL), ncnn_mat_destroy);
      auto data = tensor ? (float*)ncnn_mat_get_data(tensor.get()) : nullptr;
      if (!data) throw std::bad_alloc();
      std::fill_n(data, w * h, 0.f);
      for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
          data[(y - y0) * w + x - x0] = normalized[img.ptr<uchar>(y)[x]];
      using Clock = std::chrono::steady_clock;
      auto start = Clock::now();
      auto out = infer(*model, tensor.get(), w, h);
      if (compare_devices) {
        auto gpu_time = Clock::now() - start;
        compare_devices = false;
        // Compare actual FP32 inference on the same tile; model loading is
        // outside the timing. Keep the first result from the chosen backend.
        try {
          auto cpu = std::make_unique<Net>();
          cpu->load(root, false);
          auto cpu_start = Clock::now();
          auto cpu_out = infer(*cpu, tensor.get(), w, h);
          auto cpu_time = Clock::now() - cpu_start;
          if (cpu_time < gpu_time) {
            out = std::move(cpu_out);
            model = std::move(cpu);
          }
          std::cerr << "FP32 first tile baseline (ms): Vulkan "
                    << std::chrono::duration_cast<std::chrono::milliseconds>(gpu_time).count()
                    << ", CPU " << std::chrono::duration_cast<std::chrono::milliseconds>(cpu_time).count()
                    << "; using " << (model->uses_vulkan ? "Vulkan" : "CPU") << "\n";
        } catch (const std::exception& e) {
          std::cerr << "CPU comparison unavailable; continuing on Vulkan: " << e.what() << "\n";
        }
      }
      float* heat[4];
      for (int k = 0; k < 4; ++k)
        heat[k] = (float*)ncnn_mat_get_channel_data(out.get(), k);
      for (int y = top_core; y < bottom_core; ++y)
        for (int x = left_core; x < right_core; ++x) {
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
      if (paper && input.pts.size() == before) empty_paper_tiles.insert(shape);
    }
}
}  // namespace
int wmain(int argc, wchar_t** argv) {
  if (argc < 3 || argc > 4)
    return 2;
  try {
    cv::setNumThreads(1);
#ifdef _OPENMP
    omp_set_num_threads(compute_threads());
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
        const char* device = std::getenv("STYLOS_RASTER_DEVICE");
        predict(input, root, gpu, !device || std::string(device) != "vulkan");
      } catch (...) {
        if (!gpu)
          throw;
        input.pts.clear();
        input.pts_types.clear();
        predict(input, root, false, false);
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
