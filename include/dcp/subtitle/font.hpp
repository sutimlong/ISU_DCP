#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "dcp/core/finding.hpp"

// Font checks and subsetting for ST 428-7 LoadFont resources (HarfBuzz).
//
// SPEC 1.6 / Bv2.1: the font is TrueType (.ttf) and at most 10 MB; every
// character used must be in its cmap (a missing CJK glyph shows as nothing
// on screen, ST 428-7 5.11). Subsetting keeps only the glyphs needed, which
// is what keeps CJK fonts (often 15-40 MB) under the limit.

namespace dcp::sub {

// 10 MB, taken as 10^6 bytes (the stricter reading).
inline constexpr std::size_t kMaxFontBytes = 10'000'000;

enum class Outlines { TrueType, CFF, Unknown };

class Font {
 public:
  // Loads face `face_index` from a .ttf/.otf, or from a .ttc collection.
  // Throws dcp::Error if the data is not a font or the index is out of range.
  static Font load(std::vector<std::uint8_t> data, unsigned face_index = 0);
  static Font load_file(const std::string& path, unsigned face_index = 0);

  Font(Font&&) noexcept;
  Font& operator=(Font&&) noexcept;
  ~Font();

  unsigned face_count() const;      // faces in the file (1 unless .ttc)
  unsigned glyph_count() const;
  Outlines outlines() const;        // TrueType ('glyf') or CFF ('CFF '/'CFF2')
  bool is_collection() const;       // 'ttcf' file
  std::string family_name() const;  // name ID 1, empty if absent
  std::size_t file_bytes() const { return data_.size(); }

  bool has_char(char32_t c) const;  // mapped to a glyph other than .notdef
  std::vector<char32_t> missing(const std::set<char32_t>& chars) const;

  // A standalone TrueType font with only the glyphs for `chars` (plus
  // .notdef, and U+0000, U+000D, U+0020 when the source has them, see
  // RP 428-22). Throws dcp::Error if HarfBuzz cannot subset the font.
  std::vector<std::uint8_t> subset(const std::set<char32_t>& chars) const;

 private:
  Font() = default;
  struct Impl;
  std::vector<std::uint8_t> data_;
  unsigned face_index_ = 0;
  std::unique_ptr<Impl> impl_;
};

// Every code point used by a set of lines, without the control characters
// that are never rendered.
std::set<char32_t> used_characters(const std::vector<std::string>& utf8_texts);

// Rule ids:
//   FONT-FORMAT (error)          CFF-flavoured (.otf) instead of TrueType outlines
//   FONT-SIZE (error)            the font that goes into the DCP is over 10 MB
//   FONT-MISSING-GLYPHS (error)  characters used but not in the cmap (listed)
// `delivered_bytes` is the size of the file that will be packaged (after
// subsetting, if any).
std::vector<Finding> check_font(const Font& font, const std::set<char32_t>& used, std::size_t delivered_bytes);

// RP 428-22: the font of an empty Timed Text document has glyphs for
// .notdef, U+0000, U+000D and U+0020. Rule FONT-EMPTY-DOC-GLYPHS (error).
std::vector<Finding> check_empty_document_font(const Font& font);

}  // namespace dcp::sub
