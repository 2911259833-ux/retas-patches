#pragma once
#include "bitmap.h"

// Fixed half-edge mates are returned for reconstructed stars; -1 leaves the
// existing graph solver in charge. Sampling mode only writes training inputs.
std::vector<int> narrow_refine(Polylines&, const Bitmap&,
                               const std::filesystem::path& model_root,
                               int threads, bool gpu,
                               const std::filesystem::path& samples = {});
