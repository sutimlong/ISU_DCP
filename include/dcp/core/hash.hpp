#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dcp {

// RFC 4648 base64 with padding (the encoding used by PKL <Hash>).
std::string base64_encode(std::span<const std::uint8_t> data);
std::vector<std::uint8_t> base64_decode(std::string_view text);  // throws dcp::Error

// Raw 20-byte SHA-1 digest.
std::array<std::uint8_t, 20> sha1(std::span<const std::uint8_t> data);

// SHA-1 digest as base64: the value of PKL/CPL <Hash> (ST 429-8).
std::string sha1_base64(std::span<const std::uint8_t> data);
std::string sha1_base64(std::string_view data);

// Streams the file; suitable for multi-GB MXF files. Throws dcp::Error on I/O failure.
std::string sha1_base64_file(const std::filesystem::path& path);

}  // namespace dcp
