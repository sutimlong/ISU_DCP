#include <catch2/catch_test_macros.hpp>
#include <set>

#include "dcp/core/uuid.hpp"

using dcp::UUID;

TEST_CASE("generated UUIDs are RFC 4122 version 4", "[uuid]") {
  std::set<std::string> seen;
  for (int i = 0; i < 1000; ++i) {
    const UUID u = UUID::generate();
    REQUIRE(u.version() == 4);
    REQUIRE(u.variant_bits() == 0b10);
    const std::string s = u.str();
    REQUIRE(s.size() == 36);
    REQUIRE(s[14] == '4');
    REQUIRE((s[19] == '8' || s[19] == '9' || s[19] == 'a' || s[19] == 'b'));
    seen.insert(s);
  }
  REQUIRE(seen.size() == 1000);
}

TEST_CASE("UUID urn form and round trip", "[uuid]") {
  const UUID u = UUID::generate();
  REQUIRE(u.urn() == "urn:uuid:" + u.str());
  REQUIRE(UUID::parse(u.urn()) == u);
  REQUIRE(UUID::parse(u.str()) == u);
}

TEST_CASE("UUID parsing", "[uuid]") {
  const auto u = UUID::parse("URN:UUID:0F8FAD5B-D9CB-469F-A165-70867728950E");
  REQUIRE(u);
  REQUIRE(u->str() == "0f8fad5b-d9cb-469f-a165-70867728950e");
  REQUIRE(u->version() == 4);

  REQUIRE_FALSE(UUID::parse(""));
  REQUIRE_FALSE(UUID::parse("0f8fad5b-d9cb-469f-a165-70867728950"));    // short
  REQUIRE_FALSE(UUID::parse("0f8fad5bxd9cb-469f-a165-70867728950e"));   // bad dash
  REQUIRE_FALSE(UUID::parse("0f8fad5b-d9cb-469f-a165-70867728950g"));   // bad hex
  REQUIRE_FALSE(UUID::parse("urn:uuid:0f8fad5b-d9cb-469f-a165-70867728950e0"));
  REQUIRE(UUID().is_nil());
}
