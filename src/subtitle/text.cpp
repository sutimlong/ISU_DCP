#include "dcp/subtitle/text.hpp"

#include <cstdio>

#include "dcp/subtitle/model.hpp"

namespace dcp::sub {

std::string Line::plain() const {
  std::string s;
  for (const auto& r : runs) s += r.text;
  return s;
}

std::optional<std::u32string> decode_utf8(std::string_view s, std::size_t* error_offset) {
  std::u32string out;
  out.reserve(s.size());
  std::size_t i = 0;
  auto fail = [&]() -> std::optional<std::u32string> {
    if (error_offset) *error_offset = i;
    return std::nullopt;
  };
  while (i < s.size()) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80) {
      out.push_back(b0);
      ++i;
      continue;
    }
    std::size_t len = 0;
    char32_t c = 0, min = 0;
    if ((b0 & 0xE0) == 0xC0) {
      len = 2, c = b0 & 0x1F, min = 0x80;
    } else if ((b0 & 0xF0) == 0xE0) {
      len = 3, c = b0 & 0x0F, min = 0x800;
    } else if ((b0 & 0xF8) == 0xF0) {
      len = 4, c = b0 & 0x07, min = 0x10000;
    } else {
      return fail();
    }
    if (i + len > s.size()) return fail();
    for (std::size_t k = 1; k < len; ++k) {
      const auto b = static_cast<unsigned char>(s[i + k]);
      if ((b & 0xC0) != 0x80) return fail();
      c = (c << 6) | (b & 0x3F);
    }
    if (c < min || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return fail();
    out.push_back(c);
    i += len;
  }
  return out;
}

std::string encode_utf8(char32_t c) {
  std::string s;
  if (c < 0x80) {
    s += static_cast<char>(c);
  } else if (c < 0x800) {
    s += static_cast<char>(0xC0 | (c >> 6));
    s += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    s += static_cast<char>(0xE0 | (c >> 12));
    s += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    s += static_cast<char>(0xF0 | (c >> 18));
    s += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    s += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    s += static_cast<char>(0x80 | (c & 0x3F));
  }
  return s;
}

std::string encode_utf8(const std::u32string& s) {
  std::string out;
  for (char32_t c : s) out += encode_utf8(c);
  return out;
}

std::optional<std::string> utf16_with_bom_to_utf8(std::string_view bytes) {
  if (bytes.size() < 2) return std::nullopt;
  const auto b0 = static_cast<unsigned char>(bytes[0]), b1 = static_cast<unsigned char>(bytes[1]);
  bool le;
  if (b0 == 0xFF && b1 == 0xFE) {
    le = true;
  } else if (b0 == 0xFE && b1 == 0xFF) {
    le = false;
  } else {
    return std::nullopt;
  }
  if (bytes.size() % 2 != 0) return std::nullopt;
  auto unit = [&](std::size_t i) -> char32_t {
    const auto lo = static_cast<unsigned char>(bytes[i + (le ? 0 : 1)]);
    const auto hi = static_cast<unsigned char>(bytes[i + (le ? 1 : 0)]);
    return static_cast<char32_t>((hi << 8) | lo);
  };
  std::string out;
  for (std::size_t i = 2; i < bytes.size(); i += 2) {
    char32_t c = unit(i);
    if (c >= 0xD800 && c <= 0xDBFF) {
      if (i + 2 >= bytes.size()) return std::nullopt;
      const char32_t d = unit(i + 2);
      if (d < 0xDC00 || d > 0xDFFF) return std::nullopt;
      c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
      i += 2;
    } else if (c >= 0xDC00 && c <= 0xDFFF) {
      return std::nullopt;
    }
    out += encode_utf8(c);
  }
  return out;
}

std::string describe_codepoint(char32_t c) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "U+%04X", static_cast<unsigned>(c));
  std::string s = buf;
  if (!is_control(c) && is_xml_char(c)) s += " '" + encode_utf8(c) + "'";
  return s;
}

bool is_xml_char(char32_t c) {
  return c == 0x9 || c == 0xA || c == 0xD || (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD) ||
         (c >= 0x10000 && c <= 0x10FFFF);
}

bool is_zero_width(char32_t c) {
  return (c >= 0x0300 && c <= 0x036F) ||  // combining diacritical marks
         (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF) ||
         (c >= 0xFE20 && c <= 0xFE2F) ||  // combining half marks
         (c >= 0x200B && c <= 0x200F) ||  // ZWSP, ZWNJ, ZWJ, LRM, RLM
         (c >= 0xFE00 && c <= 0xFE0F) ||  // variation selectors
         (c >= 0xE0100 && c <= 0xE01EF) || c == 0xFEFF;
}

std::size_t visible_length(const std::u32string& line) {
  std::size_t n = 0;
  for (char32_t c : line) n += is_zero_width(c) ? 0 : 1;
  return n;
}

}  // namespace dcp::sub
