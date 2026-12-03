#pragma once
#include <array>
#include <cstddef>

// Peak metering per channel.
//
// True peak is estimated by 4x oversampling with a 32-tap-per-phase
// Hann-windowed sinc interpolator, in the spirit of ITU-R BS.1770-4
// Annex 2. It is NOT the Annex 2 reference filter, so readings can differ
// from a certified meter by a few hundredths of a dB; reports label it
// "approximate". Leq(m) (ISO 21727 / M-weighting) is a separate, later step.

namespace dcp::audio {

class PeakMeter {
 public:
  PeakMeter();
  void process(const float* samples, std::size_t n);
  // Pushes zeros through the interpolator so the final samples are measured.
  void flush();
  // Clears the peaks but keeps the interpolator history (e.g. per reel).
  void reset_peaks() { sample_peak_ = true_peak_ = 0.0; }

  double sample_peak() const { return sample_peak_; }  // linear, |x|
  double true_peak() const { return true_peak_; }      // linear, >= sample_peak

  static double to_db(double linear);  // dBFS / dBTP; -inf for 0

 private:
  void push(float x);
  static constexpr std::size_t kTaps = 32;
  static constexpr std::size_t kCentre = kTaps / 2 - 1;
  std::array<float, kTaps> history_{};
  std::array<std::array<float, kTaps>, 3> phase_{};  // fractions 1/4, 2/4, 3/4
  double sample_peak_ = 0.0;
  double true_peak_ = 0.0;
};

}  // namespace dcp::audio
