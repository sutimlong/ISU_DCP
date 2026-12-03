#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "dcp/core/finding.hpp"
#include "dcp/j2k/limits.hpp"

// JPEG 2000 codestream parser and DCI / RDD 52 §10.2.1 checker.
// Run on every encoded frame, and on frames read back from existing MXFs.

namespace dcp::j2k {

struct TilePart {
  int tile_index = 0;
  int part_index = 0;    // TPsot
  int part_count = 0;    // TNsot (0 = not given)
  std::size_t bytes = 0; // Psot: whole tile-part including its SOT
};

struct ParsedCodestream {
  // SIZ
  int rsiz = 0;
  std::uint32_t width = 0, height = 0;           // Xsiz - XOsiz, Ysiz - YOsiz
  std::uint32_t x_origin = 0, y_origin = 0;      // XOsiz, YOsiz
  std::uint32_t tile_width = 0, tile_height = 0; // XTsiz, YTsiz
  std::uint32_t tile_x_origin = 0, tile_y_origin = 0;
  struct Component { int precision = 0; bool is_signed = false; int dx = 0, dy = 0; };
  std::vector<Component> components;
  // COD
  int coding_style = 0;      // Scod
  int progression = -1;      // 0 LRCP, 1 RLCP, 2 RPCL, 3 PCRL, 4 CPRL
  int layers = 0;
  int mct = 0;
  int decomposition_levels = -1;
  int code_block_width = 0, code_block_height = 0;  // in samples
  int code_block_style = -1;
  int transform = -1;        // 0 = 9/7 irreversible, 1 = 5/3 reversible
  // QCD
  int guard_bits = -1;
  int quantization_style = -1;
  // Other main-header markers
  int poc_count = 0;         // POC segments in the main header
  int tlm_count = 0;         // TLM segments in the main header
  std::size_t main_header_bytes = 0;
  std::vector<TilePart> tile_parts;
  bool has_eoc = false;
  std::size_t total_bytes = 0;
};

// Parses structure only (no entropy decoding). On malformed input returns
// nullopt and appends a "J2K-PARSE" error to `findings` if given.
std::optional<ParsedCodestream> parse_codestream(std::span<const std::uint8_t> data,
                                                 std::vector<Finding>* findings = nullptr);

struct CheckParams {
  Resolution resolution = Resolution::k2K;
  int fps = 24;
  bool stereo = false;
  // If set, the picture must be exactly this size (the DCP container).
  std::optional<std::uint32_t> expected_width, expected_height;
};

struct CodestreamReport {
  std::vector<Finding> findings;
  std::optional<ParsedCodestream> parsed;
  std::size_t bytes = 0;
  std::vector<std::size_t> component_bytes;  // sum of tile-part bytes per component
  bool ok() const { return !has_errors(findings); }
};

CodestreamReport check_codestream(std::span<const std::uint8_t> data, const CheckParams& params);

}  // namespace dcp::j2k
