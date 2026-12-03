#include <catch2/catch_test_macros.hpp>

#include <libxml/parser.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>

#include "dcp/core/error.hpp"
#include "dcp/subtitle/dcst.hpp"
#include "dcp/subtitle/font.hpp"
#include "dcp/subtitle/srt.hpp"
#include "dcp/subtitle/text.hpp"
#include "dcp/subtitle/validate.hpp"
#include "dcp/xml/schema.hpp"

using namespace dcp::sub;
using dcp::Level;
using dcp::Rational;
using dcp::UUID;

namespace {

const std::string kFonts = DCP_TEST_FONT_DIR;
const std::string kXsd = std::string(DCP_SCHEMA_DIR) + "/DCDMSubtitle-2010.xsd";

bool have_schema() { return std::filesystem::exists(kXsd); }

Line plain_line(const std::string& s) { return Line{{Run{s}}}; }

Cue cue(std::int64_t in, std::int64_t out, std::vector<std::string> lines, int idx = 0) {
  Cue c;
  c.in = in;
  c.out = out;
  c.source_index = idx;
  for (auto& l : lines) c.lines.push_back(plain_line(l));
  return c;
}

const UUID kDocId = *UUID::parse("fbf6e056-0a6e-4dd8-8003-0a914481ed87");
const UUID kFontId = *UUID::parse("3dec6dc0-39d0-498d-97d0-928d2eb78391");

ReelDocument doc_with(std::vector<Cue> cues) {
  ReelDocument d;
  d.id = kDocId;
  d.content_title = "Test Feature";
  d.issue_date = "2026-12-03T10:00:00+00:00";
  d.reel_number = 1;
  d.language = "zh-Hant-TW";
  d.edit_rate = Rational(24, 1);
  d.font_uuid = kFontId;
  d.cues = std::move(cues);
  return d;
}

// Minimal XPath access to a generated document (namespace prefix "d").
class Xml {
 public:
  explicit Xml(const std::string& text)
      : doc_(xmlReadMemory(text.data(), static_cast<int>(text.size()), "t.xml", nullptr, XML_PARSE_NONET), xmlFreeDoc),
        ctx_(nullptr, xmlXPathFreeContext) {
    REQUIRE(doc_);
    ctx_.reset(xmlXPathNewContext(doc_.get()));
    xmlXPathRegisterNs(ctx_.get(), BAD_CAST "d", BAD_CAST kDcstNamespace);
  }
  std::vector<xmlNodePtr> nodes(const std::string& path) {
    std::vector<xmlNodePtr> out;
    xmlXPathObjectPtr r = xmlXPathEvalExpression(BAD_CAST path.c_str(), ctx_.get());
    REQUIRE(r);
    if (r->nodesetval) {
      for (int i = 0; i < r->nodesetval->nodeNr; ++i) out.push_back(r->nodesetval->nodeTab[i]);
    }
    xmlXPathFreeObject(r);
    return out;
  }
  std::string str(const std::string& path) {
    xmlXPathObjectPtr r = xmlXPathEvalExpression(BAD_CAST("string(" + path + ")").c_str(), ctx_.get());
    REQUIRE(r);
    std::string s = r->stringval ? reinterpret_cast<const char*>(r->stringval) : "";
    xmlXPathFreeObject(r);
    return s;
  }
  static int attribute_count(xmlNodePtr n) {
    int k = 0;
    for (xmlAttrPtr a = n->properties; a; a = a->next) ++k;
    return k;
  }

 private:
  std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc_;
  std::unique_ptr<xmlXPathContext, decltype(&xmlXPathFreeContext)> ctx_;
};

void require_schema_valid(const std::string& xml) {
  if (!have_schema()) {
    WARN("schemas/DCDMSubtitle-2010.xsd missing: run tools/fetch_schemas.py; XSD check skipped");
    return;
  }
  const auto f = dcp::xml::validate_against_xsd(xml, kXsd);
  for (const auto& x : f) UNSCOPED_INFO(x.rule << ": " << x.message);
  REQUIRE(f.empty());
}

}  // namespace

// --- text helpers ----------------------------------------------------------------

