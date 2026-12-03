#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "dcp/core/error.hpp"
#include "dcp/image/color.hpp"

using namespace dcp::color;
using Catch::Approx;
using CV = std::array<std::uint16_t, 3>;

// Golden values come from tools/color_reference.py (independent float64
// implementation). None of them lies within 0.01 of a rounding boundary.

TEST_CASE("Rec.709 NPM matches SPEC.md coefficients", "[color]") {
  const Mat3 m = normalized_primary_matrix(kRec709);
  const Mat3 spec{0.4124, 0.3576, 0.1805, 0.2126, 0.7152, 0.0722, 0.0193, 0.1192, 0.9505};
  for (std::size_t i = 0; i < 9; ++i) REQUIRE(m[i] == Approx(spec[i]).margin(1e-4));
}

TEST_CASE("NPM maps RGB white to the white point with Y = 1", "[color]") {
  for (const auto& cs : {kRec709, kP3D65, kP3DCI}) {
    const auto w = mul_vec(normalized_primary_matrix(cs), {1, 1, 1});
    const auto expect = white_xyz(cs.white);
    for (int i = 0; i < 3; ++i) REQUIRE(w[static_cast<std::size_t>(i)] == Approx(expect[static_cast<std::size_t>(i)]).margin(1e-12));
    REQUIRE(w[1] == Approx(1.0).margin(1e-12));
  }
}

TEST_CASE("Bradford adaptation maps D65 white to DCI white", "[color]") {
  const auto w = mul_vec(bradford(kD65, kDciWhite), white_xyz(kD65));
  const auto dci = white_xyz(kDciWhite);
  for (std::size_t i = 0; i < 3; ++i) REQUIRE(w[i] == Approx(dci[i]).margin(1e-12));
  const Mat3 id = bradford(kD65, kD65);
  for (std::size_t i = 0; i < 9; ++i) REQUIRE(id[i] == Approx(i % 4 == 0 ? 1.0 : 0.0).margin(1e-12));
}

TEST_CASE("matrix inverse", "[color]") {
  const Mat3 m = normalized_primary_matrix(kP3D65);
  const Mat3 p = multiply(m, invert(m));
  for (std::size_t i = 0; i < 9; ++i) REQUIRE(p[i] == Approx(i % 4 == 0 ? 1.0 : 0.0).margin(1e-12));
  REQUIRE_THROWS_AS(invert(Mat3{1, 2, 3, 2, 4, 6, 0, 0, 1}), dcp::Error);
}

TEST_CASE("XYZ 12-bit quantization", "[color]") {
  REQUIRE(encode_xyz12(0.0f) == 0);
  REQUIRE(encode_xyz12(-0.1f) == 0);
  REQUIRE(encode_xyz12(std::numeric_limits<float>::quiet_NaN()) == 0);
  REQUIRE(encode_xyz12(1.0f) == 3960);                     // reference white Y at 48 cd/m^2
  REQUIRE(encode_xyz12(52.37f / 48.0f) == 4095);           // peak of the code range
  REQUIRE(encode_xyz12(2.0f) == 4095);                     // clamp
  // Monotonic, no gaps larger than expected, never above 4095.
  std::uint16_t prev = 0;
  for (int i = 0; i <= 20000; ++i) {
    const auto cv = encode_xyz12(static_cast<float>(i) / 10000.0f);
    REQUIRE(cv >= prev);
    REQUIRE(cv <= 4095);
    prev = cv;
  }
}

TEST_CASE("transfer functions", "[color]") {
  REQUIRE(linearize(Transfer::BT1886, 1.0f) == Approx(1.0f));
  REQUIRE(linearize(Transfer::BT1886, 0.5f) == Approx(0.18946f).margin(1e-5));
  REQUIRE(linearize(Transfer::Gamma26, 0.5f) == Approx(0.16494f).margin(1e-5));
  REQUIRE(linearize(Transfer::sRGB, 0.04f) == Approx(0.04f / 12.92f));
  REQUIRE(linearize(Transfer::sRGB, 0.5f) == Approx(0.21404f).margin(1e-5));
  REQUIRE(linearize(Transfer::sRGB, -1.0f) == 0.0f);
  // PQ: code 1.0 = 10000 cd/m^2; 0.5081 ~ 100 cd/m^2 (ST 2084 table).
  REQUIRE(linearize(Transfer::PQ, 1.0f) == Approx(1.0f).margin(1e-5));
  REQUIRE(linearize(Transfer::PQ, 0.0f) == 0.0f);
  REQUIRE(linearize(Transfer::PQ, 0.50808f) * 10000.0f == Approx(100.0f).margin(0.1f));
}

TEST_CASE("golden pixels: Rec.709 / BT.1886, D65 white kept", "[color][golden]") {
  const Pipeline p(PipelineOptions::from_preset(Preset::Rec709));
  REQUIRE(p.process_pixel(1, 1, 1) == CV{3883, 3960, 4092});
  REQUIRE(p.process_pixel(0, 0, 0) == CV{0, 0, 0});
  REQUIRE(p.process_pixel(0.5f, 0.5f, 0.5f) == CV{2048, 2088, 2158});
  REQUIRE(p.process_pixel(1, 0, 0) == CV{2817, 2183, 868});
  REQUIRE(p.process_pixel(0, 1, 0) == CV{2666, 3481, 1747});
  REQUIRE(p.process_pixel(0, 0, 1) == CV{2050, 1441, 3884});
}

TEST_CASE("golden pixels: Bradford and P3", "[color][golden]") {
  auto o = PipelineOptions::from_preset(Preset::Rec709);
  o.bradford_to_dci_white = true;
  REQUIRE(Pipeline(o).process_pixel(1, 1, 1) == CV{3794, 3960, 3890});

  REQUIRE(Pipeline(PipelineOptions::from_preset(Preset::P3_D65)).process_pixel(1, 1, 1) == CV{3883, 3960, 4092});
  const Pipeline dci(PipelineOptions::from_preset(Preset::P3_DCI));
  REQUIRE(dci.process_pixel(1, 1, 1) == CV{3794, 3960, 3890});
  REQUIRE(dci.process_pixel(1, 0, 0) == CV{2901, 2171, 0});  // Z of DCI red is exactly 0
}

TEST_CASE("XYZ passthrough only quantizes", "[color]") {
  const Pipeline p(PipelineOptions::from_preset(Preset::XYZ));
  REQUIRE(p.process_pixel(0, 0.5f, 1) == CV{0, 2048, 4095});
  REQUIRE(p.process_pixel(-1, 2, 3960.0f / 4095.0f) == CV{0, 4095, 3960});
}

TEST_CASE("Pipeline::process matches process_pixel", "[color]") {
  const Pipeline p(PipelineOptions::from_preset(Preset::Rec709));
  dcp::ImageF32 in(4, 2);
  for (std::size_t i = 0; i < in.pixels(); ++i) {
    in.r[i] = static_cast<float>(i) / 7.0f;
    in.g[i] = 1.0f - static_cast<float>(i) / 7.0f;
    in.b[i] = 0.25f;
  }
  dcp::ImageXYZ12 out;
  p.process(in, out);
  REQUIRE(out.width == 4);
  REQUIRE(out.height == 2);
  for (std::size_t i = 0; i < in.pixels(); ++i) {
    REQUIRE(CV{out.x[i], out.y[i], out.z[i]} == p.process_pixel(in.r[i], in.g[i], in.b[i]));
  }
  dcp::ImageF32 bad(4, 2);
  bad.g.pop_back();
  REQUIRE_THROWS_AS(p.process(bad, out), dcp::Error);
}
