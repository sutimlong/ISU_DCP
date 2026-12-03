#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <numeric>

#include "dcp/core/error.hpp"
#include "dcp/image/container.hpp"
#include "dcp/image/frame_rate.hpp"
#include "dcp/image/framer.hpp"
#include "dcp/image/placement.hpp"
#include "dcp/image/resample.hpp"

using namespace dcp::image;
using dcp::Rational;
using Catch::Approx;

// ---------------------------------------------------------------- containers

TEST_CASE("Bv2.1 container sizes", "[image][container]") {
  REQUIRE(size_of(Container::Flat2K).width == 1998);
  REQUIRE(size_of(Container::Flat2K).height == 1080);
  REQUIRE(size_of(Container::Scope2K).width == 2048);
  REQUIRE(size_of(Container::Scope2K).height == 858);
  REQUIRE(size_of(Container::Flat4K).width == 3996);
  REQUIRE(size_of(Container::Flat4K).height == 2160);
  REQUIRE(size_of(Container::Scope4K).width == 4096);
  REQUIRE(size_of(Container::Scope4K).height == 1716);
  REQUIRE(parse_container("2k-scope") == Container::Scope2K);
  REQUIRE_THROWS_AS(parse_container("2k-full"), dcp::Error);
  REQUIRE_THROWS_AS(parse_container("full"), dcp::Error);
  REQUIRE_THROWS_AS(parse_container("flat"), dcp::Error);
}

TEST_CASE("frame rate rules (RDD 52 Table 1)", "[image][container]") {
  auto sev = [](Container c, Rational r, bool stereo = false) { return check_frame_rate(c, r, stereo).severity; };
  for (int f : {24, 25, 48}) {
    REQUIRE(sev(Container::Flat2K, Rational(f)) == Severity::Ok);
    REQUIRE(sev(Container::Scope2K, Rational(f), true) == Severity::Ok);
  }
  for (int f : {30, 50, 60, 96, 120}) REQUIRE(sev(Container::Flat2K, Rational(f)) == Severity::Warning);
  REQUIRE(sev(Container::Flat2K, Rational(23)) == Severity::Error);
  REQUIRE(sev(Container::Flat2K, Rational(24000, 1001)) == Severity::Error);
  REQUIRE(sev(Container::Flat4K, Rational(24)) == Severity::Ok);
  REQUIRE(sev(Container::Flat4K, Rational(25)) == Severity::Error);
  REQUIRE(sev(Container::Scope4K, Rational(48)) == Severity::Error);
  REQUIRE(sev(Container::Flat4K, Rational(24), true) == Severity::Error);  // 4K 3D
}

// ---------------------------------------------------------------- placement

TEST_CASE("nearest integer with symmetric padding", "[image][placement]") {
  REQUIRE(nearest_with_even_remainder(1920.0, 1998) == 1920);
  REQUIRE(nearest_with_even_remainder(837.05, 1080) == 838);
  REQUIRE(nearest_with_even_remainder(1587.3, 2048) == 1588);
  REQUIRE(nearest_with_even_remainder(5000.0, 1998) == 1998);
  REQUIRE(nearest_with_even_remainder(100.2, 101) == 101);
  REQUIRE(nearest_with_even_remainder(99.9, 101) == 99);
}

TEST_CASE("fit placement table", "[image][placement]") {
  struct Case { int w, h; Rational sar; Container c; Rect dst; };
  const Case cases[] = {
      {1920, 1080, {1, 1}, Container::Flat2K, {39, 0, 1920, 1080}},    // 1.78 pillarbox
      {1440, 1080, {4, 3}, Container::Flat2K, {39, 0, 1920, 1080}},    // anamorphic HD
      {1440, 1080, {1, 1}, Container::Flat2K, {279, 0, 1440, 1080}},   // 4:3
      {1998, 1080, {1, 1}, Container::Flat2K, {0, 0, 1998, 1080}},     // native flat
      {3996, 2160, {1, 1}, Container::Flat2K, {0, 0, 1998, 1080}},     // 4K flat -> 2K
      {2048, 858, {1, 1}, Container::Flat2K, {0, 121, 1998, 838}},     // scope letterboxed in flat
      {1998, 1080, {1, 1}, Container::Scope2K, {230, 0, 1588, 858}},   // flat pillarboxed in scope
      {1920, 1080, {1, 1}, Container::Scope2K, {261, 0, 1526, 858}},
      {4096, 1716, {1, 1}, Container::Scope2K, {0, 0, 2048, 858}},
      {3840, 2160, {1, 1}, Container::Flat4K, {78, 0, 3840, 2160}},    // UHD
  };
  for (const auto& t : cases) {
    const auto p = place(t.w, t.h, t.sar, t.c);
    INFO(t.w << "x" << t.h << " sar " << t.sar.num << "/" << t.sar.den << " -> " << to_string(t.c));
    REQUIRE(p.destination == t.dst);
    REQUIRE(p.source == Rect{0, 0, t.w, t.h});
    // Bars are symmetric.
    REQUIRE(p.container_width - p.destination.width == 2 * p.destination.x);
    REQUIRE(p.container_height - p.destination.height == 2 * p.destination.y);
  }
  REQUIRE(place(1998, 1080, {1, 1}, Container::Flat2K).identity());
  REQUIRE_FALSE(place(3996, 2160, {1, 1}, Container::Flat2K).identity());
  REQUIRE_THROWS_AS(place(0, 1080, {1, 1}, Container::Flat2K), dcp::Error);
}

