#include "dcp/xml/writer.hpp"

#include "dcp/core/error.hpp"

namespace dcp::xml {

namespace {

// Validates UTF-8 and XML 1.0 characters (same rules as the subtitle writer).
void check_text(std::string_view s) {
  std::size_t i = 0;
  while (i < s.size()) {
    const auto b0 = static_cast<unsigned char>(s[i]);
    char32_t c;
    std::size_t len;
    if (b0 < 0x80) {
      c = b0, len = 1;
    } else if ((b0 & 0xE0) == 0xC0) {
      c = b0 & 0x1F, len = 2;
    } else if ((b0 & 0xF0) == 0xE0) {
      c = b0 & 0x0F, len = 3;
    } else if ((b0 & 0xF8) == 0xF0) {
      c = b0 & 0x07, len = 4;
    } else {
      throw Error("xml: invalid UTF-8");
    }
    if (i + len > s.size()) throw Error("xml: truncated UTF-8");
    for (std::size_t k = 1; k < len; ++k) {
      const auto b = static_cast<unsigned char>(s[i + k]);
      if ((b & 0xC0) != 0x80) throw Error("xml: invalid UTF-8");
      c = (c << 6) | (b & 0x3F);
    }
    const char32_t min = len == 1 ? 0 : len == 2 ? 0x80 : len == 3 ? 0x800 : 0x10000;
    const bool xml_char = c == 0x9 || c == 0xA || c == 0xD || (c >= 0x20 && c <= 0xD7FF) ||
                          (c >= 0xE000 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0x10FFFF);
    if (c < min || !xml_char) throw Error("xml: character not allowed in XML 1.0");
    i += len;
  }
}

}  // namespace

std::string escape(std::string_view s, bool attribute) {
  check_text(s);
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"':
        if (attribute) {
          out += "&quot;";
          break;
        }
        [[fallthrough]];
      default: out += c;
    }
  }
  return out;
}

Writer::Writer() { out_ = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"; }

void Writer::indent() { out_.append(2 * stack_.size(), ' '); }

void Writer::start_tag(std::string_view name, const Attributes& attrs) {
  indent();
  out_ += '<';
  out_ += name;
  for (const auto& [k, v] : attrs) out_ += " " + k + "=\"" + escape(v, true) + "\"";
}

void Writer::open(std::string_view name, const Attributes& attrs) {
  start_tag(name, attrs);
  out_ += ">\n";
  stack_.emplace_back(name);
}

void Writer::close() {
  if (stack_.empty()) throw Error("xml: close() without open element");
  const std::string name = std::move(stack_.back());
  stack_.pop_back();
  indent();
  out_ += "</" + name + ">\n";
}

void Writer::leaf(std::string_view name, std::string_view text, const Attributes& attrs) {
  start_tag(name, attrs);
  out_ += ">" + escape(text, false) + "</";
  out_ += name;
  out_ += ">\n";
}

void Writer::empty(std::string_view name, const Attributes& attrs) {
  start_tag(name, attrs);
  out_ += "/>\n";
}

std::string Writer::str() const {
  if (!stack_.empty()) throw Error("xml: unclosed element <" + stack_.back() + ">");
  return out_;
}

}  // namespace dcp::xml
