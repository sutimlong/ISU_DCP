#include "dcp/image/placement.hpp"

#include <cmath>

#include "dcp/core/error.hpp"

namespace dcp::image {

int nearest_with_even_remainder(double exact, int total) {
  if (total <= 0) throw Error("nearest_with_even_remainder: total must be positive");
  if (exact >= total) return total;
  // Candidates share total's parity; pick the closer of the two around `exact`.
  const int parity = total & 1;
  int lo = static_cast<int>(std::floor(exact));
  if ((lo & 1) != parity) --lo;
  const int hi = lo + 2;
  int n = (exact - lo <= hi - exact) ? lo : hi;
  if (n > total) n = total;
  if (n < 1) n = (parity == 1) ? 1 : 2;
  return n;
}

Placement place(int sw, int sh, Rational sar, Container c, FitMode mode) {
  if (sw <= 0 || sh <= 0) throw Error("place: source size must be positive");
  if (sar.num <= 0 || sar.den <= 0) throw Error("place: sample aspect ratio must be positive");
  const auto cs = size_of(c);
  const double display_w = static_cast<double>(sw) * sar.to_double();  // in square-pixel units
  const double source_aspect = display_w / sh;
  const double container_aspect = static_cast<double>(cs.width) / cs.height;

  Placement p;
  p.container_width = cs.width;
  p.container_height = cs.height;
  p.source = {0, 0, sw, sh};

  // Treat aspects that agree to well under one pixel as equal: no bars, no crop.
  const bool same_aspect = std::abs(source_aspect - container_aspect) * cs.height < 0.5;
  if (same_aspect) {
    p.destination = {0, 0, cs.width, cs.height};
    return p;
  }

  const bool source_wider = source_aspect > container_aspect;
  if (mode == FitMode::Fit) {
    if (source_wider) {  // letterbox
      const int h = nearest_with_even_remainder(cs.width / source_aspect, cs.height);
      p.destination = {0, (cs.height - h) / 2, cs.width, h};
    } else {  // pillarbox
      const int w = nearest_with_even_remainder(cs.height * source_aspect, cs.width);
      p.destination = {(cs.width - w) / 2, 0, w, cs.height};
    }
  } else {
    p.destination = {0, 0, cs.width, cs.height};
    if (source_wider) {  // crop left/right, in source pixels
      const int w = nearest_with_even_remainder(sh * container_aspect / sar.to_double(), sw);
      p.source = {(sw - w) / 2, 0, w, sh};
    } else {  // crop top/bottom
      const int h = nearest_with_even_remainder(display_w / container_aspect, sh);
      p.source = {0, (sh - h) / 2, sw, h};
    }
  }
  return p;
}

}  // namespace dcp::image
