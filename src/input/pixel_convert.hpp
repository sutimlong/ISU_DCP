#pragma once
// Exact decoded-frame -> planar float RGB conversion.
//
// swscale is avoided for the common formats because its integer paths are
// off by ~0.4% (8-bit 255 -> 65289/65535, 10-bit limited white -> 0.996),
// which is ~10 code values after XYZ encoding. Here every component is read
// with av_read_image_line2 and converted in float:
//   - RGB: v / (2^depth - 1)   (or limited-range expansion if requested)
//   - YUV: range expansion, chroma upsampling (co-sited or centred), matrix
// Values outside 0..1 (super-whites, out-of-gamut) are kept; the colour
// encoder clamps.

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

#include "dcp/image/image.hpp"

namespace dcp::input::detail {

struct YuvParams {
  AVColorSpace matrix = AVCOL_SPC_BT709;   // resolved (never UNSPECIFIED)
  bool full_range = false;
  AVChromaLocation chroma_location = AVCHROMA_LOC_LEFT;
};

// True if convert_exact() handles this pixel format.
bool exact_supported(AVPixelFormat fmt);

// Converts `f` into `out` (resized as needed). Precondition: exact_supported.
void convert_exact(const AVFrame* f, const YuvParams& p, ImageF32& out);

// True for planar float RGB in the byte order of this machine (gbrpf32,
// gbrapf32): what the EXR decoder produces.
bool float_planar_supported(AVPixelFormat fmt);

// Copies planar float RGB into `out` (resized as needed) as it is: nothing
// is scaled or clamped, alpha is dropped. Precondition: float_planar_supported.
void convert_float_planar(const AVFrame* f, ImageF32& out);

}  // namespace dcp::input::detail