TEST_CASE("fill placement crops symmetrically", "[image][placement]") {
  const auto p = place(1920, 1080, {1, 1}, Container::Flat2K, FitMode::Fill);
  REQUIRE(p.destination == Rect{0, 0, 1998, 1080});
  REQUIRE(p.source == Rect{0, 21, 1920, 1038});  // 1920 / 1.85 = 1037.8
  const auto q = place(2048, 858, {1, 1}, Container::Flat2K, FitMode::Fill);
  REQUIRE(q.source.height == 858);
  REQUIRE(q.source.width == 1588);  // 858 * 1.85 = 1587.3
  REQUIRE(q.source.x == 230);
}

// ---------------------------------------------------------------- resampler

TEST_CASE("resampler taps are normalized", "[image][resample]") {
  for (auto f : {Filter::Lanczos3, Filter::Bicubic, Filter::Bilinear}) {
    for (auto [in, out] : {std::pair{3840, 1998}, {1920, 1920}, {858, 1080}, {7, 3}, {3, 11}}) {
      for (const auto& t : make_taps(in, out, f)) {
        const float sum = std::accumulate(t.weights.begin(), t.weights.end(), 0.0f);
        REQUIRE(sum == Approx(1.0f).margin(1e-5));
        REQUIRE(t.start >= 0);
        REQUIRE(t.start + static_cast<int>(t.weights.size()) <= in);
      }
    }
  }
}

TEST_CASE("resampler preserves flat fields and copies identity exactly", "[image][resample]") {
  std::vector<float> src(1000 * 10, 0.7f), dst(333 * 7);
  resize_plane(src.data(), 1000, 10, dst.data(), 333, 7);
  for (float v : dst) REQUIRE(v == Approx(0.7f).margin(1e-5));

  std::vector<float> ramp(64 * 4), same(64 * 4);
  for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = static_cast<float>(i) / 255.0f;
  resize_plane(ramp.data(), 64, 4, same.data(), 64, 4);
  REQUIRE(same == ramp);
}

TEST_CASE("resampler: downscale averages, upscale keeps ramps linear", "[image][resample]") {
  // Alternating 0/1 columns downscaled 2x -> ~0.5 (anti-aliased, not 0 or 1).
  std::vector<float> stripes(200 * 2), half(100 * 2);
  for (std::size_t i = 0; i < stripes.size(); ++i) stripes[i] = (i % 2) ? 1.0f : 0.0f;
  resize_plane(stripes.data(), 200, 2, half.data(), 100, 2);
  for (int x = 5; x < 95; ++x) REQUIRE(half[static_cast<std::size_t>(x)] == Approx(0.5f).margin(0.02));

  // A linear ramp stays linear in the interior when upscaled. Catmull-Rom
  // and bilinear reproduce linear functions exactly; Lanczos-3 does not
  // (error ~2% of one source step), so it gets a looser bound.
  std::vector<float> ramp(50), up(150);
  for (int i = 0; i < 50; ++i) ramp[static_cast<std::size_t>(i)] = static_cast<float>(i) / 49.0f;
  for (auto [f, tol] : {std::pair{Filter::Lanczos3, 1e-3}, {Filter::Bicubic, 1e-5}, {Filter::Bilinear, 1e-5}}) {
    resize_plane(ramp.data(), 50, 1, up.data(), 150, 1, f);
    for (int x = 12; x < 138; ++x) {
      const float centre = (static_cast<float>(x) + 0.5f) / 3.0f - 0.5f;  // source coordinate
      REQUIRE(up[static_cast<std::size_t>(x)] == Approx(centre / 49.0f).margin(tol));
    }
  }
}

// ---------------------------------------------------------------- framer

