#include "dcp/subtitle/font.hpp"

#include <hb-ot.h>
#include <hb-subset.h>
#include <hb.h>

#include <fstream>
#include <iterator>

#include "dcp/core/error.hpp"
#include "dcp/subtitle/text.hpp"

namespace dcp::sub {

struct Font::Impl {
  hb_blob_t* blob = nullptr;
  hb_face_t* face = nullptr;
  hb_font_t* font = nullptr;
  ~Impl() {
    if (font) hb_font_destroy(font);
    if (face) hb_face_destroy(face);
    if (blob) hb_blob_destroy(blob);
  }
};

Font::Font(Font&&) noexcept = default;
Font& Font::operator=(Font&&) noexcept = default;
Font::~Font() = default;

Font Font::load(std::vector<std::uint8_t> data, unsigned face_index) {
  Font f;
  f.data_ = std::move(data);
  f.face_index_ = face_index;
  f.impl_ = std::make_unique<Impl>();
  // HB_MEMORY_MODE_READONLY: data_ outlives the blob (both owned by f, and
  // moving a std::vector keeps its buffer).
  f.impl_->blob = hb_blob_create(reinterpret_cast<const char*>(f.data_.data()),
                                 static_cast<unsigned>(f.data_.size()), HB_MEMORY_MODE_READONLY, nullptr, nullptr);
  const unsigned count = hb_face_count(f.impl_->blob);
  if (count == 0) throw Error("font: not an OpenType/TrueType font");
  if (face_index >= count) {
    throw Error("font: face index " + std::to_string(face_index) + " out of range (file has " + std::to_string(count) + ")");
  }
  f.impl_->face = hb_face_create(f.impl_->blob, face_index);
  if (hb_face_get_glyph_count(f.impl_->face) == 0) throw Error("font: face has no glyphs");
  f.impl_->font = hb_font_create(f.impl_->face);
  return f;
}

Font Font::load_file(const std::string& path, unsigned face_index) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw Error("font: cannot open " + path);
  std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return load(std::move(data), face_index);
}

unsigned Font::face_count() const { return hb_face_count(impl_->blob); }
unsigned Font::glyph_count() const { return hb_face_get_glyph_count(impl_->face); }

bool Font::is_collection() const {
  return data_.size() >= 4 && data_[0] == 't' && data_[1] == 't' && data_[2] == 'c' && data_[3] == 'f';
}

Outlines Font::outlines() const {
  auto has = [&](hb_tag_t tag) {
    hb_blob_t* t = hb_face_reference_table(impl_->face, tag);
    const bool present = hb_blob_get_length(t) > 0;
    hb_blob_destroy(t);
    return present;
  };
  if (has(HB_TAG('g', 'l', 'y', 'f'))) return Outlines::TrueType;
  if (has(HB_TAG('C', 'F', 'F', ' ')) || has(HB_TAG('C', 'F', 'F', '2'))) return Outlines::CFF;
  return Outlines::Unknown;
}

std::string Font::family_name() const {
  unsigned len = 0;
  len = hb_ot_name_get_utf8(impl_->face, HB_OT_NAME_ID_FONT_FAMILY, HB_LANGUAGE_INVALID, &len, nullptr);
  if (len == 0) return {};
  std::string s(len + 1, '\0');
  unsigned size = len + 1;
  hb_ot_name_get_utf8(impl_->face, HB_OT_NAME_ID_FONT_FAMILY, HB_LANGUAGE_INVALID, &size, s.data());
  s.resize(size);
  return s;
}

bool Font::has_char(char32_t c) const {
  hb_codepoint_t gid = 0;
  return hb_font_get_nominal_glyph(impl_->font, c, &gid) && gid != 0;
}

std::vector<char32_t> Font::missing(const std::set<char32_t>& chars) const {
  std::vector<char32_t> out;
  for (char32_t c : chars) {
    if (!has_char(c)) out.push_back(c);
  }
  return out;
}

std::vector<std::uint8_t> Font::subset(const std::set<char32_t>& chars) const {
  hb_subset_input_t* input = hb_subset_input_create_or_fail();
  if (!input) throw Error("font: hb_subset_input_create_or_fail failed");
  hb_set_t* unicodes = hb_subset_input_unicode_set(input);
  for (char32_t c : chars) hb_set_add(unicodes, c);
  for (char32_t c : {U'\0', U'\r', U' '}) {
    if (has_char(c)) hb_set_add(unicodes, c);
  }
  hb_face_t* sub = hb_subset_or_fail(impl_->face, input);
  hb_subset_input_destroy(input);
  if (!sub) throw Error("font: HarfBuzz could not subset the font");
  hb_blob_t* blob = hb_face_reference_blob(sub);
  unsigned len = 0;
  const char* p = hb_blob_get_data(blob, &len);
  std::vector<std::uint8_t> out(reinterpret_cast<const std::uint8_t*>(p), reinterpret_cast<const std::uint8_t*>(p) + len);
  hb_blob_destroy(blob);
  hb_face_destroy(sub);
  if (out.empty()) throw Error("font: subset is empty");
  return out;
}

std::set<char32_t> used_characters(const std::vector<std::string>& utf8_texts) {
  std::set<char32_t> out;
  for (const auto& t : utf8_texts) {
    const auto u = decode_utf8(t);
    if (!u) continue;
    for (char32_t c : *u) {
      if (!is_control(c)) out.insert(c);
    }
  }
  return out;
}

std::vector<Finding> check_font(const Font& font, const std::set<char32_t>& used, std::size_t delivered_bytes) {
  std::vector<Finding> out;
  switch (font.outlines()) {
    case Outlines::TrueType:
      break;
    case Outlines::CFF:
      out.push_back({"FONT-FORMAT", Level::Error,
                     "font has CFF (PostScript) outlines; Bv2.1 subtitle fonts must be TrueType (.ttf)"});
      break;
    case Outlines::Unknown:
      out.push_back({"FONT-FORMAT", Level::Error, "font has neither 'glyf' nor 'CFF ' outlines"});
      break;
  }
  if (delivered_bytes > kMaxFontBytes) {
    out.push_back({"FONT-SIZE", Level::Error,
                   "font is " + std::to_string(delivered_bytes) + " bytes; Bv2.1 allows at most 10 MB (subset it)"});
  }
  const auto miss = font.missing(used);
  if (!miss.empty()) {
    std::string list;
    for (std::size_t i = 0; i < miss.size() && i < 50; ++i) list += (i ? ", " : "") + describe_codepoint(miss[i]);
    if (miss.size() > 50) list += ", ... (" + std::to_string(miss.size() - 50) + " more)";
    out.push_back({"FONT-MISSING-GLYPHS", Level::Error,
                   std::to_string(miss.size()) + " character(s) not in the font '" + font.family_name() +
                       "' would not be displayed: " + list});
  }
  return out;
}

std::vector<Finding> check_empty_document_font(const Font& font) {
  std::vector<Finding> out;
  std::string list;
  if (font.glyph_count() == 0) list += ".notdef";
  for (char32_t c : {U'\0', U'\r', U' '}) {
    if (!font.has_char(c)) list += (list.empty() ? "" : ", ") + describe_codepoint(c);
  }
  if (!list.empty()) {
    out.push_back({"FONT-EMPTY-DOC-GLYPHS", Level::Error,
                   "RP 428-22 requires the empty-document font to map .notdef, U+0000, U+000D and U+0020; missing: " + list});
  }
  return out;
}

}  // namespace dcp::sub
