#pragma once
#include <vector>

// Separable float resampler (Lanczos-3 by default). Operates on single
// float planes so precision matches the rest of the pipeline; swscale is not
// used because its integer paths are not accurate enough (see input layer).
//
// Filtering happens on transfer-encoded values (as most mastering tools do).
// Kernels with negative lobes may overshoot slightly below 0 / above 1 at
// hard edges; the XYZ encoder clamps.

namespace dcp::image {

enum class Filter { Lanczos3, Bicubic, Bilinear };

struct Taps {
  int start = 0;               // first source index (already clamped region handled in weights)
  std::vector<float> weights;  // normalized to sum 1
};

// Filter taps for resizing `in` samples to `out` samples (pixel-centre aligned).
// When downscaling, the kernel is widened by in/out to avoid aliasing.
std::vector<Taps> make_taps(int in, int out, Filter f);

// Resizes a src_w x src_h plane (row-major) to dst_w x dst_h.
// Edge samples are repeated beyond the image border.
void resize_plane(const float* src, int src_w, int src_h, float* dst, int dst_w, int dst_h, Filter f = Filter::Lanczos3);

}  // namespace dcp::image
