#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "dcp/audio/layout.hpp"
#include "dcp/audio/mapping.hpp"
#include "dcp/core/finding.hpp"
#include "dcp/core/rational.hpp"

// Renders the Main Sound track: pulls 48 kHz float from one or more
// sources, routes channels into the Configuration 4 container, quantizes to
// 24-bit and hands out one packed edit unit at a time (for the MXF writer).
// The track always has exactly `duration` edit units — the picture's
// duration: short audio is padded with silence, long audio is cut.

namespace dcp::audio {

// A 48 kHz planar-float source. input::AudioSource fits via a lambda:
//   [&](auto n, auto& p) { return src.read(n, p); }
struct Stream {
  int channels = 0;
  std::function<std::int64_t(std::int64_t frames, std::vector<std::vector<float>>& planes)> read;
};

struct ChannelStats {
  double sample_peak = 0.0;  // linear
  double true_peak = 0.0;    // linear, approximate (see meter.hpp)
  std::uint64_t clipped = 0; // samples clamped at 24-bit quantization
};

struct SoundReport {
  std::int64_t edit_units = 0;
  std::int64_t samples_per_edit_unit = 0;
  std::int64_t padded_samples = 0;     // silence added at the end (stream 0)
  std::int64_t truncated_samples = 0;  // stream 0 audio left over (counted up to 10 s)
  std::array<ChannelStats, kContainerChannels> channels{};  // by container position - 1
  std::vector<Finding> findings;
};

using EditUnitSink = std::function<void(std::int64_t index, std::span<const std::uint8_t> packed)>;

// Throws dcp::Error if the map is invalid for the streams or the edit rate
// is not usable at 48 kHz.
SoundReport render_sound_track(std::vector<Stream>& streams, const ChannelMap& map, Rational edit_rate,
                               std::int64_t duration, const EditUnitSink& sink);

}  // namespace dcp::audio
