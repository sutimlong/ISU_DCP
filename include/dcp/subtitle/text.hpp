#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

// UTF-8 and character helpers used by the SRT parser, the validator and the
// font checks.

namespace dcp::sub {

// Strict UTF-8 decode: rejects overlong forms, surrogates, values above
// U+10FFFF and truncated sequences. On failure returns nullopt and, if
// error_offset is given, the byte offset of the first bad sequence.
std::optional<std::u32string> decode_utf8(std::string_view s, std::size_t* error_offset = nullptr);
std::string encode_utf8(char32_t c);
std::string encode_utf8(const std::u32string& s);

// Converts UTF-16 with a BOM (LE or BE) to UTF-8; nullopt if there is no
// UTF-16 BOM or the data is malformed.
std::optional<std::string> utf16_with_bom_to_utf8(std::string_view bytes);

// "U+4F60 '你'" for messages.
std::string describe_codepoint(char32_t c);

// Characters that ST 428-7 5.11 treats as outside every font's character set
// (U+0000..U+001F, U+007F..U+009F).
inline bool is_control(char32_t c) { return c < 0x20 || (c >= 0x7F && c <= 0x9F); }

// Code points not allowed in an XML 1.0 document at all.
bool is_xml_char(char32_t c);

// Combining marks, variation selectors and zero-width characters: they do not
// occupy a character cell, so line-length counts skip them.
bool is_zero_width(char32_t c);

// Line length as counted by the validator: code points minus zero-width ones.
// A CJK ideograph counts as one character, like a Latin letter.
std::size_t visible_length(const std::u32string& line);

}  // namespace dcp::sub
