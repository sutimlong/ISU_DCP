#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "dcp/audio/mapping.hpp"
#include "dcp/core/finding.hpp"
#include "dcp/package/documents.hpp"

// ISDCF Digital Cinema Naming Convention (DCNC 9.x) for ContentTitleText:
//
//   FilmTitle_ContentType_ProjectorAspectRatio_Language_TerritoryRating_
//   AudioType_Resolution_Studio_Date_Facility_Standard_PackageType
//
//   e.g. BETTERLIFE_FTR-1_F_EN-XX_US-R_51-HI-VI_2K_DI_20261203_ISU_SMPTE_OV
//
// The convention is a recommendation, not a standard: the generator only
// produces what each field's rule below allows, and check_isdcf_name() uses
// the same rules (they match what ClairMeta checks).

namespace dcp::pkg {

struct IsdcfName {
  std::string title;              // FilmTitle: 1-14 of A-Z 0-9 - (see isdcf_title())
  std::string content_type;       // FTR, TLR, TSR, PRO, TST, SHR, ADV, XSN, PSA, POL, RTG-F, ...
  int version = 0;                // "-1"; 0 = omitted
  bool temp = false;              // "-Temp"
  bool pre = false;               // "-Pre"
  bool red_band = false;          // "-RedBand"
  std::string chain;              // theatre chain, e.g. "IMAX"; empty = omitted
  bool three_d = false;           // "-3D" (and SMPTE-3D)
  std::optional<int> luminance_fl;  // 3D only: "-4fl"
  std::optional<int> frame_rate;  // omitted for 24; HFR e.g. 48 -> "-48"
  std::string aspect = "F";       // F (1.85), S (2.39), C (1.90 full container)
  std::optional<int> image_aspect;  // content ratio inside the container x100, e.g. 178 -> "F-178"
  std::string audio_language;     // e.g. "EN"
  std::string subtitle_language = "XX";  // "XX" = none
  std::string subtitle_language_2;       // second subtitle language, empty = none
  bool closed_captions = false;   // "-CCAP"
  bool open_captions = false;     // "-OCAP"
  std::string territory = "INT";  // ISO 3166 alpha-2 or INT
  std::string rating;             // empty = omitted
  std::string audio_type = "51";  // 10, 20, 51, 71, MOS
  bool hearing_impaired = false;  // "-HI"
  bool visually_impaired = false; // "-VI"
  bool sign_language = false;     // "-SL"
  std::string resolution = "2K";  // 2K or 4K
  std::string studio;             // 2-4 of A-Z 0-9
  std::string date;               // YYYYMMDD
  std::string facility;           // 2-4 of A-Z 0-9
  bool ov = true;                 // OV or VF
};

// FilmTitle from a free title: ASCII letters/digits/hyphens kept and
// uppercased, everything else dropped, cut to 14 characters. Returns "" when
// nothing usable is left (e.g. a title in Chinese): give one explicitly.
std::string isdcf_title(std::string_view full_title);

// Default ContentType code for a ContentKind; empty where DCNC has no single
// code (rating tags are RTG-F/RTG-T; clip and stereocard): set it explicitly.
std::string isdcf_content_type(ContentKind kind);

// AudioType from a channel map: "51"/"71" + "-HI"/"-VI" when those channels are mapped.
void isdcf_audio_from_map(IsdcfName& n, const audio::ChannelMap& map);

// DCNC language code from an RFC 5646 tag: the primary subtag uppercased
// ("en-US" -> "EN"). DCNC also has its own codes (e.g. for Chinese variants);
// set them explicitly where the primary subtag is not what the market expects.
std::string isdcf_language(std::string_view rfc5646);

// Throws dcp::Error naming the first field that breaks its rule.
std::string isdcf_name(const IsdcfName& n);

// Rule ids: ISDCF-FIELDS (wrong number of fields), ISDCF-<FIELD> (field
// rule broken). All findings are warnings: DCNC is a recommendation.
std::vector<Finding> check_isdcf_name(const std::string& name);

}  // namespace dcp::pkg
