#pragma once
#include <cstdint>

inline constexpr int weak_ink = 20;
using ClassifyRow = void (*)(const uint8_t* gray, const uint8_t* local_min,
                             uint8_t* out, int width, uint8_t paper);
struct MaskKernel {
  ClassifyRow classify;
  const char* name;
};
MaskKernel select_mask_kernel();
