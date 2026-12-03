#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

#include <nlohmann/json.hpp>

// `dcpmaker frame`: one decoded frame of a source as an 8-bit RGB PNG, for
// previews in front ends (the macOS app uses it for sources the system
// player cannot show) and for a quick look from the shell.
//
// The picture is the source frame as decoded, at display aspect (the sample
// aspect ratio is applied) and never enlarged. Values are the source's own
// code values: nothing is colour managed, so a Rec. 709 source looks right
// on a monitor and an X'Y'Z' source does not.

namespace dcpmaker {

struct FrameOptions {
  int width = 0;                  // 0 = display width of the source
  bool sequence = false;          // `source` is a printf-style image pattern
  int sequence_rate = 24;
  std::int64_t start_number = 0;  // first file of the sequence
};

// Writes frame `index` (0 = first) of `source` to `out`. Returns
// {"file", "index", "width", "height", "out"}. Throws dcp::Error when the
// frame is past the end.
nlohmann::ordered_json write_frame_png(const std::string& source, std::int64_t index, const std::filesystem::path& out,
                                       const FrameOptions& options = {});

}  // namespace dcpmaker
