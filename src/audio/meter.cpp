#include "dcp/audio/meter.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace dcp::audio {

PeakMeter::PeakMeter() {
  // history_[0] is oldest; we interpolate between history_[kCentre] and history_[kCentre + 1].
  constexpr double half = kTaps / 2.0;
  for (std::size_t p = 0; p < 3; ++p) {
    const double frac = static_cast<double>(p + 1) / 4.0;
    double sum = 0.0;
    for (std::size_t i = 0; i < kTaps; ++i) {
      const double x = (static_cast<double>(i) - static_cast<double>(kCentre)) - frac;  // distance from the interpolation point
      const double sinc = std::abs(x) < 1e-12 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
      const double w = 0.5 * (1.0 + std::cos(std::numbers::pi * x / half));
      phase_[p][i] = static_cast<float>(sinc * w);
      sum += sinc * w;
    }
    for (auto& c : phase_[p]) c = static_cast<float>(c / sum);  // unity DC gain
  }
}

void PeakMeter::push(float x) {
  std::copy(history_.begin() + 1, history_.end(), history_.begin());
  history_[kTaps - 1] = x;
  const double s = std::abs(static_cast<double>(history_[kCentre]));
  sample_peak_ = std::max(sample_peak_, s);
  true_peak_ = std::max(true_peak_, s);
  for (const auto& ph : phase_) {
    double y = 0.0;
    for (std::size_t i = 0; i < kTaps; ++i) y += static_cast<double>(ph[i]) * history_[i];
    true_peak_ = std::max(true_peak_, std::abs(y));
  }
}

void PeakMeter::process(const float* samples, std::size_t n) {
  for (std::size_t i = 0; i < n; ++i) push(samples[i]);
}

void PeakMeter::flush() {
  for (std::size_t i = 0; i < kTaps; ++i) push(0.0f);
}

double PeakMeter::to_db(double linear) {
  return linear > 0.0 ? 20.0 * std::log10(linear) : -std::numeric_limits<double>::infinity();
}

}  // namespace dcp::audio
