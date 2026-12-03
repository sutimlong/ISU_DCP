#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "dcp/core/finding.hpp"
#include "dcp/core/rational.hpp"
#include "dcp/core/uuid.hpp"
#include "dcp/package/mxf.hpp"

// Packaging documents: Composition Playlist (ST 429-7 + ST 429-16 metadata
// + RDD 52 Bv2.1 constraints), Packing List (ST 429-8), Asset Map and
// Volume Index (ST 429-9). Unsigned here; signing is a later milestone.

namespace dcp::pkg {

inline constexpr const char* kCplNamespace = "http://www.smpte-ra.org/schemas/429-7/2006/CPL";
inline constexpr const char* kCplMetaNamespace = "http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata";
inline constexpr const char* kPklNamespace = "http://www.smpte-ra.org/schemas/429-8/2007/PKL";
inline constexpr const char* kAmNamespace = "http://www.smpte-ra.org/schemas/429-9/2007/AM";
inline constexpr const char* kMcaNamespace = "http://isdcf.com/ns/cplmd/mca";                  // RDD 52 8.6.4
inline constexpr const char* kRegGroupsNamespace = "http://www.smpte-ra.org/reg/395/2014/13/1/aaf";  // RDD 52 8.6.4
inline constexpr const char* kRegElementsNamespace = "http://www.smpte-ra.org/reg/335/2012";      // ST 2001-1 elements

// ST 429-7 Table 2, plus ST 429-16 Table 13 (clip, promo, stereocard).
enum class ContentKind {
  Feature, Trailer, Test, Teaser, Rating, Advertisement, Short, Transitional, PSA, Policy,
  Clip, Promo, Stereocard,
};
std::string content_kind_value(ContentKind k);

struct TrackRef {
  UUID id;
  Rational edit_rate{24, 1};
  std::int64_t intrinsic_duration = 0;
  std::int64_t entry_point = 0;
  std::int64_t duration = 0;
  std::string hash;  // SHA-1 base64 of the track file (RDD 52 8.4: required)
};

struct Marker {
  Marker() = default;
  Marker(std::string l, std::int64_t o, std::string s = {}) : label(std::move(l)), offset(o), scope(std::move(s)) {}
  std::string label;       // FFOC, LFOC, FFEC, FFMC, ... (ST 429-7 Table 4)
  std::int64_t offset = 0; // edit units from the start of the reel
  std::string scope;       // Label@scope as read; empty = the standard-markers default (dcpmaker never writes one)
};

// ST 429-7:2006 8.3.1 Marker Label: without a scope attribute (or with the
// default "...CPL#standard-markers") the label must be one of Table 4:
// FFOC LFOC FFTC LFTC FFOI LFOI FFEC LFEC FFOB LFOB FFMC LFMC.
inline constexpr const char* kStandardMarkerScope = "http://www.smpte-ra.org/schemas/429-7/2006/CPL#standard-markers";
bool is_standard_marker_label(const std::string& label);

struct Reel {
  UUID id;
  TrackRef picture;
  Rational frame_rate{24, 1};
  int aspect_width = 1998, aspect_height = 1080;  // ScreenAspectRatio, written unreduced ("1998 1080")
  TrackRef sound;
  std::optional<std::string> sound_language;
  std::optional<TrackRef> subtitle;
  std::optional<std::string> subtitle_language;
  UUID markers_id;
  std::vector<Marker> markers;
};

struct Rating {
  std::string agency;  // anyURI
  std::string label;
};

struct CompositionMetadata {
  UUID id;
  std::string full_content_title;
  std::optional<std::string> release_territory;  // RFC 5646 region subtag, "001" = international
  int version_number = 1;                        // RDD 52 8.6.2
  std::string version_status = "final";          // final | temp | pre
  std::optional<std::string> chain, distributor, facility;
  std::optional<double> luminance_fl;            // foot-lambert
  std::string main_sound_configuration;          // see main_sound_configuration()
  int stored_width = 1998, stored_height = 1080;
  int active_width = 1998, active_height = 1080;
  std::vector<std::string> subtitle_languages;   // MainSubtitleLanguageList
  std::vector<McaDescriptor> mca;                // from the Sound MXF
};

struct Cpl {
  UUID id;
  std::string annotation_text;  // RDD 52 8.1: should equal content_title (empty = use it)
  std::string issue_date;
  std::string issuer;
  std::string creator;
  std::string content_title;
  ContentKind kind = ContentKind::Feature;
  std::string content_version_id;     // anyURI; empty = urn:uuid of a new UUID
  std::string content_version_label;  // empty = content_title
  std::vector<Rating> ratings;
  std::vector<Reel> reels;
  CompositionMetadata metadata;
};

// Bv2.1 / ST 429-7 / ST 429-16 rules on the CPL model. Rule ids:
//   CPL-REELS, CPL-EDIT-RATE, CPL-REEL-DURATION, CPL-HASH (errors)
//   CPL-SUBTITLE-REELS, CPL-SUBTITLE-ENTRY-POINT (errors, RDD 52 8.3)
//   CPL-MARKERS (error: feature without FFEC/FFMC, RDD 52 8.5; warning: FFOC/LFOC)
//   CPL-METADATA (errors: ST 429-16 / RDD 52 8.6)
//   CPL-ANNOTATION (warning, RDD 52 8.1), CPL-LANGUAGE (error), CPL-REEL-SHORT (warning: < 1 s)
std::vector<Finding> check_cpl(const Cpl& cpl);

// Throws dcp::Error (listing the errors) if check_cpl() reports any.
std::string write_cpl(const Cpl& cpl);

// Places composition-level markers (0-based composition frame) into reels.
// Throws dcp::Error for a frame outside the composition.
struct CompositionMarker {
  std::string label;
  std::int64_t frame;
};
std::vector<std::vector<Marker>> place_markers(const std::vector<std::int64_t>& reel_durations,
                                               const std::vector<CompositionMarker>& markers);

// FFOC = 1 (first reel) and LFOC = last reel duration - 1 (last reel), as RDD 52 8.5 recommends.
void add_ffoc_lfoc(std::vector<Reel>& reels);

struct PklAsset {
  UUID id;
  std::string annotation_text;
  std::string hash;
  std::uint64_t size = 0;
  std::string type;  // "text/xml" or "application/mxf" (ST 429-8 Table 2)
  std::string original_file_name;
};

struct Pkl {
  UUID id;
  std::string annotation_text;  // RDD 52 9.1: the CPL's ContentTitleText
  std::string issue_date;
  std::string issuer;
  std::string creator;
  std::vector<PklAsset> assets;
};
std::string write_pkl(const Pkl& pkl);

struct AssetMapEntry {
  UUID id;
  std::string path;  // relative, ST 429-9 Annex A.2 characters only
  std::uint64_t length = 0;
  bool packing_list = false;
};

struct AssetMap {
  UUID id;
  std::string annotation_text;
  std::string creator;
  std::string issue_date;
  std::string issuer;
  std::vector<AssetMapEntry> assets;
};
// Throws dcp::Error for a path that breaks ST 429-9 Annex A.2.
std::string write_assetmap(const AssetMap& am);
// VOLINDEX.xml: deprecated by ST 429-9:2014 but still read by older servers.
std::string write_volindex();

// ST 429-9 Annex A.2 path rules.
bool is_valid_asset_path(const std::string& path);

}  // namespace dcp::pkg
