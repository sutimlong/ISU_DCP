#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace dcp {

// Non-drop-frame timecode at an integer edit rate (DCPs never use drop-frame).
// Format "HH:MM:SS:EE" as used by ST 428-7 TimeIn/TimeOut and StartTime,
// where EE counts edit units (frames) within the second.

std::string frames_to_timecode(std::int64_t frames, int fps);   // throws on fps <= 0 or frames < 0
std::int64_t timecode_to_frames(std::string_view tc, int fps);  // throws on malformed input or EE >= fps

// Milliseconds (e.g. from SRT) to the nearest edit unit, rounding half up.
std::int64_t ms_to_frames(std::int64_t ms, int fps);

}  // namespace dcp
