#include "dcp/core/rational.hpp"

#include <numeric>

#include "dcp/core/error.hpp"

namespace dcp {

Rational::Rational(std::int64_t n, std::int64_t d) : num(n), den(d) {
  if (den == 0) throw Error("Rational: zero denominator");
  if (den < 0) { num = -num; den = -den; }
  const std::int64_t g = std::gcd(num, den);
  if (g > 1) { num /= g; den /= g; }
}

std::string Rational::to_xml() const {
  return std::to_string(num) + " " + std::to_string(den);
}

}  // namespace dcp