TEST_CASE("UTF-8 decoding is strict", "[subtitle][text]") {
  REQUIRE(decode_utf8("A\xE4\xBD\xA0")->size() == 2);                 // "A你"
  REQUIRE(decode_utf8("\xF0\x9F\x98\x80")->front() == U'\U0001F600');  // 4-byte
  std::size_t at = 99;
  REQUIRE_FALSE(decode_utf8("ab\xC0\x80", &at));  // overlong NUL
  REQUIRE(at == 2);
  REQUIRE_FALSE(decode_utf8("\xED\xA0\x80"));     // surrogate
  REQUIRE_FALSE(decode_utf8("\xE4\xBD"));         // truncated
  REQUIRE_FALSE(decode_utf8("\xA4\xA4\xA4\xE5")); // Big5 "中文"
  REQUIRE(encode_utf8(U"A你\U0001F600") == "A\xE4\xBD\xA0\xF0\x9F\x98\x80");
}

TEST_CASE("UTF-16 with BOM converts, surrogate pairs included", "[subtitle][text]") {
  const std::string le("\xFF\xFE" "A\0" "\x60\x4F" "\x3D\xD8\x00\xDE", 10);  // A 你 U+1F600
  REQUIRE(utf16_with_bom_to_utf8(le) == std::optional<std::string>("A\xE4\xBD\xA0\xF0\x9F\x98\x80"));
  const std::string be("\xFE\xFF" "\0A" "\x4F\x60", 6);
  REQUIRE(utf16_with_bom_to_utf8(be) == std::optional<std::string>("A\xE4\xBD\xA0"));
  REQUIRE_FALSE(utf16_with_bom_to_utf8("plain"));
  REQUIRE_FALSE(utf16_with_bom_to_utf8(std::string("\xFF\xFE\x00\xDC", 4)));  // lone low surrogate
}

TEST_CASE("visible length counts CJK as one and skips combining marks", "[subtitle][text]") {
  REQUIRE(visible_length(U"你好，世界") == 5);
  REQUIRE(visible_length(U"été") == 3);
  REQUIRE(visible_length(U"a‍b") == 2);
}

// --- SRT ---------------------------------------------------------------------------

TEST_CASE("SRT: BOM, CRLF, timings and frames", "[subtitle][srt]") {
  const std::string srt =
      "\xEF\xBB\xBF" "1\r\n00:00:05,000 --> 00:00:07,500\r\nHello\r\n\r\n"
      "2\r\n00:01:00,020 --> 00:01:02,021\r\n\xE4\xBD\xA0\xE5\xA5\xBD\r\nSecond line\r\n";
  const auto p = parse_srt(srt);
  REQUIRE(p.findings.empty());
  REQUIRE(p.cues.size() == 2);
  REQUIRE(p.cues[0].start_ms == 5000);
  REQUIRE(p.cues[0].end_ms == 7500);
  REQUIRE(p.cues[0].lines == std::vector<Line>{plain_line("Hello")});
  REQUIRE(p.cues[1].lines.size() == 2);
  REQUIRE(p.cues[1].lines[0].plain() == "\xE4\xBD\xA0\xE5\xA5\xBD");

  const auto t = srt_to_track(p.cues, Rational(24, 1));
  REQUIRE(t.cues[0].in == 120);
  REQUIRE(t.cues[0].out == 180);
  REQUIRE(t.cues[1].in == 1440);  // 60.020 s * 24 = 1440.48 -> 1440
  REQUIRE(t.cues[1].out == 1489); // 62.021 s * 24 = 1488.504 -> 1489 (half up)
  REQUIRE(t.cues[1].source_index == 2);
  REQUIRE(srt_to_track(p.cues, Rational(24, 1), 100).cues[0].in == 220);
  REQUIRE_THROWS_AS(srt_to_track(p.cues, Rational(24000, 1001)), dcp::Error);
}

