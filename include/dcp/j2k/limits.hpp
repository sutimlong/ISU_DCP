#pragma once
#include <cstddef>

// JPEG 2000 codestream size limits (DCSS / RDD 52 §10.2.1):
// 250 Mb/s for the whole codestream and 200 Mb/s per colour component,
// counted per codestream (a 3D edit unit carries two codestreams).

namespace dcp::j2k {

enum class Resolution { k2K, k4K };

inline constexpr long long kMaxTotalBitsPerSecond = 250'000'000;
inline constexpr long long kMaxComponentBitsPerSecond = 200'000'000;
inline constexpr int kMinTargetMbps = 50;
inline constexpr int kMaxTargetMbps = 250;
inline constexpr int kDefaultTargetMbps = 150;

struct ByteLimits {
  std::size_t frame = 0;      // max bytes for one codestream
  std::size_t component = 0;  // max bytes for one colour component of it
  friend bool operator==(const ByteLimits&, const ByteLimits&) = default;
};

// fps is the edit rate; stereo doubles the codestreams per second.
// Throws dcp::Error for fps <= 0.
// For 4K the 2K sub-resolution must additionally satisfy the 24 fps 2K limits;
// the codestream checker enforces that, using byte_limits(k2K, 24).
ByteLimits byte_limits(int fps, bool stereo = false);

// Per-codestream byte budget for a target bit rate, never above the hard limit.
// Throws dcp::Error if target_mbps is outside [kMinTargetMbps, kMaxTargetMbps].
std::size_t target_frame_bytes(int target_mbps, int fps, bool stereo = false);

}  // namespace dcp::j2k
