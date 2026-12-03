#pragma once
#include <optional>
#include <string>

#include "dcp/core/rational.hpp"
#include "dcp/image/container.hpp"

// Frame-rate conversion planning. DCPs only carry integer rates, so a
// source is either used as-is or "relabelled": every frame is kept and
// played at the target rate (23.976 -> 24 is a 0.1% speed-up; 25 -> 24 a
// 4% slow-down). The audio must then be resampled by the same factor to
// stay in sync (pitch shifts accordingly). Frame blending or pulldown
// removal is not offered.

namespace dcp::image {

struct FrameRatePlan {
  Rational source;
  int target = 0;
  bool relabel = false;      // true when source != target
  Rational speed{1, 1};      // target / source (> 1 = faster)
  // Feed audio decoded at 48 kHz into a resampler from (48000 * speed) to 48000.
  double audio_speed() const { return speed.to_double(); }
  // Running time of the DCP relative to the source (1 / speed).
  double duration_factor() const { return 1.0 / speed.to_double(); }
  Compliance compliance;     // Ok, Warning (e.g. 4% speed change) or Error
};

// Maximum speed change accepted by relabelling (covers 25 <-> 24 at 4.17%).
inline constexpr double kMaxRelabelChange = 0.0417;

// target: the desired DCP rate; nullopt = nearest integer for N*1000/1001
// rates, otherwise the source rate itself.
FrameRatePlan plan_frame_rate(Rational source, std::optional<int> target = std::nullopt);

}  // namespace dcp::image
