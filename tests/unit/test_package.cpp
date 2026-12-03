#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <libxml/parser.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>

#include "dcp/audio/layout.hpp"
#include "dcp/audio/sound_track.hpp"
#include "dcp/core/error.hpp"
#include "dcp/core/hash.hpp"
#include "dcp/j2k/encoder.hpp"
#include "dcp/package/assemble.hpp"
#include "dcp/package/documents.hpp"
#include "dcp/package/mxf.hpp"
#include "dcp/package/naming.hpp"
#include "dcp/security/signature.hpp"
#include "dcp/subtitle/dcst.hpp"
#include "dcp/verify/verifier.hpp"
#include "dcp/xml/schema.hpp"

using namespace dcp;
using namespace dcp::pkg;
namespace fs = std::filesystem;

namespace {

const std::string kSchemas = DCP_SCHEMA_DIR;
const std::string kFonts = DCP_TEST_FONT_DIR;
const fs::path kOut = DCP_TEST_OUT_DIR;

bool have_schemas() {
  for (const char* f : {"cpl-validation.xsd", "st0429-16a-2014.xsd", "SMPTE-429-7-2006-CPL.xsd",
                        "SMPTE-429-8-2006-PKL.xsd", "SMPTE-429-9-2007-AM.xsd", "xmldsig-core-schema.xsd", "xml.xsd"}) {
    if (!fs::exists(kSchemas + "/" + f)) return false;
  }
  return true;
}

std::vector<Finding> schema_findings(const std::string& xml, const std::string& xsd) {
  return dcp::xml::validate_against_xsd(xml, kSchemas + "/" + xsd);
}

void require_valid(const std::string& xml, const std::string& xsd) {
  if (!have_schemas()) {
    WARN("schemas/ incomplete: run tools/fetch_schemas.py; XSD check skipped");
    return;
  }
  const auto f = schema_findings(xml, xsd);
  for (const auto& x : f) UNSCOPED_INFO(x.rule << ": " << x.message);
  REQUIRE(f.empty());
}

std::string read_text(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  REQUIRE(in);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::vector<std::uint8_t> read_bytes(const fs::path& p) {
  const auto s = read_text(p);
  return {s.begin(), s.end()};
}

// XPath over a generated document. Prefixes: c (CPL), m (ST 429-16),
// p (PKL), a (ASSETMAP), mca, r0, r1 (RDD 52 MCA).
class Xml {
 public:
  explicit Xml(const std::string& text)
      : doc_(xmlReadMemory(text.data(), static_cast<int>(text.size()), "t.xml", nullptr, XML_PARSE_NONET), xmlFreeDoc),
        ctx_(nullptr, xmlXPathFreeContext) {
    REQUIRE(doc_);
    ctx_.reset(xmlXPathNewContext(doc_.get()));
    const std::pair<const char*, const char*> ns[] = {
        {"c", kCplNamespace}, {"m", kCplMetaNamespace}, {"p", kPklNamespace}, {"a", kAmNamespace},
        {"mca", kMcaNamespace}, {"r0", kRegGroupsNamespace}, {"r1", kRegElementsNamespace}};
    for (const auto& [prefix, uri] : ns) xmlXPathRegisterNs(ctx_.get(), BAD_CAST prefix, BAD_CAST uri);
  }
  std::string str(const std::string& path) {
    xmlXPathObjectPtr r = xmlXPathEvalExpression(BAD_CAST("string(" + path + ")").c_str(), ctx_.get());
    REQUIRE(r);
    std::string s = r->stringval ? reinterpret_cast<const char*>(r->stringval) : "";
    xmlXPathFreeObject(r);
    return s;
  }
  int count(const std::string& path) {
    xmlXPathObjectPtr r = xmlXPathEvalExpression(BAD_CAST("count(" + path + ")").c_str(), ctx_.get());
    REQUIRE(r);
    const int n = static_cast<int>(r->floatval);
    xmlXPathFreeObject(r);
    return n;
  }
  std::vector<std::string> strs(const std::string& path) {
    std::vector<std::string> out;
    xmlXPathObjectPtr r = xmlXPathEvalExpression(BAD_CAST path.c_str(), ctx_.get());
    REQUIRE(r);
    if (r->nodesetval) {
      for (int i = 0; i < r->nodesetval->nodeNr; ++i) {
        xmlChar* c = xmlNodeGetContent(r->nodesetval->nodeTab[i]);
        out.emplace_back(c ? reinterpret_cast<const char*>(c) : "");
        xmlFree(c);
      }
    }
    xmlXPathFreeObject(r);
    return out;
  }

 private:
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc_;
  std::unique_ptr<xmlXPathContext, decltype(&xmlXPathFreeContext)> ctx_;
};

// 5.1 + HI + VI-N from one 8-channel source.
audio::ChannelMap map_51_hi_vi() {
  using audio::Channel;
  audio::ChannelMap m;
  m.soundfield = audio::Soundfield::FiveOne;
  const Channel order[] = {Channel::L, Channel::R, Channel::C, Channel::LFE, Channel::Ls, Channel::Rs,
                           Channel::HI, Channel::VIN};
  for (int i = 0; i < 8; ++i) m.channels.push_back({i, order[i], 0});
  return m;
}

audio::ChannelMap map_71() {
  using audio::Channel;
  audio::ChannelMap m;
  m.soundfield = audio::Soundfield::SevenOne;
  const Channel order[] = {Channel::L, Channel::R, Channel::C, Channel::LFE, Channel::Ls, Channel::Rs,
                           Channel::Lrs, Channel::Rrs};
  for (int i = 0; i < 8; ++i) m.channels.push_back({i, order[i], 0});
  return m;
}

// A quiet 1 kHz tone on every source channel.
audio::Stream tone_stream(int channels, std::int64_t total) {
  audio::Stream s;
  s.channels = channels;
  auto pos = std::make_shared<std::int64_t>(0);
  s.read = [channels, total, pos](std::int64_t n, std::vector<std::vector<float>>& planes) {
    const std::int64_t got = std::min(n, total - *pos);
    planes.resize(static_cast<std::size_t>(channels));
    for (auto& p : planes) p.resize(static_cast<std::size_t>(got));
    for (std::int64_t i = 0; i < got; ++i) {
      const float v = 0.05f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 1000.0 *
                                                          static_cast<double>(*pos + i) / 48000.0));
      for (auto& p : planes) p[static_cast<std::size_t>(i)] = v;
    }
    *pos += got;
    return got;
  };
  return s;
}

