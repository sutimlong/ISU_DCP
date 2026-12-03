#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "dcp/core/rational.hpp"

// In-memory subtitle model, independent of input (SRT) and output (ST 428-7)
// formats. All text is UTF-8; all times are edit units (frames).

namespace dcp::sub {

// A span of text with uniform styling.
struct Run {
  std::string text;
  bool italic = false;
  bool bold = false;
  bool underline = false;
  friend bool operator==(const Run&, const Run&) = default;
};

// One on-screen line (ST 428-7 maps each line to a sibling Text element).
struct Line {
  std::vector<Run> runs;
  std::string plain() const;  // concatenated run text, no styling
  friend bool operator==(const Line&, const Line&) = default;
};

struct Cue {
  std::int64_t in = 0;   // first frame shown
  std::int64_t out = 0;  // first frame no longer shown (exclusive), > in
  std::vector<Line> lines;
  int source_index = 0;  // e.g. the SRT counter, for messages; 0 if unknown
};

// A programme-length track: times count from the first frame of the composition.
struct Track {
  Rational edit_rate{24, 1};
  std::vector<Cue> cues;  // sorted by `in`
};

}  // namespace dcp::sub
