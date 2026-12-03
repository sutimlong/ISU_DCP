#include "dcp/image/color.hpp"

#include <algorithm>
#include <cmath>

#include "dcp/core/error.hpp"

namespace dcp::color {

Mat3 multiply(const Mat3& a, const Mat3& b) {
  Mat3 r{};
  for (std::size_t i = 0; i < 3; ++i)
    for (std::size_t j = 0; j < 3; ++j)
      for (std::size_t k = 0; k < 3; ++k) r[i * 3 + j] += a[i * 3 + k] * b[k * 3 + j];
  return r;
}

Mat3 invert(const Mat3& m) {
  const double a = m[0], b = m[1], c = m[2];
  const double d = m[3], e = m[4], f = m[5];
  const double g = m[6], h = m[7], i = m[8];
  const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
  const double det = a * A + b * B + c * C;
  if (std::abs(det) < 1e-12) throw Error("color::invert: singular matrix");
  const double s = 1.0 / det;
  return {A * s, -(b * i - c * h) * s, (b * f - c * e) * s,
          B * s, (a * i - c * g) * s, -(a * f - c * d) * s,
          C * s, -(a * h - b * g) * s, (a * e - b * d) * s};
}

std::array<double, 3> mul_vec(const Mat3& m, const std::array<double, 3>& v) {
  return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2],
          m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
          m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
}

std::array<double, 3> white_xyz(Chromaticity w) {
  return {w.x / w.y, 1.0, (1.0 - w.x - w.y) / w.y};
}

Mat3 normalized_primary_matrix(const ColorSpace& cs) {
  auto z = [](Chromaticity c) { return 1.0 - c.x - c.y; };
  const Mat3 p{cs.red.x, cs.green.x, cs.blue.x,
               cs.red.y, cs.green.y, cs.blue.y,
               z(cs.red), z(cs.green), z(cs.blue)};
  const auto s = mul_vec(invert(p), white_xyz(cs.white));
  return {p[0] * s[0], p[1] * s[1], p[2] * s[2],
          p[3] * s[0], p[4] * s[1], p[5] * s[2],
          p[6] * s[0], p[7] * s[1], p[8] * s[2]};
}

Mat3 bradford(Chromaticity from, Chromaticity to) {
  static constexpr Mat3 kBradford{0.8951, 0.2664, -0.1614,
                                  -0.7502, 1.7135, 0.0367,
                                  0.0389, -0.0685, 1.0296};
  const auto src = mul_vec(kBradford, white_xyz(from));
  const auto dst = mul_vec(kBradford, white_xyz(to));
  const Mat3 scale{dst[0] / src[0], 0, 0, 0, dst[1] / src[1], 0, 0, 0, dst[2] / src[2]};
  return multiply(invert(kBradford), multiply(scale, kBradford));
}

Mat3 rgb_to_xyz(const ColorSpace& cs, bool adapt_to_dci_white) {
  const Mat3 npm = normalized_primary_matrix(cs);
  if (!adapt_to_dci_white) return npm;
  return multiply(bradford(cs.white, kDciWhite), npm);
}

float linearize(Transfer t, float v) {
  if (!(v > 0.0f)) return 0.0f;  // also maps NaN to 0
  switch (t) {
    case Transfer::Linear:
      return v;
    case Transfer::BT1886:
      return std::pow(v, 2.4f);
    case Transfer::sRGB:
      return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    case Transfer::Gamma26:
      return std::pow(v, 2.6f);
    case Transfer::PQ: {
      constexpr float m1 = 2610.0f / 16384.0f;
      constexpr float m2 = 2523.0f / 4096.0f * 128.0f;
      constexpr float c1 = 3424.0f / 4096.0f;
      constexpr float c2 = 2413.0f / 4096.0f * 32.0f;
      constexpr float c3 = 2392.0f / 4096.0f * 32.0f;
      const float p = std::pow(std::min(v, 1.0f), 1.0f / m2);
      const float num = std::max(p - c1, 0.0f);
      return std::pow(num / (c2 - c3 * p), 1.0f / m1);
    }
  }
  return 0.0f;
}