TEST_CASE("SRT: markup becomes runs, other tags are stripped with a warning", "[subtitle][srt]") {
  const std::string srt =
      "1\n00:00:05,000 --> 00:00:07,000\n<i>Hello</i> <b>bold</b> <u>u</u>\n\n"
      "2\n00:00:08,000 --> 00:00:09,000\n<i>spans\nlines</i> plain\n\n"
      "3\n00:00:10,000 --> 00:00:11,000\n<font color=\"#ff0000\">red</font> {\\an8}top <span>x</span> a < b\n";
  const auto p = parse_srt(srt);
  REQUIRE(p.cues.size() == 3);
  const auto& l0 = p.cues[0].lines[0].runs;
  REQUIRE(l0.size() == 5);
  REQUIRE(l0[0] == Run{"Hello", true, false, false});
  REQUIRE(l0[1] == Run{" ", false, false, false});
  REQUIRE(l0[2] == Run{"bold", false, true, false});
  REQUIRE(l0[4] == Run{"u", false, false, true});
  // Italic state carries over the line break, then ends.
  REQUIRE(p.cues[1].lines[0].runs == std::vector<Run>{Run{"spans", true}});
  REQUIRE(p.cues[1].lines[1].runs == std::vector<Run>{Run{"lines", true}, Run{" plain"}});
  REQUIRE(p.cues[2].lines[0].plain() == "red top x a < b");
  REQUIRE(dcp::has_rule(p.findings, "SRT-MARKUP"));
  REQUIRE_FALSE(dcp::has_errors(p.findings));
}

TEST_CASE("SRT: tolerant of missing counters, blank lines and '.' fractions", "[subtitle][srt]") {
  const std::string srt =
      "00:00:05.5 --> 00:00:06.25\nNo counter\n"
      "7\n00:00:07,000 --> 00:00:08,000 X1:10 X2:20 Y1:5 Y2:9\nNo blank line before me\n";
  const auto p = parse_srt(srt);
  REQUIRE(p.cues.size() == 2);
  REQUIRE(p.cues[0].start_ms == 5500);
  REQUIRE(p.cues[0].end_ms == 6250);
  REQUIRE(p.cues[0].lines.size() == 1);
  REQUIRE(p.cues[1].index == 7);
  REQUIRE(dcp::has_rule(p.findings, "SRT-POSITION"));
  REQUIRE(dcp::has_rule(p.findings, "SRT-INDEX"));
  REQUIRE_FALSE(dcp::has_errors(p.findings));
}

TEST_CASE("SRT: problems are reported, not guessed", "[subtitle][srt]") {
  SECTION("legacy encodings are rejected") {
    const auto p = parse_srt("1\n00:00:05,000 --> 00:00:06,000\n\xA4\xA4\xA4\xE5\n");  // Big5
    REQUIRE(p.cues.empty());
    REQUIRE(dcp::has_rule(p.findings, "SRT-ENCODING"));
    REQUIRE(dcp::has_errors(p.findings));
  }
  SECTION("UTF-16 is accepted") {
    std::string u16 = "\xFF\xFE";
    for (char c : std::string("1\n00:00:05,000 --> 00:00:06,000\nHi\n")) u16 += std::string{c, '\0'};
    const auto p = parse_srt(u16);
    REQUIRE(p.cues.size() == 1);
    REQUIRE(p.cues[0].lines[0].plain() == "Hi");
  }
  SECTION("bad timing, empty cues, order") {
    const std::string srt =
        "1\n00:00:09,000 --> 00:00:08,000\nbackwards\n\n"
        "2\n00:00:20,000 --> 00:00:21,000\n\n"
        "3\n00:00:05,000 --> 00:00:06,000\nearlier\n\n"
        "garbage line\n";
    const auto p = parse_srt(srt);
    REQUIRE(dcp::has_rule(p.findings, "SRT-TIMING"));
    REQUIRE(dcp::has_rule(p.findings, "SRT-EMPTY-CUE"));
    REQUIRE(dcp::has_rule(p.findings, "SRT-ORDER"));
    REQUIRE(dcp::has_rule(p.findings, "SRT-SYNTAX"));
    REQUIRE(p.cues.size() == 2);
    REQUIRE(p.cues[0].lines[0].plain() == "earlier");
  }
}

// --- validation ------------------------------------------------------------------

