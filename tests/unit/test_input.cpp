#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>

#include "dcp/core/error.hpp"
#include "dcp/input/audio_source.hpp"
#include "dcp/input/ffmpeg_info.hpp"
#include "dcp/input/video_source.hpp"

// Fixtures come from tools/make_test_media.py (ctest fixture "test_media").

using namespace dcp::input;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {
const fs::path kMedia = DCP_TEST_MEDIA_DIR;

struct Range { float lo = 1e9f, hi = -1e9f; };
Range range_of(const std::vector<float>& v) {
  const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
  return {*lo, *hi};
}
}  // namespace

TEST_CASE("FFmpeg build info is reported", "[input]") {
  const auto info = ffmpeg_build_info();
  REQUIRE_FALSE(info.version.empty());
  REQUIRE_FALSE(info.license.empty());
}

TEST_CASE("8-bit PNG sequence decodes to exact float RGB", "[input][video]") {
  auto src = VideoSource::open_sequence((kMedia / "png_seq" / "f_%06d.png").string(), dcp::Rational(24), 1000);
  const auto& info = src->info();
  REQUIRE(info.width == 64);
  REQUIRE(info.height == 36);
  REQUIRE(info.frame_rate == dcp::Rational(24));
  REQUIRE_FALSE(info.drop_frame_rate());

  dcp::ImageF32 img;
  REQUIRE(src->read(img));  // red
  REQUIRE(img.width == 64);
  REQUIRE(range_of(img.r).lo == Approx(1.0f).margin(1e-6));
  REQUIRE(range_of(img.g).hi == Approx(0.0f).margin(1e-6));
  REQUIRE(range_of(img.b).hi == Approx(0.0f).margin(1e-6));

  REQUIRE(src->read(img));  // 0x80 grey
  for (const auto* plane : {&img.r, &img.g, &img.b}) {
    const auto r = range_of(*plane);
    REQUIRE(r.lo == Approx(128.0f / 255.0f).margin(1e-5));
    REQUIRE(r.hi == Approx(128.0f / 255.0f).margin(1e-5));
  }

  REQUIRE(src->read(img));  // white
  REQUIRE(range_of(img.g).lo == Approx(1.0f).margin(1e-6));
  REQUIRE_FALSE(src->read(img));
  REQUIRE(src->position() == 3);
}

TEST_CASE("16-bit TIFF sequence keeps 16-bit precision", "[input][video]") {
  auto src = VideoSource::open_sequence((kMedia / "tiff16_seq" / "t_%04d.tif").string(), dcp::Rational(25));
  REQUIRE(src->info().bits_per_component == 16);
  dcp::ImageF32 img;
  int frames = 0;
  while (src->read(img)) {
    ++frames;
    // (32896, 1, 65535): G = 1/65535 is invisible to any 8-bit path.
    REQUIRE(range_of(img.r).lo == Approx(32896.0f / 65535.0f).margin(1e-7));
    REQUIRE(range_of(img.r).hi == Approx(32896.0f / 65535.0f).margin(1e-7));
    REQUIRE(range_of(img.g).lo == Approx(1.0f / 65535.0f).margin(1e-9));
    REQUIRE(range_of(img.b).lo == 1.0f);
  }
  REQUIRE(frames == 2);
}

TEST_CASE("16-bit PNG decodes exactly", "[input][video]") {
  auto src = VideoSource::open(kMedia / "png16.png");
  dcp::ImageF32 img;
  REQUIRE(src->read(img));
  REQUIRE(range_of(img.r).lo == 1.0f);
  REQUIRE(range_of(img.g).lo == Approx(32768.0f / 65535.0f).margin(1e-7));
  REQUIRE(range_of(img.b).hi == 0.0f);
}

TEST_CASE("float EXR goes through the swscale fallback", "[input][video]") {
  auto src = VideoSource::open(kMedia / "float.exr");
  REQUIRE(src->info().codec == "exr");
  dcp::ImageF32 img;
  REQUIRE(src->read(img));
  // Source was (65535, 32768, 0) / 65535; the fallback is not bit-exact.
  REQUIRE(range_of(img.r).lo == Approx(1.0f).margin(1e-3));
  REQUIRE(range_of(img.g).lo == Approx(0.5f).margin(1e-3));
  REQUIRE(range_of(img.b).hi == Approx(0.0f).margin(1e-3));
}

