#include "dcp/package/naming.hpp"

#include <algorithm>
#include <chrono>
#include <regex>

#include "dcp/core/error.hpp"

namespace dcp::pkg {

namespace {

struct FieldRule {
  const char* rule;
  const char* what;
  std::regex re;
};

// One rule per DCNC field, in order. Kept permissive where DCNC lists open
// sets (theatre chains, immersive audio tags, ratings).
const std::vector<FieldRule>& field_rules() {
  static const std::vector<FieldRule> rules = {
      {"ISDCF-TITLE", "FilmTitle (1-14 of A-Z a-z 0-9 -)", std::regex("[A-Za-z0-9-]{1,14}")},
      {"ISDCF-CONTENT-TYPE", "ContentType (e.g. FTR-1-Temp-3D-48)",
       std::regex("(FTR|TLR|TSR|PRO|TST|RTG|SHR|ADV|XSN|PSA|POL)(-[A-Za-z0-9]+)*")},
      {"ISDCF-ASPECT", "ProjectorAspectRatio (F, S or C, optional -NNN)", std::regex("[FSC](-[0-9]{3})?")},
      {"ISDCF-LANGUAGE", "Language (AUDIO-SUB[-SUB2][-CCAP|-OCAP])",
       std::regex("[A-Z]{2,3}-[A-Z]{2,3}(-[A-Z]{2,3})?(-CCAP|-OCAP)?")},
      {"ISDCF-TERRITORY", "TerritoryRating (XX or INT, optional -rating)",
       std::regex("([A-Z]{2}|INT)(-[A-Za-z0-9+.]+)*")},
      {"ISDCF-AUDIO", "AudioType (10, 20, 51, 71 or MOS, then -HI -VI -SL ...)",
       std::regex("(10|20|51|71|MOS)(-HI)?(-VI)?(-SL)?(-[A-Za-z0-9]+)*")},
      {"ISDCF-RESOLUTION", "Resolution (2K or 4K)", std::regex("2K|4K")},
      {"ISDCF-STUDIO", "Studio (2-4 of A-Z 0-9)", std::regex("[A-Z0-9]{2,4}")},
      {"ISDCF-DATE", "Date (YYYYMMDD)", std::regex("[0-9]{8}")},
      {"ISDCF-FACILITY", "Facility (2-4 of A-Z 0-9)", std::regex("[A-Z0-9]{2,4}")},
      {"ISDCF-STANDARD", "Standard (SMPTE or SMPTE-3D)", std::regex("SMPTE(-3D)?")},
      {"ISDCF-PACKAGE", "PackageType (OV or VF)", std::regex("OV|VF(-[0-9]+)?")},
  };
  return rules;
}

bool valid_date(const std::string& d) {
  if (d.size() != 8 || !std::all_of(d.begin(), d.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
  const int y = std::stoi(d.substr(0, 4));
  const auto m = static_cast<unsigned>(std::stoi(d.substr(4, 2)));
  const auto day = static_cast<unsigned>(std::stoi(d.substr(6, 2)));
  return std::chrono::year_month_day{std::chrono::year{y}, std::chrono::month{m}, std::chrono::day{day}}.ok();
}

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  std::size_t start = 0;
  for (;;) {
    const auto p = s.find(sep, start);
    out.push_back(s.substr(start, p == std::string::npos ? std::string::npos : p - start));
    if (p == std::string::npos) break;
    start = p + 1;
  }
  return out;
}

}  // namespace

std::string isdcf_title(std::string_view full_title) {
  std::string t;
  for (char c : full_title) {
    if (c >= 'a' && c <= 'z') {
      t += static_cast<char>(c - 'a' + 'A');
    } else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') {
      t += c;
    }
  }
  if (t.size() > 14) t.resize(14);
  while (!t.empty() && t.front() == '-') t.erase(t.begin());
  while (!t.empty() && t.back() == '-') t.pop_back();
  return t;
}

std::string isdcf_content_type(ContentKind kind) {
  switch (kind) {
    case ContentKind::Feature: return "FTR";
    case ContentKind::Trailer: return "TLR";
    case ContentKind::Teaser: return "TSR";
    case ContentKind::Test: return "TST";
    case ContentKind::Advertisement: return "ADV";
    case ContentKind::Short: return "SHR";
    case ContentKind::Transitional: return "XSN";
    case ContentKind::PSA: return "PSA";
    case ContentKind::Policy: return "POL";
    case ContentKind::Promo: return "PRO";
    case ContentKind::Rating:      // RTG-F or RTG-T: depends on what it precedes
    case ContentKind::Clip:
    case ContentKind::Stereocard: return "";
  }
  return "";
}

void isdcf_audio_from_map(IsdcfName& n, const audio::ChannelMap& map) {
  n.audio_type = map.soundfield == audio::Soundfield::SevenOne ? "71" : "51";
  n.hearing_impaired = n.visually_impaired = n.sign_language = false;
  for (const auto& a : map.channels) {
    if (a.target == audio::Channel::HI) n.hearing_impaired = true;
    if (a.target == audio::Channel::VIN) n.visually_impaired = true;
    if (a.target == audio::Channel::SignLanguage) n.sign_language = true;
  }
}

std::string isdcf_language(std::string_view rfc5646) {
  std::string out;
  for (char c : rfc5646) {
    if (c == '-') break;
    out += (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
  }
  return out;
}

std::string isdcf_name(const IsdcfName& n) {
  if (n.luminance_fl && !n.three_d) throw Error("ISDCF: a luminance suffix is only used for 3D");
  if (n.temp && n.pre) throw Error("ISDCF: Temp and Pre are exclusive");
  if (n.closed_captions && n.open_captions) throw Error("ISDCF: CCAP and OCAP are exclusive");
  if (n.frame_rate && *n.frame_rate <= 0) throw Error("ISDCF: frame rate must be positive");

  std::string ct = n.content_type;
  if (n.version > 0) ct += "-" + std::to_string(n.version);
  if (n.temp) ct += "-Temp";
  if (n.pre) ct += "-Pre";
  if (n.red_band) ct += "-RedBand";
  if (!n.chain.empty()) ct += "-" + n.chain;
  if (n.three_d) ct += "-3D";
  if (n.luminance_fl) ct += "-" + std::to_string(*n.luminance_fl) + "fl";
  if (n.frame_rate && *n.frame_rate != 24) ct += "-" + std::to_string(*n.frame_rate);

  std::string aspect = n.aspect;
  if (n.image_aspect) aspect += "-" + std::to_string(*n.image_aspect);

  std::string lang = n.audio_language + "-" + n.subtitle_language;
  if (!n.subtitle_language_2.empty()) lang += "-" + n.subtitle_language_2;
  if (n.closed_captions) lang += "-CCAP";
  if (n.open_captions) lang += "-OCAP";

  std::string territory = n.territory;
  if (!n.rating.empty()) territory += "-" + n.rating;

  std::string audio = n.audio_type;
  if (n.hearing_impaired) audio += "-HI";
  if (n.visually_impaired) audio += "-VI";
  if (n.sign_language) audio += "-SL";

  const std::vector<std::string> fields = {
      n.title, ct, aspect, lang, territory, audio, n.resolution, n.studio, n.date, n.facility,
      n.three_d ? "SMPTE-3D" : "SMPTE", n.ov ? "OV" : "VF"};
  std::string name;
  for (const auto& f : fields) name += (name.empty() ? "" : "_") + f;

  const auto findings = check_isdcf_name(name);
  if (!findings.empty()) throw Error("ISDCF name '" + name + "': " + findings.front().message);
  return name;
}

std::vector<Finding> check_isdcf_name(const std::string& name) {
  std::vector<Finding> f;
  const auto fields = split(name, '_');
  const auto& rules = field_rules();
  if (fields.size() != rules.size()) {
    f.push_back({"ISDCF-FIELDS", Level::Warning,
                 "expected " + std::to_string(rules.size()) + " fields separated by '_', found " +
                     std::to_string(fields.size())});
    return f;
  }
  for (std::size_t i = 0; i < rules.size(); ++i) {
    if (!std::regex_match(fields[i], rules[i].re)) {
      f.push_back({rules[i].rule, Level::Warning, "'" + fields[i] + "' is not a valid " + rules[i].what});
    }
  }
  if (!has_rule(f, "ISDCF-DATE") && !valid_date(fields[8])) {
    f.push_back({"ISDCF-DATE", Level::Warning, "'" + fields[8] + "' is not a calendar date"});
  }
  const bool ct_3d = fields[1].find("-3D") != std::string::npos;
  const bool std_3d = fields[10] == "SMPTE-3D";
  if (ct_3d != std_3d) {
    f.push_back({"ISDCF-STANDARD", Level::Warning, "3D must appear in both ContentType and Standard"});
  }
  return f;
}

}  // namespace dcp::pkg