// Writes `units` edit units of sound into `path`; returns the track file.
TrackFile write_sound(const fs::path& path, const audio::ChannelMap& map, std::int64_t units,
                      std::vector<McaDescriptor>* mca = nullptr) {
  SoundMxfWriter w(path, Rational(24, 1), map, "en");
  std::vector<audio::Stream> streams{tone_stream(8, units * 2000)};
  audio::render_sound_track(streams, map, Rational(24, 1), units,
                            [&](std::int64_t, std::span<const std::uint8_t> p) { w.write(p); });
  if (mca) *mca = w.mca();
  return w.finalize();
}

// Moves a finished track file to <dir>/<prefix>_<AssetUUID>.mxf.
TrackFile place(TrackFile t, const fs::path& dir, const std::string& prefix) {
  const fs::path dest = dir / (prefix + "_" + t.asset_id.str() + ".mxf");
  fs::rename(t.path, dest);
  t.path = dest;
  return t;
}

// MCA sub-descriptors exactly as asdcplib writes them (one-frame sound MXF).
const std::vector<McaDescriptor>& real_mca() {
  static const std::vector<McaDescriptor> mca = [] {
    fs::create_directories(kOut);
    std::vector<McaDescriptor> out;
    write_sound(kOut / "mca_probe.mxf", map_51_hi_vi(), 1, &out);
    fs::remove(kOut / "mca_probe.mxf");
    return out;
  }();
  return mca;
}

TrackRef track(std::int64_t duration, const std::string& hash = sha1_base64(std::string_view("x"))) {
  TrackRef t;
  t.id = UUID::generate();
  t.edit_rate = Rational(24, 1);
  t.intrinsic_duration = duration;
  t.duration = duration;
  t.hash = hash;
  return t;
}

// Two 48-frame reels, flat 2K, 5.1+HI+VI-N, optional English subtitles.
Cpl sample_cpl(bool subtitles) {
  Cpl c;
  c.id = UUID::generate();
  c.issue_date = "2026-12-03T10:00:00+00:00";
  c.issuer = "ISU";
  c.creator = "dcpmaker 0.1.0";
  c.content_title = "BETTERLIFE_FTR-1_F_EN-XX_US-R_51-HI-VI_2K_DI_20261203_ISU_SMPTE_OV";
  c.annotation_text = c.content_title;
  c.kind = ContentKind::Feature;
  for (int i = 0; i < 2; ++i) {
    Reel r;
    r.id = UUID::generate();
    r.markers_id = UUID::generate();
    r.picture = track(48);
    r.sound = track(48);
    r.sound_language = "en";
    if (subtitles) {
      r.subtitle = track(48);
      r.subtitle_language = "en";
    }
    c.reels.push_back(r);
  }
  const auto placed = place_markers({48, 48}, {{"FFEC", 50}, {"FFMC", 90}});
  for (std::size_t i = 0; i < 2; ++i) c.reels[i].markers = placed[i];
  add_ffoc_lfoc(c.reels);
  auto& md = c.metadata;
  md.id = UUID::generate();
  md.full_content_title = "Better Life";
  md.release_territory = "US";
  md.main_sound_configuration = main_sound_configuration(map_51_hi_vi());
  md.mca = real_mca();
  if (subtitles) md.subtitle_languages = {"en"};
  return c;
}

}  // namespace

// --- ISDCF naming ----------------------------------------------------------------

TEST_CASE("ISDCF: FilmTitle, codes and languages", "[package][naming]") {
  REQUIRE(isdcf_title("The Better Life!") == "THEBETTERLIFE");
  REQUIRE(isdcf_title("A Very Long Title Indeed") == "AVERYLONGTITLE");
  REQUIRE(isdcf_title("美好人生") == "");
  REQUIRE(isdcf_title("-X-") == "X");
  REQUIRE(isdcf_content_type(ContentKind::Feature) == "FTR");
  REQUIRE(isdcf_content_type(ContentKind::Trailer) == "TLR");
  REQUIRE(isdcf_content_type(ContentKind::Rating).empty());
  REQUIRE(isdcf_language("en-US") == "EN");
  REQUIRE(isdcf_language("zh-Hant-TW") == "ZH");
}

TEST_CASE("ISDCF: name from fields", "[package][naming]") {
  IsdcfName n;
  n.title = isdcf_title("The Better Life");
  n.content_type = "FTR";
  n.version = 1;
  n.audio_language = "EN";
  n.territory = "US";
  n.rating = "R";
  isdcf_audio_from_map(n, map_51_hi_vi());
  n.studio = "DI";
  n.date = "20261203";
  n.facility = "ISU";
  const std::string name = isdcf_name(n);
  REQUIRE(name == "THEBETTERLIFE_FTR-1_F_EN-XX_US-R_51-HI-VI_2K_DI_20261203_ISU_SMPTE_OV");
  REQUIRE(check_isdcf_name(name).empty());

  SECTION("3D, luminance, HFR and VF") {
    n.three_d = true;
    n.luminance_fl = 4;
    n.frame_rate = 48;
    n.ov = false;
    n.aspect = "S";
    n.subtitle_language = "ZH";
    isdcf_audio_from_map(n, map_71());
    REQUIRE(isdcf_name(n) == "THEBETTERLIFE_FTR-1-3D-4fl-48_S_EN-ZH_US-R_71_2K_DI_20261203_ISU_SMPTE-3D_VF");
  }
  SECTION("24 fps is not written") {
    n.frame_rate = 24;
    REQUIRE(isdcf_name(n) == name);
  }
  SECTION("bad fields throw instead of producing a bad name") {
    IsdcfName bad = n;
    bad.title = "";
    REQUIRE_THROWS_AS(isdcf_name(bad), Error);
    bad = n;
    bad.studio = "TOOLONG";
    REQUIRE_THROWS_AS(isdcf_name(bad), Error);
    bad = n;
    bad.date = "20261332";
    REQUIRE_THROWS_AS(isdcf_name(bad), Error);
    bad = n;
    bad.luminance_fl = 4;  // 2D
    REQUIRE_THROWS_AS(isdcf_name(bad), Error);
  }
}

