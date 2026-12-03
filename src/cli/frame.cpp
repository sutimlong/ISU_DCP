#include "frame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <vector>

#include "dcp/core/error.hpp"
#include "dcp/image/resample.hpp"
#include "dcp/input/video_source.hpp"

namespace dcpmaker {

namespace fs = std::filesystem;

namespace {

// PNG (ISO/IEC 15948) with the pixel data in stored deflate blocks
// (RFC 1950 / RFC 1951 3.2.4): no compression library is needed and a
// preview frame is read once and thrown away.

std::uint32_t crc32(const std::string& kind, const std::string& data) {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t n = 0; n < 256; ++n) {
      std::uint32_t c = n;
      for (int k = 0; k < 8; ++k) c = (c & 1U) ? 0xEDB88320U ^ (c >> 1) : c >> 1;
      t[n] = c;
    }
    return t;
  }();
  std::uint32_t c = 0xFFFFFFFFU;
  for (const std::string* s : {&kind, &data}) {
    for (char b : *s) c = table[(c ^ static_cast<unsigned char>(b)) & 0xFFU] ^ (c >> 8);
  }
  return c ^ 0xFFFFFFFFU;
}

void put32(std::string& s, std::uint32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8) s += static_cast<char>((v >> shift) & 0xFFU);
}

void chunk(std::string& png, const std::string& kind, const std::string& data) {
  put32(png, static_cast<std::uint32_t>(data.size()));
  png += kind;
  png += data;
  put32(png, crc32(kind, data));
}

// rgb: h rows of w * 3 bytes.
std::string png_rgb8(int w, int h, const std::vector<unsigned char>& rgb) {
  const std::size_t row = static_cast<std::size_t>(w) * 3;
  std::string raw;  // each scanline starts with filter type 0
  raw.reserve((row + 1) * static_cast<std::size_t>(h));
  for (int y = 0; y < h; ++y) {
    raw += '\0';
    raw.append(reinterpret_cast<const char*>(rgb.data()) + static_cast<std::size_t>(y) * row, row);
  }

  std::string z;
  z.reserve(raw.size() + raw.size() / 65535 * 5 + 16);
  z += static_cast<char>(0x78);  // deflate, 32K window
  z += static_cast<char>(0x01);  // no preset dictionary, check bits
  std::uint32_t a = 1, b = 0;    // Adler-32 of the uncompressed data
  for (std::size_t off = 0; off < raw.size() || off == 0; off += 65535) {
    const std::size_t n = std::min<std::size_t>(65535, raw.size() - off);
    const bool last = off + n >= raw.size();
    z += static_cast<char>(last ? 1 : 0);  // BFINAL, BTYPE = 00 (stored)
    z += static_cast<char>(n & 0xFFU);
    z += static_cast<char>(n >> 8);
    z += static_cast<char>(~n & 0xFFU);
    z += static_cast<char>((~n >> 8) & 0xFFU);
    z.append(raw, off, n);
    for (std::size_t i = off; i < off + n; ++i) {
      a = (a + static_cast<unsigned char>(raw[i])) % 65521U;
      b = (b + a) % 65521U;
    }
    if (last) break;
  }
  put32(z, (b << 16) | a);

  std::string png("\x89PNG\r\n\x1a\n", 8);
  std::string ihdr;
  put32(ihdr, static_cast<std::uint32_t>(w));
  put32(ihdr, static_cast<std::uint32_t>(h));
  ihdr += static_cast<char>(8);  // bit depth
  ihdr += static_cast<char>(2);  // colour type: RGB
  ihdr.append(3, '\0');          // deflate, adaptive filtering, not interlaced
  chunk(png, "IHDR", ihdr);
  chunk(png, "IDAT", z);
  chunk(png, "IEND", "");
  return png;
}

}  // namespace

nlohmann::ordered_json write_frame_png(const std::string& source, std::int64_t index, const fs::path& out,
                                       const FrameOptions& o) {
  if (index < 0) throw dcp::Error("frame number must not be negative");
  if (o.width < 0) throw dcp::Error("width must not be negative");
  auto src = o.sequence
                 ? dcp::input::VideoSource::open_sequence(source, dcp::Rational(o.sequence_rate), o.start_number)
                 : dcp::input::VideoSource::open(source);
  const dcp::input::VideoInfo info = src->info();
  src->seek(index);
  dcp::ImageF32 img;
  if (!src->read(img)) {
    std::string what = "frame " + std::to_string(index) + " is past the end of " + source;
    if (info.frame_count) what += " (" + std::to_string(*info.frame_count) + " frames)";
    throw dcp::Error(what);
  }

  double sar = info.sample_aspect_ratio.to_double();
  if (!(sar > 0)) sar = 1;
  const int display_w = std::max(1, static_cast<int>(std::lround(img.width * sar)));
  const int w = o.width > 0 ? std::min(o.width, display_w) : display_w;
  const int h = std::max(1, static_cast<int>(std::lround(static_cast<double>(w) * img.height / display_w)));

  const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::vector<float> scaled[3];
  const std::vector<float>* planes[3] = {&img.r, &img.g, &img.b};
  if (w != img.width || h != img.height) {
    for (int c = 0; c < 3; ++c) {
      scaled[c].resize(n);
      dcp::image::resize_plane(planes[c]->data(), img.width, img.height, scaled[c].data(), w, h,
                               dcp::image::Filter::Bicubic);
      planes[c] = &scaled[c];
    }
  }
  std::vector<unsigned char> rgb(n * 3);
  for (int c = 0; c < 3; ++c) {
    const float* p = planes[c]->data();
    for (std::size_t i = 0; i < n; ++i) {
      rgb[i * 3 + static_cast<std::size_t>(c)] =
          static_cast<unsigned char>(std::lround(std::clamp(p[i], 0.0f, 1.0f) * 255.0f));
    }
  }

  const std::string png = png_rgb8(w, h, rgb);
  std::ofstream f(out, std::ios::binary | std::ios::trunc);
  f.write(png.data(), static_cast<std::streamsize>(png.size()));
  f.close();
  if (!f) throw dcp::Error("cannot write " + out.string());
  return {{"file", source}, {"index", index}, {"width", w}, {"height", h}, {"out", out.string()}};
}

}  // namespace dcpmaker
