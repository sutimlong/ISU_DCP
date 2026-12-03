#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "dcp/core/finding.hpp"
#include "dcp/package/documents.hpp"
#include "project.hpp"

namespace dcpmaker {

struct EncodeOptions {
  unsigned threads = 0;  // 0 = all cores
  bool force = false;    // replace dcpmaker's own files in a non-empty output folder
  std::function<void(const std::string&)> log;
  // Called with a phase ("picture", "sound", "subtitles"), units done and
  // the expected total (-1 if unknown); at most a few times a second.
  std::function<void(const std::string& phase, std::int64_t done, std::int64_t total)> progress;
};

// Decodes the project's video/audio/subtitles and writes the reel track
// files (picture, sound, timed text MXF) into the output DCP folder. The
// result is also saved to project.tracks_file() for `package`.
// Throws dcp::Error for anything that cannot give a compliant DCP;
// `findings` collects warnings along the way.
EncodedTracks encode_project(const Project& project, const EncodeOptions& options, std::vector<dcp::Finding>& findings);

dcp::pkg::ContentKind parse_kind(const std::string& value);  // ST 429-7 / 429-16 values; throws

// Removes CPL_*.xml, PKL_*.xml, ASSETMAP.xml, VOLINDEX.xml (and with
// `track_files`, j2c_/pcm_/sub_*.mxf) from a DCP folder: dcpmaker's own
// names only, nothing else is touched.
void remove_own_files(const fs::path& dir, bool track_files);

}  // namespace dcpmaker
