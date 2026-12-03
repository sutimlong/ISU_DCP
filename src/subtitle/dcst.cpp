#include "dcp/subtitle/dcst.hpp"

#include <charconv>
#include <ctime>

#include "dcp/core/error.hpp"
#include "dcp/core/timecode.hpp"
#include "dcp/subtitle/text.hpp"
#include "dcp/subtitle/validate.hpp"

namespace dcp::sub {

namespace {

int integer_fps(Rational r) {
  if (!r.is_integer() || r.num <= 0 || r.num > 1000) {
    throw Error("ST 428-7: edit rate must be a positive integer, got " + r.to_xml());
  }
  return static_cast<int>(r.num);
}

std::string escape(std::string_view s, bool attribute) {
  const auto u = decode_utf8(s);
  if (!u) throw Error("ST 428-7: text is not valid UTF-8");
  for (char32_t c : *u) {
    if (!is_xml_char(c)) throw Error("ST 428-7: character " + describe_codepoint(c) + " cannot appear in XML");
  }
  std::string out;
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += attribute ? "&quot;" : "\""; break;
      default: out += c;
    }
  }
  return out;
}

std::string decimal(double v) {
  char buf[32];
  const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::fixed, 2);
  std::string s(buf, r.ptr);
  return s == "-0.00" ? "0.00" : s;
}

std::string timecode(std::int64_t frames, int fps) {
  if (frames >= static_cast<std::int64_t>(24) * 3600 * fps) {
    throw Error("ST 428-7: time " + std::to_string(frames) + " frames is past 23:59:59 (5.10)");
  }
  return frames_to_timecode(frames, fps);
}

void check_color(const std::string& c) {
  if (c.size() != 8 || c.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
    throw Error("ST 428-7: colour must be 8 hex digits AARRGGBB, got '" + c + "'");
  }
}

const char* name(Halign h) { return h == Halign::Left ? "left" : h == Halign::Right ? "right" : "center"; }
const char* name(Valign v) { return v == Valign::Top ? "top" : v == Valign::Bottom ? "bottom" : "center"; }
const char* name(Effect e) { return e == Effect::Border ? "border" : e == Effect::Shadow ? "shadow" : "none"; }

void check_language(const std::string& lang) {
  if (!is_wellformed_language_tag(lang)) throw Error("ST 428-7: '" + lang + "' is not an RFC 5646 language tag");
}

void header(std::string& x, const UUID& id, const std::string& title, const std::optional<std::string>& annotation,
            const std::string& issue_date, std::optional<int> reel, const std::string& language, Rational rate,
            const std::string& font_id, const UUID& font_uuid) {
  if (issue_date.empty()) throw Error("ST 428-7: IssueDate is required");
  if (reel && *reel < 1) throw Error("ST 428-7: ReelNumber must be >= 1");
  const int fps = integer_fps(rate);
  x += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
  x += std::string("<SubtitleReel xmlns=\"") + kDcstNamespace + "\">\n";
  x += "  <Id>" + id.urn() + "</Id>\n";
  x += "  <ContentTitleText>" + escape(title, false) + "</ContentTitleText>\n";
  if (annotation) x += "  <AnnotationText>" + escape(*annotation, false) + "</AnnotationText>\n";
  x += "  <IssueDate>" + escape(issue_date, false) + "</IssueDate>\n";
  if (reel) x += "  <ReelNumber>" + std::to_string(*reel) + "</ReelNumber>\n";
  x += "  <Language>" + language + "</Language>\n";
  x += "  <EditRate>" + rate.to_xml() + "</EditRate>\n";
  x += "  <TimeCodeRate>" + std::to_string(fps) + "</TimeCodeRate>\n";
  x += "  <StartTime>00:00:00:00</StartTime>\n";
  x += "  <LoadFont ID=\"" + escape(font_id, true) + "\">" + font_uuid.urn() + "</LoadFont>\n";
}

void runs(std::string& x, const Line& line) {
  for (const auto& r : line.runs) {
    if (!r.italic && !r.bold && !r.underline) {
      x += escape(r.text, false);
      continue;
    }
    x += "<Font";
    if (r.italic) x += " Italic=\"yes\"";
    if (r.bold) x += " Weight=\"bold\"";
    if (r.underline) x += " Underline=\"yes\"";
    x += ">" + escape(r.text, false) + "</Font>";
  }
}

}  // namespace

double line_pitch_percent(const TextStyle& s) { return s.size / 792.0 * 100.0 * s.line_spacing; }

