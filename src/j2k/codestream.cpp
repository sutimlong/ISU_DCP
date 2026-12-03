#include "dcp/j2k/codestream.hpp"

#include <string>

namespace dcp::j2k {

namespace {

constexpr std::uint16_t SOC = 0xFF4F, SIZ = 0xFF51, COD = 0xFF52, COC = 0xFF53, TLM = 0xFF55,
                        PLM = 0xFF57, QCD = 0xFF5C, QCC = 0xFF5D, RGN = 0xFF5E, POC = 0xFF5F,
                        PPM = 0xFF60, CRG = 0xFF63, COM = 0xFF64, CAP = 0xFF50, CPF = 0xFF59,
                        SOT = 0xFF90, EOC = 0xFFD9;

struct Reader {
  std::span<const std::uint8_t> d;
  std::size_t pos = 0;
  bool ok(std::size_t n) const { return pos + n <= d.size(); }
  std::uint8_t u8(std::size_t at) const { return d[at]; }
  std::uint16_t u16(std::size_t at) const { return static_cast<std::uint16_t>((d[at] << 8) | d[at + 1]); }
  std::uint32_t u32(std::size_t at) const {
    return (std::uint32_t{d[at]} << 24) | (std::uint32_t{d[at + 1]} << 16) | (std::uint32_t{d[at + 2]} << 8) | d[at + 3];
  }
};

std::string hex(std::uint16_t m) {
  static constexpr char digits[] = "0123456789ABCDEF";
  return std::string("0x") + digits[m >> 12] + digits[(m >> 8) & 15] + digits[(m >> 4) & 15] + digits[m & 15];
}

const char* progression_name(int p) {
  switch (p) {
    case 0: return "LRCP";
    case 1: return "RLCP";
    case 2: return "RPCL";
    case 3: return "PCRL";
    case 4: return "CPRL";
    default: return "?";
  }
}

}  // namespace

std::optional<ParsedCodestream> parse_codestream(std::span<const std::uint8_t> data, std::vector<Finding>* findings) {
  auto fail = [&](const std::string& msg) -> std::optional<ParsedCodestream> {
    if (findings) findings->push_back({"J2K-PARSE", Level::Error, msg});
    return std::nullopt;
  };
  Reader r{data};
  ParsedCodestream c;
  c.total_bytes = data.size();
  if (!r.ok(2) || r.u16(0) != SOC) return fail("codestream does not start with SOC");
  r.pos = 2;
  if (!r.ok(4) || r.u16(2) != SIZ) return fail("SIZ must immediately follow SOC");

  bool seen_cod = false, seen_qcd = false;
  // Main header: marker segments until the first SOT.
  for (;;) {
    if (!r.ok(2)) return fail("truncated main header");
    const std::uint16_t m = r.u16(r.pos);
    if (m == SOT) break;
    if (m == EOC) return fail("EOC before any tile-part");
    if ((m >> 8) != 0xFF) return fail("expected a marker at offset " + std::to_string(r.pos));
    if (!r.ok(4)) return fail("truncated marker " + hex(m));
    const std::size_t len = r.u16(r.pos + 2);
    const std::size_t seg = r.pos + 2;  // segment starts at the length field
    if (len < 2 || !r.ok(2 + len)) return fail("bad length for marker " + hex(m));

    switch (m) {
      case SIZ: {
        if (len < 38) return fail("SIZ too short");
        c.rsiz = r.u16(seg + 2);
        const auto xsiz = r.u32(seg + 4), ysiz = r.u32(seg + 8);
        c.x_origin = r.u32(seg + 12);
        c.y_origin = r.u32(seg + 16);
        c.tile_width = r.u32(seg + 20);
        c.tile_height = r.u32(seg + 24);
        c.tile_x_origin = r.u32(seg + 28);
        c.tile_y_origin = r.u32(seg + 32);
        if (xsiz < c.x_origin || ysiz < c.y_origin) return fail("SIZ origin beyond image size");
        c.width = xsiz - c.x_origin;
        c.height = ysiz - c.y_origin;
        const int csiz = r.u16(seg + 36);
        if (len != 38 + 3 * static_cast<std::size_t>(csiz)) return fail("SIZ length does not match Csiz");
        for (int i = 0; i < csiz; ++i) {
          const std::size_t at = seg + 38 + 3 * static_cast<std::size_t>(i);
          const auto ssiz = r.u8(at);
          c.components.push_back({(ssiz & 0x7F) + 1, (ssiz & 0x80) != 0, r.u8(at + 1), r.u8(at + 2)});
        }
        break;
      }
      case COD: {
        if (len < 12) return fail("COD too short");
        seen_cod = true;
        c.coding_style = r.u8(seg + 2);
        c.progression = r.u8(seg + 3);
        c.layers = r.u16(seg + 4);
        c.mct = r.u8(seg + 6);
        c.decomposition_levels = r.u8(seg + 7);
        c.code_block_width = 1 << (r.u8(seg + 8) + 2);
        c.code_block_height = 1 << (r.u8(seg + 9) + 2);
        c.code_block_style = r.u8(seg + 10);
        c.transform = r.u8(seg + 11);
        break;
      }
      case QCD: {
        if (len < 3) return fail("QCD too short");
        seen_qcd = true;
        const auto sqcd = r.u8(seg + 2);
        c.guard_bits = sqcd >> 5;
        c.quantization_style = sqcd & 0x1F;
        break;
      }
      case POC: ++c.poc_count; break;
      case TLM: ++c.tlm_count; break;
      case COC: case QCC: case RGN: case COM: case PLM: case PPM: case CRG: case CAP: case CPF:
        break;
      default:
        if (findings) findings->push_back({"J2K-UNKNOWN-MARKER", Level::Warning, "unknown main-header marker " + hex(m)});
        break;
    }
    r.pos += 2 + len;
  }
  if (!seen_cod) return fail("no COD marker in main header");
  if (!seen_qcd) return fail("no QCD marker in main header");
  c.main_header_bytes = r.pos;

  // Tile-parts: SOT ... (Psot bytes) until EOC.
  for (;;) {
    if (!r.ok(2)) return fail("missing EOC (truncated codestream)");
    const std::uint16_t m = r.u16(r.pos);
    if (m == EOC) {
      c.has_eoc = true;
      if (r.pos + 2 != data.size()) {
        if (findings) findings->push_back({"J2K-TRAILING-DATA", Level::Warning,
                                           std::to_string(data.size() - r.pos - 2) + " bytes after EOC"});
      }
      break;
    }
    if (m != SOT) return fail("expected SOT or EOC at offset " + std::to_string(r.pos) + ", found " + hex(m));
    if (!r.ok(12) || r.u16(r.pos + 2) != 10) return fail("malformed SOT");
    TilePart tp;
    tp.tile_index = r.u16(r.pos + 4);
    tp.bytes = r.u32(r.pos + 6);
    tp.part_index = r.u8(r.pos + 10);
    tp.part_count = r.u8(r.pos + 11);
    if (tp.bytes == 0) return fail("Psot = 0 (tile-part runs to EOC) is not allowed in D-Cinema");
    if (tp.bytes < 14 || !r.ok(tp.bytes)) return fail("tile-part length exceeds codestream");
    c.tile_parts.push_back(tp);
    r.pos += tp.bytes;
  }
  return c;
}

CodestreamReport check_codestream(std::span<const std::uint8_t> data, const CheckParams& p) {
  CodestreamReport rep;
  rep.bytes = data.size();
  auto& f = rep.findings;
  auto err = [&](const char* rule, std::string msg) { f.push_back({rule, Level::Error, std::move(msg)}); };

  rep.parsed = parse_codestream(data, &f);
  if (!rep.parsed) return rep;
  const ParsedCodestream& c = *rep.parsed;
  const bool k4 = p.resolution == Resolution::k4K;

  // Profile.
  const int want_rsiz = k4 ? 4 : 3;
  if (c.rsiz != want_rsiz) {
    err("J2K-RSIZ", "Rsiz is " + std::to_string(c.rsiz) + ", D-Cinema " + (k4 ? "4K" : "2K") + " requires " +
                        std::to_string(want_rsiz));
  }
  // Geometry: origin (0,0), single tile covering the picture.
  if (c.x_origin || c.y_origin || c.tile_x_origin || c.tile_y_origin) {
    err("J2K-ORIGIN", "image and tile origins must be (0,0)");
  }
  if (c.tile_width < c.width || c.tile_height < c.height) err("J2K-TILING", "codestream is tiled; D-Cinema requires a single tile");
  if (p.expected_width && c.width != *p.expected_width) {
    err("J2K-PICTURE-SIZE", "width " + std::to_string(c.width) + " != container " + std::to_string(*p.expected_width));
  }
  if (p.expected_height && c.height != *p.expected_height) {
    err("J2K-PICTURE-SIZE", "height " + std::to_string(c.height) + " != container " + std::to_string(*p.expected_height));
  }
  const std::uint32_t max_w = k4 ? 4096 : 2048, max_h = k4 ? 2160 : 1080;
  if (c.width > max_w || c.height > max_h) err("J2K-PICTURE-SIZE", "picture larger than the " + std::string(k4 ? "4K" : "2K") + " maximum");
  // Components: three 12-bit unsigned, not subsampled.
  if (c.components.size() != 3) {
    err("J2K-COMPONENTS", "expected 3 components, found " + std::to_string(c.components.size()));
  }
  for (const auto& comp : c.components) {
    if (comp.precision != 12 || comp.is_signed || comp.dx != 1 || comp.dy != 1) {
      err("J2K-COMPONENTS", "components must be 12-bit unsigned without subsampling");
      break;
    }
  }
  // COD.
  if (!k4 && c.progression != 4) {
    err("J2K-PROGRESSION", std::string("2K progression must be CPRL, found ") + progression_name(c.progression));
  }
  const int max_levels = k4 ? 6 : 5;
  if (c.decomposition_levels < 1 || c.decomposition_levels > max_levels) {
    err("J2K-DECOMPOSITION", std::to_string(c.decomposition_levels) + " decomposition levels (allowed 1-" +
                                 std::to_string(max_levels) + ")");
  }
  if (c.code_block_width != 32 || c.code_block_height != 32) {
    err("J2K-CODEBLOCK", "code-block is " + std::to_string(c.code_block_width) + "x" +
                             std::to_string(c.code_block_height) + ", must be 32x32");
  }
  if (c.mct != 1) {
    // Not an ISO/IEC 15444-1 Table A.46 requirement (any transform is allowed
    // for Rsiz 3/4); DCI DCSS section 4.4 is the place to confirm. libdcp's
    // verifier rejects it, so it is an interoperability warning here.
    f.push_back({"J2K-MCT", Level::Warning,
                 "multiple component transform is " + std::to_string(c.mct) + "; DCP encoders use 1 (ICT), "
                 "and some verifiers (libdcp) reject anything else"});
  }
  if (c.code_block_style != 0) err("J2K-CODEBLOCK-STYLE", "code-block style must be 0, found " + std::to_string(c.code_block_style));
  // QCD.
  const int want_guard = k4 ? 2 : 1;
  if (c.guard_bits != want_guard) {
    err("J2K-GUARD-BITS", "QCD guard bits " + std::to_string(c.guard_bits) + ", must be " + std::to_string(want_guard));
  }
  // POC / TLM.
  if (!k4 && c.poc_count != 0) err("J2K-POC", "POC marker is not allowed in 2K");
  if (k4 && c.poc_count != 1) err("J2K-POC", "4K requires exactly one POC in the main header, found " + std::to_string(c.poc_count));
  if (c.tlm_count == 0) err("J2K-TLM", "TLM marker is required");
  // Tile-parts.
  const std::size_t want_tp = k4 ? 6 : 3;
  if (c.tile_parts.size() != want_tp) {
    err("J2K-TILE-PARTS", std::to_string(c.tile_parts.size()) + " tile-parts, must be exactly " + std::to_string(want_tp));
  }
  if (!c.has_eoc) err("J2K-EOC", "missing EOC");

  // Sizes. One tile-part per component (per progression stage for 4K).
  if (c.tile_parts.size() % 3 == 0 && !c.tile_parts.empty()) {
    rep.component_bytes.assign(3, 0);
    for (std::size_t i = 0; i < c.tile_parts.size(); ++i) rep.component_bytes[i % 3] += c.tile_parts[i].bytes;
  }
  const ByteLimits lim = byte_limits(p.fps, p.stereo);
  if (rep.bytes > lim.frame) {
    err("J2K-FRAME-BYTES", std::to_string(rep.bytes) + " bytes exceeds the " + std::to_string(lim.frame) + "-byte limit");
  }
  for (std::size_t i = 0; i < rep.component_bytes.size(); ++i) {
    if (rep.component_bytes[i] > lim.component) {
      err("J2K-COMPONENT-BYTES", "component " + std::to_string(i) + ": " + std::to_string(rep.component_bytes[i]) +
                                     " bytes exceeds the " + std::to_string(lim.component) + "-byte limit");
    }
  }
  if (k4 && c.tile_parts.size() == 6) {
    // The 2K sub-image (main header + first three tile-parts) must meet 2K/24 limits.
    const ByteLimits l2k = byte_limits(24);
    std::size_t sub = c.main_header_bytes;
    for (std::size_t i = 0; i < 3; ++i) {
      sub += c.tile_parts[i].bytes;
      if (c.tile_parts[i].bytes > l2k.component) err("J2K-4K-2K-SUBSET", "2K part of component " + std::to_string(i) + " too large");
    }
    if (sub > l2k.frame) err("J2K-4K-2K-SUBSET", "2K part of the 4K codestream exceeds " + std::to_string(l2k.frame) + " bytes");
  }
  // Informational facts.
  f.push_back({"J2K-INFO", Level::Info,
               std::string("transform ") + (c.transform == 0 ? "9/7" : "5/3") + ", MCT " + std::to_string(c.mct) +
                   ", layers " + std::to_string(c.layers) + ", " + std::to_string(rep.bytes) + " bytes"});
  return rep;
}

}  // namespace dcp::j2k