TEST_CASE("validator: a clean track has no findings", "[subtitle][validate]") {
  Track t;
  t.edit_rate = Rational(24, 1);
  t.cues = {cue(96, 144, {"One"}), cue(146, 200, {"Two", "lines"})};
  REQUIRE(validate_track(t, 1000).empty());
}

TEST_CASE("validator: recommended values give warnings", "[subtitle][validate]") {
  Track t;
  t.edit_rate = Rational(24, 1);
  const std::string l53(53, 'x'), l80(80, 'x');
  t.cues = {
      cue(48, 58, {"early and short"}, 1),       // first TimeIn 2 s, 10 frames
      cue(59, 100, {"gap of 1 frame"}, 2),
      cue(90, 130, {"overlap"}, 3),
      cue(200, 260, {"a", "b", "c", "d"}, 4),
      cue(300, 360, {l53}, 5),
      cue(400, 460, {l80}, 6),
  };
  const auto f = validate_track(t, 1000);
  for (const char* r : {"SUB-FIRST-TIME-IN", "SUB-MIN-DURATION", "SUB-MIN-GAP", "SUB-OVERLAP", "SUB-LINE-COUNT",
                        "SUB-LINE-LENGTH"}) {
    INFO(r);
    REQUIRE(dcp::has_rule(f, r));
  }
  REQUIRE_FALSE(dcp::has_errors(f));
  REQUIRE(std::count_if(f.begin(), f.end(), [](const dcp::Finding& x) { return x.rule == "SUB-LINE-LENGTH"; }) == 2);
}

TEST_CASE("validator: 52 CJK characters are fine, 53 are not", "[subtitle][validate]") {
  std::string l52, l53;
  for (int i = 0; i < 52; ++i) l52 += "\xE5\xAD\x97";  // 字
  l53 = l52 + "\xE5\xAD\x97";
  Track t;
  t.edit_rate = Rational(24, 1);
  t.cues = {cue(96, 144, {l52})};
  REQUIRE(validate_track(t, -1).empty());
  t.cues = {cue(96, 144, {l53})};
  REQUIRE(dcp::has_rule(validate_track(t, -1), "SUB-LINE-LENGTH"));
}

TEST_CASE("validator: errors", "[subtitle][validate]") {
  Track t;
  t.edit_rate = Rational(24, 1);
  t.cues = {cue(100, 100, {"zero"}), cue(200, 260, {"tab\there"}), cue(900, 1100, {"late"})};
  const auto f = validate_track(t, 1000);
  REQUIRE(dcp::has_rule(f, "SUB-TIMING"));
  REQUIRE(dcp::has_rule(f, "SUB-CONTROL-CHAR"));
  REQUIRE(dcp::has_rule(f, "SUB-BEYOND-END"));
}

TEST_CASE("RFC 5646 language tags", "[subtitle][validate]") {
  for (const char* ok : {"en", "zh-TW", "zh-Hant-TW", "cmn-Hans-CN", "zh-yue-HK", "de-CH-1996", "sl-rozaj-biske",
                         "es-419", "en-a-bbb-x-a-ccc", "x-private", "i-klingon", "zh-min-nan", "EN-us"}) {
    INFO(ok);
    REQUIRE(is_wellformed_language_tag(ok));
  }
  for (const char* bad : {"", "e", "zh_TW", "zh-", "-zh", "123", "en-US-x", "en-a", "toolongtag9", "en--US",
                          "zh-Hant-TW-Hant"}) {
    INFO(bad);
    REQUIRE_FALSE(is_wellformed_language_tag(bad));
  }
}