TEST_CASE("ISDCF: checking existing names", "[package][naming]") {
  REQUIRE(has_rule(check_isdcf_name("TITLE_FTR"), "ISDCF-FIELDS"));
  REQUIRE(has_rule(check_isdcf_name("TITLE_FTR_F_EN-XX_US_51_2K_DI_20260229_ISU_SMPTE_OV"), "ISDCF-DATE"));
  REQUIRE(check_isdcf_name("TITLE_FTR_F_EN-XX_US_51_2K_DI_20280229_ISU_SMPTE_OV").empty());  // leap year
  REQUIRE(has_rule(check_isdcf_name("TITLE_FTR_F_EN-XX_US_51_2K_DI_20261203_ISU_IOP_OV"), "ISDCF-STANDARD"));
  REQUIRE(has_rule(check_isdcf_name("TITLE_FTR-3D_F_EN-XX_US_51_2K_DI_20261203_ISU_SMPTE_OV"), "ISDCF-STANDARD"));
  REQUIRE(has_rule(check_isdcf_name("TITLE_XYZ_F_EN-XX_US_51_2K_DI_20261203_ISU_SMPTE_OV"), "ISDCF-CONTENT-TYPE"));
  REQUIRE(has_rule(check_isdcf_name("TITLE_FTR_F_EN-XX_US_51_8K_DI_20261203_ISU_SMPTE_OV"), "ISDCF-RESOLUTION"));
  for (const auto& f : check_isdcf_name("TITLE_FTR_F_EN-XX_US_51_8K_DI_20261203_ISU_SMPTE_OV")) {
    REQUIRE(f.level == Level::Warning);
  }
}

// --- CPL ------------------------------------------------------------------------

TEST_CASE("CPL: Bv2.1 document passes ST 429-7 + ST 429-16 schemas", "[package][cpl]") {
  const bool subs = GENERATE(false, true);
  const Cpl c = sample_cpl(subs);
  const auto findings = check_cpl(c);
  for (const auto& f : findings) UNSCOPED_INFO(f.rule << ": " << f.message);
  REQUIRE(findings.empty());
  const std::string xml = write_cpl(c);
  require_valid(xml, "cpl-validation.xsd");

  Xml x(xml);
  REQUIRE(x.count("/c:CompositionPlaylist/c:ReelList/c:Reel") == 2);
  REQUIRE(x.str("/c:CompositionPlaylist/c:AnnotationText") == x.str("/c:CompositionPlaylist/c:ContentTitleText"));
  REQUIRE(x.str("/c:CompositionPlaylist/c:ContentKind") == "feature");
  REQUIRE(x.count("//c:Reel[1]//m:CompositionMetadataAsset") == 1);
  REQUIRE(x.count("//c:Reel[2]//m:CompositionMetadataAsset") == 0);
  REQUIRE(x.str("//c:Reel[1]//c:MainPicture/c:ScreenAspectRatio") == "1998 1080");
  REQUIRE(x.str("//c:Reel[1]//c:MainPicture/c:FrameRate") == "24 1");
  REQUIRE(x.str("//c:Reel[1]/c:AssetList/c:MainMarkers/c:IntrinsicDuration") == "48");
  REQUIRE(x.count("//c:MainMarkers/c:EntryPoint") == 0);
  REQUIRE(x.count("//c:MainMarkers/c:Duration") == 0);

  // Markers: FFOC 1, LFOC = last reel duration - 1 (RDD 52 8.5).
  REQUIRE(x.str("//c:Reel[1]//c:Marker[c:Label='FFOC']/c:Offset") == "1");
  REQUIRE(x.str("//c:Reel[2]//c:Marker[c:Label='FFEC']/c:Offset") == "2");
  REQUIRE(x.str("//c:Reel[2]//c:Marker[c:Label='FFMC']/c:Offset") == "42");
  REQUIRE(x.str("//c:Reel[2]//c:Marker[c:Label='LFOC']/c:Offset") == "47");

  // ST 429-16 4.4.1: picture's EditRate and the reel's duration; no EntryPoint/Duration.
  const std::string meta = "//m:CompositionMetadataAsset";
  REQUIRE(x.str(meta + "/c:EditRate") == "24 1");
  REQUIRE(x.str(meta + "/c:IntrinsicDuration") == "48");
  REQUIRE(x.count(meta + "/c:EntryPoint") == 0);
  REQUIRE(x.count(meta + "/c:Duration") == 0);
  REQUIRE(x.str(meta + "/m:VersionNumber") == "1");
  REQUIRE(x.str(meta + "/m:VersionNumber/@status") == "final");
  REQUIRE(x.str(meta + "/m:MainSoundConfiguration") == "51/L,R,C,LFE,Ls,Rs,HI,VIN,-,-,-,-,-,-,-,-");
  REQUIRE(x.str(meta + "/m:MainSoundSampleRate") == "48000 1");
  REQUIRE(x.str(meta + "/m:MainPictureActiveArea/m:Width") == "1998");
  REQUIRE(x.str(meta + "//m:ExtensionMetadata[@scope='http://isdcf.com/ns/cplmd/app']//m:Property/m:Value") ==
          "SMPTE-RDD-52:2020-Bv2.1");
  REQUIRE(x.count(meta + "/m:MainSubtitleLanguageList") == (subs ? 1 : 0));
  if (subs) {
    REQUIRE(x.str("//c:Reel[2]//c:MainSubtitle/c:Language") == "en");
    REQUIRE(x.str("//c:Reel[2]//c:MainSubtitle/c:EntryPoint") == "0");
  }

  // RDD 52 8.6.4: one SoundfieldGroup + 8 channels, as in the Sound MXF.
  REQUIRE(c.metadata.mca.size() == 9);
  REQUIRE(x.count(meta + "/mca:MCASubDescriptors/r0:SoundfieldGroupLabelSubDescriptor") == 1);
  REQUIRE(x.count(meta + "/mca:MCASubDescriptors/r0:AudioChannelLabelSubDescriptor") == 8);
  REQUIRE(x.str(meta + "//r0:SoundfieldGroupLabelSubDescriptor/r1:MCATagSymbol") == "sg51");
  const auto ids = x.strs(meta + "//r1:InstanceID");
  std::set<std::string> expected;
  for (const auto& m : c.metadata.mca) expected.insert(m.instance_id.urn());
  REQUIRE(std::set<std::string>(ids.begin(), ids.end()) == expected);
  for (const auto& d : x.strs(meta + "//r1:MCALabelDictionaryID")) REQUIRE(d.rfind("urn:smpte:ul:060e2b34.", 0) == 0);
}

TEST_CASE("CPL: the 429-16 metadata is really validated, not skipped", "[package][cpl]") {
  if (!have_schemas()) {
    WARN("schemas/ incomplete: run tools/fetch_schemas.py");
    return;
  }
  std::string xml = write_cpl(sample_cpl(false));
  const auto pos = xml.find("meta:MainSoundSampleRate>");
  REQUIRE(pos != std::string::npos);
  xml.replace(xml.find("<meta:MainSoundSampleRate>"), 26, "<meta:MainSoundRate>");
  xml.replace(xml.find("</meta:MainSoundSampleRate>"), 27, "</meta:MainSoundRate>");
  REQUIRE_FALSE(schema_findings(xml, "cpl-validation.xsd").empty());
}

