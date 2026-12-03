#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

#include "dcp/core/finding.hpp"
#include "dcp/core/rational.hpp"
#include "dcp/subtitle/model.hpp"

// SubRip (.srt) reader.
//
// Accepted: UTF-8 (with or without BOM) and UTF-16 with BOM; LF, CRLF or CR
// line ends; "HH:MM:SS,mmm --> HH:MM:SS,mmm" with ',' or '.' before the
// fraction; missing or non-sequential counters; <i> <b> <u> markup (also
// spanning lines). <font ...> and other tags are removed, ASS override
// blocks such as {\an8} are removed, both with a warning: positioning and
// colour come from the DCP style, not the SRT.
//
// Anything not UTF-8/UTF-16 (Big5, GBK, Shift-JIS, CP1252) is rejected with
// SRT-ENCODING instead of guessed: convert the file to UTF-8 first.
//
// Rule ids: SRT-ENCODING (error), SRT-SYNTAX (error), SRT-TIMING (error:
// end <= start), SRT-INDEX (info), SRT-ORDER (warning: re-sorted),
// SRT-EMPTY-CUE (warning: dropped), SRT-MARKUP (warning), SRT-POSITION
// (warning: X1/Y1 coordinates ignored).

namespace dcp::sub {

struct SrtCue {
  int index = 0;            // the counter line, or the 1-based ordinal if missing
  std::int64_t start_ms = 0;
  std::int64_t end_ms = 0;
  std::vector<Line> lines;
  int source_line = 0;      // 1-based line of the timing line, for messages
};

struct SrtParse {
  std::vector<SrtCue> cues;  // sorted by start time
  std::vector<Finding> findings;
};

SrtParse parse_srt(std::string_view file_bytes);

// Converts to edit units on the programme timeline: in = round(start), out =
// round(end) (half up, ST 428-7 counts whole frames), shifted by
// offset_frames. Requires an integer edit rate (DCP rates are); throws
// dcp::Error otherwise.
Track srt_to_track(const std::vector<SrtCue>& cues, Rational edit_rate, std::int64_t offset_frames = 0);

}  // namespace dcp::sub