namespace {
// Expected RGB for Y'=1, Cr=+0.5, Cb=c, from the YCbCr definition.
std::array<float, 3> yuv_to_rgb(float kr, float kb, float cb, float cr) {
  const float kg = 1.0f - kr - kb;
  const float r = 1.0f + 2.0f * (1.0f - kr) * cr;
  const float b = 1.0f + 2.0f * (1.0f - kb) * cb;
  return {r, (1.0f - kr * r - kb * b) / kg, b};
}
}  // namespace

TEST_CASE("10-bit 4:2:2 YUV: matrix, range and co-sited chroma", "[input][video]") {
  const float cb = -100.0f / 896.0f;  // 412 in 10-bit limited
  const float cr = 448.0f / 896.0f;   // 960

  auto check = [&](VideoSource& src, float kr, float kb) {
    dcp::ImageF32 img;
    REQUIRE(src.read(img));
    REQUIRE(img.width == 8);
    // Chroma columns alternate 412 / 612 (Cb = -c / +c). Co-sited siting:
    // even luma x = 2i takes chroma i exactly; odd x averages chroma i and
    // i + 1 (-> 0), except the last column, whose right neighbour is the
    // edge sample repeated.
    auto chroma = [&](int i) { return (i % 2 == 0) ? cb : -cb; };
    for (int x = 0; x < 8; ++x) {
      const int i = x / 2;
      const float c = (x % 2 == 0) ? chroma(i) : 0.5f * (chroma(i) + chroma(std::min(i + 1, 3)));
      const auto e = yuv_to_rgb(kr, kb, c, cr);
      const auto px = static_cast<std::size_t>(8 + x);  // second row
      REQUIRE(img.r[px] == Approx(e[0]).margin(1e-5));
      REQUIRE(img.g[px] == Approx(e[1]).margin(1e-5));
      REQUIRE(img.b[px] == Approx(e[2]).margin(1e-5));
    }
  };

  SECTION("untagged, height < 720 -> BT.601") {
    auto src = VideoSource::open(kMedia / "yuv422p10.y4m");
    REQUIRE(src->info().pixel_format == "yuv422p10le");
    check(*src, 0.299f, 0.114f);
  }
  SECTION("explicit BT.709 override") {
    auto src = VideoSource::open(kMedia / "yuv422p10.y4m", {.matrix = YuvMatrix::BT709});
    check(*src, 0.2126f, 0.0722f);
  }
}

TEST_CASE("tagged BT.709 ProRes: metadata and limited-range white", "[input][video]") {
  auto src = VideoSource::open(kMedia / "prores_white_709.mov");
  const auto& info = src->info();
  REQUIRE(info.codec == "prores");
  REQUIRE(info.width == 128);
  REQUIRE(info.height == 72);
  REQUIRE(info.frame_rate == dcp::Rational(24));
  REQUIRE(info.frame_count == 24);
  REQUIRE(info.bits_per_component == 10);
  REQUIRE(info.color.matrix == "bt709");
  REQUIRE(info.color.transfer == "bt709");
  REQUIRE(info.color.range == "tv");

  dcp::ImageF32 img;
  int frames = 0;
  while (src->read(img)) {
    ++frames;
    // 10-bit Y=940, Cb=Cr=512 -> RGB 1.0 after limited-range expansion.
    for (const auto* plane : {&img.r, &img.g, &img.b}) {
      const auto r = range_of(*plane);
      REQUIRE(r.lo == Approx(1.0f).margin(1e-6));
      REQUIRE(r.hi == Approx(1.0f).margin(1e-6));
    }
  }
  REQUIRE(frames == 24);
}

