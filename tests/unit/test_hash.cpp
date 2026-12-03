#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>

#include "dcp/core/error.hpp"
#include "dcp/core/hash.hpp"

// FIPS 180 / RFC 3174 test vectors, expressed as base64 of the 20-byte digest.

TEST_CASE("SHA-1 base64 known vectors", "[hash]") {
  REQUIRE(dcp::sha1_base64(std::string_view{""}) == "2jmj7l5rSw0yVb/vlWAYkK/YBwk=");
  REQUIRE(dcp::sha1_base64(std::string_view{"abc"}) == "qZk+NkcGgWq6PiVxeFDCbJzQ2J0=");
  REQUIRE(dcp::sha1_base64(std::string_view{"The quick brown fox jumps over the lazy dog"}) ==
          "L9ThxnotKPzthJ7hu3bnORuT6xI=");
}

TEST_CASE("SHA-1 of a file matches the in-memory digest", "[hash]") {
  const auto path = std::filesystem::temp_directory_path() / "dcp_hash_test.bin";
  std::string data;
  for (int i = 0; i < 5 * 1024 * 1024 + 17; ++i) data.push_back(static_cast<char>(i * 31 + 7));
  {
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
  }
  REQUIRE(dcp::sha1_base64_file(path) == dcp::sha1_base64(std::string_view{data}));
  std::filesystem::remove(path);
  REQUIRE_THROWS_AS(dcp::sha1_base64_file(path), dcp::Error);
}

TEST_CASE("base64 encode/decode (RFC 4648 vectors)", "[hash]") {
  const std::pair<std::string, std::string> vectors[] = {
      {"", ""}, {"f", "Zg=="}, {"fo", "Zm8="}, {"foo", "Zm9v"},
      {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"}};
  for (const auto& [plain, enc] : vectors) {
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(plain.data()), plain.size());
    REQUIRE(dcp::base64_encode(bytes) == enc);
    const auto dec = dcp::base64_decode(enc);
    REQUIRE(std::string(dec.begin(), dec.end()) == plain);
  }
  REQUIRE(dcp::base64_decode("Zm9v\nYmFy") == dcp::base64_decode("Zm9vYmFy"));
  REQUIRE_THROWS_AS(dcp::base64_decode("Zm9v!"), dcp::Error);
}
