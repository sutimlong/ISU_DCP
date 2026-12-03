#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>

#include "dcp/core/error.hpp"
#include "dcp/core/thread_pool.hpp"
#include "dcp/j2k/codestream.hpp"
#include "dcp/j2k/encoder.hpp"

using namespace dcp::j2k;
using dcp::ImageXYZ12;

namespace {

// Worst case for the rate allocator: uniform noise.
ImageXYZ12 noise_image(int w, int h, unsigned seed = 1) {
  ImageXYZ12 img(w, h);
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int> d(0, 4095);
  for (auto* p : {&img.x, &img.y, &img.z})
    for (auto& v : *p) v = static_cast<std::uint16_t>(d(rng));
  return img;
}

// Smooth content: compresses well, decodes almost losslessly.
ImageXYZ12 gradient_image(int w, int h) {
  ImageXYZ12 img(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const auto i = static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
      img.x[i] = static_cast<std::uint16_t>(4095 * x / (w - 1));
      img.y[i] = static_cast<std::uint16_t>(4095 * y / (h - 1));
      img.z[i] = static_cast<std::uint16_t>(2048 + 1000 * std::sin(x / 50.0) * std::cos(y / 40.0));
    }
  return img;
}

const auto& encoder() {
  static const auto e = make_openjpeg_encoder();
  return *e;
}

CheckParams check_2k(int fps = 24, int w = 1998, int h = 1080) {
  CheckParams c;
  c.fps = fps;
  c.expected_width = static_cast<std::uint32_t>(w);
  c.expected_height = static_cast<std::uint32_t>(h);
  return c;
}

// Offset of the first main-header marker `m` (its 0xFF byte), or npos.
std::size_t find_marker(const std::vector<std::uint8_t>& d, std::uint16_t m) {
  std::size_t pos = 2;
  while (pos + 4 <= d.size()) {
    const auto mk = static_cast<std::uint16_t>((d[pos] << 8) | d[pos + 1]);
    if (mk == m) return pos;
    if (mk == 0xFF90) break;
    pos += 2 + static_cast<std::size_t>((d[pos + 2] << 8) | d[pos + 3]);
  }
  return std::string::npos;
}

// Encoded once and shared by the checker tests.
const std::vector<std::uint8_t>& reference_frame() {
  static const auto f = encoder().encode(gradient_image(1998, 1080), {}).data;
  return f;
}

}  // namespace

TEST_CASE("2K flat frame meets every DCI codestream rule", "[j2k]") {
  const auto frame = encoder().encode(gradient_image(1998, 1080), {});
  INFO(encoder().name());
  for (const auto& f : frame.report.findings) INFO(f.rule << ": " << f.message);
  REQUIRE(frame.report.ok());
  const auto& c = *frame.report.parsed;
  REQUIRE(c.rsiz == 3);
  REQUIRE(c.width == 1998);
  REQUIRE(c.height == 1080);
  REQUIRE(c.progression == 4);  // CPRL
  REQUIRE(c.code_block_width == 32);
  REQUIRE(c.code_block_style == 0);
  REQUIRE(c.guard_bits == 1);
  REQUIRE(c.decomposition_levels <= 5);
  REQUIRE(c.poc_count == 0);
  REQUIRE(c.tlm_count >= 1);
  REQUIRE(c.tile_parts.size() == 3);
  REQUIRE(c.transform == 0);  // 9/7 irreversible
  REQUIRE(c.mct == 1);        // ICT, as DCP verifiers expect
  REQUIRE_FALSE(dcp::has_rule(frame.report.findings, "J2K-MCT"));
  REQUIRE(frame.data.size() <= target_frame_bytes(150, 24));
}

TEST_CASE("2K scope frame is compliant", "[j2k]") {
  EncodeParams p;
  const auto frame = encoder().encode(gradient_image(2048, 858), p);
  REQUIRE(frame.report.ok());
  REQUIRE(frame.report.parsed->width == 2048);
}