TEST_CASE("CPL: rule checks", "[package][cpl]") {
  SECTION("subtitles on some reels only") {
    Cpl c = sample_cpl(true);
    c.reels[1].subtitle.reset();
    REQUIRE(has_rule(check_cpl(c), "CPL-SUBTITLE-REELS"));
    REQUIRE_THROWS_AS(write_cpl(c), Error);
  }
  SECTION("track durations differ") {
    Cpl c = sample_cpl(false);
    c.reels[0].sound.duration = 47;
    REQUIRE(has_rule(check_cpl(c), "CPL-REEL-DURATION"));
  }
  SECTION("missing hash") {
    Cpl c = sample_cpl(false);
    c.reels[1].picture.hash.clear();
    REQUIRE(has_rule(check_cpl(c), "CPL-HASH"));
  }
  SECTION("feature without FFEC/FFMC; a trailer does not need them") {
    Cpl c = sample_cpl(false);
    for (auto& r : c.reels) r.markers.clear();
    add_ffoc_lfoc(c.reels);
    REQUIRE(has_errors(check_cpl(c)));
    REQUIRE(has_rule(check_cpl(c), "CPL-MARKERS"));
    c.kind = ContentKind::Trailer;
    REQUIRE_FALSE(has_errors(check_cpl(c)));
  }
  SECTION("marker labels outside ST 429-7 Table 4, unless another scope is given") {
    Cpl c = sample_cpl(false);
    REQUIRE_FALSE(has_errors(check_cpl(c)));
    c.reels[0].markers.emplace_back("FFXX", 3);
    REQUIRE(has_rule(check_cpl(c), "CPL-MARKERS"));
    c.reels[0].markers.back().scope = kStandardMarkerScope;
    REQUIRE(has_rule(check_cpl(c), "CPL-MARKERS"));
    c.reels[0].markers.back().scope = "urn:example:custom-markers";
    REQUIRE_FALSE(has_errors(check_cpl(c)));
    for (const char* l : {"FFOC", "LFOC", "FFTC", "LFTC", "FFOI", "LFOI", "FFEC", "LFEC", "FFOB", "LFOB", "FFMC", "LFMC"}) {
      REQUIRE(is_standard_marker_label(l));
    }
    REQUIRE_FALSE(is_standard_marker_label("ffoc"));
    REQUIRE_FALSE(is_standard_marker_label("FFHS"));
  }
  SECTION("subtitle entry point") {
    Cpl c = sample_cpl(true);
    c.reels[0].subtitle->intrinsic_duration = 49;
    c.reels[0].subtitle->entry_point = 1;
    REQUIRE(has_rule(check_cpl(c), "CPL-SUBTITLE-ENTRY-POINT"));
  }
  SECTION("active area larger than stored area, odd sizes") {
    Cpl c = sample_cpl(false);
    c.metadata.active_width = 2048;
    REQUIRE(has_rule(check_cpl(c), "CPL-METADATA"));
    c.metadata.active_width = 1997;
    REQUIRE(has_rule(check_cpl(c), "CPL-METADATA"));
  }
  SECTION("MainSubtitleLanguageList must start with the subtitle language") {
    Cpl c = sample_cpl(true);
    c.metadata.subtitle_languages = {"fr"};
    REQUIRE(has_rule(check_cpl(c), "CPL-LANGUAGE"));
    c.metadata.subtitle_languages.clear();
    REQUIRE(has_rule(check_cpl(c), "CPL-METADATA"));
  }
  SECTION("ReleaseTerritory and MCA") {
    Cpl c = sample_cpl(false);
    c.metadata.release_territory = "USA";
    REQUIRE(has_rule(check_cpl(c), "CPL-METADATA"));
    c.metadata.release_territory = "001";
    c.metadata.mca.clear();
    REQUIRE(has_rule(check_cpl(c), "CPL-METADATA"));
  }
  SECTION("AnnotationText different from the title is only a warning") {
    Cpl c = sample_cpl(false);
    c.annotation_text = "something else";
    const auto f = check_cpl(c);
    REQUIRE(has_rule(f, "CPL-ANNOTATION"));
    REQUIRE_FALSE(has_errors(f));
  }
  SECTION("ST 429-16 content kinds carry their scope") {
    Cpl c = sample_cpl(false);
    c.kind = ContentKind::Clip;
    const std::string xml = write_cpl(c);
    Xml x(xml);
    REQUIRE(x.str("//c:ContentKind") == "clip");
    REQUIRE(x.str("//c:ContentKind/@scope") == "http://www.smpte-ra.org/schemas/429-16/2014/CPL-Metadata#scope/content-kind");
    require_valid(xml, "cpl-validation.xsd");
  }
}

TEST_CASE("markers: composition frames to reel offsets", "[package][cpl]") {
  const auto m = place_markers({48, 24, 48}, {{"FFEC", 0}, {"FFMC", 71}, {"LFMC", 72}});
  REQUIRE(m[0].size() == 1);
  REQUIRE(m[0][0].offset == 0);
  REQUIRE(m[1][0].label == "FFMC");
  REQUIRE(m[1][0].offset == 23);
  REQUIRE(m[2][0].offset == 0);
  REQUIRE_THROWS_AS(place_markers({48}, {{"LFMC", 48}}), Error);
  REQUIRE_THROWS_AS(place_markers({48}, {{"FFEC", -1}}), Error);
}

// --- PKL / ASSETMAP / VOLINDEX ------------------------------------------------------

