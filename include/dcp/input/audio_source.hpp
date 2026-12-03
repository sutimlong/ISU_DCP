#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dcp/core/rational.hpp"

// Decodes an audio stream (from a WAV/BWF or the audio of a movie file) and
// resamples it to 48 kHz planar float, keeping the source channel order.
// Mapping into the 16-channel Configuration 4 container, 24-bit quantization
// and MCA labelling belong to the audio layer.

namespace dcp::input {

struct AudioInfo {
  int sample_rate = 0;                         // source rate
  int channels = 0;
  std::string channel_layout;                  // FFmpeg description, e.g. "5.1(side)"
  std::vector<std::string> channel_names;      // per channel, e.g. "FL", "FR", "FC"
  std::string codec;
  int bits_per_sample = 0;                     // 0 if not meaningful (compressed)
  std::optional<std::int64_t> duration_samples; // at the source rate, if known
};

struct AudioOptions {
  int stream_index = -1;  // -1 = FFmpeg's "best" audio stream
  // Playback speed change for frame-rate relabelling (FrameRatePlan::speed):
  // 1001/1000 plays 0.1% faster, so 1 s of source becomes 1000/1001 s at
  // 48 kHz. Pitch shifts with speed (no time-stretching).
  Rational speed{1, 1};
};

class AudioSource {
 public:
  static constexpr int kOutputRate = 48000;

  virtual ~AudioSource() = default;

  // Throws dcp::Error if the file cannot be opened or has no audio stream.
  static std::unique_ptr<AudioSource> open(const std::filesystem::path& path, const AudioOptions& options = {});

  virtual const AudioInfo& info() const = 0;

  // Reads up to `frames` samples per channel at 48 kHz into `planes`
  // (resized to info().channels, each plane resized to the count returned).
  // Returns fewer than requested only at end of stream, 0 after it.
  virtual std::int64_t read(std::int64_t frames, std::vector<std::vector<float>>& planes) = 0;

  // Samples per channel at 48 kHz returned so far.
  virtual std::int64_t position() const = 0;
};

}  // namespace dcp::input
