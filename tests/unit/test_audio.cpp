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

// ======================================================================
// Audio layer: mapping, MCA labels, 24-bit packing, metering, rendering.

#include <catch2/catch_approx.hpp>

#include <cmath>
#include <numbers>

#include "dcp/audio/mapping.hpp"
#include "dcp/audio/meter.hpp"
#include "dcp/audio/pcm.hpp"
#include "dcp/audio/sound_track.hpp"

using namespace dcp::audio;
using Catch::Approx;

TEST_CASE("24-bit quantization", "[audio][pcm]") {
  REQUIRE(quantize24(0.0f) == 0);
  REQUIRE(quantize24(0.5f) == 4194304);
  REQUIRE(quantize24(-1.0f) == kInt24Min);
  bool clipped = false;
  REQUIRE(quantize24(1.0f, &clipped) == kInt24Max);
  REQUIRE(clipped);
  clipped = false;
  REQUIRE(quantize24(-1.5f, &clipped) == kInt24Min);
  REQUIRE(clipped);
  clipped = false;
  REQUIRE(quantize24(std::nanf(""), &clipped) == 0);
  REQUIRE(clipped);
  // Floats that came from 24-bit PCM round-trip exactly.
  for (std::int32_t s : {1, -1, 838860, -8388608, 8388607, 12345, -777777}) {
    clipped = false;
    REQUIRE(quantize24(static_cast<float>(s) / 8388608.0f, &clipped) == s);
    REQUIRE_FALSE(clipped);
  }
}

TEST_CASE("container packing is 16-channel interleaved little-endian 24-bit", "[audio][pcm]") {
  const float one = 1.0f / 8388608.0f;
  const float a[2] = {one, 0.5f};
  const float b[2] = {-one, -1.0f};
  std::array<const float*, kContainerChannels> ch{};
  ch[0] = a;   // L
  ch[3] = b;   // LFE
  std::vector<std::uint8_t> out(packed_bytes(2));
  REQUIRE(out.size() == 2 * 16 * 3);
  REQUIRE(pack_container(ch, 2, out.data()) == 0);
  auto at = [&](std::size_t sample, std::size_t channel) {
    const std::size_t o = (sample * 16 + channel) * 3;
    return std::array<std::uint8_t, 3>{out[o], out[o + 1], out[o + 2]};
  };
  REQUIRE(at(0, 0) == std::array<std::uint8_t, 3>{0x01, 0x00, 0x00});
  REQUIRE(at(0, 3) == std::array<std::uint8_t, 3>{0xFF, 0xFF, 0xFF});
  REQUIRE(at(1, 0) == std::array<std::uint8_t, 3>{0x00, 0x00, 0x40});
  REQUIRE(at(1, 3) == std::array<std::uint8_t, 3>{0x00, 0x00, 0x80});
  for (std::size_t c : {1u, 2u, 4u, 8u, 9u, 15u}) REQUIRE(at(1, c) == std::array<std::uint8_t, 3>{0, 0, 0});
}

TEST_CASE("automatic channel maps", "[audio][mapping]") {
  using A = Assignment;
  const auto side = auto_map({"FL", "FR", "FC", "LFE", "SL", "SR"});
  REQUIRE(side.soundfield == Soundfield::FiveOne);
  REQUIRE(side.channels == std::vector<A>{{0, Channel::L}, {1, Channel::R}, {2, Channel::C},
                                          {3, Channel::LFE}, {4, Channel::Ls}, {5, Channel::Rs}});
  const auto back = auto_map({"FL", "FR", "FC", "LFE", "BL", "BR"});
  REQUIRE(back.channels[4] == A{4, Channel::Ls});

  // FFmpeg 7.1 order: FL FR FC LFE BL BR SL SR.
  const auto seven = auto_map({"FL", "FR", "FC", "LFE", "BL", "BR", "SL", "SR"});
  REQUIRE(seven.soundfield == Soundfield::SevenOne);
  REQUIRE(std::find(seven.channels.begin(), seven.channels.end(), A{6, Channel::Ls}) != seven.channels.end());
  REQUIRE(std::find(seven.channels.begin(), seven.channels.end(), A{4, Channel::Lrs}) != seven.channels.end());

  std::vector<dcp::Finding> f;
  const auto unl = auto_map({"USR0", "USR1", "USR2", "USR3", "USR4", "USR5"}, &f);
  REQUIRE(unl.channels.size() == 6);
  REQUIRE(dcp::has_rule(f, "AUDIO-ASSUMED-ORDER"));

  REQUIRE_THROWS_AS(auto_map({"FL", "FR"}), dcp::Error);  // stereo: explicit map only
  REQUIRE_THROWS_AS(auto_map({"FC"}), dcp::Error);
}