TEST_CASE("reels: split, plan and size", "[subtitle][reels]") {
  Track t;
  t.edit_rate = Rational(24, 1);
  t.cues = {cue(100, 150, {"a"}, 1), cue(200, 300, {"across"}, 2), cue(500, 520, {"after"}, 3)};
  std::vector<dcp::Finding> f;
  const auto reels = split_into_reels(t, {240, 240, 240}, f);
  REQUIRE(reels.size() == 3);
  REQUIRE(reels[0].size() == 2);
  REQUIRE(reels[0][1].in == 200);
  REQUIRE(reels[0][1].out == 240);
  REQUIRE(reels[1].size() == 1);
  REQUIRE(reels[1][0].in == 0);
  REQUIRE(reels[1][0].out == 60);
  REQUIRE(reels[2].size() == 1);
  REQUIRE(reels[2][0].in == 20);
  REQUIRE(dcp::has_rule(f, "SUB-REEL-SPLIT"));
  REQUIRE_FALSE(dcp::has_errors(f));

  std::vector<dcp::Finding> g;
  t.cues = {cue(800, 820, {"beyond"})};
  REQUIRE(split_into_reels(t, {240, 240, 240}, g)[2].empty());
  REQUIRE(dcp::has_rule(g, "SUB-BEYOND-END"));

  REQUIRE(plan_reel_subtitles({{cue(1, 20, {"x"})}, {}}) ==
          std::vector<ReelSubtitle>{ReelSubtitle::Content, ReelSubtitle::Empty});
  REQUIRE(plan_reel_subtitles({{}, {}}) == std::vector<ReelSubtitle>{ReelSubtitle::None, ReelSubtitle::None});

  REQUIRE(check_reel_subtitle_size(1, 115'000'000).empty());
  REQUIRE(dcp::has_rule(check_reel_subtitle_size(1, 115'000'001), "SUB-REEL-SIZE"));
}

// --- fonts --------------------------------------------------------------------------

TEST_CASE("font: cmap check lists missing CJK characters", "[subtitle][font]") {
  const auto font = Font::load_file(kFonts + "/dcp_test_cjk.ttf");
  REQUIRE(font.outlines() == Outlines::TrueType);
  REQUIRE(font.family_name() == "DCP Test CJK");
  REQUIRE(font.face_count() == 1);
  REQUIRE(font.has_char(U'你'));
  REQUIRE(font.has_char(U'A'));
  REQUIRE_FALSE(font.has_char(U'狗'));

  const auto used = used_characters({"你好 A", "狗\xE7\x8C\xAB"});  // 狗猫 not in the font
  REQUIRE(used.count(U'你') == 1);
  const auto f = check_font(font, used, font.file_bytes());
  REQUIRE(f.size() == 1);
  REQUIRE(f[0].rule == "FONT-MISSING-GLYPHS");
  REQUIRE(f[0].message.find("U+72D7") != std::string::npos);  // 狗
  REQUIRE(f[0].message.find("U+732B") != std::string::npos);  // 猫
  REQUIRE(f[0].message.find("2 character(s)") != std::string::npos);

  REQUIRE(check_font(font, used_characters({"你好 A"}), font.file_bytes()).empty());
  REQUIRE(dcp::has_rule(check_font(font, {}, kMaxFontBytes + 1), "FONT-SIZE"));
  REQUIRE(check_font(font, {}, kMaxFontBytes).empty());
}

TEST_CASE("font: subsetting keeps exactly what is needed", "[subtitle][font]") {
  const auto font = Font::load_file(kFonts + "/dcp_test_cjk.ttf");
  const auto used = used_characters({"你好 AB"});
  const auto bytes = font.subset(used);
  REQUIRE(bytes.size() < font.file_bytes());
  const auto sub = Font::load(bytes);
  REQUIRE(sub.outlines() == Outlines::TrueType);
  REQUIRE(sub.missing(used).empty());
  REQUIRE_FALSE(sub.has_char(U'Z'));
  REQUIRE_FALSE(sub.has_char(U'世'));
  // RP 428-22 glyphs survive subsetting when the source has them.
  REQUIRE(check_empty_document_font(sub).empty());
  REQUIRE(sub.glyph_count() < font.glyph_count());
}

