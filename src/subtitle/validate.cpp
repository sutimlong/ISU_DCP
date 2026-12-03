#include "dcp/subtitle/validate.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

#include "dcp/core/timecode.hpp"
#include "dcp/subtitle/text.hpp"

namespace dcp::sub {

namespace {

std::string where(const Cue& c, int fps) {
  std::string s = "subtitle";
  if (c.source_index > 0) s += " " + std::to_string(c.source_index);
  if (c.in >= 0 && fps > 0) s += " at " + frames_to_timecode(c.in, fps);
  return s;
}

}  // namespace

std::vector<Finding> validate_track(const Track& track, std::int64_t programme_duration, const SubtitleRules& rules) {
  std::vector<Finding> out;
  const int fps = track.edit_rate.is_integer() ? static_cast<int>(track.edit_rate.num) : 0;
  if (fps <= 0) {
    out.push_back({"SUB-TIMING", Level::Error, "edit rate " + track.edit_rate.to_xml() + " is not an integer frame rate"});
    return out;
  }
  if (track.cues.empty()) return out;

  if (track.cues.front().in < static_cast<std::int64_t>(rules.min_first_time_in_seconds) * fps) {
    out.push_back({"SUB-FIRST-TIME-IN", Level::Warning,
                   "first " + where(track.cues.front(), fps) + " starts before " +
                       std::to_string(rules.min_first_time_in_seconds) + " s; some servers drop or garble it"});
  }
  for (std::size_t i = 0; i < track.cues.size(); ++i) {
    const Cue& c = track.cues[i];
    if (c.out <= c.in) {
      out.push_back({"SUB-TIMING", Level::Error, where(c, fps) + ": TimeOut is not after TimeIn (after rounding to frames)"});
    } else if (c.out - c.in < rules.min_duration_frames) {
      out.push_back({"SUB-MIN-DURATION", Level::Warning,
                     where(c, fps) + " is on screen for " + std::to_string(c.out - c.in) + " frames (recommended >= " +
                         std::to_string(rules.min_duration_frames) + ")"});
    }
    if (programme_duration >= 0 && c.out > programme_duration) {
      out.push_back({"SUB-BEYOND-END", Level::Error, where(c, fps) + " ends after the end of the composition"});
    }
    if (i + 1 < track.cues.size()) {
      const Cue& n = track.cues[i + 1];
      const std::int64_t gap = n.in - c.out;
      if (gap < 0) {
        out.push_back({"SUB-OVERLAP", Level::Warning,
                       where(c, fps) + " overlaps the next subtitle by " + std::to_string(-gap) +
                           " frames; both are rendered at the same position"});
      } else if (gap < rules.min_gap_frames) {
        out.push_back({"SUB-MIN-GAP", Level::Warning,
                       where(c, fps) + " is followed after " + std::to_string(gap) + " frame(s) (recommended >= " +
                           std::to_string(rules.min_gap_frames) + ")"});
      }
    }
    if (c.lines.size() > rules.max_lines) {
      out.push_back({"SUB-LINE-COUNT", Level::Warning,
                     where(c, fps) + " has " + std::to_string(c.lines.size()) + " lines (recommended <= " +
                         std::to_string(rules.max_lines) + ")"});
    }
    for (std::size_t l = 0; l < c.lines.size(); ++l) {
      const auto text = decode_utf8(c.lines[l].plain());
      if (!text) {
        out.push_back({"SUB-CONTROL-CHAR", Level::Error, where(c, fps) + " line " + std::to_string(l + 1) + " is not valid UTF-8"});
        continue;
      }
      const auto ctrl = std::find_if(text->begin(), text->end(), [](char32_t ch) { return is_control(ch); });
      if (ctrl != text->end()) {
        out.push_back({"SUB-CONTROL-CHAR", Level::Error,
                       where(c, fps) + " line " + std::to_string(l + 1) + " contains control character " +
                           describe_codepoint(*ctrl)});
      }
      const auto len = visible_length(*text);
      if (len > rules.max_chars_per_line) {
        out.push_back({"SUB-LINE-LENGTH", Level::Warning,
                       where(c, fps) + " line " + std::to_string(l + 1) + " has " + std::to_string(len) +
                           " characters (maximum " + std::to_string(rules.max_chars_per_line) + ")"});
      } else if (len > rules.recommended_chars_per_line) {
        out.push_back({"SUB-LINE-LENGTH", Level::Warning,
                       where(c, fps) + " line " + std::to_string(l + 1) + " has " + std::to_string(len) +
                           " characters (recommended <= " + std::to_string(rules.recommended_chars_per_line) + ")"});
      }
    }
  }
  return out;
}

bool is_wellformed_language_tag(std::string_view tag) {
  static constexpr std::array<std::string_view, 26> kGrandfathered = {
      "en-gb-oed", "i-ami",     "i-bnn",     "i-default",   "i-enochian", "i-hak",     "i-klingon",
      "i-lux",     "i-mingo",   "i-navajo",  "i-pwn",       "i-tao",      "i-tay",     "i-tsu",
      "sgn-be-fr", "sgn-be-nl", "sgn-ch-de", "art-lojban",  "cel-gaulish", "no-bok",   "no-nyn",
      "zh-guoyu",  "zh-hakka",  "zh-min",    "zh-min-nan",  "zh-xiang"};
  std::string lower;
  for (char c : tag) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (std::find(kGrandfathered.begin(), kGrandfathered.end(), lower) != kGrandfathered.end()) return true;

  std::vector<std::string> sub;
  {
    std::size_t start = 0;
    for (std::size_t i = 0; i <= lower.size(); ++i) {
      if (i == lower.size() || lower[i] == '-') {
        sub.push_back(lower.substr(start, i - start));
        start = i + 1;
      }
    }
  }
  auto alpha = [](const std::string& s) { return std::all_of(s.begin(), s.end(), [](char c) { return c >= 'a' && c <= 'z'; }); };
  auto digit = [](const std::string& s) { return std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); };
  auto alnum = [](const std::string& s) {
    return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); });
  };
  for (const auto& s : sub) {
    if (s.empty() || s.size() > 8 || !alnum(s)) return false;
  }
  std::size_t i = 0;
  auto privateuse = [&]() {  // at "x"
    ++i;
    if (i >= sub.size()) return false;
    for (; i < sub.size(); ++i) {
      if (sub[i].size() < 1 || sub[i].size() > 8) return false;
    }
    return true;
  };
  if (sub[0] == "x") return privateuse();

  // language
  const auto& lang = sub[0];
  if (!alpha(lang) || lang.size() < 2) return false;
  i = 1;
  if (lang.size() <= 3) {
    for (int k = 0; k < 3 && i < sub.size() && sub[i].size() == 3 && alpha(sub[i]); ++k) ++i;  // extlang
  }
  if (i < sub.size() && sub[i].size() == 4 && alpha(sub[i])) ++i;  // script
  if (i < sub.size() && ((sub[i].size() == 2 && alpha(sub[i])) || (sub[i].size() == 3 && digit(sub[i])))) ++i;  // region
  while (i < sub.size() && ((sub[i].size() >= 5) || (sub[i].size() == 4 && sub[i][0] >= '0' && sub[i][0] <= '9'))) ++i;  // variants
  while (i < sub.size() && sub[i].size() == 1 && sub[i] != "x") {  // extensions
    ++i;
    std::size_t n = 0;
    while (i < sub.size() && sub[i].size() >= 2) ++i, ++n;
    if (n == 0) return false;
  }
  if (i < sub.size() && sub[i] == "x") return privateuse();
  return i == sub.size();
}