TEST_CASE("channel map validation", "[audio][mapping]") {
  auto base = auto_map({"FL", "FR", "FC", "LFE", "SL", "SR"});
  REQUIRE(validate(base, {6}).empty());

  auto hi = base;
  hi.channels.push_back({0, Channel::HI, 1});
  REQUIRE(validate(hi, {6, 1}).empty());
  REQUIRE(dcp::has_rule(validate(hi, {6}), "AUDIO-MAP-SOURCE"));  // stream 1 missing

  auto dup = base;
  dup.channels.push_back({5, Channel::VIN});
  REQUIRE(dcp::has_rule(validate(dup, {6}), "AUDIO-MAP-DUPLICATE"));

  auto rear = base;
  rear.channels.push_back({0, Channel::Lrs, 1});
  REQUIRE(dcp::has_rule(validate(rear, {6, 1}), "AUDIO-MAP-SOUNDFIELD"));

  auto unused = base;
  unused.channels.push_back({0, static_cast<Channel>(9), 1});
  REQUIRE(dcp::has_rule(validate(unused, {6, 1}), "AUDIO-MAP-POSITION"));

  auto missing = base;
  missing.channels.erase(missing.channels.begin() + 2);  // no C
  REQUIRE(dcp::has_rule(validate(missing, {6}), "AUDIO-MAP-MISSING"));
}

TEST_CASE("MCA labels follow the soundfield", "[audio][mca]") {
  auto five = auto_map({"FL", "FR", "FC", "LFE", "SL", "SR"});
  five.channels.push_back({0, Channel::HI, 1});
  five.channels.push_back({0, Channel::VIN, 2});
  std::vector<std::string> sym;
  for (const auto& l : mca_labels(five)) sym.push_back(l.symbol);
  REQUIRE(sym == std::vector<std::string>{"L", "R", "C", "LFE", "Ls", "Rs", "HI", "VIN"});
  REQUIRE(soundfield_symbol(Soundfield::FiveOne) == "51");

  sym.clear();
  for (const auto& l : mca_labels(auto_map({"FL", "FR", "FC", "LFE", "BL", "BR", "SL", "SR"}))) sym.push_back(l.symbol);
  REQUIRE(sym == std::vector<std::string>{"L", "R", "C", "LFE", "Lss", "Rss", "Lrs", "Rrs"});
  REQUIRE(soundfield_symbol(Soundfield::SevenOne) == "71");
}

TEST_CASE("peak meter: sample peak vs true peak", "[audio][meter]") {
  // Full-scale sine at fs/4 sampled 45 degrees off its peaks: every sample
  // is +-0.7071, the waveform between samples reaches 1.0.
  std::vector<float> x(4800);
  for (std::size_t i = 0; i < x.size(); ++i) {
    x[i] = static_cast<float>(std::sin(std::numbers::pi / 2.0 * static_cast<double>(i) + std::numbers::pi / 4.0));
  }
  // Measure the steady state: an abrupt start or end from silence really
  // does overshoot (Gibbs), by about 1% here.
  PeakMeter m;
  m.process(x.data(), 100);
  m.reset_peaks();
  m.process(x.data() + 100, x.size() - 100);
  REQUIRE(m.sample_peak() == Approx(std::sqrt(0.5)).margin(1e-6));
  REQUIRE(m.true_peak() == Approx(1.0).margin(0.002));
  PeakMeter edge;
  edge.process(x.data(), x.size());
  edge.flush();
  REQUIRE(edge.true_peak() > 1.0);  // onset overshoot is a real inter-sample peak
  REQUIRE(PeakMeter::to_db(m.sample_peak()) == Approx(-3.01).margin(0.01));

  // Low-frequency sine: true peak ~ sample peak.
  for (std::size_t i = 0; i < x.size(); ++i) x[i] = 0.5f * static_cast<float>(std::sin(2.0 * std::numbers::pi * 997.0 * static_cast<double>(i) / 48000.0));
  PeakMeter m2;
  m2.process(x.data(), x.size());
  REQUIRE(m2.true_peak() == Approx(0.5).margin(0.002));
  REQUIRE(m2.true_peak() >= m2.sample_peak());
}

