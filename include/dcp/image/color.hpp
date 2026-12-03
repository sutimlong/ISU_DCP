#pragma once
#include <array>
#include <cstdint>
#include <string_view>

#include "dcp/image/image.hpp"

// Source RGB -> DCDM X'Y'Z' (SMPTE ST 428-1).
//
//   1. linearize with the source transfer function
//   2. 3x3 RGB -> XYZ (derived from primaries + white point, optionally
//      followed by Bradford adaptation to the DCI white)
//   3. CV = round(4095 * clamp(L * XYZ / 52.37, 0, 1) ^ (1/2.6)),  L = 48 cd/m^2
//
// Linear XYZ is relative: Y = 1.0 is reference white at L cd/m^2.
// Matrices are derived in double precision; pixel processing is 32-bit float.

namespace dcp::color {

inline constexpr double kDcdmNormalization = 52.37;  // cd/m^2, ST 428-1
inline constexpr double kDcdmGamma = 2.6;
inline constexpr double kReferenceWhite = 48.0;      // cd/m^2

struct Chromaticity { double x, y; };

struct ColorSpace {
  Chromaticity red, green, blue, white;
};

inline constexpr Chromaticity kD65{0.3127, 0.3290};
inline constexpr Chromaticity kDciWhite{0.314, 0.351};

inline constexpr ColorSpace kRec709{{0.640, 0.330}, {0.300, 0.600}, {0.150, 0.060}, kD65};
inline constexpr ColorSpace kP3D65{{0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}, kD65};
inline constexpr ColorSpace kP3DCI{{0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}, kDciWhite};

enum class Transfer {
  Linear,
  BT1886,   // pure power 2.4 (black level 0): Rec.709 mastered on a BT.1886 display
  sRGB,     // IEC 61966-2-1 piecewise
  Gamma26,  // pure power 2.6 (P3-D65 / P3-DCI masters); also the "709 at 2.6" option
  PQ,       // SMPTE ST 2084, absolute luminance
};

enum class Preset { Rec709, P3_D65, P3_DCI, XYZ };

// Row-major 3x3.
using Mat3 = std::array<double, 9>;

Mat3 multiply(const Mat3& a, const Mat3& b);
Mat3 invert(const Mat3& m);  // throws dcp::Error if singular
std::array<double, 3> mul_vec(const Mat3& m, const std::array<double, 3>& v);

// XYZ (Y = 1) of a chromaticity.
std::array<double, 3> white_xyz(Chromaticity w);

// Normalized primary matrix (SMPTE RP 177): RGB(1,1,1) -> white with Y = 1.
Mat3 normalized_primary_matrix(const ColorSpace& cs);

// Bradford chromatic adaptation from one white to another.
Mat3 bradford(Chromaticity from, Chromaticity to);

// Full RGB -> XYZ matrix, optionally adapting the source white to DCI white.
Mat3 rgb_to_xyz(const ColorSpace& cs, bool adapt_to_dci_white);

// Transfer-encoded value -> linear. Inputs below 0 are treated as 0.
// For PQ the result is absolute luminance / 10000 cd/m^2.
float linearize(Transfer t, float v);

// Linear relative XYZ component (Y = 1 at L cd/m^2) -> 12-bit code value.
std::uint16_t encode_xyz12(float linear, float luminance = static_cast<float>(kReferenceWhite));

struct PipelineOptions {
  ColorSpace space = kRec709;
  Transfer transfer = Transfer::BT1886;
  bool bradford_to_dci_white = false;   // default: keep the source (D65) white
  float luminance = static_cast<float>(kReferenceWhite);
  // XYZ passthrough: input planes already hold X'Y'Z' code values / 4095;
  // they are only quantized, no linearization or matrix.
  bool xyz_passthrough = false;

  static PipelineOptions from_preset(Preset p);
};

class Pipeline {
 public:
  explicit Pipeline(const PipelineOptions& options);

  // out is resized to match in.
  void process(const ImageF32& in, ImageXYZ12& out) const;

  // Single pixel, for tests and previews.
  std::array<std::uint16_t, 3> process_pixel(float r, float g, float b) const;

  const PipelineOptions& options() const { return options_; }
  const std::array<float, 9>& matrix() const { return matrix_; }

 private:
  PipelineOptions options_;
  std::array<float, 9> matrix_{};
  float pq_scale_ = 1.0f;  // PQ: 10000 / L converts to relative linear
};

std::string_view to_string(Preset p);
std::string_view to_string(Transfer t);

}  // namespace dcp::color
