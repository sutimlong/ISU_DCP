#include "dcp/verify/verifier.hpp"

#include <libxml/parser.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>

#include "dcp/audio/layout.hpp"
#include "dcp/core/error.hpp"
#include "dcp/core/hash.hpp"
#include "dcp/core/timecode.hpp"
#include "dcp/j2k/codestream.hpp"
#include "dcp/package/documents.hpp"
#include "dcp/package/mxf.hpp"
#include "dcp/package/naming.hpp"
#include "dcp/security/signature.hpp"
#include "dcp/subtitle/dcst.hpp"
#include "dcp/subtitle/font.hpp"
#include "dcp/subtitle/validate.hpp"
#include "dcp/xml/schema.hpp"

// Rule ids emitted here (the packaging, J2K, subtitle, font and signature
// checkers add their own: CPL-*, J2K-*, SUB-*, FONT-*, SIG-*, CERT-*):
//   DCP-INTEROP      Interop (not SMPTE) documents or track files
//   DCP-NO-CPL       no Composition Playlist in the package
//   DCP-EXTRA-FILE   file in the folder that the ASSETMAP does not list (warning)
//   VERIFY-SCHEMA    an XSD is not available, validation skipped (warning)
//   XML-PARSE, XML-SCHEMA  from the XSD validation of each document
//   AM-MISSING, AM-PATH, AM-LENGTH, AM-DUPLICATE, AM-VOLINDEX (info)
//   PKL-MISSING, PKL-ASSET, PKL-SIZE, PKL-HASH, PKL-TYPE, PKL-ANNOTATION
//   SIG-MISSING      CPL/PKL not signed (error if anything is encrypted, RDD 52 8.7/9.2)
//   CPL-ASSET-MISSING, CPL-HASH-PKL, CPL-HASH-FILE, CPL-FORBIDDEN-ASSET,
//   CPL-CCAP-REELS, CPL-ENCRYPTION, CPL-MCA, CPL-UNKNOWN-ASSET (info)
//   MXF-READ, MXF-KIND, MXF-ID, MXF-EDIT-RATE, MXF-DURATION, MXF-ENCRYPTION, MXF-HMAC
//   PIC-FORMAT, PIC-SIZE
//   SND-RATE, SND-BITS, SND-CONFIG, SND-MCA, SND-CHANNEL, SND-SILENCE, SND-LAYOUT
//   TT-NAMESPACE, TT-RESOURCE-ID, TT-DURATION, TT-LANGUAGE, TT-START-TIME,
//   TT-EDIT-RATE, TT-REEL-NUMBER, TT-RESOURCES, TT-TIMECODE

#ifndef DCP_VERSION
#define DCP_VERSION "0.0.0"
#endif