TEST_CASE("PKL and ASSETMAP pass their schemas", "[package][pkl][assetmap]") {
  Pkl p;
  p.id = UUID::generate();
  p.annotation_text = "BETTERLIFE_FTR";
  p.issue_date = "2026-12-03T10:00:00+00:00";
  p.issuer = "ISU";
  p.creator = "dcpmaker";
  const UUID cpl = UUID::generate(), mxf = UUID::generate();
  p.assets.push_back({cpl, "BETTERLIFE_FTR", sha1_base64(std::string_view("cpl")), 1234, "text/xml", "CPL_x.xml"});
  p.assets.push_back({mxf, "", sha1_base64(std::string_view("mxf")), 99999999999ull, "application/mxf", "j2c_x.mxf"});
  const std::string pkl = write_pkl(p);
  require_valid(pkl, "SMPTE-429-8-2006-PKL.xsd");
  Xml px(pkl);
  REQUIRE(px.str("//p:Asset[2]/p:Size") == "99999999999");
  REQUIRE(px.str("//p:Asset[1]/p:Type") == "text/xml");

  AssetMap am;
  am.id = UUID::generate();
  am.creator = "dcpmaker";
  am.issuer = "ISU";
  am.issue_date = p.issue_date;
  am.assets.push_back({p.id, "PKL_x.xml", 500, true});
  am.assets.push_back({cpl, "CPL_x.xml", 1234, false});
  am.assets.push_back({mxf, "reel1/j2c_x.mxf", 99999999999ull, false});
  const std::string xml = write_assetmap(am);
  require_valid(xml, "SMPTE-429-9-2007-AM.xsd");
  Xml ax(xml);
  REQUIRE(ax.str("//a:Asset[1]/a:PackingList") == "true");
  REQUIRE(ax.count("//a:Asset[2]/a:PackingList") == 0);
  REQUIRE(ax.str("//a:Asset[3]//a:Path") == "reel1/j2c_x.mxf");
  REQUIRE(ax.str("//a:Asset[3]//a:Length") == "99999999999");
  REQUIRE(ax.str("/a:AssetMap/a:VolumeCount") == "1");

  SECTION("duplicate (case-insensitive) or illegal paths throw") {
    AssetMap bad = am;
    bad.assets[1].path = "pkl_X.xml";
    REQUIRE_THROWS_AS(write_assetmap(bad), Error);
    bad = am;
    bad.assets[2].path = "reel 1/j2c.mxf";
    REQUIRE_THROWS_AS(write_assetmap(bad), Error);
  }
  SECTION("PKL needs AnnotationText") {
    Pkl bad = p;
    bad.annotation_text.clear();
    REQUIRE_THROWS_AS(write_pkl(bad), Error);
  }
}

TEST_CASE("ST 429-9 Annex A.2 path rules", "[package][assetmap]") {
  REQUIRE(is_valid_asset_path("j2c_0a1b.mxf"));
  REQUIRE(is_valid_asset_path("a/b/c.mxf"));
  REQUIRE_FALSE(is_valid_asset_path(""));
  REQUIRE_FALSE(is_valid_asset_path("/abs.mxf"));
  REQUIRE_FALSE(is_valid_asset_path("a//b"));
  REQUIRE_FALSE(is_valid_asset_path("../up.mxf"));
  REQUIRE_FALSE(is_valid_asset_path("a/./b"));
  REQUIRE_FALSE(is_valid_asset_path("space here.mxf"));
  REQUIRE_FALSE(is_valid_asset_path("中文.mxf"));
  REQUIRE_FALSE(is_valid_asset_path(std::string(101, 'a')));
  REQUIRE(is_valid_asset_path("a/b/c/d/e/f/g/h/i/j"));
  REQUIRE_FALSE(is_valid_asset_path("a/b/c/d/e/f/g/h/i/j/k"));
}

TEST_CASE("VOLINDEX", "[package][assetmap]") {
  Xml x(write_volindex());
  REQUIRE(x.str("/a:VolumeIndex/a:Index") == "1");
}

// --- MXF ------------------------------------------------------------------------

TEST_CASE("MCA expressions and MainSoundConfiguration", "[package][mxf]") {
  REQUIRE(mca_expression(map_51_hi_vi()) == "51(L,R,C,LFE,Ls,Rs),HI,VIN,-,-,-,-,-,-,-,-");
  REQUIRE(mca_expression(map_71()) == "71(L,R,C,LFE,Lss,Rss),-,-,-,-,(Lrs,Rrs),-,-,-,-");
  REQUIRE(main_sound_configuration(map_71()) == "71/L,R,C,LFE,Lss,Rss,-,-,-,-,Lrs,Rrs,-,-,-,-");
}

TEST_CASE("Sound MXF: Configuration 4 with MCA labels, 7.1 in one soundfield group", "[package][mxf]") {
  fs::create_directories(kOut);
  const fs::path p = kOut / "sound71.mxf";
  const TrackFile t = write_sound(p, map_71(), 24);
  const MxfInfo i = read_mxf(p);
  REQUIRE(i.kind == MxfInfo::Kind::Sound);
  REQUIRE(i.smpte_labels);
  REQUIRE(i.asset_id == t.asset_id);
  REQUIRE(i.duration == 24);
  REQUIRE(i.channels == 16);
  REQUIRE(i.bits == 24);
  REQUIRE(i.sample_rate == Rational(48000, 1));
  REQUIRE(i.channel_config_4);
  REQUIRE_FALSE(i.has_group_of_soundfield_groups);
  int groups = 0;
  UUID group_link;
  std::set<std::uint32_t> channel_ids;
  for (const auto& m : i.mca) {
    if (m.kind == McaDescriptor::Kind::SoundfieldGroup) {
      ++groups;
      group_link = m.link_id;
      REQUIRE(m.tag_symbol == "sg71");
    } else {
      REQUIRE(m.channel_id);
      channel_ids.insert(*m.channel_id);
      REQUIRE(m.spoken_language == "en");
    }
  }
  REQUIRE(groups == 1);
  REQUIRE(channel_ids == std::set<std::uint32_t>{1, 2, 3, 4, 5, 6, 11, 12});
  for (const auto& m : i.mca) {
    if (m.kind == McaDescriptor::Kind::AudioChannel) {
      REQUIRE(m.soundfield_group_link_id);
      REQUIRE(*m.soundfield_group_link_id == group_link);
    }
  }
  fs::remove(p);
}

TEST_CASE("Sound MXF rejects wrong edit unit sizes", "[package][mxf]") {
  fs::create_directories(kOut);
  SoundMxfWriter w(kOut / "bad.mxf", Rational(24, 1), map_51_hi_vi(), "en");
  std::vector<std::uint8_t> tiny(100);
  REQUIRE_THROWS_AS(w.write(tiny), Error);
  REQUIRE_THROWS_AS(SoundMxfWriter(kOut / "bad2.mxf", Rational(24, 1), map_51_hi_vi(), ""), Error);
}

// --- end to end -----------------------------------------------------------------------

