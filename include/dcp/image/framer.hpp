#pragma once
#include "dcp/image/image.hpp"
#include "dcp/image/placement.hpp"
#include "dcp/image/resample.hpp"

// Puts decoded source frames into the DCP container: crop (Fill), scale,
// and pad with black (code value 0, which the XYZ encoder maps to X'Y'Z' 0).

namespace dcp::image {

class Framer {
 public:
  Framer(int source_width, int source_height, Rational sample_aspect, Container container,
         FitMode mode = FitMode::Fit, Filter filter = Filter::Lanczos3);

  const Placement& placement() const { return placement_; }

  // in must be source_width x source_height; out becomes the container size.
  void process(const ImageF32& in, ImageF32& out) const;

 private:
  Placement placement_;
  Filter filter_;
  int source_width_, source_height_;
};

}  // namespace dcp::image
