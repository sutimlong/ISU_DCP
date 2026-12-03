#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "dcp/core/finding.hpp"
#include "dcp/core/rational.hpp"

// DCP verifier: SMPTE (ST 429-x) + RDD 52 (Bv2.1) rules on a DCP folder.
//
// What it does, in order:
//   1. ASSETMAP / VOLINDEX: XSD, ST 429-9 path rules, files present, sizes.
//   2. Every PKL: XSD, XML-DSig + ST 430-2 chain, sizes and recomputed SHA-1
//      hashes of every asset, Type, RDD 52 9.1 AnnotationText.
//   3. Every CPL: XSD (ST 429-7 + ST 429-16), XML-DSig, the composition rules
//      of the packaging layer (check_cpl), RDD 52 8.x/10.x extras, ISDCF name.
//   4. Every track file the CPLs use: MXF identity (kind, SMPTE labels,
//      AssetUUID, edit rate, duration), encryption consistency (RDD 52 10.1);
//      picture: Table 1 formats and the J2K codestream rules on each frame;
//      sound: 48 kHz, 24-bit, Configuration 4 + MCA, silent unused channels;
//      timed text: RDD 52 7.2/10.4, ST 428-7 XSD, fonts, subtitle timing.
//
// Findings carry a rule id (stable, documented in docs or with the checker
// that emits it), a level and the file they refer to.

namespace dcp::verify {

struct Options {
  // Folder holding the XSDs from tools/fetch_schemas.py. If it is empty or
  // misses a schema, XSD validation is skipped with a VERIFY-SCHEMA warning.
  std::filesystem::path schema_dir;
  bool check_hashes = true;           // recompute SHA-1 of every asset (reads every byte)
  bool check_picture = true;          // J2K codestream rules on picture frames
  std::int64_t picture_step = 1;      // check every n-th frame
  bool check_sound = true;            // read every edit unit (silence of unused channels)
  // Progress lines ("hashing j2c_....mxf"), optional.
  std::function<void(const std::string&)> progress;
};

struct CplSummary {
  std::string file;
  std::string id;
  std::string content_title;
  std::string kind;
  std::size_t reels = 0;
  std::int64_t duration = 0;  // edit units
  Rational edit_rate;
  int width = 0, height = 0;
  bool is_signed = false;
  bool encrypted = false;
};

struct Report {
  std::string dcp;           // folder as given
  std::string tool;          // "dcpmaker 0.1.0"
  std::string checked_at;    // xs:dateTime, UTC
  std::vector<CplSummary> cpls;
  std::vector<Finding> findings;

  std::size_t count(Level l) const;
  bool ok() const { return count(Level::Error) == 0; }
};

// Never throws for problems in the DCP (they become findings); throws
// dcp::Error only if `dir` is not a folder.
Report verify_dcp(const std::filesystem::path& dir, const Options& options = {});

// Machine-readable report: {"dcp", "tool", "checked_at", "summary":
// {"errors", "warnings", "infos", "ok"}, "cpls": [...], "findings": [{"rule",
// "level", "message", "location"}]}.
std::string to_json(const Report& report);
// Self-contained HTML page (no scripts, no external resources).
std::string to_html(const Report& report);
// Plain text, one finding per line (for the CLI).
std::string to_text(const Report& report);

}  // namespace dcp::verify