TEST_CASE("font: format and RP 428-22 checks", "[subtitle][font]") {
  const auto latin = Font::load_file(kFonts + "/dcp_test_latin.ttf");
  const auto e = check_empty_document_font(latin);
  REQUIRE(dcp::has_rule(e, "FONT-EMPTY-DOC-GLYPHS"));
  const auto listed = e[0].message.substr(e[0].message.find("missing:"));
  REQUIRE(listed.find("U+0000") != std::string::npos);
  REQUIRE(listed.find("U+000D") != std::string::npos);
  REQUIRE(listed.find("U+0020") == std::string::npos);

  const auto cff = Font::load_file(kFonts + "/dcp_test_cff.otf");
  REQUIRE(cff.outlines() == Outlines::CFF);
  REQUIRE(dcp::has_rule(check_font(cff, {}, cff.file_bytes()), "FONT-FORMAT"));

  REQUIRE_THROWS_AS(Font::load(std::vector<std::uint8_t>(100, 0x42)), dcp::Error);
  REQUIRE_THROWS_AS(Font::load_file(kFonts + "/dcp_test_cjk.ttf", 1), dcp::Error);
  REQUIRE_THROWS_AS(Font::load_file(kFonts + "/does-not-exist.ttf"), dcp::Error);
}

// --- ST 428-7 writer ------------------------------------------------------------------

TEST_CASE("DCST: document structure and schema", "[subtitle][dcst]") {
  Cue c1 = cue(120, 180, {"First & <only>"}, 1);
  Cue c2;
  c2.in = 1440;
  c2.out = 1489;
  c2.lines = {Line{{Run{"\xE4\xBD\xA0\xE5\xA5\xBD "}, Run{"italic", true}}}, plain_line("second")};
  const auto xml = write_dcst(doc_with({c1, c2}));
  require_schema_valid(xml);

  Xml x(xml);
  REQUIRE(x.nodes("/d:SubtitleReel").size() == 1);
  REQUIRE(x.str("/d:SubtitleReel/d:Id") == "urn:uuid:fbf6e056-0a6e-4dd8-8003-0a914481ed87");
  REQUIRE(x.str("/d:SubtitleReel/d:Language") == "zh-Hant-TW");
  REQUIRE(x.str("/d:SubtitleReel/d:EditRate") == "24 1");
  REQUIRE(x.str("/d:SubtitleReel/d:TimeCodeRate") == "24");
  REQUIRE(x.str("/d:SubtitleReel/d:StartTime") == "00:00:00:00");
  REQUIRE(x.str("/d:SubtitleReel/d:LoadFont/@ID") == "Font1");
  REQUIRE(x.str("/d:SubtitleReel/d:LoadFont") == "urn:uuid:3dec6dc0-39d0-498d-97d0-928d2eb78391");
  REQUIRE(x.str("//d:SubtitleList/d:Font/@ID") == "Font1");
  REQUIRE(x.str("//d:SubtitleList/d:Font/@Effect") == "border");

  auto subs = x.nodes("//d:Subtitle");
  REQUIRE(subs.size() == 2);
  REQUIRE(x.str("(//d:Subtitle)[1]/@TimeIn") == "00:00:05:00");
  REQUIRE(x.str("(//d:Subtitle)[1]/@TimeOut") == "00:00:07:12");
  REQUIRE(x.str("(//d:Subtitle)[1]/@SpotNumber") == "1");
  REQUIRE(x.str("(//d:Subtitle)[1]/@FadeUpTime") == "00:00:00:00");
  REQUIRE(x.str("(//d:Subtitle)[1]/d:Text") == "First & <only>");
  REQUIRE(x.str("(//d:Subtitle)[1]/d:Text/@Vposition") == "8.00");
  REQUIRE(x.str("(//d:Subtitle)[2]/@TimeIn") == "00:01:00:00");
  REQUIRE(x.str("(//d:Subtitle)[2]/@TimeOut") == "00:01:02:01");
  // Two lines, bottom aligned: the first sits one line pitch higher.
  // 42 pt / 792 * 100 * 1.1 = 5.833 %.
  REQUIRE(x.str("(//d:Subtitle)[2]/d:Text[1]/@Vposition") == "13.83");
  REQUIRE(x.str("(//d:Subtitle)[2]/d:Text[2]/@Vposition") == "8.00");
  REQUIRE(x.str("(//d:Subtitle)[2]/d:Text[1]/d:Font/@Italic") == "yes");
  REQUIRE(x.str("(//d:Subtitle)[2]/d:Text[1]/d:Font") == "italic");
  REQUIRE(x.str("(//d:Subtitle)[2]/d:Text[1]") == "\xE4\xBD\xA0\xE5\xA5\xBD italic");
}