std::uint16_t encode_xyz12(float linear, float luminance) {
  float v = luminance * linear / static_cast<float>(kDcdmNormalization);
  if (!(v > 0.0f)) return 0;  // negatives (out of gamut) and NaN
  if (v >= 1.0f) return 4095;
  const float cv = 4095.0f * std::pow(v, static_cast<float>(1.0 / kDcdmGamma));
  return static_cast<std::uint16_t>(std::lround(cv));
}

PipelineOptions PipelineOptions::from_preset(Preset p) {
  PipelineOptions o;
  switch (p) {
    case Preset::Rec709: o.space = kRec709; o.transfer = Transfer::BT1886; break;
    case Preset::P3_D65: o.space = kP3D65; o.transfer = Transfer::Gamma26; break;
    case Preset::P3_DCI: o.space = kP3DCI; o.transfer = Transfer::Gamma26; break;
    case Preset::XYZ: o.xyz_passthrough = true; o.transfer = Transfer::Linear; break;
  }
  return o;
}

Pipeline::Pipeline(const PipelineOptions& options) : options_(options) {
  if (!(options_.luminance > 0.0f)) throw Error("color::Pipeline: luminance must be positive");
  const Mat3 m = options_.xyz_passthrough ? Mat3{1, 0, 0, 0, 1, 0, 0, 0, 1}
                                          : rgb_to_xyz(options_.space, options_.bradford_to_dci_white);
  // Snap derivation round-off to exact zero: with a 1/2.6 power, a coefficient
  // of 1e-17 would otherwise turn a true 0 (e.g. Z of P3 red) into CV 1-2.
  for (std::size_t i = 0; i < 9; ++i) matrix_[i] = std::abs(m[i]) < 1e-12 ? 0.0f : static_cast<float>(m[i]);
  if (options_.transfer == Transfer::PQ) pq_scale_ = 10000.0f / options_.luminance;
}

std::array<std::uint16_t, 3> Pipeline::process_pixel(float r, float g, float b) const {
  if (options_.xyz_passthrough) {
    auto q = [](float v) -> std::uint16_t {
      if (!(v > 0.0f)) return 0;
      if (v >= 1.0f) return 4095;
      return static_cast<std::uint16_t>(std::lround(v * 4095.0f));
    };
    return {q(r), q(g), q(b)};
  }
  const float lr = linearize(options_.transfer, r) * pq_scale_;
  const float lg = linearize(options_.transfer, g) * pq_scale_;
  const float lb = linearize(options_.transfer, b) * pq_scale_;
  const auto& m = matrix_;
  const float x = m[0] * lr + m[1] * lg + m[2] * lb;
  const float y = m[3] * lr + m[4] * lg + m[5] * lb;
  const float z = m[6] * lr + m[7] * lg + m[8] * lb;
  return {encode_xyz12(x, options_.luminance), encode_xyz12(y, options_.luminance),
          encode_xyz12(z, options_.luminance)};
}

void Pipeline::process(const ImageF32& in, ImageXYZ12& out) const {
  if (in.g.size() != in.r.size() || in.b.size() != in.r.size() ||
      in.r.size() != static_cast<std::size_t>(in.width) * static_cast<std::size_t>(in.height)) {
    throw Error("color::Pipeline::process: inconsistent input image planes");
  }
  if (out.width != in.width || out.height != in.height) out = ImageXYZ12(in.width, in.height);
  // TODO(milestone 1.4): split rows across the encoder thread pool; add 1D LUTs
  // for integer sources so pow() is not evaluated per pixel.
  for (std::size_t i = 0; i < in.pixels(); ++i) {
    const auto xyz = process_pixel(in.r[i], in.g[i], in.b[i]);
    out.x[i] = xyz[0];
    out.y[i] = xyz[1];
    out.z[i] = xyz[2];
  }
}

std::string_view to_string(Preset p) {
  switch (p) {
    case Preset::Rec709: return "rec709";
    case Preset::P3_D65: return "p3-d65";
    case Preset::P3_DCI: return "p3-dci";
    case Preset::XYZ: return "xyz";
  }
  return "?";
}

std::string_view to_string(Transfer t) {
  switch (t) {
    case Transfer::Linear: return "linear";
    case Transfer::BT1886: return "bt1886";
    case Transfer::sRGB: return "srgb";
    case Transfer::Gamma26: return "gamma2.6";
    case Transfer::PQ: return "pq";
  }
  return "?";
}

}  // namespace dcp::color
