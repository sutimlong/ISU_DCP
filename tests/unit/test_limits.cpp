#include <catch2/catch_test_macros.hpp>

#include "dcp/core/error.hpp"
#include "dcp/j2k/limits.hpp"

using namespace dcp::j2k;

TEST_CASE("codestream byte limits from SPEC.md 2.1", "[j2k][limits]") {
  REQUIRE(byte_limits(24) == ByteLimits{1'302'083, 1'041'666});
  REQUIRE(byte_limits(48) == ByteLimits{651'041, 520'833});
  REQUIRE(byte_limits(25) == ByteLimits{1'250'000, 1'000'000});
  // 3D at 24 fps: two codestreams per edit unit -> same budget as 48 fps 2D.
  REQUIRE(byte_limits(24, true) == byte_limits(48));
  // Limits never exceed the bit-rate ceiling.
  for (int fps : {24, 25, 30, 48, 50, 60, 96, 120}) {
    const auto l = byte_limits(fps);
    REQUIRE(static_cast<long long>(l.frame) * 8 * fps <= kMaxTotalBitsPerSecond);
    REQUIRE(static_cast<long long>(l.component) * 8 * fps <= kMaxComponentBitsPerSecond);
  }
  REQUIRE_THROWS_AS(byte_limits(0), dcp::Error);
}

TEST_CASE("target frame bytes", "[j2k][limits]") {
  REQUIRE(target_frame_bytes(150, 24) == 781'250);
  REQUIRE(target_frame_bytes(250, 24) == 1'302'083);  // capped at the hard limit
  REQUIRE(target_frame_bytes(50, 48) == 130'208);
  REQUIRE_THROWS_AS(target_frame_bytes(49, 24), dcp::Error);
  REQUIRE_THROWS_AS(target_frame_bytes(251, 24), dcp::Error);
}