TEST_CASE("DCST: top and centre alignment", "[subtitle][dcst]") {
  auto d = doc_with({cue(100, 200, {"a", "b", "c"})});
  d.style.valign = Valign::Top;
  d.style.vposition = 10.0;
  Xml top(write_dcst(d));
  REQUIRE(top.str("//d:Text[1]/@Vposition") == "10.00");
  REQUIRE(top.str("//d:Text[3]/@Vposition") == "21.67");
  d.style.valign = Valign::Center;
  d.style.vposition = 0.0;
  Xml mid(write_dcst(d));
  REQUIRE(mid.str("//d:Text[1]/@Vposition") == "-5.83");
  REQUIRE(mid.str("//d:Text[2]/@Vposition") == "0.00");
  REQUIRE(mid.str("//d:Text[3]/@Vposition") == "5.83");
}

TEST_CASE("DCST: invalid input throws instead of writing a bad file", "[subtitle][dcst]") {
  auto d = doc_with({cue(100, 200, {"x"})});
  SECTION("language") {
    d.language = "Chinese (Taiwan)";
    REQUIRE_THROWS_AS(write_dcst(d), dcp::Error);
  }
  SECTION("fractional rate") {
    d.edit_rate = Rational(24000, 1001);
    REQUIRE_THROWS_AS(write_dcst(d), dcp::Error);
  }
  SECTION("timing") {
    d.cues = {cue(200, 200, {"x"})};
    REQUIRE_THROWS_AS(write_dcst(d), dcp::Error);
  }
  SECTION("order") {
    d.cues = {cue(300, 400, {"x"}), cue(100, 200, {"y"})};
    REQUIRE_THROWS_AS(write_dcst(d), dcp::Error);
  }
  SECTION("characters not allowed in XML") {
    d.cues = {cue(100, 200, {"bell\x07"})};
    REQUIRE_THROWS_AS(write_dcst(d), dcp::Error);
  }
  SECTION("colour") {
    d.style.color = "FFFFFF";
    REQUIRE_THROWS_AS(write_dcst(d), dcp::Error);
  }
  SECTION("past 23:59:59") {
    d.cues = {cue(24 * 3600 * 24, 24 * 3600 * 24 + 10, {"x"})};
    REQUIRE_THROWS_AS(write_dcst(d), dcp::Error);
  }
}

TEST_CASE("DCST: RP 428-22 empty document", "[subtitle][dcst]") {
  EmptyReelDocument e;
  e.id = kDocId;
  e.content_title = "Test Feature";
  e.issue_date = "2026-12-03T10:00:00+00:00";
  e.reel_number = 2;
  e.language = "zh-Hant-TW";
  e.edit_rate = Rational(24, 1);
  e.font_uuid = kFontId;
  e.reel_duration = 24 * 60;

  const auto xml = write_empty_dcst(e);
  require_schema_valid(xml);
  Xml x(xml);
  auto subs = x.nodes("//d:Subtitle");
  REQUIRE(subs.size() == 1);
  REQUIRE(Xml::attribute_count(subs[0]) == 2);
  REQUIRE(x.str("//d:Subtitle/@TimeIn") == "00:00:01:00");
  REQUIRE(x.str("//d:Subtitle/@TimeOut") == "00:00:01:15");
  auto fonts = x.nodes("//d:SubtitleList/d:Font");
  REQUIRE(fonts.size() == 1);
  REQUIRE(Xml::attribute_count(fonts[0]) == 0);
  auto texts = x.nodes("//d:Subtitle/d:Text");
  REQUIRE(texts.size() == 1);
  REQUIRE(Xml::attribute_count(texts[0]) == 0);
  REQUIRE(texts[0]->children == nullptr);
  REQUIRE(x.str("/d:SubtitleReel/d:StartTime") == "00:00:00:00");
  REQUIRE(x.nodes("/d:SubtitleReel/d:LoadFont").size() == 1);

  REQUIRE(empty_document_timing(true, 24, 2400) == std::pair<std::int64_t, std::int64_t>{96, 111});
  REQUIRE(empty_document_timing(false, 25, 2400) == std::pair<std::int64_t, std::int64_t>{25, 40});
  REQUIRE(empty_document_timing(true, 24, 50) == std::pair<std::int64_t, std::int64_t>{35, 50});
  REQUIRE_THROWS_AS(empty_document_timing(false, 24, 15), dcp::Error);
}

