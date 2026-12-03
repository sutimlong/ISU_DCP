#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "dcp/core/rational.hpp"
#include "dcp/image/image.hpp"

// Decodes a movie file or an image sequence (via FFmpeg) into planar 32-bit
// float RGB at the source resolution. Values stay transfer-encoded (0..1);
// linearization and the XYZ conversion belong to dcp::color::Pipeline.
// Resizing and letterboxing belong to the image layer.

namespace dcp::input {

// Colour metadata as tagged in the source (FFmpeg names, e.g. "bt709",
// "smpte2084"). "unknown" when untagged. Used to suggest a colour preset;
// never trusted blindly.
struct ColorTags {
  std::string primaries = "unknown";
  std::string transfer = "unknown";
  std::string matrix = "unknown";
  std::string range = "unknown";
};

struct VideoInfo {
  int width = 0;
  int height = 0;
  Rational frame_rate;                    // e.g. 24/1, 24000/1001
  Rational sample_aspect_ratio{1, 1};
  std::optional<std::int64_t> frame_count; // from container metadata; may be absent or approximate
  std::string codec;                       // e.g. "prores", "png"
  std::string pixel_format;                // e.g. "yuv422p10le"
  int bits_per_component = 8;
  ColorTags color;
  bool drop_frame_rate() const { return !frame_rate.is_integer(); }
};

// How to interpret YUV sources whose tags are missing.
enum class YuvMatrix { Auto, BT601, BT709, BT2020 };
enum class YuvRange { Auto, Limited, Full };

struct VideoOptions {
  // Untagged YUV: Auto = BT.709 if height >= 720 else BT.601 (matches common
  // players); Auto range = limited for YUV, full for RGB.
  YuvMatrix matrix = YuvMatrix::Auto;
  YuvRange range = YuvRange::Auto;
  int decoder_threads = 0;  // 0 = automatic
};

class VideoSource {
 public:
  virtual ~VideoSource() = default;

  // A movie file. Throws dcp::Error if it cannot be opened or has no video.
  static std::unique_ptr<VideoSource> open(const std::filesystem::path& path, const VideoOptions& options = {});

  // An image sequence: printf-style pattern such as "frames/shot_%06d.tif".
  // Image files carry no frame rate, so it is given here.
  static std::unique_ptr<VideoSource> open_sequence(const std::string& pattern, Rational frame_rate,
                                                    std::int64_t start_number = 0,
                                                    const VideoOptions& options = {});

  virtual const VideoInfo& info() const = 0;

  // Decodes the next frame. Returns false at end of stream; throws on errors.
  // out is resized if needed.
  virtual bool read(ImageF32& out) = 0;

  // Index of the frame the next read() returns: frames returned so far, or
  // the frame last asked for with seek().
  virtual std::int64_t position() const = 0;

  // Makes the next read() return frame `frame` (0 = first). A frame past the
  // end is not an error: read() then returns false. Seeks to the key frame
  // before it and decodes forward, so the result is the same frame a
  // sequential read gives. Throws dcp::Error for a negative index or a
  // source that cannot seek.
  virtual void seek(std::int64_t frame) = 0;
};

}  // namespace dcp::input
