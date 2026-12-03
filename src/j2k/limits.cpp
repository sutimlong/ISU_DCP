#include "dcp/j2k/limits.hpp"

#include <algorithm>
#include <string>

#include "dcp/core/error.hpp"

namespace dcp::j2k {

namespace {
long long codestreams_per_second(int fps, bool stereo) {
  if (fps <= 0) throw Error("j2k: fps must be positive");
  return static_cast<long long>(fps) * (stereo ? 2 : 1);
}
}  // namespace

ByteLimits byte_limits(int fps, bool stereo) {
  const long long n = codestreams_per_second(fps, stereo);
  // Integer division floors, so the limit is never rounded up past the bit rate.
  return {static_cast<std::size_t>(kMaxTotalBitsPerSecond / 8 / n),
          static_cast<std::size_t>(kMaxComponentBitsPerSecond / 8 / n)};
}

std::size_t target_frame_bytes(int target_mbps, int fps, bool stereo) {
  if (target_mbps < kMinTargetMbps || target_mbps > kMaxTargetMbps) {
    throw Error("j2k: target bit rate " + std::to_string(target_mbps) + " Mb/s outside " +
                std::to_string(kMinTargetMbps) + "-" + std::to_string(kMaxTargetMbps));
  }
  const long long n = codestreams_per_second(fps, stereo);
  const auto target = static_cast<std::size_t>(static_cast<long long>(target_mbps) * 1'000'000 / 8 / n);
  return std::min(target, byte_limits(fps, stereo).frame);
}

}  // namespace dcp::j2k
