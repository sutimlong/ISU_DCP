#pragma once
#include <cstdint>
#include <string>

namespace dcp {

// Edit rates and aspect ratios. Always stored reduced with a positive denominator.
struct Rational {
  std::int64_t num = 0;
  std::int64_t den = 1;

  Rational() = default;
  Rational(std::int64_t n, std::int64_t d = 1);  // throws dcp::Error if d == 0

  double to_double() const { return static_cast<double>(num) / static_cast<double>(den); }
  bool is_integer() const { return den == 1; }

  // XML form used by CPL <EditRate>/<FrameRate>: "24 1".
  std::string to_xml() const;

  friend bool operator==(const Rational&, const Rational&) = default;
};

}  // namespace dcp
