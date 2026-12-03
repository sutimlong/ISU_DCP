#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "dcp/audio/mapping.hpp"
#include "dcp/core/finding.hpp"
#include "dcp/package/documents.hpp"
#include "dcp/package/mxf.hpp"
#include "dcp/security/certificate.hpp"

// Assembles a DCP folder from track files that are already written into it:
// hashes the MXFs, writes CPL_<uuid>.xml, PKL_<uuid>.xml, ASSETMAP.xml and
// VOLINDEX.xml. One CPL, one PKL, one volume.
//
// Every MXF is read back first (asdcplib) and its kind, AssetUUID, edit rate
// and duration must match what the caller says, so the documents always
// describe the files on disk.

namespace dcp::pkg {

struct ReelTracks {
  TrackFile picture;
  TrackFile sound;
  std::optional<TrackFile> subtitle;
  std::optional<std::string> subtitle_language;  // RFC 5646; required with a subtitle
};

struct PackageInfo {
  std::string content_title;              // ContentTitleText (usually the ISDCF name)
  std::string full_title;                 // FullContentTitleText (ST 429-16)
  ContentKind kind = ContentKind::Feature;
  std::string issuer = "ISU";
  std::string creator = "dcpmaker 0.1.0";
  std::string issue_date;                 // empty = now (UTC)
  std::vector<Rating> ratings;

  int stored_width = 1998, stored_height = 1080;   // MainPictureStoredArea
  int active_width = 1998, active_height = 1080;   // MainPictureActiveArea
  audio::ChannelMap channel_map;                   // MainSoundConfiguration
  std::optional<std::string> sound_language;       // MainSound <Language>, RFC 5646

  std::optional<std::string> release_territory;
  int version_number = 1;
  std::string version_status = "final";
  std::optional<std::string> chain, distributor, facility;
  std::optional<double> luminance_fl;

  // Composition-level markers (0-based frame from the start of reel 1), e.g.
  // FFEC/FFMC. FFOC and LFOC are always added (RDD 52 8.5).
  std::vector<CompositionMarker> markers;
};

struct DcpResult {
  std::filesystem::path cpl_path, pkl_path, assetmap_path, volindex_path;
  UUID cpl_id, pkl_id, assetmap_id;
  std::vector<Finding> findings;          // warnings from check_cpl()
};

// Throws dcp::Error if a track file is missing, outside `dir`, does not
// match its TrackFile, the composition breaks a rule check_cpl() reports
// as an error, or the signer's chain fails ST 430-2 validation at the
// IssueDate. Nothing is written in that case.
//
// With a signer the CPL and PKL carry Signer + ds:Signature (ST 429-7 6.12,
// 6.13); the PKL lists the signed CPL's hash and size.
DcpResult write_dcp(const std::filesystem::path& dir, const PackageInfo& info, const std::vector<ReelTracks>& reels,
                    const sec::SigningIdentity* signer = nullptr);

}  // namespace dcp::pkg