TEST_CASE("byte limits hold for worst-case noise", "[j2k][limits]") {
  for (int fps : {24, 25, 48}) {
    EncodeParams p;
    p.fps = fps;
    p.target_mbps = 250;
    const auto frame = encoder().encode(noise_image(1998, 1080, static_cast<unsigned>(fps)), p);
    const auto lim = byte_limits(fps);
    INFO("fps " << fps << ": " << frame.data.size() << " bytes, attempts " << frame.attempts);
    REQUIRE(frame.report.ok());
    REQUIRE(frame.data.size() <= lim.frame);
    REQUIRE(frame.report.component_bytes.size() == 3);
    for (auto b : frame.report.component_bytes) REQUIRE(b <= lim.component);
    // Noise fills the budget: the allocator should use most of it.
    REQUIRE(frame.data.size() > lim.frame * 8 / 10);
  }
}

TEST_CASE("3D halves the per-codestream budget", "[j2k][limits]") {
  EncodeParams p;
  p.stereo = true;
  p.target_mbps = 250;
  const auto frame = encoder().encode(noise_image(1998, 1080), p);
  REQUIRE(frame.report.ok());
  REQUIRE(frame.data.size() <= byte_limits(48).frame);
}

TEST_CASE("encoded frames decode back close to the source", "[j2k]") {
  const auto src = gradient_image(1998, 1080);
  const auto frame = encoder().encode(src, {});
  const auto back = decode(frame.data);
  REQUIRE(back.width == 1998);
  REQUIRE(back.height == 1080);
  double sq = 0.0;
  int worst = 0;
  for (auto [a, b] : {std::pair{&src.x, &back.x}, {&src.y, &back.y}, {&src.z, &back.z}}) {
    for (std::size_t i = 0; i < a->size(); ++i) {
      const int d = static_cast<int>((*a)[i]) - static_cast<int>((*b)[i]);
      sq += static_cast<double>(d) * d;
      worst = std::max(worst, std::abs(d));
    }
  }
  const double psnr = 10.0 * std::log10(4095.0 * 4095.0 / (sq / (3.0 * static_cast<double>(src.pixels()))));
  INFO("PSNR " << psnr << " dB, worst " << worst);
  REQUIRE(psnr > 55.0);  // smooth content at 150 Mb/s is near-transparent
}

TEST_CASE("encoder rejects pictures outside the profile", "[j2k]") {
  REQUIRE_THROWS_AS(encoder().encode(gradient_image(2050, 1080), {}), dcp::Error);
  EncodeParams p4;
  p4.resolution = Resolution::k4K;
  p4.fps = 48;
  REQUIRE_THROWS_AS(encoder().encode(gradient_image(64, 64), p4), dcp::Error);
  EncodeParams bad_rate;
  bad_rate.target_mbps = 300;
  REQUIRE_THROWS_AS(encoder().encode(gradient_image(64, 64), bad_rate), dcp::Error);
}

// ---------------------------------------------------------------- checker: negative tests

