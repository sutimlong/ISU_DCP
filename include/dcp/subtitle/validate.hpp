#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "dcp/core/finding.hpp"
#include "dcp/subtitle/model.hpp"

// Subtitle checks that do not depend on the output format.

namespace dcp::sub {

// Recommended values (SPEC milestone 1.6). All are warnings: they make
// subtitles hard to read, not unplayable.
struct SubtitleRules {
  int min_first_time_in_seconds = 4;   // first TimeIn >= 4 s
  int min_duration_frames = 15;        // each subtitle on screen >= 15 frames
  int min_gap_frames = 2;              // gap between consecutive subtitles >= 2 frames
  std::size_t recommended_chars_per_line = 52;
  std::size_t max_chars_per_line = 79;
  std::size_t max_lines = 3;
};

// Rule ids:
//   SUB-TIMING (error)        TimeOut <= TimeIn
//   SUB-BEYOND-END (error)    subtitle ends after the composition
//   SUB-CONTROL-CHAR (error)  control characters (never displayed, ST 428-7 5.11)
//   SUB-FIRST-TIME-IN, SUB-MIN-DURATION, SUB-MIN-GAP, SUB-OVERLAP,
//   SUB-LINE-LENGTH, SUB-LINE-COUNT (warnings)
// programme_duration < 0 skips SUB-BEYOND-END.
std::vector<Finding> validate_track(const Track& track, std::int64_t programme_duration,
                                    const SubtitleRules& rules = {});

// RFC 5646 well-formedness ("zh-Hant-TW", "cmn-Hans", "en", "x-private").
// ST 428-7 types Language as xs:language; SPEC requires RFC 5646 tags.
bool is_wellformed_language_tag(std::string_view tag);

// Splits a programme track at reel boundaries. Times in each result are
// relative to the start of its reel (ST 428-7 StartTime 00:00:00:00). A cue
// crossing a boundary is cut into two (SUB-REEL-SPLIT warning); a cue after
// the last reel is dropped (SUB-BEYOND-END error).
std::vector<std::vector<Cue>> split_into_reels(const Track& track, const std::vector<std::int64_t>& reel_durations,
                                               std::vector<Finding>& findings);

// Empty-reel rule (SPEC 1.6, RP 428-22): if any reel has subtitles, every
// reel needs a subtitle asset; reels without cues get an empty document.
enum class ReelSubtitle { None, Content, Empty };
std::vector<ReelSubtitle> plan_reel_subtitles(const std::vector<std::vector<Cue>>& per_reel);

// Bv2.1: a reel's subtitle track file (XML + fonts + images) <= 115 MB.
// MB is taken as 10^6 bytes, the stricter reading. Rule SUB-REEL-SIZE (error).
inline constexpr std::size_t kMaxReelSubtitleBytes = 115'000'000;
std::vector<Finding> check_reel_subtitle_size(int reel_number, std::size_t total_bytes);

}  // namespace dcp::sub
