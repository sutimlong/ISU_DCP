#include "dcp/core/timecode.hpp"

#include <cstdio>

#include "dcp/core/error.hpp"

namespace dcp {

std::string frames_to_timecode(std::int64_t frames, int fps) {
  if (fps <= 0) throw Error("frames_to_timecode: fps must be positive");
  if (frames < 0) throw Error("frames_to_timecode: negative frame count");
  const std::int64_t ee = frames % fps;
  const std::int64_t total_s = frames / fps;
  const std::int64_t ss = total_s % 60;
  const std::int64_t mm = (total_s / 60) % 60;
  const std::int64_t hh = total_s / 3600;
  if (hh > 99) throw Error("frames_to_timecode: exceeds 99 hours");
  char buf[32];
  std::snprintf(buf, sizeof buf, "%02lld:%02lld:%02lld:%02lld",
                static_cast<long long>(hh), static_cast<long long>(mm),
                static_cast<long long>(ss), static_cast<long long>(ee));
  return buf;
}

std::int64_t timecode_to_frames(std::string_view tc, int fps) {
  if (fps <= 0) throw Error("timecode_to_frames: fps must be positive");
  if (tc.size() != 11 || tc[2] != ':' || tc[5] != ':' || tc[8] != ':') {
    throw Error("timecode_to_frames: expected HH:MM:SS:EE, got '" + std::string(tc) + "'");
  }
  auto field = [&](std::size_t pos) -> std::int64_t {
    const char a = tc[pos], b = tc[pos + 1];
    if (a < '0' || a > '9' || b < '0' || b > '9') {
      throw Error("timecode_to_frames: non-digit in '" + std::string(tc) + "'");
    }
    return (a - '0') * 10 + (b - '0');
  };
  const auto hh = field(0), mm = field(3), ss = field(6), ee = field(9);
  if (mm > 59 || ss > 59 || ee >= fps) {
    throw Error("timecode_to_frames: field out of range in '" + std::string(tc) + "'");
  }
  return ((hh * 60 + mm) * 60 + ss) * fps + ee;
}

std::int64_t ms_to_frames(std::int64_t ms, int fps) {
  if (fps <= 0) throw Error("ms_to_frames: fps must be positive");
  if (ms < 0) throw Error("ms_to_frames: negative time");
  return (ms * fps + 500) / 1000;
}

}  // namespace dcp