std::vector<std::vector<Cue>> split_into_reels(const Track& track, const std::vector<std::int64_t>& reel_durations,
                                               std::vector<Finding>& findings) {
  const int fps = track.edit_rate.is_integer() ? static_cast<int>(track.edit_rate.num) : 0;
  std::vector<std::vector<Cue>> out(reel_durations.size());
  std::vector<std::int64_t> starts;
  std::int64_t total = 0;
  for (auto d : reel_durations) {
    starts.push_back(total);
    total += d;
  }
  for (const Cue& c : track.cues) {
    if (c.in >= total) {
      findings.push_back({"SUB-BEYOND-END", Level::Error, where(c, fps) + " starts after the last reel; dropped"});
      continue;
    }
    if (c.out > total) {
      findings.push_back({"SUB-BEYOND-END", Level::Error, where(c, fps) + " ends after the last reel; cut at the end"});
    }
    bool split = false;
    for (std::size_t r = 0; r < reel_durations.size(); ++r) {
      const std::int64_t a = std::max(c.in, starts[r]);
      const std::int64_t b = std::min(c.out, starts[r] + reel_durations[r]);
      if (a >= b) continue;
      if (a != c.in || b != std::min(c.out, total)) split = true;
      Cue part = c;
      part.in = a - starts[r];
      part.out = b - starts[r];
      out[r].push_back(std::move(part));
    }
    if (split) {
      findings.push_back({"SUB-REEL-SPLIT", Level::Warning, where(c, fps) + " crosses a reel boundary and was split"});
    }
  }
  return out;
}

std::vector<ReelSubtitle> plan_reel_subtitles(const std::vector<std::vector<Cue>>& per_reel) {
  const bool any = std::any_of(per_reel.begin(), per_reel.end(), [](const auto& r) { return !r.empty(); });
  std::vector<ReelSubtitle> plan;
  for (const auto& r : per_reel) {
    plan.push_back(!any ? ReelSubtitle::None : r.empty() ? ReelSubtitle::Empty : ReelSubtitle::Content);
  }
  return plan;
}

std::vector<Finding> check_reel_subtitle_size(int reel_number, std::size_t total_bytes) {
  if (total_bytes <= kMaxReelSubtitleBytes) return {};
  return {{"SUB-REEL-SIZE", Level::Error,
           "reel " + std::to_string(reel_number) + " subtitle data is " + std::to_string(total_bytes) +
               " bytes; Bv2.1 allows at most 115 MB per reel"}};
}

}  // namespace dcp::sub
