#include "dcp/image/frame_rate.hpp"

#include <cmath>
#include <cstdio>

namespace dcp::image {

namespace {
std::string describe(Rational r) {
  if (r.is_integer()) return std::to_string(r.num);
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.3f", r.to_double());
  return buf;
}
}  // namespace

FrameRatePlan plan_frame_rate(Rational source, std::optional<int> target) {
  FrameRatePlan p;
  p.source = source;
  if (source.num <= 0) {
    p.compliance = {Severity::Error, "source frame rate must be positive"};
    return p;
  }

  if (target) {
    p.target = *target;
  } else if (source.is_integer()) {
    p.target = static_cast<int>(source.num);
  } else if (source.den == 1001 && source.num % 1000 == 0) {
    p.target = static_cast<int>(source.num / 1000);  // 24000/1001 -> 24
  } else {
    p.compliance = {Severity::Error, "source frame rate " + describe(source) +
                                         " has no obvious integer target; specify one explicitly"};
    return p;
  }
  if (p.target <= 0) {
    p.compliance = {Severity::Error, "target frame rate must be positive"};
    return p;
  }

  p.speed = Rational(p.target * source.den, source.num);
  p.relabel = !(p.speed == Rational(1, 1));
  if (!p.relabel) return p;

  const double change = std::abs(p.speed.to_double() - 1.0);
  char pct[32];
  std::snprintf(pct, sizeof pct, "%.2f%%", change * 100.0);
  const std::string what = describe(source) + " -> " + std::to_string(p.target) + " fps";
  if (change > kMaxRelabelChange) {
    p.compliance = {Severity::Error, what + " would change speed by " + pct +
                                         "; real frame-rate conversion (blending/pulldown) is not supported"};
  } else if (change > 0.002) {
    p.compliance = {Severity::Warning, what + ": running time and audio pitch change by " + std::string(pct)};
  } else {
    p.compliance = {Severity::Ok, ""};  // 1000/1001 speed-up: standard practice
  }
  return p;
}

}  // namespace dcp::image
