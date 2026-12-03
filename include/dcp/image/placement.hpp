#pragma once
#include "dcp/core/rational.hpp"
#include "dcp/image/container.hpp"

// Where a source picture goes inside a container.
//
// Fit  (default): scale to fit, preserving display aspect, centred, black
//                 bars (pillarbox or letterbox).
// Fill:           scale to cover the container, centre crop.
//
// Integer rounding: the scaled dimension is the integer nearest to the exact
// value for which the remaining padding (or crop) is even, so bars are
// always symmetric. Sources whose aspect equals the container's (e.g.
// 1998x1080 into 2K flat) map 1:1.

namespace dcp::image {

enum class FitMode { Fit, Fill };

struct Rect {
  int x = 0, y = 0, width = 0, height = 0;
  friend bool operator==(const Rect&, const Rect&) = default;
};

struct Placement {
  Rect source;       // region of the source picture used (full frame unless Fill crops)
  Rect destination;  // where it lands in the container
  int container_width = 0;
  int container_height = 0;
  bool identity() const {
    return source.width == destination.width && source.height == destination.height &&
           source.width == container_width && source.height == container_height;
  }
};

// sample_aspect: the source's pixel aspect (1:1 for square pixels; 4:3 for
// 1440x1080 anamorphic HD). Throws dcp::Error for non-positive sizes.
Placement place(int source_width, int source_height, Rational sample_aspect, Container c,
                FitMode mode = FitMode::Fit);

// Integer n closest to `exact` such that (total - n) is even and 0 < n <= total.
int nearest_with_even_remainder(double exact, int total);

}  // namespace dcp::image