TEST_CASE("23.976 source is flagged as a drop-frame rate", "[input][video]") {
  auto src = VideoSource::open(kMedia / "prores_grey_23976.mov");
  REQUIRE(src->info().frame_rate == dcp::Rational(24000, 1001));
  REQUIRE(src->info().drop_frame_rate());
  REQUIRE(src->info().color.matrix == "unknown");
  dcp::ImageF32 img;
  int frames = 0;
  while (src->read(img)) ++frames;
  REQUIRE(frames == 10);
  REQUIRE(img.width == 1280);
  // Mid grey survives the YUV round trip to within 10-bit quantization.
  REQUIRE(range_of(img.g).lo == Approx(128.0f / 255.0f).margin(0.003));
}

TEST_CASE("missing files and streams throw dcp::Error", "[input]") {
  REQUIRE_THROWS_AS(VideoSource::open(kMedia / "does_not_exist.mov"), dcp::Error);
  REQUIRE_THROWS_AS(VideoSource::open(kMedia / "dc_48k_51.wav"), dcp::Error);  // no video
  REQUIRE_THROWS_AS(AudioSource::open(kMedia / "png_seq" / "f_001000.png"), dcp::Error);  // no audio
  REQUIRE_THROWS_AS(VideoSource::open_sequence("x_%04d.png", dcp::Rational(0)), dcp::Error);
}

TEST_CASE("48 kHz 5.1 WAV passes through sample-exact", "[input][audio]") {
  auto src = AudioSource::open(kMedia / "dc_48k_51.wav");
  const auto& info = src->info();
  REQUIRE(info.sample_rate == 48000);
  REQUIRE(info.channels == 6);
  REQUIRE(info.channel_layout == "5.1(side)");
  REQUIRE(info.channel_names == std::vector<std::string>{"FL", "FR", "FC", "LFE", "SL", "SR"});
  REQUIRE(info.bits_per_sample == 24);

  std::vector<std::vector<float>> planes;
  std::int64_t total = 0;
  bool first = true;
  for (;;) {
    const auto n = src->read(2000, planes);  // one 24 fps edit unit
    if (n == 0) break;
    total += n;
    if (first) {
      for (std::size_t ch = 0; ch < 6; ++ch) {
        const auto r = range_of(planes[ch]);
        const float expect = 0.1f * static_cast<float>(ch + 1);
        REQUIRE(r.lo == Approx(expect).margin(1e-6));
        REQUIRE(r.hi == Approx(expect).margin(1e-6));
      }
      first = false;
    }
  }
  REQUIRE(total == 96000);
  REQUIRE(src->position() == 96000);
}

TEST_CASE("44.1 kHz stereo is resampled to 48 kHz", "[input][audio]") {
  auto src = AudioSource::open(kMedia / "sine_44k1_stereo.wav");
  REQUIRE(src->info().sample_rate == 44100);
  REQUIRE(src->info().duration_samples == 44100);
  std::vector<std::vector<float>> planes;
  std::int64_t total = 0;
  float peak = 0.0f;
  double energy = 0.0;
  for (std::int64_t n; (n = src->read(4800, planes)) > 0;) {
    total += n;
    for (float v : planes[0]) {
      peak = std::max(peak, std::abs(v));
      energy += static_cast<double>(v) * v;
    }
  }
  // 1 s of audio -> 48000 samples (allow the resampler's edge rounding).
  REQUIRE(std::abs(total - 48000) <= 2);
  REQUIRE(peak == Approx(0.5f).margin(0.01));
  // RMS of a 0.5 sine is 0.5/sqrt(2).
  REQUIRE(std::sqrt(energy / static_cast<double>(total)) == Approx(0.5 / std::sqrt(2.0)).margin(0.005));
}

TEST_CASE("audio track of a movie file", "[input][audio]") {
  auto src = AudioSource::open(kMedia / "prores_white_709.mov");
  REQUIRE(src->info().channels == 2);
  REQUIRE(src->info().sample_rate == 48000);
  std::vector<std::vector<float>> planes;
  REQUIRE(src->read(2000, planes) == 2000);
  REQUIRE(range_of(planes[0]).lo == Approx(0.25f).margin(1e-6));
  REQUIRE(range_of(planes[1]).hi == Approx(-0.25f).margin(1e-6));
  REQUIRE_THROWS_AS(AudioSource::open(kMedia / "prores_white_709.mov", {.stream_index = 0}), dcp::Error);
}
