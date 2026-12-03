#include <catch2/catch_test_macros.hpp>

#include "dcp/core/error.hpp"
#include "dcp/core/rational.hpp"
#include "dcp/core/timecode.hpp"

TEST_CASE("Rational reduces and normalizes", "[rational]") {
  REQUIRE(dcp::Rational(48, 2) == dcp::Rational(24, 1));
  REQUIRE(dcp::Rational(24, 1).to_xml() == "24 1");
  REQUIRE(dcp::Rational(-24, -1).to_xml() == "24 1");
  REQUIRE(dcp::Rational(24000, 1001).to_xml() == "24000 1001");
  REQUIRE(dcp::Rational(24, 1).is_integer());
  REQUIRE_FALSE(dcp::Rational(24000, 1001).is_integer());
  REQUIRE_THROWS_AS(dcp::Rational(1, 0), dcp::Error);
}

TEST_CASE("timecode conversions", "[timecode]") {
  REQUIRE(dcp::frames_to_timecode(0, 24) == "00:00:00:00");
  REQUIRE(dcp::frames_to_timecode(23, 24) == "00:00:00:23");
  REQUIRE(dcp::frames_to_timecode(24, 24) == "00:00:01:00");
  REQUIRE(dcp::frames_to_timecode(24 * 3600 + 24 * 61 + 5, 24) == "01:01:01:05");
  REQUIRE(dcp::frames_to_timecode(1920 / 1920 * 25 * 60, 25) == "00:01:00:00");

  for (std::int64_t f : {0LL, 1LL, 47LL, 172800LL, 345599LL}) {
    REQUIRE(dcp::timecode_to_frames(dcp::frames_to_timecode(f, 48), 48) == f);
  }
  REQUIRE_THROWS_AS(dcp::timecode_to_frames("00:00:00:24", 24), dcp::Error);  // EE >= fps
  REQUIRE_THROWS_AS(dcp::timecode_to_frames("00:60:00:00", 24), dcp::Error);
  REQUIRE_THROWS_AS(dcp::timecode_to_frames("0:00:00:00", 24), dcp::Error);
  REQUIRE_THROWS_AS(dcp::frames_to_timecode(-1, 24), dcp::Error);
}

TEST_CASE("milliseconds to frames rounds to nearest", "[timecode]") {
  REQUIRE(dcp::ms_to_frames(0, 24) == 0);
  REQUIRE(dcp::ms_to_frames(1000, 24) == 24);
  REQUIRE(dcp::ms_to_frames(4000, 24) == 96);  // first-subtitle 4 s guideline
  REQUIRE(dcp::ms_to_frames(20, 24) == 0);     // 0.48 frame
  REQUIRE(dcp::ms_to_frames(21, 24) == 1);     // 0.504 frame
  REQUIRE(dcp::ms_to_frames(1234, 25) == 31);  // 30.85
}