TEST_CASE("checker catches each violation", "[j2k][checker]") {
  const auto good = reference_frame();
  REQUIRE(check_codestream(good, check_2k()).ok());

  auto expect_rule = [](const std::vector<std::uint8_t>& d, const CheckParams& p, const char* rule) {
    const auto r = check_codestream(d, p);
    INFO("expected " << rule);
    for (const auto& f : r.findings) INFO(f.rule << ": " << f.message);
    REQUIRE(dcp::has_rule(r.findings, rule));
    REQUIRE_FALSE(r.ok());
  };

  SECTION("Rsiz") {
    auto d = good;
    d[7] = 4;  // SOC(2) SIZ(2) Lsiz(2) Rsiz(2)
    expect_rule(d, check_2k(), "J2K-RSIZ");
  }
  SECTION("image origin") {
    auto d = good;
    d[2 + 2 + 2 + 2 + 4 + 4 + 3] = 1;  // XOsiz low byte
    expect_rule(d, check_2k(), "J2K-ORIGIN");
  }
  SECTION("progression order") {
    auto d = good;
    const auto cod = find_marker(d, 0xFF52);
    REQUIRE(cod != std::string::npos);
    d[cod + 5] = 0;  // LRCP
    expect_rule(d, check_2k(), "J2K-PROGRESSION");
  }
  SECTION("code-block size") {
    auto d = good;
    const auto cod = find_marker(d, 0xFF52);
    d[cod + 10] = 4;  // 64 wide
    expect_rule(d, check_2k(), "J2K-CODEBLOCK");
  }
  SECTION("multiple component transform 0 is an interoperability warning") {
    auto d = good;
    const auto cod = find_marker(d, 0xFF52);
    d[cod + 8] = 0;  // SGcod MCT
    const auto r = check_codestream(d, check_2k());
    REQUIRE(dcp::has_rule(r.findings, "J2K-MCT"));
    REQUIRE(r.ok());  // a warning, not an error
  }
  SECTION("guard bits") {
    auto d = good;
    const auto qcd = find_marker(d, 0xFF5C);
    REQUIRE(qcd != std::string::npos);
    d[qcd + 4] = static_cast<std::uint8_t>((2 << 5) | (d[qcd + 4] & 0x1F));
    expect_rule(d, check_2k(), "J2K-GUARD-BITS");
  }
  SECTION("missing TLM") {
    auto d = good;
    const auto tlm = find_marker(d, 0xFF55);
    REQUIRE(tlm != std::string::npos);
    const std::size_t len = static_cast<std::size_t>((d[tlm + 2] << 8) | d[tlm + 3]);
    d.erase(d.begin() + static_cast<std::ptrdiff_t>(tlm), d.begin() + static_cast<std::ptrdiff_t>(tlm + 2 + len));
    expect_rule(d, check_2k(), "J2K-TLM");
  }
  SECTION("wrong container size") {
    expect_rule(good, check_2k(24, 2048, 858), "J2K-PICTURE-SIZE");
  }
  SECTION("truncated codestream") {
    auto d = good;
    d.resize(d.size() - 100);
    expect_rule(d, check_2k(), "J2K-PARSE");
  }
  SECTION("not a codestream") {
    expect_rule(std::vector<std::uint8_t>{0x00, 0x01, 0x02}, check_2k(), "J2K-PARSE");
  }
}

TEST_CASE("checker enforces byte limits per frame rate", "[j2k][checker]") {
  EncodeParams p;
  p.target_mbps = 250;
  const auto big = encoder().encode(noise_image(1998, 1080, 7), p).data;  // ~1.3 MB, fine at 24 fps
  REQUIRE(check_codestream(big, check_2k(24)).ok());
  REQUIRE(dcp::has_rule(check_codestream(big, check_2k(48)).findings, "J2K-FRAME-BYTES"));

  // The same noise in X, Y and Z: after the ICT it is all in component 0
  // (the two difference components are flat), which takes most of the
  // budget, exceeding the 48 fps per-component limit while each 24 fps
  // limit still holds.
  auto img = noise_image(1998, 1080, 9);
  img.y = img.x;
  img.z = img.x;
  const auto lopsided = encoder().encode(img, p);
  REQUIRE(lopsided.report.ok());
  REQUIRE(lopsided.report.component_bytes[0] > byte_limits(48).component);
  REQUIRE(dcp::has_rule(check_codestream(lopsided.data, check_2k(48)).findings, "J2K-COMPONENT-BYTES"));
}

// ---------------------------------------------------------------- threading

TEST_CASE("thread pool runs tasks and propagates exceptions", "[thread_pool]") {
  dcp::ThreadPool pool(4);
  std::vector<std::future<int>> futs;
  for (int i = 0; i < 64; ++i) futs.push_back(pool.submit([i] { return i * i; }));
  for (int i = 0; i < 64; ++i) REQUIRE(futs[static_cast<std::size_t>(i)].get() == i * i);
  auto bad = pool.submit([]() -> int { throw dcp::Error("boom"); });
  REQUIRE_THROWS_AS(bad.get(), dcp::Error);
}

TEST_CASE("parallel encoding matches serial encoding byte for byte", "[j2k][thread_pool]") {
  std::vector<ImageXYZ12> frames;
  for (unsigned i = 0; i < 6; ++i) frames.push_back(noise_image(512, 256, i + 100));
  std::vector<std::vector<std::uint8_t>> serial;
  for (const auto& f : frames) serial.push_back(encoder().encode(f, {}).data);

  dcp::ThreadPool pool(4);
  std::vector<std::future<EncodedFrame>> futs;
  for (const auto& f : frames) futs.push_back(pool.submit([&f] { return encoder().encode(f, {}); }));
  for (std::size_t i = 0; i < frames.size(); ++i) REQUIRE(futs[i].get().data == serial[i]);
}
