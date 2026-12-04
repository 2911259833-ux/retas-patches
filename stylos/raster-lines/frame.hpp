#pragma once
#include "retas/preview.hpp"
#include "../motion-check/worker/rebuild/src/core/vector_stored_render_costs.hpp"
namespace inbetween {
struct Frame {
  int w, h;
  std::vector<uint32_t> pixels;
  explicit Frame(const retas::DocumentData& doc)
      : w(doc.base.width()), h(doc.base.height()) {
    if (w <= 0 || h <= 0 || int64_t(w) * h > 32000000)
      throw std::runtime_error("Canvas size exceeds selection preview limit");
    retas::PreviewOptions options;
    options.force_density = true;
    auto render = [&]() {
      retas::PreviewScene scene(doc, nullptr, {}, options);
      return scene.render_layers({0, 0, w, h});
    };
    // Isolated x64 selection workers can render production drawings using the
    // same bounded work allowance as the offline frame renderer.
    retas::vector_render_detail::MotionVectorWorkScope offline(true);
    auto image = [&]() {
      try {
        return render();
      } catch (const std::length_error&) {
        // Large vector caches can exceed the document compositor's AA2
        // work budget. Its single-sample reference renderer draws the
        // same stored curves without allocating the supersampled cache.
        options.reference_source = true;
        options.reference_qt_text_fonts = true;
        return render();
      }
    }();
    pixels.reserve(size_t(w) * h);
    for (auto p : image.pixels()) {
      auto c = retas::preview_display(p);
      pixels.push_back(0xff000000u | (uint32_t(c.r / 257) << 16) |
                       (uint32_t(c.g / 257) << 8) | uint32_t(c.b / 257));
    }
  }
};
}  // namespace inbetween
