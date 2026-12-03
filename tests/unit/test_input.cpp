#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

#include "dcp/core/error.hpp"
#include "dcp/input/audio_source.hpp"
#include "dcp/input/ffmpeg_info.hpp"
#include "dcp/input/video_source.hpp"
#include "pixel_convert.hpp"  // internal to dcpinput (src/input)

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

TEST_CASE("CIE XYZ pixel formats are not taken for YCbCr or RGB", "[input][video]") {
  // xyz12 has three full-resolution 12-bit components and no RGB flag, so to
  // the exact converter it would look like 4:4:4 YCbCr. FFmpeg marks it with
  // AV_PIX_FMT_FLAG_XYZ only from libavutil 58.31 (FFmpeg 7.0); FFmpeg 6.1
  // (Ubuntu 24.04) does not have the flag.
  using dcp::input::detail::exact_supported;
  REQUIRE_FALSE(exact_supported(AV_PIX_FMT_XYZ12LE));
  REQUIRE_FALSE(exact_supported(AV_PIX_FMT_XYZ12BE));
  // What the exact converter is for ...
  REQUIRE(exact_supported(AV_PIX_FMT_YUV420P));
  REQUIRE(exact_supported(AV_PIX_FMT_YUV422P10LE));
  REQUIRE(exact_supported(AV_PIX_FMT_RGB24));
  REQUIRE(exact_supported(AV_PIX_FMT_RGB48LE));
  REQUIRE(exact_supported(AV_PIX_FMT_GBRP12LE));
  // ... and what it leaves to swscale.
  REQUIRE_FALSE(exact_supported(AV_PIX_FMT_PAL8));
  REQUIRE_FALSE(exact_supported(AV_PIX_FMT_GRAY8));
  REQUIRE_FALSE(exact_supported(AV_PIX_FMT_GBRPF32LE));
  REQUIRE_FALSE(exact_supported(AV_PIX_FMT_YUV411P));
  REQUIRE_FALSE(exact_supported(AV_PIX_FMT_NONE));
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

TEST_CASE("planar float RGB is copied as it is, every pixel", "[input][video]") {
  using namespace dcp::input::detail;
  REQUIRE(float_planar_supported(AV_PIX_FMT_GBRPF32));
  REQUIRE(float_planar_supported(AV_PIX_FMT_GBRAPF32));
  REQUIRE_FALSE(float_planar_supported(AV_PIX_FMT_GRAYF32));
  REQUIRE_FALSE(float_planar_supported(AV_PIX_FMT_RGB48LE));
  REQUIRE_FALSE(float_planar_supported(AV_PIX_FMT_NONE));

  // Plane order is G, B, R (, A). Values outside 0..1 have to survive.
  const auto value = [](int plane, int x, int y) {
    return static_cast<float>(plane * 100 + y * 10 + x) - 3.5f;
  };
  for (const AVPixelFormat fmt : {AV_PIX_FMT_GBRPF32, AV_PIX_FMT_GBRAPF32}) {
    const std::unique_ptr<AVFrame, void (*)(AVFrame*)> f(av_frame_alloc(), [](AVFrame* p) { av_frame_free(&p); });
    REQUIRE(f);
    f->format = fmt;
    f->width = 5;  // odd, so the rows carry padding
    f->height = 3;
    REQUIRE(av_frame_get_buffer(f.get(), 0) == 0);
    const int planes = fmt == AV_PIX_FMT_GBRAPF32 ? 4 : 3;
    std::vector<float> row(static_cast<std::size_t>(f->width));
    for (int p = 0; p < planes; ++p) {
      REQUIRE(f->linesize[p] > f->width * static_cast<int>(sizeof(float)));
      for (int y = 0; y < f->height; ++y) {
        for (int x = 0; x < f->width; ++x) row[static_cast<std::size_t>(x)] = value(p, x, y);
        std::memcpy(f->data[p] + static_cast<std::ptrdiff_t>(y) * f->linesize[p], row.data(), row.size() * sizeof(float));
      }
    }

    dcp::ImageF32 img;
    convert_float_planar(f.get(), img);
    REQUIRE(img.width == 5);
    REQUIRE(img.height == 3);
    bool same = true;
    for (int y = 0; y < 3; ++y) {
      for (int x = 0; x < 5; ++x) {
        const auto i = static_cast<std::size_t>(y * 5 + x);
        same = same && img.g[i] == value(0, x, y) && img.b[i] == value(1, x, y) && img.r[i] == value(2, x, y);
      }
    }
    REQUIRE(same);
  }
}

TEST_CASE("float EXR is read as it is, the whole picture", "[input][video]") {
  auto src = VideoSource::open(kMedia / "float.exr");
  REQUIRE(src->info().codec == "exr");
  dcp::ImageF32 img;
  REQUIRE(src->read(img));
  // Every pixel of the source was (65535, 32768, 0) / 65535. The file is
  // written by the ffmpeg tool, whose conversion to float is not bit-exact.
  const auto r = range_of(img.r), g = range_of(img.g), b = range_of(img.b);
  CAPTURE(r.lo, r.hi, g.lo, g.hi, b.lo, b.hi);
  REQUIRE(r.lo == Approx(1.0f).margin(1e-3));
  REQUIRE(r.hi == Approx(1.0f).margin(1e-3));
  REQUIRE(g.lo == Approx(0.5f).margin(1e-3));
  REQUIRE(g.hi == Approx(0.5f).margin(1e-3));
  REQUIRE(b.lo == Approx(0.0f).margin(1e-3));
  REQUIRE(b.hi == Approx(0.0f).margin(1e-3));
}

TEST_CASE("8-bit grey PNG goes through the swscale fallback", "[input][video]") {
  auto src = VideoSource::open(kMedia / "grey8.png");
  dcp::ImageF32 img;
  REQUIRE(src->read(img));
  REQUIRE(img.width == 16);
  REQUIRE(img.height == 8);
  // Full-range grey 128 in every pixel: the same value in R, G and B.
  // swscale widens 8 bits by shifting (128 -> 32768 / 65535), about 0.4 % low:
  // the reason the common formats do not go through it (pixel_convert.hpp).
  for (const auto* plane : {&img.r, &img.g, &img.b}) {
    const auto v = range_of(*plane);
    CAPTURE(v.lo, v.hi);
    REQUIRE(v.lo == Approx(128.0f / 255.0f).margin(5e-3));
    REQUIRE(v.hi == Approx(128.0f / 255.0f).margin(5e-3));
  }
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

TEST_CASE("8-bit 4:1:1 YUV goes through the swscale fallback: matrix and range", "[input][video]") {
  auto src = VideoSource::open(kMedia / "yuv411p.y4m");
  REQUIRE(src->info().frame_count == 2);
  // Y = 180, Cb = 100, Cr = 160, limited range, BT.601 (untagged, height < 720).
  const float y = (180.0f - 16.0f) / 219.0f;
  const float cb = (100.0f - 128.0f) / 224.0f, cr = (160.0f - 128.0f) / 224.0f;
  const float kr = 0.299f, kb = 0.114f;
  const float er = y + 2.0f * (1.0f - kr) * cr;
  const float eb = y + 2.0f * (1.0f - kb) * cb;
  const float eg = (y - kr * er - kb * eb) / (1.0f - kr - kb);

  dcp::ImageF32 img;
  int frames = 0;
  while (src->read(img)) {
    ++frames;
    REQUIRE(img.width == 16);
    REQUIRE(img.height == 8);
    const auto r = range_of(img.r), g = range_of(img.g), b = range_of(img.b);
    CAPTURE(r.lo, r.hi, g.lo, g.hi, b.lo, b.hi, er, eg, eb);
    // swscale is not exact (see the grey PNG); BT.709 would be off by 0.025.
    REQUIRE(r.lo == Approx(er).margin(1e-2));
    REQUIRE(r.hi == Approx(er).margin(1e-2));
    REQUIRE(g.lo == Approx(eg).margin(1e-2));
    REQUIRE(g.hi == Approx(eg).margin(1e-2));
    REQUIRE(b.lo == Approx(eb).margin(1e-2));
    REQUIRE(b.hi == Approx(eb).margin(1e-2));
  }
  REQUIRE(frames == 2);
}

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
  // Neither ProRes nor the QuickTime 'colr' atom stores the range. Recent
  // FFmpeg reports ProRes as "tv" all the same, FFmpeg 6.1 as "unknown";
  // either way the picture is read as limited range (checked below).
  REQUIRE((info.color.range == "tv" || info.color.range == "unknown"));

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

namespace {
float mean_of(const std::vector<float>& v) {
  double sum = 0;
  for (float x : v) sum += x;
  return static_cast<float>(sum / static_cast<double>(v.size()));
}
}  // namespace

TEST_CASE("seek: the next frame read is the one asked for (long GOP, B-frames, 23.976)", "[input][video][seek]") {
  auto src = VideoSource::open(kMedia / "seek_ramp_23976.mov");
  REQUIRE(src->info().frame_rate == dcp::Rational(24000, 1001));
  dcp::ImageF32 img;

  // Reference: every frame in order. Frame N has Y = 16 + 4 N.
  std::vector<float> ref;
  while (src->read(img)) ref.push_back(mean_of(img.g));
  REQUIRE(ref.size() == 48);
  for (std::size_t i = 0; i < ref.size(); ++i) {
    REQUIRE(ref[i] == Approx(4.0f * static_cast<float>(i) / 219.0f).margin(0.006));
  }

  for (const std::int64_t k : {30, 0, 47, 13, 12, 11, 1, 36}) {
    INFO("frame " << k);
    src->seek(k);
    REQUIRE(src->position() == k);
    REQUIRE(src->read(img));
    REQUIRE(mean_of(img.g) == Approx(ref[static_cast<std::size_t>(k)]).margin(1e-6));
    REQUIRE(src->position() == k + 1);
    if (k + 1 < 48) {  // and reading goes on from there
      REQUIRE(src->read(img));
      REQUIRE(mean_of(img.g) == Approx(ref[static_cast<std::size_t>(k) + 1]).margin(1e-6));
    }
  }

  src->seek(48);  // one past the last frame
  REQUIRE_FALSE(src->read(img));
  src->seek(5);   // still usable after running off the end
  REQUIRE(src->read(img));
  REQUIRE(mean_of(img.g) == Approx(ref[5]).margin(1e-6));
  REQUIRE_THROWS_AS(src->seek(-1), dcp::Error);
}

TEST_CASE("seek in an image sequence", "[input][video][seek]") {
  auto src = VideoSource::open_sequence((kMedia / "png_seq" / "f_%06d.png").string(), dcp::Rational(24), 1000);
  dcp::ImageF32 img;
  src->seek(2);  // white
  REQUIRE(src->read(img));
  REQUIRE(range_of(img.b).lo == Approx(1.0f).margin(1e-6));
  REQUIRE_FALSE(src->read(img));
  src->seek(0);  // red
  REQUIRE(src->read(img));
  REQUIRE(range_of(img.r).lo == Approx(1.0f).margin(1e-6));
  REQUIRE(range_of(img.b).hi == Approx(0.0f).margin(1e-6));
  src->seek(3);  // past the end
  REQUIRE_FALSE(src->read(img));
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

// ---------------------------------------------------------------- audio layer end-to-end

#include "dcp/audio/mapping.hpp"
#include "dcp/audio/pcm.hpp"
#include "dcp/audio/sound_track.hpp"

namespace {
dcp::audio::Stream as_stream(AudioSource& s) {
  return {s.info().channels, [&s](std::int64_t n, std::vector<std::vector<float>>& p) { return s.read(n, p); }};
}
std::int32_t packed_sample(std::span<const std::uint8_t> unit, std::size_t sample, int position) {
  const std::size_t o = (sample * 16 + static_cast<std::size_t>(position - 1)) * 3;
  const auto u = static_cast<std::uint32_t>(unit[o] | (unit[o + 1] << 8) | (unit[o + 2] << 16));
  return static_cast<std::int32_t>(u << 8) >> 8;
}
// The 24-bit value FFmpeg wrote for constant v (it truncates).
std::int32_t s24(double v) { return static_cast<std::int32_t>(v * 8388608.0); }
}  // namespace

TEST_CASE("7.1 WAV + mono HI render bit-exactly into Configuration 4", "[input][audio][render]") {
  using namespace dcp::audio;
  auto main = AudioSource::open(kMedia / "dc_48k_71.wav");
  auto hi = AudioSource::open(kMedia / "hi_mono.wav");
  auto map = auto_map(main->info().channel_names);
  map.channels.push_back({0, Channel::HI, 1});
  std::vector<Stream> streams{as_stream(*main), as_stream(*hi)};

  std::vector<std::uint8_t> first;
  const auto rep = render_sound_track(streams, map, dcp::Rational(24), 24, [&](std::int64_t i, std::span<const std::uint8_t> b) {
    if (i == 0) first.assign(b.begin(), b.end());
  });
  REQUIRE(rep.padded_samples == 0);
  REQUIRE(rep.truncated_samples == 0);
  // File order FL FR FC LFE BL BR SL SR = 0.1 ... 0.8.
  const std::pair<int, double> expect[] = {{1, 0.1}, {2, 0.2}, {3, 0.3}, {4, 0.4}, {5, 0.7}, {6, 0.8},
                                           {7, 0.05}, {11, 0.5}, {12, 0.6}};
  for (auto [position, v] : expect) {
    INFO("container channel " << position);
    REQUIRE(packed_sample(first, 1000, position) == s24(v));
  }
  for (int p : {8, 9, 10, 13, 14, 15, 16}) REQUIRE(packed_sample(first, 1000, p) == 0);
}

TEST_CASE("23.976 -> 24 speed-up shortens audio by 1000/1001", "[input][audio]") {
  auto src = AudioSource::open(kMedia / "sine_44k1_stereo.wav", {.speed = dcp::Rational(1001, 1000)});
  std::vector<std::vector<float>> planes;
  std::int64_t total = 0;
  for (std::int64_t n; (n = src->read(4800, planes)) > 0;) total += n;
  // 1 s at 44.1 kHz played 0.1% faster -> 48000 * 1000/1001 = 47952.05 samples.
  REQUIRE(std::abs(total - 47952) <= 2);
}