TEST_CASE("schema validation reports violations", "[subtitle][xml]") {
  if (!have_schema()) SKIP("schemas/DCDMSubtitle-2010.xsd missing: run tools/fetch_schemas.py");
  auto xml = write_dcst(doc_with({cue(100, 200, {"x"})}));
  auto bad = xml;
  bad.replace(bad.find("Vposition=\"8.00\""), 16, "Vposition=\"200\"");
  REQUIRE(dcp::has_rule(dcp::xml::validate_against_xsd(bad, kXsd), "XML-SCHEMA"));
  auto missing_rate = xml;
  missing_rate.erase(missing_rate.find("  <EditRate>"), std::string("  <EditRate>24 1</EditRate>\n").size());
  REQUIRE(dcp::has_rule(dcp::xml::validate_against_xsd(missing_rate, kXsd), "XML-SCHEMA"));
  REQUIRE(dcp::has_rule(dcp::xml::validate_against_xsd("<SubtitleReel", kXsd), "XML-PARSE"));
  REQUIRE_THROWS_AS(dcp::xml::validate_against_xsd(xml, kXsd + ".missing"), dcp::Error);
}

TEST_CASE("end to end: CJK SRT to reels, font subset and ST 428-7", "[subtitle][e2e]") {
  const std::string srt =
      "1\n00:00:05,000 --> 00:00:07,000\n\xE4\xBD\xA0\xE5\xA5\xBD\xEF\xBC\x8C\xE4\xB8\x96\xE7\x95\x8C\n\n"  // 你好，世界
      "2\n00:00:09,000 --> 00:00:12,000\n<i>\xE5\xAD\x97\xE5\xB9\x95</i> test\n";                            // 字幕
  const auto p = parse_srt(srt);
  REQUIRE(p.findings.empty());
  const auto track = srt_to_track(p.cues, Rational(24, 1));
  REQUIRE(validate_track(track, 2 * 480).empty());

  std::vector<dcp::Finding> f;
  const auto reels = split_into_reels(track, {480, 480}, f);
  REQUIRE(f.empty());
  const auto plan = plan_reel_subtitles(reels);
  REQUIRE(plan == std::vector<ReelSubtitle>{ReelSubtitle::Content, ReelSubtitle::Empty});

  std::vector<std::string> texts;
  for (const auto& c : track.cues)
    for (const auto& l : c.lines) texts.push_back(l.plain());
  const auto used = used_characters(texts);
  const auto source = Font::load_file(kFonts + "/dcp_test_cjk.ttf");
  const auto subset_bytes = source.subset(used);
  const auto subset = Font::load(subset_bytes);
  REQUIRE(check_font(subset, used, subset_bytes.size()).empty());
  REQUIRE(check_empty_document_font(subset).empty());

  auto d = doc_with(reels[0]);
  const auto xml = write_dcst(d);
  require_schema_valid(xml);
  REQUIRE(check_reel_subtitle_size(1, xml.size() + subset_bytes.size()).empty());

  EmptyReelDocument e;
  e.id = UUID::generate();
  e.content_title = d.content_title;
  e.issue_date = d.issue_date;
  e.reel_number = 2;
  e.language = d.language;
  e.edit_rate = d.edit_rate;
  e.font_uuid = d.font_uuid;
  e.reel_duration = 480;
  require_schema_valid(write_empty_dcst(e));
}

TEST_CASE("issue date is an xs:dateTime in UTC", "[subtitle][dcst]") {
  const auto s = issue_date_now();
  REQUIRE(s.size() == 25);
  REQUIRE(s[4] == '-');
  REQUIRE(s[10] == 'T');
  REQUIRE(s.substr(19) == "+00:00");
}
