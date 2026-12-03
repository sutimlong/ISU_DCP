#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

#include "dcp/audio/layout.hpp"

// 24-bit PCM for the sound track file: float [-1, 1) -> signed 24-bit,
// packed little-endian and interleaved across the 16 container channels
// (the layout asdcplib's PCM writer takes as one edit unit).

namespace dcp::audio {

inline constexpr std::int32_t kInt24Max = (1 << 23) - 1;
inline constexpr std::int32_t kInt24Min = -(1 << 23);

// round(v * 2^23), clamped. A float that came from 24-bit PCM (s / 2^23)
// round-trips exactly. *clipped is set when clamping happened.
std::int32_t quantize24(float v, bool* clipped = nullptr);

// Bytes for `samples` sample frames of the 16-channel container.
constexpr std::size_t packed_bytes(std::size_t samples) {
  return samples * kContainerChannels * (kBitsPerSample / 8);
}

// channels[i] = samples for container position i + 1, or nullptr for
// digital silence. Writes packed_bytes(samples) bytes to out. Returns the
// number of samples that clipped.
std::size_t pack_container(const std::array<const float*, kContainerChannels>& channels, std::size_t samples,
                           std::uint8_t* out);

}  // namespace dcp::audio
