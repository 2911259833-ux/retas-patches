#include "fast_mask.h"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <string>
#if defined(__GNUC__) && defined(__x86_64__)
#include <immintrin.h>
#endif

namespace {
// A relative threshold suppresses a grey fringe around dark ink. The floor
// also lets a faint stroke seed its own component on otherwise clean paper.
constexpr int weak = weak_ink, strong = 55;
void generic(const uint8_t* gray, const uint8_t* minimum, uint8_t* out, int n,
             uint8_t paper) {
  for (int i = 0; i < n; ++i) {
    int ink = std::max(0, paper - gray[i]),
        peak = std::max(0, paper - minimum[i]);
    out[i] = uint8_t((ink >= std::max(weak, peak / 4)) +
                     (ink >= std::max(strong, peak / 2)));
  }
}
#if defined(__GNUC__) && defined(__x86_64__)
__attribute__((target("avx2"))) void avx2(const uint8_t* gray,
                                          const uint8_t* minimum, uint8_t* out,
                                          int n, uint8_t paper) {
  const auto bg = _mm256_set1_epi8(char(paper));
  int i = 0;
  for (; i + 32 <= n; i += 32) {
    auto ink =
        _mm256_subs_epu8(bg, _mm256_loadu_si256((const __m256i*)(gray + i)));
    auto peak =
        _mm256_subs_epu8(bg, _mm256_loadu_si256((const __m256i*)(minimum + i)));
    auto lo = _mm256_max_epu8(
        _mm256_set1_epi8(weak),
        _mm256_and_si256(_mm256_srli_epi16(peak, 2), _mm256_set1_epi8(63)));
    auto hi = _mm256_max_epu8(
        _mm256_set1_epi8(strong),
        _mm256_and_si256(_mm256_srli_epi16(peak, 1), _mm256_set1_epi8(127)));
    auto a = _mm256_cmpeq_epi8(_mm256_max_epu8(ink, lo), ink);
    auto b = _mm256_cmpeq_epi8(_mm256_max_epu8(ink, hi), ink);
    _mm256_storeu_si256(
        (__m256i*)(out + i),
        _mm256_sub_epi8(_mm256_setzero_si256(), _mm256_add_epi8(a, b)));
  }
  generic(gray + i, minimum + i, out + i, n - i, paper);
}
__attribute__((target("avx512f,avx512bw"))) void avx512(const uint8_t* gray,
                                                        const uint8_t* minimum,
                                                        uint8_t* out, int n,
                                                        uint8_t paper) {
  const auto bg = _mm512_set1_epi8(char(paper));
  int i = 0;
  for (; i + 64 <= n; i += 64) {
    auto ink = _mm512_subs_epu8(bg, _mm512_loadu_si512(gray + i));
    auto peak = _mm512_subs_epu8(bg, _mm512_loadu_si512(minimum + i));
    auto lo = _mm512_max_epu8(
        _mm512_set1_epi8(weak),
        _mm512_and_si512(_mm512_srli_epi16(peak, 2), _mm512_set1_epi8(63)));
    auto hi = _mm512_max_epu8(
        _mm512_set1_epi8(strong),
        _mm512_and_si512(_mm512_srli_epi16(peak, 1), _mm512_set1_epi8(127)));
    auto a = _mm512_maskz_set1_epi8(_mm512_cmpge_epu8_mask(ink, lo), 1);
    auto b = _mm512_maskz_set1_epi8(_mm512_cmpge_epu8_mask(ink, hi), 1);
    _mm512_storeu_si512(out + i, _mm512_add_epi8(a, b));
  }
  generic(gray + i, minimum + i, out + i, n - i, paper);
}
#endif
}  // namespace

MaskKernel select_mask_kernel() {
  const char* env = std::getenv("STYLOS_FAST_ISA");
  std::string choice = env ? env : "auto";
#if defined(__GNUC__) && defined(__x86_64__)
  if ((choice == "auto" || choice == "avx512") &&
      __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw"))
    return {avx512, "AVX-512BW"};
  if ((choice == "auto" || choice == "avx2") && __builtin_cpu_supports("avx2"))
    return {avx2, "AVX2"};
#endif
  if (choice == "auto" || choice == "generic") return {generic, "generic"};
  throw std::runtime_error("Requested mask instruction set unavailable");
}