namespace dcp::verify {

namespace fs = std::filesystem;

namespace {

constexpr const char* kDcstNamespace = "http://www.smpte-ra.org/schemas/428-7/2010/DCST";
constexpr const char* kInteropAm = "http://www.digicine.com/PROTO-ASDCP-AM-20040311#";
constexpr const char* kCplXsd = "cpl-validation.xsd";
constexpr const char* kPklXsd = "SMPTE-429-8-2006-PKL.xsd";
constexpr const char* kAmXsd = "SMPTE-429-9-2007-AM.xsd";
constexpr const char* kDcstXsd = "DCDMSubtitle-2010.xsd";

std::string trim(const std::string& s) {
  const auto b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return {};
  return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

// Parsed document with XPath; fixed prefixes for every namespace we read.
class Xml {
 public:
  explicit Xml(const std::string& text) {
    doc_ = xmlReadMemory(text.data(), static_cast<int>(text.size()), "document.xml", nullptr,
                         XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
    if (!doc_) return;
    ctx_ = xmlXPathNewContext(doc_);
    const std::pair<const char*, const char*> ns[] = {
        {"c", pkg::kCplNamespace},       {"m", pkg::kCplMetaNamespace}, {"p", pkg::kPklNamespace},
        {"a", pkg::kAmNamespace},        {"d", kDcstNamespace},         {"ds", sec::kDsigNamespace},
        {"mca", pkg::kMcaNamespace},     {"r0", pkg::kRegGroupsNamespace}, {"r1", pkg::kRegElementsNamespace},
    };
    for (const auto& [p, uri] : ns) {
      xmlXPathRegisterNs(ctx_, reinterpret_cast<const xmlChar*>(p), reinterpret_cast<const xmlChar*>(uri));
    }
  }
  ~Xml() {
    if (ctx_) xmlXPathFreeContext(ctx_);
    if (doc_) xmlFreeDoc(doc_);
  }
  Xml(const Xml&) = delete;
  Xml& operator=(const Xml&) = delete;

  bool ok() const { return doc_ != nullptr; }
  xmlNode* root() const { return doc_ ? xmlDocGetRootElement(doc_) : nullptr; }
  std::string root_namespace() const {
    const xmlNode* r = root();
    return r && r->ns ? reinterpret_cast<const char*>(r->ns->href) : "";
  }
  std::string root_name() const { return root() ? reinterpret_cast<const char*>(root()->name) : ""; }

  std::vector<xmlNode*> nodes(const std::string& xpath, xmlNode* at = nullptr) const {
    std::vector<xmlNode*> out;
    if (!ctx_) return out;
    ctx_->node = at ? at : root();
    xmlXPathObjectPtr o = xmlXPathEvalExpression(reinterpret_cast<const xmlChar*>(xpath.c_str()), ctx_);
    if (o && o->nodesetval) {
      for (int i = 0; i < o->nodesetval->nodeNr; ++i) out.push_back(o->nodesetval->nodeTab[i]);
    }
    xmlXPathFreeObject(o);
    return out;
  }
  static std::string text(const xmlNode* n) {
    if (!n) return {};
    xmlChar* s = xmlNodeGetContent(n);
    std::string out = s ? reinterpret_cast<const char*>(s) : "";
    xmlFree(s);
    return out;
  }
  std::optional<std::string> opt(const std::string& xpath, xmlNode* at = nullptr) const {
    const auto n = nodes(xpath, at);
    if (n.empty()) return std::nullopt;
    return trim(text(n.front()));
  }
  std::string str(const std::string& xpath, xmlNode* at = nullptr) const { return opt(xpath, at).value_or(""); }

 private:
  xmlDocPtr doc_ = nullptr;
  xmlXPathContextPtr ctx_ = nullptr;
};

std::int64_t to_int(const std::string& s, std::int64_t fallback = 0) {
  try {
    std::size_t used = 0;
    const long long v = std::stoll(s, &used);
    return used == s.size() ? v : fallback;
  } catch (...) {
    return fallback;
  }
}

Rational to_rational(const std::string& s) {
  std::istringstream in(s);
  std::int64_t n = 0, d = 0;
  if (!(in >> n >> d) || d <= 0) return Rational(0, 1);
  return Rational(n, d);
}

UUID to_uuid(const std::string& s) { return UUID::parse(s).value_or(UUID()); }

std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw Error("cannot read " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

pkg::ContentKind kind_of(const std::string& v, bool& known) {
  using K = pkg::ContentKind;
  for (K k : {K::Feature, K::Trailer, K::Test, K::Teaser, K::Rating, K::Advertisement, K::Short, K::Transitional,
              K::PSA, K::Policy, K::Clip, K::Promo, K::Stereocard}) {
    if (pkg::content_kind_value(k) == v) {
      known = true;
      return k;
    }
  }
  known = false;
  return K::Feature;
}

// RDD 52 7.1 Table 1 picture containers (2D).
struct Format {
  int w, h;
  const char* name;
  bool k4;
};
constexpr Format kFormats[] = {{1998, 1080, "2K Flat", false}, {2048, 858, "2K Scope", false},
                               {3996, 2160, "4K Flat", true},  {4096, 1716, "4K Scope", true}};

struct Asset {
  UUID id;
  std::string path;  // as in the ASSETMAP
  fs::path file;
  bool exists = false;
  bool packing_list = false;
};

struct PklEntry {
  std::string hash;
  std::string pkl;  // file name of the PKL that lists it
};

struct TrackCtx {
  std::string cpl_file;
  std::size_t reel = 0;      // 0-based
  bool key_id = false;       // CPL says encrypted
  std::int64_t reel_duration = 0;
  std::optional<std::string> language;  // CPL MainSubtitle Language
};

class Verifier {
 public:
  Verifier(const fs::path& dir, const Options& o, Report& r) : dir_(dir), o_(o), r_(r) {}

  void run() {
    if (!assetmap()) return;
    extra_files();
    std::vector<const Asset*> pkls;
    for (const auto& [id, a] : assets_) {
      if (a.packing_list && a.exists) pkls.push_back(&a);
    }
    if (pkls.empty()) add("PKL-MISSING", Level::Error, "the ASSETMAP lists no packing list that exists");
    for (const Asset* p : pkls) pkl(*p);
    if (cpls_done_.empty()) add("DCP-NO-CPL", Level::Error, "no Composition Playlist found through the packing lists");
    for (const auto& file : unsigned_docs_) {
      add("SIG-MISSING", any_encrypted_ ? Level::Error : Level::Warning,
          any_encrypted_ ? "not signed; RDD 52 8.7/9.2 require signed CPLs and PKLs when content is encrypted"
                         : "not signed; dcpmaker signs every CPL and PKL (servers may refuse unsigned ones)",
          file);
    }
  }

 private:
  // --- helpers ----------------------------------------------------------------
  void add(std::string rule, Level l, std::string msg, std::string where = {}) {
    r_.findings.emplace_back(std::move(rule), l, std::move(msg), std::move(where));
  }
  void add_all(std::vector<Finding> fs, const std::string& where, const std::string& prefix = {}) {
    for (auto& f : fs) {
      if (f.location.empty()) f.location = where;
      if (!prefix.empty()) f.message = prefix + f.message;
      r_.findings.push_back(std::move(f));
    }
  }
  void progress(const std::string& s) {
    if (o_.progress) o_.progress(s);
  }
  std::string rel(const fs::path& p) const {
    std::error_code ec;
    const fs::path r = fs::relative(p, dir_, ec);
    return ec || r.empty() ? p.filename().string() : r.generic_string();
  }
  void schema(const std::string& doc, const char* xsd, const std::string& where) {
    const fs::path path = o_.schema_dir / xsd;
    if (o_.schema_dir.empty() || !fs::exists(path)) {
      if (missing_schemas_.insert(xsd).second) {
        add("VERIFY-SCHEMA", Level::Warning,
            std::string(xsd) + " not available (run tools/fetch_schemas.py); schema validation skipped");
      }
      return;
    }
    try {
      add_all(xml::validate_against_xsd(doc, path.string()), where);
    } catch (const Error& e) {
      add("VERIFY-SCHEMA", Level::Warning, std::string(xsd) + ": " + e.what());
    }
  }
  const std::string& file_hash(const Asset& a) {
    auto it = hashes_.find(a.file.string());
    if (it != hashes_.end()) return it->second;
    progress("hashing " + a.path);
    std::string h;
    try {
      h = sha1_base64_file(a.file);
    } catch (const Error& e) {
      add("PKL-HASH", Level::Error, std::string("cannot read: ") + e.what(), a.path);
    }
    return hashes_.emplace(a.file.string(), h).first->second;
  }
  const Asset* asset(const UUID& id) const {
    auto it = assets_.find(id);
    return it == assets_.end() || !it->second.exists ? nullptr : &it->second;
  }

  // --- ASSETMAP --------------------------------------------------------------------
  bool assetmap() {
    const fs::path am_path = dir_ / "ASSETMAP.xml";
    if (!fs::exists(am_path)) {
      if (fs::exists(dir_ / "ASSETMAP")) {
        add("DCP-INTEROP", Level::Error, "Interop package (ASSETMAP without .xml); Bv2.1 needs SMPTE (ST 429-9)", "ASSETMAP");
      } else {
        add("AM-MISSING", Level::Error, "ASSETMAP.xml not found: not a DCP folder");
      }
      return false;
    }
    const std::string text = read_file(am_path);
    schema(text, kAmXsd, "ASSETMAP.xml");
    Xml x(text);
    if (!x.ok()) {
      add("XML-PARSE", Level::Error, "not well-formed XML", "ASSETMAP.xml");
      return false;
    }
    if (x.root_namespace() == kInteropAm) {
      add("DCP-INTEROP", Level::Error, "Interop ASSETMAP namespace; Bv2.1 needs SMPTE ST 429-9", "ASSETMAP.xml");
      return false;
    }
    for (xmlNode* n : x.nodes("/a:AssetMap/a:AssetList/a:Asset")) {
      Asset a;
      a.id = to_uuid(x.str("a:Id", n));
      const std::string pl = x.str("a:PackingList", n);
      a.packing_list = pl == "true" || pl == "1";
      const auto chunks = x.nodes("a:ChunkList/a:Chunk", n);
      if (chunks.size() != 1) {
        add("AM-PATH", Level::Warning, a.id.urn() + " has " + std::to_string(chunks.size()) + " chunks; only single-chunk assets are checked", "ASSETMAP.xml");
        if (chunks.empty()) continue;
      }
      a.path = x.str("a:Path", chunks[0]);
      if (!pkg::is_valid_asset_path(a.path)) {
        add("AM-PATH", Level::Error, "path '" + a.path + "' breaks ST 429-9 Annex A.2", "ASSETMAP.xml");
        continue;
      }
      a.file = dir_ / fs::path(a.path);
      a.exists = fs::is_regular_file(a.file);
      if (!a.exists) {
        add("AM-MISSING", Level::Error, "listed file is missing: " + a.path, "ASSETMAP.xml");
      } else if (const auto len = x.opt("a:Length", chunks[0])) {
        const auto size = fs::file_size(a.file);
        if (to_int(*len, -1) != static_cast<std::int64_t>(size)) {
          add("AM-LENGTH", Level::Error, a.path + ": Length " + *len + " but the file has " + std::to_string(size) + " bytes",
              "ASSETMAP.xml");
        }
      }
      if (assets_.count(a.id)) {
        add("AM-DUPLICATE", Level::Error, a.id.urn() + " is listed twice", "ASSETMAP.xml");
        continue;
      }
      assets_.emplace(a.id, a);
    }
    const fs::path vol = dir_ / "VOLINDEX.xml";
    if (fs::exists(vol)) {
      schema(read_file(vol), kAmXsd, "VOLINDEX.xml");
    } else {
      add("AM-VOLINDEX", Level::Info, "VOLINDEX.xml absent (optional since ST 429-9:2014; some older servers want it)");
    }
    return true;
  }

  void extra_files() {
    std::set<std::string> known{"ASSETMAP.xml", "VOLINDEX.xml"};
    for (const auto& [id, a] : assets_) known.insert(a.path);
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir_, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (!it->is_regular_file()) continue;
      const std::string r = rel(it->path());
      if (!known.count(r)) {
        const bool hidden = it->path().filename().string().rfind('.', 0) == 0;
        add("DCP-EXTRA-FILE", hidden ? Level::Info : Level::Warning, "not listed in the ASSETMAP: " + r);
      }
    }
  }

  // --- PKL ---------------------------------------------------------------------------
  void signature(const std::string& doc, const std::string& where) {
    const sec::SignatureReport s = sec::verify_document_signature(doc);
    if (!s.is_signed) {
      unsigned_docs_.push_back(where);
      return;
    }
    add_all(s.findings, where);
  }

  void pkl(const Asset& a) {
    progress("checking " + a.path);
    const std::string text = read_file(a.file);
    schema(text, kPklXsd, a.path);
    Xml x(text);
    if (!x.ok()) {
      add("XML-PARSE", Level::Error, "not well-formed XML", a.path);
      return;
    }
    if (x.root_name() != "PackingList" || x.root_namespace() != pkg::kPklNamespace) {
      add("DCP-INTEROP", Level::Error, "not an ST 429-8 PackingList (namespace " + x.root_namespace() + ")", a.path);
      return;
    }
    signature(text, a.path);
    const std::string annotation = x.str("/p:PackingList/p:AnnotationText");
    if (annotation.empty()) add("PKL-ANNOTATION", Level::Error, "AnnotationText must be present (RDD 52 9.1)", a.path);

    std::vector<std::pair<const Asset*, std::string>> cpls;  // asset, ContentTitleText
    for (xmlNode* n : x.nodes("/p:PackingList/p:AssetList/p:Asset")) {
      const UUID id = to_uuid(x.str("p:Id", n));
      const std::string hash = x.str("p:Hash", n);
      const std::string type = x.str("p:Type", n);
      const Asset* f = asset(id);
      if (!f) {
        add("PKL-ASSET", Level::Warning, id.urn() + " is not in this volume (supplemental package?)", a.path);
        continue;
      }
      const auto size = fs::file_size(f->file);
      if (to_int(x.str("p:Size", n), -1) != static_cast<std::int64_t>(size)) {
        add("PKL-SIZE", Level::Error, f->path + ": Size " + x.str("p:Size", n) + " but the file has " + std::to_string(size) + " bytes", a.path);
      }
      if (o_.check_hashes && file_hash(*f) != hash) {
        add("PKL-HASH", Level::Error, f->path + ": SHA-1 of the file differs from the PKL Hash", a.path);
      }
      pkl_assets_[id] = {hash, a.path};

      std::string root_name;
      if (fs::path(f->path).extension() == ".xml" && size < (64u << 20)) {
        const std::string doc = read_file(f->file);
        Xml y(doc);
        root_name = y.root_name();
        if (root_name == "CompositionPlaylist") cpls.emplace_back(f, y.str("/c:CompositionPlaylist/c:ContentTitleText"));
      }
      const bool is_mxf = fs::path(f->path).extension() == ".mxf";
      const char* want = root_name == "CompositionPlaylist" ? "text/xml" : is_mxf ? "application/mxf" : nullptr;
      if (want && type != want) {
        add("PKL-TYPE", Level::Warning, f->path + ": Type '" + type + "', ST 429-8 uses '" + want + "'", a.path);
      }
    }
    if (cpls.size() == 1 && cpls[0].second != annotation) {
      add("PKL-ANNOTATION", Level::Error,
          "AnnotationText '" + annotation + "' must equal the CPL's ContentTitleText '" + cpls[0].second + "' (RDD 52 9.1)", a.path);
    }
    for (const auto& [c, title] : cpls) {
      if (cpls_done_.insert(c->id).second) cpl(*c);
    }
  }

  // --- CPL ---------------------------------------------------------------------------
  pkg::TrackRef track_ref(const Xml& x, xmlNode* n) const {
    pkg::TrackRef t;
    t.id = to_uuid(x.str("c:Id", n));
    t.edit_rate = to_rational(x.str("c:EditRate", n));
    t.intrinsic_duration = to_int(x.str("c:IntrinsicDuration", n));
    t.entry_point = to_int(x.opt("c:EntryPoint", n).value_or("0"));
    t.duration = x.opt("c:Duration", n) ? to_int(x.str("c:Duration", n)) : t.intrinsic_duration - t.entry_point;
    t.hash = x.str("c:Hash", n);
    return t;
  }

  void cpl(const Asset& a) {
    progress("checking " + a.path);
    const std::string text = read_file(a.file);
    schema(text, kCplXsd, a.path);
    Xml x(text);
    if (!x.ok()) {
      add("XML-PARSE", Level::Error, "not well-formed XML", a.path);
      return;
    }
    if (x.root_namespace() != pkg::kCplNamespace) {
      add("DCP-INTEROP", Level::Error, "not an ST 429-7 CompositionPlaylist (namespace " + x.root_namespace() + ")", a.path);
      return;
    }
    signature(text, a.path);

    pkg::Cpl c;
    c.id = to_uuid(x.str("/c:CompositionPlaylist/c:Id"));
    c.annotation_text = x.str("/c:CompositionPlaylist/c:AnnotationText");
    c.issue_date = x.str("/c:CompositionPlaylist/c:IssueDate");
    c.issuer = x.str("/c:CompositionPlaylist/c:Issuer");
    c.creator = x.str("/c:CompositionPlaylist/c:Creator");
    c.content_title = x.str("/c:CompositionPlaylist/c:ContentTitleText");
    const std::string kind_text = x.str("/c:CompositionPlaylist/c:ContentKind");
    bool known_kind = false;
    c.kind = kind_of(kind_text, known_kind);
    if (!known_kind) add("CPL-METADATA", Level::Error, "unknown ContentKind '" + kind_text + "'", a.path);
    if (c.annotation_text.empty()) add("CPL-ANNOTATION", Level::Error, "AnnotationText must be present (RDD 52 8.1)", a.path);

    const auto reels = x.nodes("/c:CompositionPlaylist/c:ReelList/c:Reel");
    std::vector<TrackCtx> pic_ctx, snd_ctx, sub_ctx;
    std::vector<int> ccap_counts;
    bool metadata_found = false, any_key = false, all_key = true;
    for (std::size_t i = 0; i < reels.size(); ++i) {
      xmlNode* rn = reels[i];
      pkg::Reel r;
      r.id = to_uuid(x.str("c:Id", rn));
      const std::string where = "reel " + std::to_string(i + 1);
      int ccaps = 0;
      for (xmlNode* an : x.nodes("c:AssetList/*", rn)) {
        const std::string name = reinterpret_cast<const char*>(an->name);
        const bool key = !x.nodes("c:KeyId", an).empty();
        auto note_key = [&] {
          any_key = any_key || key;
          all_key = all_key && key;
        };
        if (name == "MainPicture") {
          r.picture = track_ref(x, an);
          const std::string fr = x.str("c:FrameRate", an);
          r.frame_rate = fr.empty() ? r.picture.edit_rate : to_rational(fr);
          std::istringstream ar(x.str("c:ScreenAspectRatio", an));
          int w = 0, h = 0;
          if (ar >> w >> h) r.aspect_width = w, r.aspect_height = h;
          note_key();
          pic_ctx.push_back({a.path, i, key, 0, std::nullopt});
        } else if (name == "MainSound") {
          r.sound = track_ref(x, an);
          if (auto l = x.opt("c:Language", an)) r.sound_language = *l;
          note_key();
          snd_ctx.push_back({a.path, i, key, 0, std::nullopt});
        } else if (name == "MainSubtitle") {
          r.subtitle = track_ref(x, an);
          if (auto l = x.opt("c:Language", an)) r.subtitle_language = *l;
          note_key();
          sub_ctx.push_back({a.path, i, key, 0, r.subtitle_language});
        } else if (name == "MainMarkers") {
          for (xmlNode* m : x.nodes("c:MarkerList/c:Marker", an)) {
            std::string scope;
            for (xmlNode* label : x.nodes("c:Label", m)) {
              if (xmlChar* s = xmlGetProp(label, reinterpret_cast<const xmlChar*>("scope"))) {
                scope = reinterpret_cast<const char*>(s);
                xmlFree(s);
              }
            }
            r.markers.emplace_back(x.str("c:Label", m), to_int(x.str("c:Offset", m), -1), scope);
          }
        } else if (name == "CompositionMetadataAsset") {
          metadata_found = true;
          if (i != 0) add("CPL-METADATA", Level::Warning, "CompositionMetadataAsset should be in the first reel (ST 429-16)", a.path);
          read_metadata(x, an, c.metadata);
        } else if (name == "MainCaption" || name == "ClosedSubtitle") {
          add("CPL-FORBIDDEN-ASSET", Level::Error, where + ": " + name + " is not allowed (RDD 52 8.3)", a.path);
        } else if (name == "MainClosedCaption" || name == "ClosedCaption") {
          ++ccaps;
        } else {
          add("CPL-UNKNOWN-ASSET", Level::Info, where + ": asset " + name + " is not checked", a.path);
        }
      }
      ccap_counts.push_back(ccaps);
      if (r.frame_rate != r.picture.edit_rate) {
        add("CPL-EDIT-RATE", Level::Error, where + ": MainPicture FrameRate differs from EditRate (2D)", a.path);
      }
      for (auto* v : {&pic_ctx, &snd_ctx, &sub_ctx}) {
        if (!v->empty() && v->back().reel == i) v->back().reel_duration = r.picture.duration;
      }
      c.reels.push_back(std::move(r));
    }
    if (!metadata_found) add("CPL-METADATA", Level::Error, "CompositionMetadataAsset is missing (RDD 52 8.6)", a.path);
    if (std::adjacent_find(ccap_counts.begin(), ccap_counts.end(), std::not_equal_to<>()) != ccap_counts.end()) {
      add("CPL-CCAP-REELS", Level::Error, "the number of closed caption assets differs between reels (RDD 52 8.3)", a.path);
    }
    if (any_key && !all_key) {
      add("CPL-ENCRYPTION", Level::Error, "some track files are encrypted and some are not (RDD 52 10.1)", a.path);
    }
    any_encrypted_ = any_encrypted_ || any_key;

    add_all(pkg::check_cpl(c), a.path);
    add_all(pkg::check_isdcf_name(c.content_title), a.path, "ContentTitleText: ");

    // Picture container (RDD 52 7.1 Table 1).
    const auto& md = c.metadata;
    const Format* fmt = nullptr;
    for (const auto& f : kFormats) {
      if (f.w == md.stored_width && f.h == md.stored_height) fmt = &f;
    }
    const Rational rate = c.reels.empty() ? Rational(24, 1) : c.reels.front().picture.edit_rate;
    if (!fmt) {
      const bool full = (md.stored_width == 2048 && md.stored_height == 1080) || (md.stored_width == 4096 && md.stored_height == 2160);
      add("PIC-FORMAT", Level::Error,
          "MainPictureStoredArea " + std::to_string(md.stored_width) + "x" + std::to_string(md.stored_height) +
              (full ? " is the 1.90 Full container, not allowed by RDD 52 7.1" : " is not a Table 1 container (RDD 52 7.1)"),
          a.path);
    } else {
      const bool rate_ok = fmt->k4 ? rate == Rational(24, 1)
                                   : (rate == Rational(24, 1) || rate == Rational(25, 1) || rate == Rational(48, 1));
      if (!rate_ok) {
        add("PIC-FORMAT", Level::Error, std::string(fmt->name) + " at " + std::to_string(rate.num) + "/" + std::to_string(rate.den) +
                                            " fps is not in RDD 52 Table 1", a.path);
      }
    }

    // Track files.
    std::vector<std::vector<pkg::McaDescriptor>> layouts;
    std::vector<std::string> tt_languages;
    for (std::size_t i = 0; i < c.reels.size(); ++i) {
      const pkg::Reel& r = c.reels[i];
      const auto ctx = [&](const std::vector<TrackCtx>& v) {
        for (const auto& t : v)
          if (t.reel == i) return t;
        return TrackCtx{a.path, i, false, r.picture.duration, std::nullopt};
      };
      if (auto info = track(r.picture, pkg::MxfInfo::Kind::Picture, ctx(pic_ctx), c)) picture(*info, r.picture, ctx(pic_ctx), md);
      if (auto info = track(r.sound, pkg::MxfInfo::Kind::Sound, ctx(snd_ctx), c)) {
        sound(*info, r.sound, ctx(snd_ctx));
        layouts.push_back(info->mca);
        if (i == 0) compare_cpl_mca(md, info->mca, a.path);
      }
      if (r.subtitle) {
        if (auto info = track(*r.subtitle, pkg::MxfInfo::Kind::TimedText, ctx(sub_ctx), c)) {
          if (auto lang = timed_text(*info, *r.subtitle, ctx(sub_ctx))) tt_languages.push_back(*lang);
        }
      }
    }
    for (std::size_t i = 1; i < layouts.size(); ++i) {
      if (!same_layout(layouts[0], layouts[i])) {
        add("SND-LAYOUT", Level::Error, "reel " + std::to_string(i + 1) + ": channel layout differs from reel 1 (RDD 52 10.3.1)", a.path);
      }
    }
    if (std::adjacent_find(tt_languages.begin(), tt_languages.end(), std::not_equal_to<>()) != tt_languages.end()) {
      add("TT-LANGUAGE", Level::Warning, "subtitle Language changes between reels (RDD 52 7.2)", a.path);
    }

    CplSummary s;
    s.file = a.path;
    s.id = c.id.urn();
    s.content_title = c.content_title;
    s.kind = kind_text;
    s.reels = c.reels.size();
    for (const auto& r : c.reels) s.duration += r.picture.duration;
    s.edit_rate = rate;
    s.width = md.stored_width;
    s.height = md.stored_height;
    s.is_signed = std::find(unsigned_docs_.begin(), unsigned_docs_.end(), a.path) == unsigned_docs_.end();
    s.encrypted = any_key;
    r_.cpls.push_back(s);
  }

  void read_metadata(const Xml& x, xmlNode* n, pkg::CompositionMetadata& md) {
    md.id = to_uuid(x.str("c:Id", n));
    md.full_content_title = x.str("m:FullContentTitleText", n);
    if (auto v = x.opt("m:ReleaseTerritory", n)) md.release_territory = *v;
    md.version_number = static_cast<int>(to_int(x.str("m:VersionNumber", n), -1));
    if (const auto v = x.nodes("m:VersionNumber", n); !v.empty()) {
      xmlChar* st = xmlGetProp(v[0], reinterpret_cast<const xmlChar*>("status"));
      md.version_status = st ? reinterpret_cast<const char*>(st) : "";
      xmlFree(st);
    }
    if (auto v = x.opt("m:Chain", n)) md.chain = *v;
    if (auto v = x.opt("m:Distributor", n)) md.distributor = *v;
    if (auto v = x.opt("m:Facility", n)) md.facility = *v;
    md.main_sound_configuration = x.str("m:MainSoundConfiguration", n);
    md.stored_width = static_cast<int>(to_int(x.str("m:MainPictureStoredArea/m:Width", n)));
    md.stored_height = static_cast<int>(to_int(x.str("m:MainPictureStoredArea/m:Height", n)));
    md.active_width = static_cast<int>(to_int(x.str("m:MainPictureActiveArea/m:Width", n)));
    md.active_height = static_cast<int>(to_int(x.str("m:MainPictureActiveArea/m:Height", n)));
    std::istringstream langs(x.str("m:MainSubtitleLanguageList", n));
    for (std::string l; langs >> l;) md.subtitle_languages.push_back(l);
    for (xmlNode* d : x.nodes(".//mca:MCASubDescriptors/*", n)) {
      pkg::McaDescriptor m;
      m.kind = xmlStrEqual(d->name, reinterpret_cast<const xmlChar*>("SoundfieldGroupLabelSubDescriptor"))
                   ? pkg::McaDescriptor::Kind::SoundfieldGroup : pkg::McaDescriptor::Kind::AudioChannel;
      m.instance_id = to_uuid(x.str("r1:InstanceID", d));
      m.tag_symbol = x.str("r1:MCATagSymbol", d);
      md.mca.push_back(m);
    }
  }

  void compare_cpl_mca(const pkg::CompositionMetadata& md, const std::vector<pkg::McaDescriptor>& mxf, const std::string& where) {
    std::set<UUID> a, b;
    for (const auto& m : md.mca) a.insert(m.instance_id);
    for (const auto& m : mxf) b.insert(m.instance_id);
    if (!md.mca.empty() && a != b) {
      add("CPL-MCA", Level::Warning, "MCASubDescriptors differ from the first reel's sound track file (RDD 52 8.6.4)", where);
    }
  }

  static bool same_layout(const std::vector<pkg::McaDescriptor>& a, const std::vector<pkg::McaDescriptor>& b) {
    auto key = [](const std::vector<pkg::McaDescriptor>& v) {
      std::set<std::pair<std::uint32_t, std::string>> s;
      for (const auto& m : v) s.insert({m.channel_id.value_or(0), m.tag_symbol});
      return s;
    };
    return key(a) == key(b);
  }

  // Identity checks shared by every kind; returns the MXF info when the file can be read.
  std::optional<pkg::MxfInfo> track(const pkg::TrackRef& t, pkg::MxfInfo::Kind kind, const TrackCtx& ctx, const pkg::Cpl& c) {
    const std::string where = ctx.cpl_file;
    const std::string reel = "reel " + std::to_string(ctx.reel + 1) + ": ";
    const Asset* f = asset(t.id);
    if (!f) {
      const bool vf = c.content_title.find("_VF") != std::string::npos;
      add("CPL-ASSET-MISSING", vf ? Level::Warning : Level::Error,
          reel + "track file " + t.id.urn() + " is not in this package" + (vf ? " (version file)" : ""), where);
      return std::nullopt;
    }
    auto pk = pkl_assets_.find(t.id);
    if (pk == pkl_assets_.end()) {
      add("CPL-ASSET-MISSING", Level::Error, reel + f->path + " is not listed in a packing list", where);
    } else if (pk->second.hash != t.hash) {
      add("CPL-HASH-PKL", Level::Error, reel + f->path + ": CPL Hash differs from the PKL Hash", where);
    }
    if (o_.check_hashes && file_hash(*f) != t.hash) {
      add("CPL-HASH-FILE", Level::Error, reel + f->path + ": CPL Hash differs from the file's SHA-1", where);
    }
    pkg::MxfInfo info;
    try {
      info = pkg::read_mxf(f->file);
    } catch (const Error& e) {
      add("MXF-READ", Level::Error, e.what(), f->path);
      return std::nullopt;
    }
    const char* kinds[] = {"picture", "sound", "timed text", "other"};
    if (info.kind != kind) {
      add("MXF-KIND", Level::Error, std::string("expected a ") + kinds[static_cast<int>(kind)] + " track file, found " +
                                        kinds[static_cast<int>(info.kind)], f->path);
      return std::nullopt;
    }
    if (!info.smpte_labels) add("DCP-INTEROP", Level::Error, "Interop MXF labels; Bv2.1 needs SMPTE track files", f->path);
    if (info.asset_id != t.id) add("MXF-ID", Level::Error, "AssetUUID " + info.asset_id.urn() + " differs from the CPL Id", f->path);
    if (info.edit_rate != t.edit_rate) add("MXF-EDIT-RATE", Level::Error, "edit rate differs from the CPL EditRate", f->path);
    if (info.duration != t.intrinsic_duration) {
      add("MXF-DURATION", Level::Error, "ContainerDuration " + std::to_string(info.duration) + " differs from the CPL IntrinsicDuration " +
                                            std::to_string(t.intrinsic_duration), f->path);
    }
    if (info.encrypted != ctx.key_id) {
      add("MXF-ENCRYPTION", Level::Error, info.encrypted ? "encrypted, but the CPL has no KeyId" : "not encrypted, but the CPL has a KeyId",
          f->path);
    }
    if (info.encrypted && !info.hmac) add("MXF-HMAC", Level::Error, "encrypted without HMAC (RDD 52 10.1)", f->path);
    any_encrypted_ = any_encrypted_ || info.encrypted;
    return info;
  }

  void picture(const pkg::MxfInfo& info, const pkg::TrackRef& t, const TrackCtx& ctx, const pkg::CompositionMetadata& md) {
    const Asset* f = asset(t.id);
    if (info.width != md.stored_width || info.height != md.stored_height) {
      add("PIC-SIZE", Level::Error, "picture is " + std::to_string(info.width) + "x" + std::to_string(info.height) +
                                        ", MainPictureStoredArea says " + std::to_string(md.stored_width) + "x" +
                                        std::to_string(md.stored_height), f->path);
    }
    if (!o_.check_picture || info.encrypted || !essence_checked_.insert(t.id).second) return;
    j2k::CheckParams p;
    p.resolution = info.width > 2048 ? j2k::Resolution::k4K : j2k::Resolution::k2K;
    p.fps = static_cast<int>(info.edit_rate.num / std::max<std::int64_t>(info.edit_rate.den, 1));
    p.expected_width = static_cast<std::uint32_t>(info.width);
    p.expected_height = static_cast<std::uint32_t>(info.height);
    struct Seen {
      Level level;
      std::string message;
      std::int64_t first;
      std::int64_t count;
    };
    std::map<std::string, Seen> seen;
    progress("checking frames of " + f->path);
    try {
      pkg::read_picture_frames(f->file, o_.picture_step, [&](std::int64_t frame, std::span<const std::uint8_t> cs) {
        for (const auto& x : j2k::check_codestream(cs, p).findings) {
          auto [it, fresh] = seen.try_emplace(x.rule, Seen{x.level, x.message, frame, 0});
          ++it->second.count;
        }
        return true;
      });
    } catch (const Error& e) {
      add("MXF-READ", Level::Error, e.what(), f->path);
    }
    for (const auto& [rule, s] : seen) {
      add(rule, s.level, s.message + " (" + std::to_string(s.count) + " frame(s), first at frame " + std::to_string(s.first) + ")",
          f->path);
    }
    (void)ctx;
  }

  void sound(const pkg::MxfInfo& info, const pkg::TrackRef& t, const TrackCtx& ctx) {
    const Asset* f = asset(t.id);
    (void)ctx;
    if (info.sample_rate != Rational(48000, 1)) {
      add("SND-RATE", Level::Error, "sampling rate " + std::to_string(info.sample_rate.num) + " Hz; Bv2.1 allows 48 kHz only (RDD 52 7.3)", f->path);
    }
    if (info.bits != 24) add("SND-BITS", Level::Error, std::to_string(info.bits) + "-bit samples; ST 429-3 uses 24", f->path);
    if (info.channels != audio::kContainerChannels || !info.channel_config_4) {
      add("SND-CONFIG", Level::Error, std::to_string(info.channels) + " channels" + (info.channel_config_4 ? "" : ", not Configuration 4") +
                                          "; RDD 52 10.3.1 requires 16 channels, ST 429-2 Configuration 4", f->path);
    }
    if (info.mca.empty()) add("SND-MCA", Level::Error, "no MCA label sub-descriptors (RDD 52 10.3.2)", f->path);
    if (info.has_group_of_soundfield_groups) add("SND-MCA", Level::Error, "GroupOfSoundfieldGroups is not allowed (RDD 52 10.3.2)", f->path);
    std::set<std::uint32_t> labelled;
    for (const auto& m : info.mca) {
      if (!m.channel_id) continue;
      labelled.insert(*m.channel_id);
      if (*m.channel_id == 9 || *m.channel_id == 10 || *m.channel_id == 16) {
        add("SND-CHANNEL", Level::Error, "channel " + std::to_string(*m.channel_id) + " carries label " + m.tag_symbol +
                                             "; channels 9, 10 and 16 are unused in Bv2.1 (RDD 52 10.3.1)", f->path);
      }
    }
    if (!o_.check_sound || info.encrypted || info.bits != 24 || info.channels <= 0 || !essence_checked_.insert(t.id).second) return;
    const auto channels = static_cast<std::size_t>(info.channels);
    std::vector<bool> loud(channels, false);
    progress("checking audio of " + f->path);
    try {
      pkg::read_sound_edit_units(f->file, [&](std::int64_t, std::span<const std::uint8_t> pcm) {
        const std::size_t frame = channels * 3;
        for (std::size_t off = 0; off + frame <= pcm.size(); off += frame) {
          for (std::size_t ch = 0; ch < channels; ++ch) {
            const std::uint8_t* s = pcm.data() + off + ch * 3;
            if (s[0] | s[1] | s[2]) loud[ch] = true;
          }
        }
        return true;
      });
    } catch (const Error& e) {
      add("MXF-READ", Level::Error, e.what(), f->path);
      return;
    }
    for (std::size_t ch = 0; ch < channels; ++ch) {
      const auto n = static_cast<std::uint32_t>(ch + 1);
      if (loud[ch] && (!labelled.count(n) || n == 9 || n == 10 || n == 16)) {
        add("SND-SILENCE", Level::Error, "channel " + std::to_string(n) +
                                             " is unused (no MCA label) but not silent; RDD 52 10.3.1 requires all-zero samples", f->path);
      }
    }
  }

  // Returns the document's Language.
  std::optional<std::string> timed_text(const pkg::MxfInfo& info, const pkg::TrackRef& t, const TrackCtx& ctx) {
    const Asset* f = asset(t.id);
    const std::string where = f->path;
    const std::string reel = "reel " + std::to_string(ctx.reel + 1) + ": ";
    if (info.namespace_name != kDcstNamespace) {
      add("TT-NAMESPACE", Level::Error, "NamespaceURI '" + info.namespace_name + "'; Bv2.1 subtitles are ST 428-7:2010 (" + kDcstNamespace + ")", where);
    }
    if (info.resource_id == info.asset_id) {
      add("TT-RESOURCE-ID", Level::Error, "ResourceID equals the MXF AssetUUID (RDD 52 10.4)", where);
    }
    if (info.duration != ctx.reel_duration) {
      add("TT-DURATION", Level::Error, "ContainerDuration " + std::to_string(info.duration) + " differs from the reel Duration " +
                                           std::to_string(ctx.reel_duration) + " (RDD 52 10.4)", where);
    }
    if (info.encrypted) return std::nullopt;

    std::string doc;
    std::vector<pkg::TimedTextResource> resources;
    try {
      doc = pkg::read_timed_text_xml(f->file);
      resources = pkg::read_timed_text_resources(f->file);
    } catch (const Error& e) {
      add("MXF-READ", Level::Error, e.what(), where);
      return std::nullopt;
    }
    schema(doc, kDcstXsd, where);
    Xml x(doc);
    if (!x.ok()) {
      add("XML-PARSE", Level::Error, "timed text document is not well-formed XML", where);
      return std::nullopt;
    }
    if (to_uuid(x.str("/d:SubtitleReel/d:Id")) != info.resource_id) {
      add("TT-RESOURCE-ID", Level::Error, "document Id differs from the MXF ResourceID (RDD 52 10.4)", where);
    }
    const std::string language = x.str("/d:SubtitleReel/d:Language");
    if (language.empty()) {
      add("TT-LANGUAGE", Level::Error, "Language element is required (RDD 52 7.2)", where);
    } else {
      if (!sub::is_wellformed_language_tag(language)) add("TT-LANGUAGE", Level::Error, "'" + language + "' is not an RFC 5646 tag", where);
      if (ctx.language && *ctx.language != language) {
        add("TT-LANGUAGE", Level::Warning, "Language '" + language + "' differs from the CPL MainSubtitle Language '" + *ctx.language + "'", where);
      }
    }
    if (x.str("/d:SubtitleReel/d:StartTime") != "00:00:00:00") {
      add("TT-START-TIME", Level::Error, "StartTime must be 00:00:00:00 (RDD 52 7.2)", where);
    }
    const Rational er = to_rational(x.str("/d:SubtitleReel/d:EditRate"));
    const std::int64_t tcr = to_int(x.str("/d:SubtitleReel/d:TimeCodeRate"));
    if (er != t.edit_rate) add("TT-EDIT-RATE", Level::Error, "EditRate differs from the track's", where);
    if (!er.is_integer() || tcr != er.num) add("TT-EDIT-RATE", Level::Error, "TimeCodeRate must equal the EditRate", where);
    if (const auto rn = x.opt("/d:SubtitleReel/d:ReelNumber"); rn && to_int(*rn) != static_cast<std::int64_t>(ctx.reel + 1)) {
      add("TT-REEL-NUMBER", Level::Warning, "ReelNumber " + *rn + " in reel " + std::to_string(ctx.reel + 1), where);
    }

    // Resources: every LoadFont/Image reference is carried, sizes.
    std::set<UUID> carried;
    std::size_t total = doc.size();
    for (const auto& r : resources) {
      carried.insert(r.id);
      total += r.data.size();
    }
    for (xmlNode* n : x.nodes("/d:SubtitleReel/d:LoadFont")) {
      if (!carried.count(to_uuid(trim(Xml::text(n))))) add("TT-RESOURCES", Level::Error, "LoadFont " + trim(Xml::text(n)) + " is not in the MXF", where);
    }
    for (xmlNode* n : x.nodes("//d:Image")) {
      if (!carried.count(to_uuid(trim(Xml::text(n))))) add("TT-RESOURCES", Level::Error, "Image " + trim(Xml::text(n)) + " is not in the MXF", where);
    }
    add_all(sub::check_reel_subtitle_size(static_cast<int>(ctx.reel + 1), total), where);

    // Cues.
    sub::Track track;
    track.edit_rate = t.edit_rate;
    bool has_text = false, has_image = false;
    std::vector<std::string> texts;
    int ordinal = 0;
    for (xmlNode* sn : x.nodes("//d:Subtitle")) {
      ++ordinal;
      sub::Cue cue;
      cue.source_index = ordinal;
      try {
        xmlChar* in = xmlGetProp(sn, reinterpret_cast<const xmlChar*>("TimeIn"));
        xmlChar* out = xmlGetProp(sn, reinterpret_cast<const xmlChar*>("TimeOut"));
        const std::string tin = in ? reinterpret_cast<const char*>(in) : "";
        const std::string tout = out ? reinterpret_cast<const char*>(out) : "";
        xmlFree(in);
        xmlFree(out);
        cue.in = timecode_to_frames(tin, static_cast<int>(std::max<std::int64_t>(tcr, 1)));
        cue.out = timecode_to_frames(tout, static_cast<int>(std::max<std::int64_t>(tcr, 1)));
      } catch (const Error& e) {
        add("TT-TIMECODE", Level::Error, "subtitle " + std::to_string(ordinal) + ": " + e.what(), where);
        continue;
      }
      for (xmlNode* tn : x.nodes("d:Text", sn)) {
        const std::string line = Xml::text(tn);
        if (!trim(line).empty()) has_text = true;
        texts.push_back(line);
        cue.lines.push_back(sub::Line{{sub::Run{line}}});
      }
      if (!x.nodes("d:Image", sn).empty()) has_image = true;
      track.cues.push_back(std::move(cue));
    }
    std::sort(track.cues.begin(), track.cues.end(), [](const sub::Cue& a, const sub::Cue& b) { return a.in < b.in; });
    const bool empty_doc = !has_text && !has_image;
    if (!empty_doc) {
      auto f2 = sub::validate_track(track, ctx.reel_duration);
      f2.erase(std::remove_if(f2.begin(), f2.end(),
                              [&](const Finding& x2) { return ctx.reel != 0 && x2.rule == "SUB-FIRST-TIME-IN"; }),
               f2.end());
      add_all(std::move(f2), where, reel);
    } else if (ctx.reel == 0 && !track.cues.empty() && track.cues.front().in < 4 * std::max<std::int64_t>(tcr, 1)) {
      // ClairMeta and DCP-o-matic count the empty RP 428-22 cue as the first subtitle too.
      add("SUB-FIRST-TIME-IN", Level::Warning,
          "the empty subtitle document of reel 1 starts before 4 s (reel 1 is shorter than 4 s + 15 frames)", where);
    }
    const auto used = sub::used_characters(texts);
    for (const auto& r : resources) {
      if (!r.is_font) continue;
      try {
        const sub::Font font = sub::Font::load(r.data);
        add_all(empty_doc ? sub::check_empty_document_font(font) : sub::check_font(font, used, r.data.size()), where,
                "font " + r.id.urn() + ": ");
      } catch (const Error& e) {
        add("FONT-FORMAT", Level::Error, "font " + r.id.urn() + " does not load: " + e.what(), where);
      }
    }
    return language.empty() ? std::nullopt : std::optional<std::string>(language);
  }

  fs::path dir_;
  const Options& o_;
  Report& r_;
  std::map<UUID, Asset> assets_;
  std::map<std::string, std::string> hashes_;
  std::map<UUID, PklEntry> pkl_assets_;
  std::set<UUID> cpls_done_;
  std::set<UUID> essence_checked_;
  std::set<std::string> missing_schemas_;
  std::vector<std::string> unsigned_docs_;
  bool any_encrypted_ = false;
};

}  // namespace

std::size_t Report::count(Level l) const {
  return static_cast<std::size_t>(std::count_if(findings.begin(), findings.end(), [&](const Finding& f) { return f.level == l; }));
}

Report verify_dcp(const fs::path& dir, const Options& options) {
  if (!fs::is_directory(dir)) throw Error(dir.string() + " is not a folder");
  Report r;
  r.dcp = dir.string();
  r.tool = std::string("dcpmaker ") + DCP_VERSION;
  r.checked_at = sub::issue_date_now();
  Verifier v(dir, options, r);
  try {
    v.run();
  } catch (const std::exception& e) {
    r.findings.emplace_back("VERIFY-INTERNAL", Level::Error, std::string("verification stopped: ") + e.what());
  }
  // Errors first, then warnings, then infos; stable within a level.
  std::stable_sort(r.findings.begin(), r.findings.end(),
                   [](const Finding& a, const Finding& b) { return static_cast<int>(a.level) < static_cast<int>(b.level); });
  return r;
}

}  // namespace dcp::verify