namespace {

struct E2E {
  fs::path dir;
  PackageInfo info;
  DcpResult result;
  std::vector<ReelTracks> reels;
  UUID font_id;
  std::vector<UUID> doc_ids;
  std::vector<std::string> dcst;
  std::string title;
};

// Reels of 144 and 48 frames: flat 2K picture, 5.1 + HI + VI-N, an English
// subtitle at 4.5 s on reel 1 (Bv2.1 recommends nothing before 4 s) and an
// RP 428-22 empty document on reel 2. Left on disk in
// <build>/tests/dcp_out/e2e for ClairMeta / asdcp-info.
const E2E& e2e() {
  static const E2E e = [] {
    E2E e;
    e.dir = kOut / "e2e";
    fs::remove_all(e.dir);
    fs::create_directories(e.dir);
    const Rational rate(24, 1);
    const std::int64_t kReel[2] = {144, 48};

    IsdcfName n;
    n.title = "BETTERLIFE";
    n.content_type = "FTR";
    n.version = 1;
    n.audio_language = "EN";
    n.subtitle_language = "EN";
    n.territory = "US";
    isdcf_audio_from_map(n, map_51_hi_vi());
    n.studio = "ISU";
    n.date = "20261203";
    n.facility = "ISU";
    e.title = isdcf_name(n);

    ImageXYZ12 img(1998, 1080);
    for (int y = 0; y < 1080; ++y)
      for (int x = 0; x < 1998; ++x) {
        const auto i = static_cast<std::size_t>(y) * 1998 + static_cast<std::size_t>(x);
        img.x[i] = static_cast<std::uint16_t>(1000 + x);
        img.y[i] = static_cast<std::uint16_t>(1000 + y);
        img.z[i] = 1800;
      }
    const auto frame = j2k::make_openjpeg_encoder()->encode(img, {}).data;

    e.font_id = UUID::generate();
    const auto font = read_bytes(kFonts + "/dcp_test_cjk.ttf");
    const std::string issue = sub::issue_date_now();  // a fixed date can lie in the future

    for (int r = 0; r < 2; ++r) {
      ReelTracks rt;
      PictureMxfWriter pw(e.dir / "tmp_j2c.mxf", rate);
      for (std::int64_t f = 0; f < kReel[r]; ++f) pw.write(frame);
      rt.picture = place(pw.finalize(), e.dir, "j2c");
      rt.sound = place(write_sound(e.dir / "tmp_pcm.mxf", map_51_hi_vi(), kReel[r]), e.dir, "pcm");

      std::string xml;
      const UUID doc_id = UUID::generate();
      if (r == 0) {
        sub::ReelDocument d;
        d.id = doc_id;
        d.content_title = e.title;
        d.issue_date = issue;
        d.reel_number = 1;
        d.language = "en";
        d.edit_rate = rate;
        d.font_uuid = e.font_id;
        sub::Cue c;
        c.in = 108;
        c.out = 140;
        c.lines.push_back(sub::Line{{sub::Run{"Hello, DCP"}}});
        d.cues.push_back(c);
        xml = sub::write_dcst(d);
      } else {
        sub::EmptyReelDocument d;
        d.id = doc_id;
        d.content_title = e.title;
        d.issue_date = issue;
        d.reel_number = 2;
        d.language = "en";
        d.edit_rate = rate;
        d.font_uuid = e.font_id;
        d.reel_duration = kReel[r];
        xml = sub::write_empty_dcst(d);
      }
      rt.subtitle = place(write_timed_text_mxf(e.dir / "tmp_sub.mxf", xml, doc_id, {{e.font_id, font, true}}, rate, kReel[r]),
                          e.dir, "sub");
      rt.subtitle_language = "en";
      e.doc_ids.push_back(doc_id);
      e.dcst.push_back(xml);
      e.reels.push_back(rt);
    }

    PackageInfo info;
    info.content_title = e.title;
    info.full_title = "Better Life";
    info.issue_date = issue;
    info.channel_map = map_51_hi_vi();
    info.sound_language = "en";
    info.release_territory = "US";
    info.markers = {{"FFEC", 12}, {"FFMC", 186}};
    sec::ChainOptions co;
    co.organization = "dcpmaker.test";
    co.organizational_unit = "tests";
    const sec::GeneratedChain chain = sec::generate_chain(co);
    e.info = info;
    e.result = write_dcp(e.dir, info, e.reels, &chain.signer);
    return e;
  }();
  return e;
}

}  // namespace

TEST_CASE("end to end: track files read back as Bv2.1 requires", "[package][e2e]") {
  const E2E& e = e2e();
  const std::int64_t durations[2] = {144, 48};
  for (std::size_t r = 0; r < 2; ++r) {
    const std::int64_t d = durations[r];
    const MxfInfo pic = read_mxf(e.reels[r].picture.path);
    REQUIRE(pic.kind == MxfInfo::Kind::Picture);
    REQUIRE(pic.smpte_labels);
    REQUIRE(pic.width == 1998);
    REQUIRE(pic.height == 1080);
    REQUIRE(pic.duration == d);
    REQUIRE(pic.edit_rate == Rational(24, 1));

    const MxfInfo snd = read_mxf(e.reels[r].sound.path);
    REQUIRE(snd.channels == 16);
    REQUIRE(snd.channel_config_4);
    REQUIRE(snd.mca.size() == 9);
    REQUIRE_FALSE(snd.has_group_of_soundfield_groups);
    REQUIRE(snd.duration == d);

    const MxfInfo tt = read_mxf(e.reels[r].subtitle->path);
    REQUIRE(tt.kind == MxfInfo::Kind::TimedText);
    REQUIRE(tt.smpte_labels);
    REQUIRE(tt.resource_id == e.doc_ids[r]);      // RDD 52 10.4.1
    REQUIRE(tt.asset_id != tt.resource_id);       // RDD 52 10.4.2
    REQUIRE(tt.duration == d);                    // RDD 52 10.4.3
    REQUIRE(tt.namespace_name == "http://www.smpte-ra.org/schemas/428-7/2010/DCST");
    REQUIRE(tt.resources == std::vector<UUID>{e.font_id});
    REQUIRE(read_timed_text_xml(e.reels[r].subtitle->path) == e.dcst[r]);
  }
}