std::string write_dcst(const ReelDocument& d) {
  const int fps = integer_fps(d.edit_rate);
  check_language(d.language);
  check_color(d.style.color);
  check_color(d.style.effect_color);
  if (d.style.size <= 0) throw Error("ST 428-7: font size must be a positive integer");
  if (d.style.fade_up < 0 || d.style.fade_down < 0) throw Error("ST 428-7: negative fade time");
  if (d.font_id.empty()) throw Error("ST 428-7: LoadFont ID is empty");
  const double pitch = line_pitch_percent(d.style);

  std::string x;
  header(x, d.id, d.content_title, d.annotation, d.issue_date, d.reel_number, d.language, d.edit_rate, d.font_id,
         d.font_uuid);
  x += "  <SubtitleList>\n";
  x += "    <Font ID=\"" + escape(d.font_id, true) + "\" Size=\"" + std::to_string(d.style.size) + "\" Color=\"" +
       d.style.color + "\" Effect=\"" + name(d.style.effect) + "\" EffectColor=\"" + d.style.effect_color +
       "\" Italic=\"no\" Weight=\"normal\" Underline=\"no\" Script=\"normal\">\n";
  std::int64_t prev_in = 0;
  int spot = 0;
  for (const Cue& c : d.cues) {
    if (c.out <= c.in) throw Error("ST 428-7: TimeOut must be after TimeIn (6.1.3)");
    if (c.in < prev_in) throw Error("ST 428-7: subtitles must be in ascending TimeIn order (5.12.1)");
    if (c.lines.empty()) throw Error("ST 428-7: subtitle without text");
    prev_in = c.in;
    x += "      <Subtitle SpotNumber=\"" + std::to_string(++spot) + "\" TimeIn=\"" + timecode(c.in, fps) +
         "\" TimeOut=\"" + timecode(c.out, fps) + "\" FadeUpTime=\"" + timecode(d.style.fade_up, fps) +
         "\" FadeDownTime=\"" + timecode(d.style.fade_down, fps) + "\">\n";
    const auto n = c.lines.size();
    for (std::size_t i = 0; i < n; ++i) {
      double v = d.style.vposition;
      switch (d.style.valign) {
        case Valign::Bottom: v += static_cast<double>(n - 1 - i) * pitch; break;
        case Valign::Top: v += static_cast<double>(i) * pitch; break;
        case Valign::Center: v += (static_cast<double>(i) - static_cast<double>(n - 1) / 2.0) * pitch; break;
      }
      if (v < -100.0 || v > 100.0 || (d.style.valign != Valign::Center && v < 0.0)) {
        throw Error("ST 428-7: Vposition " + decimal(v) + " out of range (too many lines?)");
      }
      x += std::string("        <Text Halign=\"") + name(d.style.halign) + "\" Hposition=\"" +
           decimal(d.style.hposition) + "\" Valign=\"" + name(d.style.valign) + "\" Vposition=\"" + decimal(v) +
           "\" Direction=\"ltr\">";
      runs(x, c.lines[i]);
      x += "</Text>\n";
    }
    x += "      </Subtitle>\n";
  }
  x += "    </Font>\n";
  x += "  </SubtitleList>\n";
  x += "</SubtitleReel>\n";
  return x;
}

std::pair<std::int64_t, std::int64_t> empty_document_timing(bool first_reel, int fps, std::int64_t reel_duration) {
  if (fps <= 0) throw Error("empty_document_timing: fps must be positive");
  constexpr std::int64_t kDuration = 15;
  if (reel_duration < kDuration + 1) {
    throw Error("empty Timed Text: reel of " + std::to_string(reel_duration) + " edit units is too short");
  }
  std::int64_t in = static_cast<std::int64_t>(first_reel ? 4 : 1) * fps;
  if (in + kDuration > reel_duration) in = reel_duration - kDuration;  // keep it inside the reel
  return {in, in + kDuration};
}

std::string write_empty_dcst(const EmptyReelDocument& d) {
  const int fps = integer_fps(d.edit_rate);
  check_language(d.language);
  if (d.font_id.empty()) throw Error("ST 428-7: LoadFont ID is empty");
  const auto [in, out] = empty_document_timing(d.first_reel, fps, d.reel_duration);
  std::string x;
  header(x, d.id, d.content_title, std::nullopt, d.issue_date, d.reel_number, d.language, d.edit_rate, d.font_id,
         d.font_uuid);
  x += "  <SubtitleList>\n";
  x += "    <Font>\n";
  x += "      <Subtitle TimeIn=\"" + timecode(in, fps) + "\" TimeOut=\"" + timecode(out, fps) + "\">\n";
  x += "        <Text></Text>\n";
  x += "      </Subtitle>\n";
  x += "    </Font>\n";
  x += "  </SubtitleList>\n";
  x += "</SubtitleReel>\n";
  return x;
}

std::string issue_date_now() {
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &t);
#else
  gmtime_r(&t, &tm);
#endif
  char buf[40];
  std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S+00:00", &tm);
  return buf;
}

}  // namespace dcp::sub