namespace {
dcp::ImageF32 flat_image(int w, int h, float v) {
  dcp::ImageF32 img(w, h);
  std::fill(img.r.begin(), img.r.end(), v);
  std::fill(img.g.begin(), img.g.end(), v);
  std::fill(img.b.begin(), img.b.end(), v);
  return img;
}
float at(const std::vector<float>& p, int w, int x, int y) {
  return p[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
}
}  // namespace

TEST_CASE("framer pillarboxes HD into 2K flat with black bars", "[image][framer]") {
  const Framer f(1920, 1080, {1, 1}, Container::Flat2K);
  dcp::ImageF32 out;
  f.process(flat_image(1920, 1080, 1.0f), out);
  REQUIRE(out.width == 1998);
  REQUIRE(out.height == 1080);
  for (int y : {0, 539, 1079}) {
    REQUIRE(at(out.g, 1998, 0, y) == 0.0f);
    REQUIRE(at(out.g, 1998, 38, y) == 0.0f);
    REQUIRE(at(out.g, 1998, 39, y) == 1.0f);  // no scaling needed: exact
    REQUIRE(at(out.r, 1998, 1958, y) == 1.0f);
    REQUIRE(at(out.b, 1998, 1959, y) == 0.0f);
    REQUIRE(at(out.b, 1998, 1997, y) == 0.0f);
  }
}

TEST_CASE("framer scales UHD into 2K flat", "[image][framer]") {
  const Framer f(3840, 2160, {1, 1}, Container::Flat2K);
  dcp::ImageF32 out;
  f.process(flat_image(3840, 2160, 0.5f), out);
  REQUIRE(at(out.g, 1998, 38, 500) == 0.0f);
  REQUIRE(at(out.g, 1998, 39, 500) == Approx(0.5f).margin(1e-5));
  REQUIRE(at(out.g, 1998, 1000, 0) == Approx(0.5f).margin(1e-5));
  REQUIRE(at(out.g, 1998, 1958, 1079) == Approx(0.5f).margin(1e-5));
  REQUIRE(at(out.g, 1998, 1959, 500) == 0.0f);
}

TEST_CASE("framer fill mode crops the centre", "[image][framer]") {
  dcp::ImageF32 in(1920, 1080);
  for (int y = 0; y < 1080; ++y)
    for (int x = 0; x < 1920; ++x) {
      const auto i = static_cast<std::size_t>(y) * 1920 + static_cast<std::size_t>(x);
      in.r[i] = in.g[i] = in.b[i] = static_cast<float>(y) / 1079.0f;  // vertical ramp
    }
  const Framer f(1920, 1080, {1, 1}, Container::Flat2K, FitMode::Fill);
  dcp::ImageF32 out;
  f.process(in, out);
  // Crop starts at source row 21 and ends at row 1058.
  REQUIRE(at(out.g, 1998, 999, 0) == Approx(21.0f / 1079.0f).margin(0.002));
  REQUIRE(at(out.g, 1998, 999, 1079) == Approx(1058.0f / 1079.0f).margin(0.002));
  REQUIRE(at(out.g, 1998, 0, 540) > 0.0f);  // no bars
  REQUIRE_THROWS_AS(f.process(flat_image(1280, 720, 0.0f), out), dcp::Error);
}

// ---------------------------------------------------------------- frame rate

TEST_CASE("frame rate plans", "[image][frame_rate]") {
  auto p = plan_frame_rate(Rational(24000, 1001));
  REQUIRE(p.target == 24);
  REQUIRE(p.relabel);
  REQUIRE(p.speed == Rational(1001, 1000));
  REQUIRE(p.compliance.severity == Severity::Ok);
  REQUIRE(p.audio_speed() == Approx(1.001));

  REQUIRE(plan_frame_rate(Rational(30000, 1001)).target == 30);
  REQUIRE(plan_frame_rate(Rational(48000, 1001)).target == 48);

  p = plan_frame_rate(Rational(25));
  REQUIRE(p.target == 25);
  REQUIRE_FALSE(p.relabel);
  REQUIRE(p.compliance.severity == Severity::Ok);

  p = plan_frame_rate(Rational(25), 24);  // PAL slow-down
  REQUIRE(p.speed == Rational(24, 25));
  REQUIRE(p.compliance.severity == Severity::Warning);
  REQUIRE(p.duration_factor() == Approx(25.0 / 24.0));

  REQUIRE(plan_frame_rate(Rational(24), 25).compliance.severity == Severity::Warning);  // 4.17%
  REQUIRE(plan_frame_rate(Rational(24000, 1001), 25).compliance.severity == Severity::Error);  // 4.27%
  REQUIRE(plan_frame_rate(Rational(30), 24).compliance.severity == Severity::Error);
  REQUIRE(plan_frame_rate(Rational(25, 2)).compliance.severity == Severity::Error);
}