TEST_CASE("end to end: CPL, PKL, ASSETMAP describe the files on disk", "[package][e2e]") {
  const E2E& e = e2e();
  for (const auto& f : e.result.findings) UNSCOPED_INFO(f.rule << ": " << f.message);
  REQUIRE_FALSE(has_errors(e.result.findings));
  REQUIRE(e.result.findings.empty());

  const std::string cpl = read_text(e.result.cpl_path);
  const std::string pkl = read_text(e.result.pkl_path);
  const std::string am = read_text(e.result.assetmap_path);
  require_valid(cpl, "cpl-validation.xsd");
  require_valid(pkl, "SMPTE-429-8-2006-PKL.xsd");
  require_valid(am, "SMPTE-429-9-2007-AM.xsd");
  REQUIRE(e.result.cpl_path.filename() == "CPL_" + e.result.cpl_id.str() + ".xml");
  REQUIRE(fs::exists(e.dir / "VOLINDEX.xml"));

  Xml c(cpl);
  REQUIRE(c.str("//c:ContentTitleText") == e.title);
  REQUIRE(c.str("//m:FullContentTitleText") == "Better Life");
  REQUIRE(c.str("//m:MainSubtitleLanguageList") == "en");
  for (std::size_t r = 0; r < 2; ++r) {
    const std::string reel = "//c:Reel[" + std::to_string(r + 1) + "]";
    const ReelTracks& rt = e.reels[r];
    REQUIRE(c.str(reel + "//c:MainPicture/c:Id") == rt.picture.asset_id.urn());
    REQUIRE(c.str(reel + "//c:MainPicture/c:Hash") == sha1_base64_file(rt.picture.path));
    REQUIRE(c.str(reel + "//c:MainSound/c:Hash") == sha1_base64_file(rt.sound.path));
    REQUIRE(c.str(reel + "//c:MainSound/c:Language") == "en");
    REQUIRE(c.str(reel + "//c:MainSubtitle/c:Id") == rt.subtitle->asset_id.urn());
    REQUIRE(c.str(reel + "//c:MainSubtitle/c:Hash") == sha1_base64_file(rt.subtitle->path));
  }
  REQUIRE(c.str("//c:Reel[1]//c:Marker[c:Label='FFOC']/c:Offset") == "1");
  REQUIRE(c.str("//c:Reel[1]//c:Marker[c:Label='FFEC']/c:Offset") == "12");
  REQUIRE(c.str("//c:Reel[2]//c:Marker[c:Label='FFMC']/c:Offset") == "42");
  REQUIRE(c.str("//c:Reel[2]//c:Marker[c:Label='LFOC']/c:Offset") == "47");
  REQUIRE(c.str("//m:CompositionMetadataAsset/c:IntrinsicDuration") == "144");  // first reel only
  // The CPL's MCA sub-descriptors are the first reel's Sound MXF's.
  const MxfInfo snd = read_mxf(e.reels[0].sound.path);
  std::set<std::string> mxf_ids;
  for (const auto& m : snd.mca) mxf_ids.insert(m.instance_id.urn());
  const auto cpl_ids = c.strs("//mca:MCASubDescriptors//r1:InstanceID");
  REQUIRE(std::set<std::string>(cpl_ids.begin(), cpl_ids.end()) == mxf_ids);

  // Both documents are signed (ST 429-7 6.13, ST 429-8) and verify.
  for (const std::string* doc : {&cpl, &pkl}) {
    const sec::SignatureReport sr = sec::verify_document_signature(*doc);
    for (const auto& f : sr.findings) UNSCOPED_INFO(f.rule << ": " << f.message);
    REQUIRE(sr.is_signed);
    REQUIRE(sr.findings.empty());
    REQUIRE(sr.chain.size() == 3);
  }

  Xml p(pkl);
  REQUIRE(p.str("/p:PackingList/p:AnnotationText") == e.title);  // RDD 52 9.1
  REQUIRE(p.count("//p:Asset") == 7);                               // CPL + 6 MXF
  const std::string cpl_asset = "//p:Asset[p:Id='" + e.result.cpl_id.urn() + "']";
  REQUIRE(p.str(cpl_asset + "/p:Hash") == sha1_base64_file(e.result.cpl_path));
  REQUIRE(p.str(cpl_asset + "/p:Size") == std::to_string(fs::file_size(e.result.cpl_path)));
  REQUIRE(p.str(cpl_asset + "/p:Type") == "text/xml");
  for (const auto& rt : e.reels) {
    for (const TrackFile* t : {&rt.picture, &rt.sound, &*rt.subtitle}) {
      const std::string a = "//p:Asset[p:Id='" + t->asset_id.urn() + "']";
      REQUIRE(p.str(a + "/p:Hash") == sha1_base64_file(t->path));
      REQUIRE(p.str(a + "/p:Size") == std::to_string(fs::file_size(t->path)));
      REQUIRE(p.str(a + "/p:Type") == "application/mxf");
    }
  }

  Xml a(am);
  REQUIRE(a.count("//a:Asset") == 8);  // PKL + CPL + 6 MXF
  REQUIRE(a.str("//a:Asset[a:Id='" + e.result.pkl_id.urn() + "']/a:PackingList") == "true");
  const auto paths = a.strs("//a:Chunk/a:Path");
  const auto lengths = a.strs("//a:Chunk/a:Length");
  REQUIRE(paths.size() == 8);
  for (std::size_t i = 0; i < paths.size(); ++i) {
    REQUIRE(fs::exists(e.dir / paths[i]));
    REQUIRE(lengths[i] == std::to_string(fs::file_size(e.dir / paths[i])));
  }
}

TEST_CASE("end to end: write_dcp refuses track files that do not match", "[package][e2e]") {
  const E2E& e = e2e();
  PackageInfo info;
  info.content_title = e.title;
  info.channel_map = map_51_hi_vi();
  info.markers = {{"FFEC", 0}, {"FFMC", 1}};
  const fs::path scratch = kOut / "e2e_bad";
  fs::remove_all(scratch);
  fs::create_directories(scratch);

  SECTION("duration differs from the file") {
    auto reels = e.reels;
    reels[0].picture.duration = 47;
    REQUIRE_THROWS_AS(write_dcp(e.dir, info, reels), Error);
  }
  SECTION("picture and sound swapped") {
    auto reels = e.reels;
    std::swap(reels[0].picture, reels[0].sound);
    REQUIRE_THROWS_AS(write_dcp(e.dir, info, reels), Error);
  }
  SECTION("track file outside the DCP folder") {
    REQUIRE_THROWS_AS(write_dcp(scratch, info, e.reels), Error);
  }
  SECTION("stored area differs from the picture") {
    PackageInfo scope = info;
    scope.stored_width = 2048;
    scope.stored_height = 858;
    scope.active_width = 2048;
    scope.active_height = 858;
    REQUIRE_THROWS_AS(write_dcp(e.dir, scope, e.reels), Error);
  }
  // Nothing was written by the failed calls.
  int cpls = 0;
  for (const auto& f : fs::directory_iterator(e.dir)) cpls += f.path().filename().string().rfind("CPL_", 0) == 0;
  REQUIRE(cpls == 1);
}

// --- verifier ------------------------------------------------------------------

