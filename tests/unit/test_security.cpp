#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>


#include "dcp/core/error.hpp"
#include "dcp/core/hash.hpp"
#include "dcp/security/certificate.hpp"
#include "dcp/security/signature.hpp"

using namespace dcp;
using namespace dcp::sec;
using namespace std::chrono;
namespace fs = std::filesystem;

namespace {

const GeneratedChain& chain() {
  static const GeneratedChain g = [] {
    ChainOptions o;
    o.organization = "dcpmaker.test";
    o.organizational_unit = "unit tests";
    o.entity = "dcpmaker";
    return generate_chain(o);
  }();
  return g;
}

std::string read_text(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

// RFC 4514 escaping of the characters base64 can contain.
std::string escaped(const std::string& v) {
  std::string out;
  for (char ch : v) {
    if (ch == '+') out += '\\';
    out += ch;
  }
  return out;
}

// A minimal CPL-shaped document: the signer only needs the root's last
// element to be ReelList.
const std::string kDoc =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<CompositionPlaylist xmlns=\"http://www.smpte-ra.org/schemas/429-7/2006/CPL\">\n"
    "  <Id>urn:uuid:8f1c7a4e-1b53-4b2f-9c0e-3d7a1c2b4e5f</Id>\n"
    "  <AnnotationText>\xE6\xB8\xAC\xE8\xA9\xA6 &amp; test</AnnotationText>\n"
    "  <IssueDate>" + std::string("2026-12-03T00:00:00+00:00") + "</IssueDate>\n"
    "  <ReelList>\n"
    "    <Reel>\n"
    "      <Id>urn:uuid:0a6b2d7e-2f8c-4d1e-8b3a-5c9e7f1a2b3c</Id>\n"
    "    </Reel>\n"
    "  </ReelList>\n"
    "</CompositionPlaylist>\n";

void replace_once(std::string& s, const std::string& from, const std::string& to) {
  const auto at = s.find(from);
  REQUIRE(at != std::string::npos);
  s.replace(at, from.size(), to);
}

}  // namespace

TEST_CASE("certificates: generated chain follows ST 430-2", "[security][cert]") {
  const auto& c = chain().signer.chain;
  REQUIRE(c.size() == 3);
  const Certificate& leaf = c[0];
  const Certificate& inter = c[1];
  const Certificate& root = c[2];

  REQUIRE(leaf.common_name() == "CS.dcpmaker.LEAF");
  REQUIRE(inter.common_name() == ".dcpmaker.INTERMEDIATE");
  REQUIRE(root.common_name() == ".dcpmaker.ROOT");
  for (const auto& x : c) {
    REQUIRE(x.organization() == "dcpmaker.test");
    REQUIRE(x.dn_qualifier() == x.public_key_thumbprint());
    REQUIRE(x.dn_qualifier().size() == 28);  // base64 of 20 bytes
  }
  REQUIRE_FALSE(leaf.is_ca());
  REQUIRE(inter.is_ca());
  REQUIRE(root.is_ca());

  // RFC 2253: last RDN first.
  REQUIRE(root.subject_name() ==
          "dnQualifier=" + escaped(root.dn_qualifier()) + ",CN=.dcpmaker.ROOT,OU=unit tests,O=dcpmaker.test");
  REQUIRE(leaf.issuer_name() == inter.subject_name());
  REQUIRE(inter.issuer_name() == root.subject_name());
  REQUIRE(root.issuer_name() == root.subject_name());

  // Validity: same start, children end first, before 2038.
  REQUIRE(leaf.not_before() == root.not_before());
  REQUIRE(inter.not_before() == root.not_before());
  REQUIRE(leaf.not_after() < inter.not_after());
  REQUIRE(inter.not_after() < root.not_after());
  REQUIRE(root.not_after() <= sys_days(year{2038} / January / 1));
  REQUIRE(root.not_before() < system_clock::now());

  // Serial: decimal, positive, at most 63 bits.
  for (const auto& x : c) {
    const std::string s = x.serial_decimal();
    REQUIRE(!s.empty());
    REQUIRE(s.find_first_not_of("0123456789") == std::string::npos);
    REQUIRE(std::stoull(s) <= 0x7FFFFFFFFFFFFFFFull);
  }

  const auto f = check_chain(c, floor<seconds>(system_clock::now()) + hours(1));
  for (const auto& x : f) UNSCOPED_INFO(x.rule << ": " << x.message);
  REQUIRE(f.empty());
}

TEST_CASE("certificates: PEM and DER round trip, chain ordering", "[security][cert]") {
  const auto& c = chain().signer.chain;
  std::string pem;
  for (const auto& x : c) pem += x.pem();
  const auto back = Certificate::from_pem(pem);
  REQUIRE(back == c);
  REQUIRE(Certificate::from_der(c[1].der()) == c[1]);
  REQUIRE_THROWS_AS(Certificate::from_pem("not a certificate"), Error);
  auto bad = c[0].der();
  bad.push_back(0);
  REQUIRE_THROWS_AS(Certificate::from_der(bad), Error);

  REQUIRE(order_leaf_first({c[2], c[0], c[1]}) == c);
  REQUIRE(order_leaf_first({c[1], c[2], c[0]}) == c);
  REQUIRE_THROWS_AS(order_leaf_first({c[0], c[2]}), Error);  // gap
  REQUIRE_THROWS_AS(order_leaf_first({c[0], c[0], c[1]}), Error);
}

TEST_CASE("certificates: validation finds broken chains", "[security][cert]") {
  const auto& c = chain().signer.chain;

  SECTION("chain of two is only a warning (ST 430-2 6.2 step 16 recommends three)") {
    // Leaf + intermediate: the intermediate is not self-signed.
    const auto f = check_chain({c[1], c[2]}, std::nullopt);
    REQUIRE(has_rule(f, "CERT-CHAIN-LENGTH"));
    REQUIRE(has_rule(f, "CERT-BASIC-CONSTRAINTS"));  // a CA in the signer position
  }
  SECTION("IssueDate outside the validity period") {
    const auto f = check_chain(c, sys_days(year{2001} / January / 1));
    REQUIRE(has_rule(f, "CERT-VALIDITY"));
    REQUIRE(has_errors(f));
  }
  SECTION("wanted role missing") {
    const auto f = check_chain(c, std::nullopt, "SM");
    REQUIRE(has_rule(f, "CERT-ROLE"));
  }
  SECTION("leaf from another root") {
    ChainOptions o;
    o.organization = "dcpmaker.test";
    o.organizational_unit = "unit tests";
    const GeneratedChain other = generate_chain(o);
    // Same names, different keys: issuer names match, signatures and key ids do not.
    const auto f = check_chain({other.signer.chain[0], c[1], c[2]}, std::nullopt);
    REQUIRE(has_rule(f, "CERT-ISSUER"));
    REQUIRE(has_rule(f, "CERT-SIGNATURE"));
  }
  SECTION("organization differs across the chain") {
    ChainOptions o;
    o.organization = "someone.else";
    const GeneratedChain other = generate_chain(o);
    const auto f = check_chain({c[0], c[1], other.signer.chain[2]}, std::nullopt);
    REQUIRE(has_errors(f));
  }
}

TEST_CASE("certificates: names must be PrintableString", "[security][cert]") {
  ChainOptions o;
  o.organization = "\xE6\xB8\xAC\xE8\xA9\xA6";  // not PrintableString
  REQUIRE_THROWS_AS(generate_chain(o), Error);
  o.organization = "x";
  o.entity = "a_b";  // '_' is not PrintableString
  REQUIRE_THROWS_AS(generate_chain(o), Error);
  o.entity = "";
  REQUIRE_THROWS_AS(generate_chain(o), Error);
}

TEST_CASE("certificates: validity stops before 2038", "[security][cert]") {
  ChainOptions o;
  o.not_before = sys_days(year{2033} / January / 1);
  const GeneratedChain g = generate_chain(o);
  REQUIRE(g.signer.chain[2].not_after() == sys_days(year{2038} / January / 1));
  REQUIRE(g.signer.chain[0].not_after() == sys_days(year{2037} / December / 30));
}

TEST_CASE("keystore: encrypted keys, no overwrite, wrong passphrase", "[security][keystore]") {
  const fs::path dir = fs::temp_directory_path() / ("dcpmaker_keystore_" + std::to_string(std::random_device{}()));
  fs::remove_all(dir);
  REQUIRE_FALSE(keystore_exists(dir));
  save_keystore(dir, chain(), "correct horse");
  REQUIRE(keystore_exists(dir));
  for (const char* k : {"leaf.key", "intermediate.key", "root.key"}) {
    const std::string pem = read_text(dir / k);
    REQUIRE(pem.find("-----BEGIN ENCRYPTED PRIVATE KEY-----") == 0);
#if !defined(_WIN32)
    REQUIRE((fs::status(dir / k).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none);
#endif
  }
  const SigningIdentity id = load_signer(dir, "correct horse");
  REQUIRE(id.chain == chain().signer.chain);
  REQUIRE_THROWS_AS(load_signer(dir, "wrong"), Error);
  REQUIRE_THROWS_AS(load_signer(dir, ""), Error);
  REQUIRE_THROWS_AS(save_keystore(dir, chain(), "x"), Error);  // never overwrites

  // The loaded key signs documents that verify.
  const auto r = verify_document_signature(sign_document(kDoc, id));
  REQUIRE(r.findings.empty());

  const fs::path plain = dir / "plain";
  save_keystore(plain, chain(), "");
  REQUIRE(read_text(plain / "leaf.key").find("-----BEGIN PRIVATE KEY-----") == 0);
  REQUIRE(load_signer(plain, "").chain.size() == 3);
  fs::remove_all(dir);
}

TEST_CASE("XML-DSig: sign and verify (ST 429-7 6.13)", "[security][dsig]") {
  const std::string signed_doc = sign_document(kDoc, chain().signer);

  // Unsigned content is kept as it was.
  REQUIRE(signed_doc.find("<AnnotationText>\xE6\xB8\xAC\xE8\xA9\xA6 &amp; test</AnnotationText>") != std::string::npos);
  REQUIRE(signed_doc.find("<CompositionPlaylist xmlns=\"http://www.smpte-ra.org/schemas/429-7/2006/CPL\" "
                          "xmlns:dsig=\"http://www.w3.org/2000/09/xmldsig#\">") != std::string::npos);
  // Signer after ReelList, Signature last.
  const auto reel_list = signed_doc.find("</ReelList>");
  const auto signer = signed_doc.find("<Signer>");
  const auto signature = signed_doc.find("<dsig:Signature>");
  REQUIRE(reel_list < signer);
  REQUIRE(signer < signature);
  REQUIRE(signed_doc.find("</dsig:Signature>\n</CompositionPlaylist>") != std::string::npos);
  for (const char* uri : {"http://www.w3.org/TR/2001/REC-xml-c14n-20010315",
                          "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256",
                          "http://www.w3.org/2000/09/xmldsig#enveloped-signature",
                          "http://www.w3.org/2000/09/xmldsig#sha1"}) {
    REQUIRE(signed_doc.find(std::string("Algorithm=\"") + uri + "\"") != std::string::npos);
  }
  REQUIRE(signed_doc.find("<dsig:Reference URI=\"\">") != std::string::npos);

  const SignatureReport r = verify_document_signature(signed_doc);
  for (const auto& f : r.findings) UNSCOPED_INFO(f.rule << ": " << f.message);
  REQUIRE(r.is_signed);
  REQUIRE(r.findings.empty());
  REQUIRE(r.chain == chain().signer.chain);  // leaf first

  REQUIRE_FALSE(verify_document_signature(kDoc).is_signed);
  REQUIRE_THROWS_AS(sign_document(signed_doc, chain().signer), Error);  // already signed
}

TEST_CASE("XML-DSig: tampering is detected", "[security][dsig]") {
  const std::string good = sign_document(kDoc, chain().signer);

  SECTION("content changed") {
    std::string d = good;
    replace_once(d, "&amp; test", "&amp; tesT");
    REQUIRE(has_rule(verify_document_signature(d).findings, "SIG-DIGEST"));
  }
  SECTION("whitespace outside the root is not signed, inside it is") {
    std::string d = good;
    replace_once(d, "  <ReelList>", "   <ReelList>");
    REQUIRE(has_rule(verify_document_signature(d).findings, "SIG-DIGEST"));
  }
  SECTION("SignedInfo changed") {
    std::string d = good;
    replace_once(d, "<dsig:Reference URI=\"\">", "<dsig:Reference URI=\"\" >");  // same canonical form
    REQUIRE(verify_document_signature(d).findings.empty());
    replace_once(d, "#enveloped-signature", "#enveloped-signaturE");
    const auto f = verify_document_signature(d).findings;
    REQUIRE(has_rule(f, "SIG-ALGORITHM"));
  }
  SECTION("signature value changed") {
    std::string d = good;
    const auto at = d.find("<dsig:SignatureValue>") + std::string("<dsig:SignatureValue>").size();
    d[at] = d[at] == 'A' ? 'B' : 'A';
    REQUIRE(has_rule(verify_document_signature(d).findings, "SIG-VALUE"));
  }
  SECTION("Signer names another certificate") {
    std::string d = good;
    const std::string serial = chain().signer.chain[0].serial_decimal();
    replace_once(d, "<dsig:X509SerialNumber>" + serial, "<dsig:X509SerialNumber>1" + serial);
    REQUIRE(has_rule(verify_document_signature(d).findings, "SIG-SIGNER"));
  }
  SECTION("signed with a key that is not the leaf's") {
    ChainOptions o;
    o.organization = "dcpmaker.test";
    o.organizational_unit = "unit tests";
    SigningIdentity wrong = chain().signer;
    wrong.private_key_pem = generate_chain(o).signer.private_key_pem;
    REQUIRE(has_rule(verify_document_signature(sign_document(kDoc, wrong)).findings, "SIG-VALUE"));
  }
  SECTION("KeyInfo order root first is a warning") {
    // KeyInfo is outside the signed data: reorder the signed text.
    std::string d = good;
    const auto first = d.find("<dsig:X509Data>", d.find("<dsig:KeyInfo>"));
    const auto last_end = d.find("</dsig:KeyInfo>");
    const std::string block = d.substr(first, last_end - first);
    // Split the three X509Data blocks and write them root first.
    std::vector<std::string> parts;
    std::size_t p = 0;
    while (true) {
      const auto s = block.find("<dsig:X509Data>", p);
      if (s == std::string::npos) break;
      const auto e = block.find("</dsig:X509Data>", s) + std::string("</dsig:X509Data>").size();
      parts.push_back(block.substr(s, e - s));
      p = e;
    }
    REQUIRE(parts.size() == 3);
    std::string swapped = block;
    for (std::size_t i = 0; i < 3; ++i) replace_once(swapped, parts[i], "@@" + std::to_string(i) + "@@");
    for (std::size_t i = 0; i < 3; ++i) replace_once(swapped, "@@" + std::to_string(i) + "@@", parts[2 - i]);
    d.replace(first, last_end - first, swapped);
    const auto f = verify_document_signature(d).findings;  // KeyInfo is outside the signed data
    REQUIRE(has_rule(f, "SIG-KEYINFO"));
    REQUIRE_FALSE(has_errors(f));
  }
}

TEST_CASE("XML-DSig: documents of the wrong shape are refused", "[security][dsig]") {
  REQUIRE_THROWS_AS(sign_document("<a/>", chain().signer), Error);
  REQUIRE_THROWS_AS(sign_document("<a><ReelList/><b/></a>", chain().signer), Error);
  REQUIRE_THROWS_AS(sign_document("not xml", chain().signer), Error);
  REQUIRE(has_rule(verify_document_signature("not xml").findings, "SIG-PARSE"));
}

TEST_CASE("xs:dateTime parsing", "[security]") {
  REQUIRE(parse_xs_datetime("2026-12-03T10:00:00+08:00") == sys_days(year{2026} / December / 3) + hours(2));
  REQUIRE(parse_xs_datetime("2026-12-03T10:00:00Z") == sys_days(year{2026} / December / 3) + hours(10));
  REQUIRE(parse_xs_datetime("2026-12-03T10:00:00.5-01:30") == sys_days(year{2026} / December / 3) + hours(11) + minutes(30));
  REQUIRE(parse_xs_datetime("2026-12-03T10:00:00") == sys_days(year{2026} / December / 3) + hours(10));
  REQUIRE_FALSE(parse_xs_datetime("2026-13-03T10:00:00Z"));
  REQUIRE_FALSE(parse_xs_datetime("yesterday"));
}
