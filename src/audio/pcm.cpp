#include "dcp/audio/pcm.hpp"

#include <cmath>

namespace dcp::audio {

std::int32_t quantize24(float v, bool* clipped) {
  const double s = std::nearbyint(static_cast<double>(v) * 8388608.0);  // round half to even
  if (!(s <= kInt24Max)) {  // also catches NaN
    if (clipped) *clipped = true;
    return std::isnan(s) ? 0 : kInt24Max;
  }
  if (s < kInt24Min) {
    if (clipped) *clipped = true;
    return kInt24Min;
  }
  return static_cast<std::int32_t>(s);
}

std::size_t pack_container(const std::array<const float*, kContainerChannels>& channels, std::size_t samples,
                           std::uint8_t* out) {
  std::size_t clipped_count = 0;
  for (std::size_t n = 0; n < samples; ++n) {
    for (std::size_t ch = 0; ch < kContainerChannels; ++ch) {
      std::int32_t v = 0;
      if (channels[ch]) {
        bool clipped = false;
        v = quantize24(channels[ch][n], &clipped);
        if (clipped) ++clipped_count;
      }
      const auto u = static_cast<std::uint32_t>(v);
      *out++ = static_cast<std::uint8_t>(u & 0xFF);
      *out++ = static_cast<std::uint8_t>((u >> 8) & 0xFF);
      *out++ = static_cast<std::uint8_t>((u >> 16) & 0xFF);
    }
  }
  return clipped_count;
}

}  // namespace dcp::audio
