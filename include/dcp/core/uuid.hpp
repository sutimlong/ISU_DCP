#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace dcp {

// RFC 4122 UUID. DCP Ids are always version 4 (random), written as urn:uuid:.
class UUID {
 public:
  UUID() = default;  // nil UUID
  explicit UUID(const std::array<std::uint8_t, 16>& bytes) : bytes_(bytes) {}

  // Version 4, variant 1, from a cryptographic RNG (OpenSSL RAND_bytes).
  static UUID generate();

  // Accepts "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx", optionally prefixed with
  // "urn:uuid:". Case-insensitive. Returns nullopt on malformed input.
  static std::optional<UUID> parse(std::string_view text);

  std::string str() const;  // lowercase canonical form
  std::string urn() const { return "urn:uuid:" + str(); }

  int version() const { return bytes_[6] >> 4; }
  int variant_bits() const { return bytes_[8] >> 6; }  // 0b10 for RFC 4122
  bool is_nil() const;

  const std::array<std::uint8_t, 16>& bytes() const { return bytes_; }
  auto operator<=>(const UUID&) const = default;

 private:
  std::array<std::uint8_t, 16> bytes_{};
};

}  // namespace dcp
