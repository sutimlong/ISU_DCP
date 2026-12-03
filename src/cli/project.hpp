#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dcp/audio/mapping.hpp"
#include "dcp/core/rational.hpp"
#include "dcp/package/mxf.hpp"

// dcpmaker project file (JSON, docs/project.schema.json). Paths inside it are
// relative to the project file's folder.

namespace dcpmaker {

namespace fs = std::filesystem;

struct VideoInput {
  std::string path;              // movie file, or
  std::string sequence;          // printf pattern of an image sequence, e.g. "frames/f_%06d.tif"
  dcp::Rational sequence_rate{24, 1};
  std::int64_t start_number = 0;
};

struct AudioInput {
  std::string path;
  int stream = -1;                // FFmpeg stream index, -1 = best
  // One target per source channel ("L", "R", "C", "LFE", "Ls", "Rs", "Lss",
  // "Rss", "Lrs", "Rrs", "HI", "VIN", "-" = unused). Empty = automatic from
  // the source's channel layout (main programme only).
  std::vector<std::string> map;
};

struct SubtitleInput {
  std::string path;               // .srt (UTF-8 / UTF-16)
  std::string language;           // RFC 5646, e.g. "zh-Hant"
  std::string font;               // TrueType font with every character used
  std::int64_t offset_frames = 0; // shift on the DCP timeline
  int size = 42;                  // points (ST 428-7)
  double vposition = 8.0;         // % from the bottom
};

struct IsdcfFields {
  std::string title;              // FilmTitle; empty = from the title
  std::string content_type;       // empty = from the kind
  int version = 1;
  std::string audio_language;     // empty = from sound_language
  std::string subtitle_language;  // empty = from the subtitle, "XX" without
  std::string territory = "INT";
  std::string rating;
  std::string studio;
  std::string facility;
};

struct Project {
  fs::path file;                  // where it lives (not stored)

  std::string title;              // FullContentTitleText
  std::string content_title;      // ContentTitleText; empty = ISDCF name
  std::string kind = "feature";   // ST 429-7 ContentKind
  std::string container = "2k-flat";
  std::string fit = "fit";        // fit | fill
  std::optional<int> frame_rate;  // DCP rate; empty = from the source
  std::string color = "rec709";   // rec709 | p3-d65 | p3-dci | xyz
  int target_mbps = 150;
  std::string issuer = "dcpmaker";
  std::string sound_language;     // RFC 5646 (MainSound Language, MCA)
  std::optional<std::string> release_territory;
  IsdcfFields isdcf;
  std::optional<VideoInput> video;
  std::vector<AudioInput> audio;  // [0] = main programme
  std::vector<SubtitleInput> subtitles;  // at most one (MainSubtitle)
  double reel_seconds = 0;        // 0 = one reel
  std::optional<std::int64_t> max_frames;  // stop after this many frames (tests, previews)
  std::map<std::string, std::int64_t> markers;  // composition frame, e.g. FFEC, FFMC
  std::string output;             // DCP folder; empty = "dcp/<content title>"

  fs::path dir() const { return file.parent_path(); }
  fs::path resolve(const std::string& p) const;
  fs::path tracks_file() const;   // encode -> package hand-over
};

Project load_project(const fs::path& file);   // throws dcp::Error with the problem
void save_project(const Project& p);           // writes p.file
Project new_project(const fs::path& file);     // defaults

// The encode step's result, read by package.
struct ReelFiles {
  dcp::pkg::TrackFile picture, sound;
  std::optional<dcp::pkg::TrackFile> subtitle;
  std::optional<std::string> subtitle_language;
};

struct EncodedTracks {
  std::string content_title;
  fs::path output;                // DCP folder (absolute)
  dcp::Rational edit_rate{24, 1};
  int stored_width = 1998, stored_height = 1080;
  int active_width = 1998, active_height = 1080;
  dcp::audio::ChannelMap channel_map;
  std::vector<ReelFiles> reels;
};

void save_tracks(const fs::path& file, const EncodedTracks& t);
EncodedTracks load_tracks(const fs::path& file);

// "L" -> Channel::L etc. (see AudioInput::map); nullopt for "-".
std::optional<dcp::audio::Channel> parse_channel(const std::string& name);

}  // namespace dcpmaker
