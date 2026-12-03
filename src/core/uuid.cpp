#include "dcp/core/uuid.hpp"

#include <openssl/rand.h>

#include "dcp/core/error.hpp"

namespace dcp {

UUID UUID::generate() {
  std::array<std::uint8_t, 16> b{};
  if (RAND_bytes(b.data(), static_cast<int>(b.size())) != 1) {
    throw Error("UUID::generate: RAND_bytes failed");
  }
  b[6] = static_cast<std::uint8_t>((b[6] & 0x0F) | 0x40);  // version 4
  b[8] = static_cast<std::uint8_t>((b[8] & 0x3F) | 0x80);  // variant RFC 4122
  return UUID(b);
}

namespace {
int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
}  // namespace

std::optional<UUID> UUID::parse(std::string_view text) {
  constexpr std::string_view prefix = "urn:uuid:";
  if (text.size() >= prefix.size()) {
    bool has_prefix = true;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
      char c = text[i];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      if (c != prefix[i]) { has_prefix = false; break; }
    }
    if (has_prefix) text.remove_prefix(prefix.size());
  }
  if (text.size() != 36) return std::nullopt;

  std::array<std::uint8_t, 16> b{};
  std::size_t out = 0;
  for (std::size_t i = 0; i < 36;) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (text[i] != '-') return std::nullopt;
      ++i;
      continue;
    }
    const int hi = hex_value(text[i]);
    const int lo = i + 1 < 36 ? hex_value(text[i + 1]) : -1;
    if (hi < 0 || lo < 0) return std::nullopt;
    b[out++] = static_cast<std::uint8_t>((hi << 4) | lo);
    i += 2;
  }
  return UUID(b);
}

std::string UUID::str() const {
  static constexpr char digits[] = "0123456789abcdef";
  std::string s;
  s.reserve(36);
  for (std::size_t i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) s.push_back('-');
    s.push_back(digits[bytes_[i] >> 4]);
    s.push_back(digits[bytes_[i] & 0x0F]);
  }
  return s;
}

bool UUID::is_nil() const {
  for (auto v : bytes_) if (v != 0) return false;
  return true;
}

}  // namespace dcp
