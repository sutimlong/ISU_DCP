#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dcp/core/rational.hpp"
#include "dcp/core/uuid.hpp"
#include "dcp/subtitle/model.hpp"

// SMPTE ST 428-7 (DCDM Subtitle, "SMPTE Timed Text") XML writer, text mode.
//
// Namespace http://www.smpte-ra.org/schemas/428-7/2010/DCST (ST 428-7:2010
// section 4; ST 428-7:2014 requires decoders to accept it and recommends it
// when no 2014 feature is used). Elements are namespace-qualified
// (elementFormDefault="qualified" in DCDMSubtitle-2010.xsd), so the
// namespace is declared as the default namespace.
//
// Fixed choices (SPEC 1.6): StartTime 00:00:00:00, Language always written,
// TimeCodeRate = the integer edit rate, one LoadFont. DisplayType is omitted
// (its default is MainSubtitle) in every document of a set, which keeps it
// homogeneous as RP 428-22 requires.

namespace dcp::sub {

inline constexpr const char* kDcstNamespace = "http://www.smpte-ra.org/schemas/428-7/2010/DCST";

enum class Halign { Left, Center, Right };
enum class Valign { Top, Center, Bottom };
enum class Effect { None, Border, Shadow };

// Text appearance. Positions are percentages of picture height/width
// (ST 428-7 6.3.2/6.3.4).
struct TextStyle {
  int size = 42;                       // points; 72 pt = 1/11 picture height (6.4.9)
  std::string color = "FFFFFFFF";      // AARRGGBB
  Effect effect = Effect::Border;      // always written: prose default is none, XSD default is shadow
  std::string effect_color = "FF000000";
  Halign halign = Halign::Center;
  double hposition = 0.0;
  Valign valign = Valign::Bottom;
  double vposition = 8.0;              // bottom line's distance from the picture bottom, %
  double line_spacing = 1.1;           // line pitch as a multiple of the font size
  std::int64_t fade_up = 0;            // edit units; written explicitly (default would be 2)
  std::int64_t fade_down = 0;
};

// Line pitch in percent of picture height: size/792 * 100 * line_spacing
// (a frame is rendered as if 11 in = 792 pt tall, ST 428-7 6.4.9).
double line_pitch_percent(const TextStyle& style);

struct ReelDocument {
  UUID id;
  std::string content_title;
  std::optional<std::string> annotation;
  std::string issue_date;              // xs:dateTime, e.g. "2026-12-03T10:00:00+00:00"
  std::optional<int> reel_number;
  std::string language;                // RFC 5646
  Rational edit_rate{24, 1};
  std::string font_id = "Font1";       // LoadFont ID
  UUID font_uuid;                      // LoadFont body (urn:uuid of the font asset)
  TextStyle style;
  std::vector<Cue> cues;               // times relative to the reel start, sorted
};

// Throws dcp::Error for input that cannot produce a valid document:
// non-integer edit rate, malformed language tag, bad colour, a time past
// 23:59:59, TimeOut <= TimeIn, characters not allowed in XML.
std::string write_dcst(const ReelDocument& doc);

// RP 428-22 (formerly ISDCF Doc 16) empty document for reels without
// subtitles. TimeIn is 00:00:01:00, or 00:00:04:00 for the first reel;
// TimeOut = TimeIn + 15 edit units. The SubtitleList has one Font without
// attributes; the Subtitle has only TimeIn/TimeOut and one Text with no
// attributes and no content.
struct EmptyReelDocument {
  UUID id;
  std::string content_title;           // same as the other reels (RP 428-22)
  std::string issue_date;
  std::optional<int> reel_number;
  std::string language;                // same as the other reels
  Rational edit_rate{24, 1};           // same as the other reels
  std::string font_id = "Font1";
  UUID font_uuid;                      // font must map .notdef, U+0000, U+000D, U+0020
  bool first_reel = false;
  std::int64_t reel_duration = 0;      // edit units
};

// TimeIn/TimeOut in edit units, moved earlier if the reel is too short.
// Throws dcp::Error if the reel is shorter than 16 edit units.
std::pair<std::int64_t, std::int64_t> empty_document_timing(bool first_reel, int fps, std::int64_t reel_duration);

std::string write_empty_dcst(const EmptyReelDocument& doc);

// Current UTC time as xs:dateTime ("YYYY-MM-DDThh:mm:ss+00:00").
std::string issue_date_now();

}  // namespace dcp::sub
