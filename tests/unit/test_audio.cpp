#include <catch2/catch_test_macros.hpp>

#include "dcp/audio/layout.hpp"
#include "dcp/core/error.hpp"

using dcp::Rational;
using dcp::audio::samples_per_edit_unit;

TEST_CASE("samples per edit unit at 48 kHz", "[audio]") {
  REQUIRE(samples_per_edit_unit(Rational(24)) == 2000);
  REQUIRE(samples_per_edit_unit(Rational(25)) == 1920);
  REQUIRE(samples_per_edit_unit(Rational(30)) == 1600);
  REQUIRE(samples_per_edit_unit(Rational(48)) == 1000);
  REQUIRE(samples_per_edit_unit(Rational(50)) == 960);
  REQUIRE(samples_per_edit_unit(Rational(60)) == 800);
  REQUIRE(samples_per_edit_unit(Rational(96)) == 500);
  REQUIRE(samples_per_edit_unit(Rational(120)) == 400);
}

TEST_CASE("non-integer samples per frame are rejected", "[audio]") {
  REQUIRE_THROWS_AS(samples_per_edit_unit(Rational(24000, 1001)), dcp::Error);  // 23.976
  REQUIRE_THROWS_AS(samples_per_edit_unit(Rational(30000, 1001)), dcp::Error);  // 29.97
  REQUIRE_THROWS_AS(samples_per_edit_unit(Rational(7)), dcp::Error);            // 6857.14
  REQUIRE_THROWS_AS(samples_per_edit_unit(Rational(0)), dcp::Error);
}

TEST_CASE("Configuration 4 channel positions", "[audio]") {
  using dcp::audio::Channel;
  REQUIRE(static_cast<int>(Channel::C) == 3);
  REQUIRE(static_cast<int>(Channel::HI) == 7);
  REQUIRE(static_cast<int>(Channel::VIN) == 8);
  REQUIRE(static_cast<int>(Channel::Lrs) == 11);
  REQUIRE(static_cast<int>(Channel::SignLanguage) == 15);
}
