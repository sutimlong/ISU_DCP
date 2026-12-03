#include "dcp/image/framer.hpp"

#include <algorithm>
#include <string>

#include "dcp/core/error.hpp"

namespace dcp::image {

Framer::Framer(int sw, int sh, Rational sar, Container c, FitMode mode, Filter filter)
    : placement_(place(sw, sh, sar, c, mode)), filter_(filter), source_width_(sw), source_height_(sh) {}

void Framer::process(const ImageF32& in, ImageF32& out) const {
  if (in.width != source_width_ || in.height != source_height_) {
    throw Error("Framer: frame is " + std::to_string(in.width) + "x" + std::to_string(in.height) + ", expected " +
                std::to_string(source_width_) + "x" + std::to_string(source_height_));
  }
  const auto& p = placement_;
  if (out.width != p.container_width || out.height != p.container_height) {
    out = ImageF32(p.container_width, p.container_height);
  }
  const auto cw = static_cast<std::size_t>(p.container_width);
  const auto& s = p.source;
  const auto& d = p.destination;

  std::vector<float> crop, scaled;
  auto do_plane = [&](const std::vector<float>& src, std::vector<float>& dst) {
    std::fill(dst.begin(), dst.end(), 0.0f);  // black bars
    // Extract the source rectangle (no copy needed for the full frame).
    const float* sp = src.data();
    if (s.x != 0 || s.y != 0 || s.width != in.width || s.height != in.height) {
      crop.resize(static_cast<std::size_t>(s.width) * static_cast<std::size_t>(s.height));
      for (int y = 0; y < s.height; ++y) {
        const float* row = src.data() + static_cast<std::size_t>(s.y + y) * static_cast<std::size_t>(in.width) +
                           static_cast<std::size_t>(s.x);
        std::copy(row, row + s.width, crop.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(s.width));
      }
      sp = crop.data();
    }
    scaled.resize(static_cast<std::size_t>(d.width) * static_cast<std::size_t>(d.height));
    resize_plane(sp, s.width, s.height, scaled.data(), d.width, d.height, filter_);
    for (int y = 0; y < d.height; ++y) {
      const float* row = scaled.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(d.width);
      std::copy(row, row + d.width,
                dst.data() + static_cast<std::size_t>(d.y + y) * cw + static_cast<std::size_t>(d.x));
    }
  };
  do_plane(in.r, out.r);
  do_plane(in.g, out.g);
  do_plane(in.b, out.b);
}

}  // namespace dcp::image
