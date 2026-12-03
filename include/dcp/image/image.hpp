#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dcp {

// Planar 32-bit float RGB, values nominally 0..1 (code values, i.e. still
// transfer-encoded). Planar layout matches what the J2K encoder consumes.
struct ImageF32 {
  int width = 0;
  int height = 0;
  std::vector<float> r, g, b;

  ImageF32() = default;
  ImageF32(int w, int h)
      : width(w), height(h),
        r(static_cast<std::size_t>(w) * static_cast<std::size_t>(h)),
        g(r.size()), b(r.size()) {}
  std::size_t pixels() const { return r.size(); }
};

// Planar 12-bit X'Y'Z' code values (0..4095) per ST 428-1.
struct ImageXYZ12 {
  int width = 0;
  int height = 0;
  std::vector<std::uint16_t> x, y, z;

  ImageXYZ12() = default;
  ImageXYZ12(int w, int h)
      : width(w), height(h),
        x(static_cast<std::size_t>(w) * static_cast<std::size_t>(h)),
        y(x.size()), z(x.size()) {}
  std::size_t pixels() const { return x.size(); }
};

}  // namespace dcp