namespace {
// A synthetic 48 kHz stream: channel c is the constant values[c], for `total` samples.
Stream constant_stream(std::vector<float> values, std::int64_t total) {
  auto remaining = std::make_shared<std::int64_t>(total);
  Stream s;
  s.channels = static_cast<int>(values.size());
  s.read = [values, remaining](std::int64_t n, std::vector<std::vector<float>>& planes) {
    const auto got = std::min(n, *remaining);
    *remaining -= got;
    planes.resize(values.size());
    for (std::size_t c = 0; c < values.size(); ++c) planes[c].assign(static_cast<std::size_t>(got), values[c]);
    return got;
  };
  return s;
}
std::int32_t sample_at(const std::vector<std::uint8_t>& unit, std::size_t sample, int position) {
  const std::size_t o = (sample * 16 + static_cast<std::size_t>(position - 1)) * 3;
  const auto u = static_cast<std::uint32_t>(unit[o] | (unit[o + 1] << 8) | (unit[o + 2] << 16));
  return static_cast<std::int32_t>(u << 8) >> 8;  // sign-extend
}
}  // namespace

TEST_CASE("sound track rendering: routing, length and padding", "[audio][render]") {
  const std::vector<float> v{0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f};
  auto map = auto_map({"FL", "FR", "FC", "LFE", "SL", "SR"});
  map.channels.push_back({0, Channel::HI, 1});

  SECTION("audio shorter than picture is padded") {
    std::vector<Stream> streams{constant_stream(v, 2000 * 10 + 500), constant_stream({0.05f}, 2000 * 12)};
    std::vector<std::vector<std::uint8_t>> units;
    const auto rep = render_sound_track(streams, map, dcp::Rational(24), 12,
                                        [&](std::int64_t i, std::span<const std::uint8_t> b) {
                                          REQUIRE(i == static_cast<std::int64_t>(units.size()));
                                          units.emplace_back(b.begin(), b.end());
                                        });
    REQUIRE(units.size() == 12);
    REQUIRE(units[0].size() == packed_bytes(2000));
    REQUIRE(rep.padded_samples == 2000 + 1500);
    REQUIRE(dcp::has_rule(rep.findings, "AUDIO-PADDED"));
    for (int p = 1; p <= 6; ++p) REQUIRE(sample_at(units[0], 7, p) == quantize24(v[static_cast<std::size_t>(p - 1)]));
    REQUIRE(sample_at(units[0], 7, 7) == quantize24(0.05f));  // HI from stream 1
    for (int p : {8, 9, 10, 11, 12, 13, 14, 15, 16}) REQUIRE(sample_at(units[0], 7, p) == 0);
    REQUIRE(sample_at(units[10], 499, 1) == quantize24(0.1f));  // last real sample
    REQUIRE(sample_at(units[10], 500, 1) == 0);                 // silence after it
    REQUIRE(rep.channels[0].sample_peak == Approx(0.1).margin(1e-6));
    REQUIRE(rep.channels[8].sample_peak == 0.0);
  }
  SECTION("audio longer than picture is truncated") {
    std::vector<Stream> streams{constant_stream(v, 2000 * 20), constant_stream({0.05f}, 2000 * 20)};
    std::int64_t count = 0;
    const auto rep = render_sound_track(streams, map, dcp::Rational(24), 15, [&](auto, auto) { ++count; });
    REQUIRE(count == 15);
    REQUIRE(rep.padded_samples == 0);
    REQUIRE(rep.truncated_samples == 2000 * 5);
    REQUIRE(dcp::has_rule(rep.findings, "AUDIO-TRUNCATED"));
  }
  SECTION("clipping is reported") {
    std::vector<Stream> streams{constant_stream({1.2f, 0, 0, 0, 0, 0}, 2000), constant_stream({0.0f}, 2000)};
    const auto rep = render_sound_track(streams, map, dcp::Rational(24), 1, [](auto, auto) {});
    REQUIRE(rep.channels[0].clipped == 2000);
    REQUIRE(dcp::has_rule(rep.findings, "AUDIO-CLIPPED"));
  }
  SECTION("invalid inputs throw") {
    std::vector<Stream> one{constant_stream(v, 2000)};
    REQUIRE_THROWS_AS(render_sound_track(one, map, dcp::Rational(24), 1, [](auto, auto) {}), dcp::Error);  // HI stream missing
    std::vector<Stream> two{constant_stream(v, 2000), constant_stream({0.0f}, 2000)};
    REQUIRE_THROWS_AS(render_sound_track(two, map, dcp::Rational(24000, 1001), 1, [](auto, auto) {}), dcp::Error);
  }
}
