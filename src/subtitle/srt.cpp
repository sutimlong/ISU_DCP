#include "dcp/subtitle/srt.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>

#include "dcp/core/error.hpp"
#include "dcp/core/timecode.hpp"
#include "dcp/subtitle/text.hpp"

namespace dcp::sub {

namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\f' || c == '\v'; }

std::string_view trim(std::string_view s) {
  while (!s.empty() && is_space(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_space(s.back())) s.remove_suffix(1);
  return s;
}

bool all_digits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// H+:M{1,2}:S{1,2}[,.]f{1,3} -> ms. Advances pos.
std::optional<std::int64_t> parse_time(std::string_view s, std::size_t& pos) {
  auto digits = [&](std::size_t min, std::size_t max, std::int64_t& v, std::size_t& count) {
    v = 0;
    count = 0;
    while (pos < s.size() && count < max && s[pos] >= '0' && s[pos] <= '9') {
      v = v * 10 + (s[pos] - '0');
      ++pos, ++count;
    }
    return count >= min;
  };
  std::int64_t h, m, sec, frac = 0;
  std::size_t n;
  if (!digits(1, 3, h, n) || pos >= s.size() || s[pos++] != ':') return std::nullopt;
  if (!digits(1, 2, m, n) || pos >= s.size() || s[pos++] != ':') return std::nullopt;
  if (!digits(1, 2, sec, n)) return std::nullopt;
  if (m > 59 || sec > 59) return std::nullopt;
  if (pos < s.size() && (s[pos] == ',' || s[pos] == '.')) {
    ++pos;
    if (!digits(1, 3, frac, n)) return std::nullopt;
    for (; n < 3; ++n) frac *= 10;  // ",5" means 500 ms
  }
  return ((h * 60 + m) * 60 + sec) * 1000 + frac;
}

struct Timing {
  std::int64_t start, end;
  bool extra;  // trailing X1:... coordinates
};

std::optional<Timing> parse_timing(std::string_view line) {
  line = trim(line);
  std::size_t pos = 0;
  const auto a = parse_time(line, pos);
  if (!a) return std::nullopt;
  while (pos < line.size() && is_space(line[pos])) ++pos;
  if (line.substr(pos, 3) != "-->") return std::nullopt;
  pos += 3;
  while (pos < line.size() && is_space(line[pos])) ++pos;
  const auto b = parse_time(line, pos);
  if (!b) return std::nullopt;
  return Timing{*a, *b, !trim(line.substr(pos)).empty()};
}

struct MarkupStats {
  int font_tags = 0, other_tags = 0, ass_blocks = 0;
};

// Applies <i>/<b>/<u> state changes and strips other markup from one line.
Line parse_markup(std::string_view text, Run& style, MarkupStats& stats) {
  Line line;
  auto put = [&](std::string_view s) {
    if (s.empty()) return;
    if (line.runs.empty() || line.runs.back().italic != style.italic || line.runs.back().bold != style.bold ||
        line.runs.back().underline != style.underline) {
      line.runs.push_back(Run{"", style.italic, style.bold, style.underline});
    }
    line.runs.back().text += s;
  };
  std::size_t i = 0;
  while (i < text.size()) {
    const char c = text[i];
    if (c == '<') {
      const auto close = text.find('>', i + 1);
      if (close != std::string_view::npos) {
        std::string tag;
        for (char t : trim(text.substr(i + 1, close - i - 1))) tag += static_cast<char>(std::tolower(static_cast<unsigned char>(t)));
        const bool closing = !tag.empty() && tag[0] == '/';
        std::string name = closing ? tag.substr(1) : tag;
        const auto sp = name.find_first_of(" \t=");
        const std::string base = name.substr(0, sp);
        const bool looks_like_tag = !base.empty() && std::isalpha(static_cast<unsigned char>(base[0])) &&
                                    std::all_of(base.begin(), base.end(), [](char x) { return std::isalnum(static_cast<unsigned char>(x)); });
        if (looks_like_tag) {
          if (base == "i" && sp == std::string::npos) {
            style.italic = !closing;
          } else if (base == "b" && sp == std::string::npos) {
            style.bold = !closing;
          } else if (base == "u" && sp == std::string::npos) {
            style.underline = !closing;
          } else if (base == "font") {
            ++stats.font_tags;
          } else {
            ++stats.other_tags;
          }
          i = close + 1;
          continue;
        }
      }
    } else if (c == '{' && i + 1 < text.size() && text[i + 1] == '\\') {
      const auto close = text.find('}', i + 2);
      if (close != std::string_view::npos) {
        ++stats.ass_blocks;
        i = close + 1;
        continue;
      }
    }
    // Plain text up to the next possible markup character.
    const auto next = text.find_first_of("<{", i + 1);
    put(text.substr(i, (next == std::string_view::npos ? text.size() : next) - i));
    i = next == std::string_view::npos ? text.size() : next;
  }
  // Trim spaces at the line edges: they would shift centred text.
  while (!line.runs.empty()) {
    auto& t = line.runs.front().text;
    t.erase(0, t.find_first_not_of(" \t"));
    if (!t.empty()) break;
    line.runs.erase(line.runs.begin());
  }
  while (!line.runs.empty()) {
    auto& t = line.runs.back().text;
    const auto last = t.find_last_not_of(" \t");
    t.erase(last == std::string::npos ? 0 : last + 1);
    if (!t.empty()) break;
    line.runs.pop_back();
  }
  return line;
}

}  // namespace

SrtParse parse_srt(std::string_view bytes) {
  SrtParse res;
  std::string text;
  if (auto u16 = utf16_with_bom_to_utf8(bytes)) {
    text = std::move(*u16);
  } else {
    if (bytes.size() >= 3 && bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    text = std::string(bytes);
  }
  std::size_t bad = 0;
  if (!decode_utf8(text, &bad)) {
    res.findings.push_back({"SRT-ENCODING", Level::Error,
                            "not valid UTF-8 at byte " + std::to_string(bad) +
                                "; convert the file to UTF-8 (e.g. from Big5/GBK/Shift-JIS/CP1252) and try again"});
    return res;
  }

  // Split into lines, normalising CRLF and CR.
  std::vector<std::string_view> lines;
  {
    std::string_view t = text;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= t.size(); ++i) {
      if (i == t.size() || t[i] == '\n' || t[i] == '\r') {
        lines.push_back(t.substr(start, i - start));
        if (i + 1 < t.size() && t[i] == '\r' && t[i + 1] == '\n') ++i;
        start = i + 1;
      }
    }
  }
  auto timing_at = [&](std::size_t i) { return i < lines.size() ? parse_timing(lines[i]) : std::nullopt; };
  // A cue starts at a timing line, or at a counter line directly followed by one.
  auto cue_starts_at = [&](std::size_t i) {
    return timing_at(i).has_value() || (all_digits(trim(lines[i])) && timing_at(i + 1).has_value());
  };

  MarkupStats stats;
  int position_lines = 0, ordinal = 0, prev_index = 0;
  bool index_warned = false;
  std::size_t i = 0;
  while (i < lines.size()) {
    if (trim(lines[i]).empty()) {
      ++i;
      continue;
    }
    if (!cue_starts_at(i)) {
      res.findings.push_back({"SRT-SYNTAX", Level::Error,
                              "line " + std::to_string(i + 1) + ": expected a counter or a timing line, got '" +
                                  std::string(trim(lines[i]).substr(0, 60)) + "'"});
      // Skip to the next blank line.
      while (i < lines.size() && !trim(lines[i]).empty()) ++i;
      continue;
    }
    SrtCue cue;
    ++ordinal;
    cue.index = ordinal;
    if (!timing_at(i)) {
      cue.index = std::stoi(std::string(trim(lines[i]).substr(0, 9)));
      ++i;
    }
    const auto tm = *timing_at(i);
    cue.start_ms = tm.start;
    cue.end_ms = tm.end;
    cue.source_line = static_cast<int>(i + 1);
    if (tm.extra) ++position_lines;
    ++i;
    Run style;  // markup state resets per cue
    while (i < lines.size() && !trim(lines[i]).empty() && !cue_starts_at(i)) {
      Line l = parse_markup(lines[i], style, stats);
      if (!l.runs.empty()) cue.lines.push_back(std::move(l));
      ++i;
    }
    if (!index_warned && cue.index != prev_index + 1) {
      res.findings.push_back({"SRT-INDEX", Level::Info,
                              "line " + std::to_string(cue.source_line) + ": counter " + std::to_string(cue.index) +
                                  " is not sequential (counters are ignored)"});
      index_warned = true;
    }
    prev_index = cue.index;
    if (cue.end_ms <= cue.start_ms) {
      res.findings.push_back({"SRT-TIMING", Level::Error,
                              "cue " + std::to_string(cue.index) + " (line " + std::to_string(cue.source_line) +
                                  "): end time is not after start time"});
    }
    if (cue.lines.empty()) {
      res.findings.push_back({"SRT-EMPTY-CUE", Level::Warning,
                              "cue " + std::to_string(cue.index) + " (line " + std::to_string(cue.source_line) +
                                  ") has no text and was dropped"});
      continue;
    }
    res.cues.push_back(std::move(cue));
  }

  if (!std::is_sorted(res.cues.begin(), res.cues.end(),
                      [](const SrtCue& a, const SrtCue& b) { return a.start_ms < b.start_ms; })) {
    std::stable_sort(res.cues.begin(), res.cues.end(),
                     [](const SrtCue& a, const SrtCue& b) { return a.start_ms < b.start_ms; });
    res.findings.push_back({"SRT-ORDER", Level::Warning, "cues were not in time order; they have been sorted"});
  }
  if (stats.font_tags) {
    res.findings.push_back({"SRT-MARKUP", Level::Warning,
                            std::to_string(stats.font_tags) + " <font> tag(s) removed; colour comes from the DCP style"});
  }
  if (stats.other_tags) {
    res.findings.push_back({"SRT-MARKUP", Level::Warning,
                            std::to_string(stats.other_tags) + " unsupported tag(s) removed (only <i>, <b>, <u> are kept)"});
  }
  if (stats.ass_blocks) {
    res.findings.push_back({"SRT-MARKUP", Level::Warning,
                            std::to_string(stats.ass_blocks) + " ASS override block(s) such as {\\an8} removed"});
  }
  if (position_lines) {
    res.findings.push_back({"SRT-POSITION", Level::Warning,
                            std::to_string(position_lines) + " timing line(s) carry X1/Y1 coordinates; ignored"});
  }
  return res;
}

Track srt_to_track(const std::vector<SrtCue>& cues, Rational edit_rate, std::int64_t offset_frames) {
  if (!edit_rate.is_integer() || edit_rate.num <= 0) {
    throw Error("srt_to_track: edit rate must be a positive integer, got " + edit_rate.to_xml());
  }
  const int fps = static_cast<int>(edit_rate.num);
  Track t;
  t.edit_rate = edit_rate;
  for (const auto& c : cues) {
    Cue out;
    out.in = ms_to_frames(c.start_ms, fps) + offset_frames;
    out.out = ms_to_frames(c.end_ms, fps) + offset_frames;
    out.lines = c.lines;
    out.source_index = c.index;
    t.cues.push_back(std::move(out));
  }
  return t;
}

}  // namespace dcp::sub
