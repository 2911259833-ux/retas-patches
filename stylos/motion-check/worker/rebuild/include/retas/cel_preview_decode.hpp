#pragma once
#include "document.hpp"

namespace retas {
// Read-only rendering view. Raster placement follows the plane DPI when an
// imported image has the same pixel dimensions but a different offscreen DPI.
Raster decode_offscreen_for_preview(Reader& parent, double plane_dpi);
DocumentData decode_cel_for_preview(std::span<const std::uint8_t> bytes);
}