namespace {

verify::Options verify_options() {
  verify::Options o;
  o.schema_dir = kSchemas;
  return o;
}

void show(const verify::Report& r) {
  for (const auto& f : r.findings) UNSCOPED_INFO(level_name(f.level) << " " << f.rule << ": " << f.message << " [" << f.location << "]");
}

fs::path copy_of_e2e(const std::string& name) {
  const fs::path d = kOut / name;
  fs::remove_all(d);
  fs::copy(e2e().dir, d, fs::copy_options::recursive);
  return d;
}

void edit_file(const fs::path& p, const std::function<void(std::string&)>& fn) {
  std::string s = read_text(p);
  fn(s);
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << s;
}

}  // namespace

TEST_CASE("verifier: the end-to-end DCP passes", "[verify][e2e]") {
  const verify::Report r = verify::verify_dcp(e2e().dir, verify_options());
  show(r);
  REQUIRE(r.ok());
  if (have_schemas()) REQUIRE(r.count(Level::Warning) == 0);
  REQUIRE(r.cpls.size() == 1);
  REQUIRE(r.cpls[0].is_signed);
  REQUIRE_FALSE(r.cpls[0].encrypted);
  REQUIRE(r.cpls[0].reels == 2);
  REQUIRE(r.cpls[0].duration == 192);
  REQUIRE(r.cpls[0].width == 1998);
  const std::string json = verify::to_json(r);
  REQUIRE(json.find("\"ok\": true") != std::string::npos);
  REQUIRE(json.find("\"signed\": true") != std::string::npos);
  const std::string html = verify::to_html(r);
  REQUIRE(html.rfind("<!DOCTYPE html>", 0) == 0);
  REQUIRE(html.find("No errors") != std::string::npos);
}

TEST_CASE("verifier: damaged packages are reported", "[verify][e2e]") {
  const E2E& e = e2e();
  const auto rel = [&](const fs::path& p) { return fs::relative(p, e.dir); };

  SECTION("a changed byte in a track file") {
    const fs::path d = copy_of_e2e("verify_hash");
    const fs::path pic = d / rel(e.reels[0].picture.path);
    edit_file(pic, [](std::string& s) { s[s.size() / 2] = static_cast<char>(s[s.size() / 2] ^ 0x5A); });
    const auto r = verify::verify_dcp(d, verify_options());
    show(r);
    REQUIRE(has_rule(r.findings, "PKL-HASH"));
    REQUIRE(has_rule(r.findings, "CPL-HASH-FILE"));
    REQUIRE_FALSE(r.ok());
  }
  SECTION("a missing track file") {
    const fs::path d = copy_of_e2e("verify_missing");
    fs::remove(d / rel(e.reels[1].subtitle->path));
    const auto r = verify::verify_dcp(d, verify_options());
    show(r);
    REQUIRE(has_rule(r.findings, "AM-MISSING"));
    REQUIRE(has_rule(r.findings, "CPL-ASSET-MISSING"));
  }
  SECTION("the CPL edited after signing") {
    const fs::path d = copy_of_e2e("verify_cpl_edit");
    edit_file(d / e.result.cpl_path.filename(), [](std::string& s) {
      const auto at = s.find("<ContentTitleText>BETTERLIFE");
      REQUIRE(at != std::string::npos);
      s[at + std::string("<ContentTitleText>BETTERLIF").size()] = 'F';  // same length: ASSETMAP Length still matches
    });
    const auto r = verify::verify_dcp(d, verify_options());
    show(r);
    REQUIRE(has_rule(r.findings, "SIG-DIGEST"));      // signature no longer matches
    REQUIRE(has_rule(r.findings, "PKL-HASH"));        // PKL hash of the CPL
    REQUIRE(has_rule(r.findings, "PKL-ANNOTATION"));  // RDD 52 9.1
    REQUIRE_FALSE(has_rule(r.findings, "AM-LENGTH"));
  }
  SECTION("a wrong ASSETMAP length and a stray file") {
    const fs::path d = copy_of_e2e("verify_am");
    const std::string size = std::to_string(fs::file_size(e.result.cpl_path));
    edit_file(d / "ASSETMAP.xml", [&](std::string& s) {
      const auto at = s.find("<Length>" + size + "</Length>");
      REQUIRE(at != std::string::npos);
      s.replace(at, size.size() + 8, "<Length>" + std::to_string(std::stoll(size) + 1));
    });
    { std::ofstream(d / "notes.txt") << "x"; }
    const auto r = verify::verify_dcp(d, verify_options());
    show(r);
    REQUIRE(has_rule(r.findings, "AM-LENGTH"));
    REQUIRE(has_rule(r.findings, "DCP-EXTRA-FILE"));
  }
  SECTION("an Interop ASSETMAP name") {
    const fs::path d = copy_of_e2e("verify_interop");
    fs::rename(d / "ASSETMAP.xml", d / "ASSETMAP");
    const auto r = verify::verify_dcp(d, verify_options());
    REQUIRE(has_rule(r.findings, "DCP-INTEROP"));
    REQUIRE_FALSE(r.ok());
  }
}

TEST_CASE("verifier: unsigned package with sound in an unused channel", "[verify][e2e]") {
  const E2E& e = e2e();
  const fs::path d = kOut / "verify_unsigned";
  fs::remove_all(d);
  fs::create_directories(d);
  std::vector<ReelTracks> reels = e.reels;
  for (auto& rt : reels) {
    for (TrackFile* t : {&rt.picture, &*rt.subtitle}) {
      const fs::path to = d / t->path.filename();
      fs::copy_file(t->path, to);
      t->path = to;
    }
    // Configuration 4 sound with one non-zero sample in channel 16 (RDD 52 10.3.1: must be silent).
    SoundMxfWriter w(d / "tmp_pcm.mxf", Rational(24, 1), map_51_hi_vi(), "en");
    std::vector<audio::Stream> streams{tone_stream(8, rt.picture.duration * 2000)};
    audio::render_sound_track(streams, map_51_hi_vi(), Rational(24, 1), rt.picture.duration,
                              [&](std::int64_t i, std::span<const std::uint8_t> p) {
                                std::vector<std::uint8_t> v(p.begin(), p.end());
                                if (i == 3) v[15 * 3 + 2] = 0x01;  // sample 0, channel 16, most significant byte
                                w.write(v);
                              });
    rt.sound = place(w.finalize(), d, "pcm");
  }
  write_dcp(d, e.info, reels, nullptr);
  const auto r = verify::verify_dcp(d, verify_options());
  show(r);
  REQUIRE(has_rule(r.findings, "SIG-MISSING"));
  REQUIRE(has_rule(r.findings, "SND-SILENCE"));
  REQUIRE_FALSE(r.cpls.at(0).is_signed);
  for (const auto& f : r.findings) {
    if (f.rule == "SIG-MISSING") REQUIRE(f.level == Level::Warning);  // nothing is encrypted
  }
}
