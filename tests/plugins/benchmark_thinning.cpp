// Developer-only target. Exercise the production mask and frontier on identical
// pixels.
#define wmain fast_worker_main
#include "../../stylos/raster-lines/native/fast.cpp"
#undef wmain
#include <random>
template <class Pixel>
void dense(Raster& raster, bool lookup) {
  std::vector<Pixel> mask(raster.mask.begin(), raster.mask.end());
  const auto rules = thinning_rules();
  bool changed;
  do {
    changed = false;
    for (int phase : {0, 1}) {
      std::vector<int> deletions;
      for (int p = 0; p < int(mask.size()); ++p) {
        if (!mask[p]) continue;
        unsigned m = 0;
        for (int d = 0; d < 8; ++d)
          m |= unsigned(mask[p + raster.offset[d]]) << d;
        bool remove;
        if (lookup)
          remove = rules[phase][m];
        else {
          int degree = bits(m),
              starts = bits(m & ~((m << 1) | (m >> 7)) & 255u);
          bool n = m & 1, e = m & 4, s = m & 16, w = m & 64;
          remove = degree >= 2 && degree <= 6 && starts == 1 &&
                   (phase ? !(n && e && w) && !(n && s && w)
                          : !(n && e && s) && !(e && s && w));
        }
        if (remove) deletions.push_back(p);
      }
      changed |= !deletions.empty();
      for (int p : deletions) mask[p] = 0;
    }
  } while (changed);
  std::copy(mask.begin(), mask.end(), raster.mask.begin());
}

int wmain(int argc, wchar_t** argv) {
  if (argc != 2) return 2;
  auto image = read_bitmap(argv[1]);
  if (image.gray.empty()) return 2;
  cv::setNumThreads(1);
#ifdef _OPENMP
  omp_set_num_threads(1);
#endif
  Raster original(image.gray.cols, image.gray.rows);
  classify_tiles(image.gray, original, select_mask_kernel().classify);
  retain_ink(original);
  Raster reference = original;
  thin(reference);
  std::mt19937 random(101);
  std::array<int, 4> order{0, 1, 2, 3};
  std::array<std::vector<double>, 4> times;
  for (int iteration = 0; iteration < 7; ++iteration) {
    std::shuffle(order.begin(), order.end(), random);
    for (int variant : order) {
      auto raster = original;
      auto start = Clock::now();
      switch (variant) {
        case 0:
          dense<uint32_t>(raster, false);
          break;
        case 1:
          dense<Byte>(raster, false);
          break;
        case 2:
          dense<Byte>(raster, true);
          break;
        case 3:
          thin(raster);
          break;
      }
      times[variant].push_back(
          std::chrono::duration<double, std::milli>(Clock::now() - start)
              .count());
      if (raster.mask != reference.mask) return 1;
    }
  }
  const char* names[] = {"dense/32-bit/branches", "dense/8-bit/branches",
                         "dense/8-bit/LUT", "frontier/8-bit/LUT"};
  for (int i = 0; i < 4; ++i) {
    auto& t = times[i];
    std::sort(t.begin(), t.end());
    std::cout << names[i] << " " << t[t.size() / 2] << " ms\n";
  }
  return 0;
}
