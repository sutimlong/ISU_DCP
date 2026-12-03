#pragma once
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "dcp/core/finding.hpp"

struct x509_st;  // OpenSSL X509

// D-Cinema digital certificates (SMPTE ST 430-2:2017), with OpenSSL.
//
// Generated chains have three certificates (root -> intermediate -> leaf),
// as ST 430-2 6.2 step 16 recommends:
//   - RSA 2048, e = 65537, sha256WithRSAEncryption, X.509 v3, serial <= 63 bits.
//   - Names hold exactly O, OU, CN and dnQualifier, all PrintableString;
//     dnQualifier is the base64 SHA-1 public key thumbprint (5.3.1, 5.4).
//   - CN is "<roles>.<entity>": no roles for the two CAs (".dcpmaker.ROOT"),
//     "CS" (content signer) for the leaf.
//   - Extensions: BasicConstraints (critical; CA pathlen 1/0, leaf CA:false),
//     KeyUsage (critical; CAs keyCertSign only, leaf digitalSignature +
//     keyEncipherment), SubjectKeyIdentifier, AuthorityKeyIdentifier (key id
//     + issuer name + issuer serial).
//   - Validity nests (child inside parent, step 18) and ends before
//     2038-01-19, because some players overflow a signed 32-bit time.

namespace dcp::sec {

using TimePoint = std::chrono::sys_seconds;

class Certificate {
 public:
  // Throws dcp::Error if the bytes are not one DER X.509 certificate.
  static Certificate from_der(std::span<const std::uint8_t> der);
  // Every certificate in a PEM text, in order. Throws if there is none.
  static std::vector<Certificate> from_pem(std::string_view pem);

  const std::vector<std::uint8_t>& der() const { return der_; }
  std::string pem() const;

  // RFC 2253 distinguished names (as XML-DSig X509IssuerName wants), e.g.
  // "dnQualifier=8O8W8oYHlf+mzdbjjvYFtuJAFvc=,CN=.dcpmaker.ROOT,OU=ISU,O=dcpmaker.ISU"
  std::string subject_name() const;
  std::string issuer_name() const;
  std::string serial_decimal() const;
  std::string common_name() const;
  std::string organization() const;
  std::string dn_qualifier() const;            // as written in the subject name
  std::string public_key_thumbprint() const;   // computed (ST 430-2 5.4), base64
  TimePoint not_before() const;
  TimePoint not_after() const;
  bool is_ca() const;

  friend bool operator==(const Certificate& a, const Certificate& b) { return a.der_ == b.der_; }

  const x509_st* get() const { return x_.get(); }  // OpenSSL handle, owned by this object

 private:
  std::vector<std::uint8_t> der_;
  std::shared_ptr<x509_st> x_;
};

// The signer of CPLs and PKLs: certificate chain (leaf first, root last; the
// KeyInfo order) and the leaf's private key.
struct SigningIdentity {
  std::vector<Certificate> chain;
  std::string private_key_pem;  // PKCS#8 PEM, unencrypted, kept in memory only
};

struct ChainOptions {
  std::string organization = "dcpmaker.local";  // O: root of trust name, the same in every certificate
  std::string organizational_unit = "dcpmaker"; // OU
  std::string entity = "dcpmaker";              // CN after the roles
  int validity_days = 3640;                     // root; capped at 2038-01-01
  std::optional<TimePoint> not_before;          // default: now - 1 day
};

struct GeneratedChain {
  SigningIdentity signer;
  std::string root_key_pem;
  std::string intermediate_key_pem;
};

// Throws dcp::Error for names that are not PrintableString or empty.
GeneratedChain generate_chain(const ChainOptions& options = {});

// Keystore folder layout: root.pem, intermediate.pem, leaf.pem (certificates)
// and root.key, intermediate.key, leaf.key (PKCS#8; AES-256-CBC with PBKDF2
// when a passphrase is given, otherwise plain and readable by the owner only).
void save_keystore(const std::filesystem::path& dir, const GeneratedChain& chain, const std::string& passphrase);
bool keystore_exists(const std::filesystem::path& dir);
// Throws dcp::Error if files are missing, the passphrase is wrong, or the
// key does not belong to the leaf certificate.
SigningIdentity load_signer(const std::filesystem::path& dir, const std::string& passphrase);

// ST 430-2 6.2 validation of a chain given leaf first (any order is accepted;
// it is sorted by issuer). `at`: validity time (step 9), e.g. the document's
// IssueDate; nullopt skips that step. Rule ids:
//   CERT-PARSE, CERT-VERSION, CERT-EXTENSION, CERT-BASIC-CONSTRAINTS,
//   CERT-KEY-USAGE, CERT-ORGANIZATION, CERT-ROLE, CERT-VALIDITY,
//   CERT-ALGORITHM, CERT-KEY, CERT-DN-QUALIFIER, CERT-ISSUER, CERT-SIGNATURE,
//   CERT-CHAIN-LENGTH (warning < 3), CERT-NAME (PrintableString, attributes),
//   CERT-SERIAL
std::vector<Finding> check_chain(const std::vector<Certificate>& chain, std::optional<TimePoint> at,
                                 std::string_view desired_role = "CS");

// Orders a chain leaf first by following issuer -> subject. Throws dcp::Error
// if the certificates do not form a single chain.
std::vector<Certificate> order_leaf_first(std::vector<Certificate> chain);

// xs:dateTime ("2026-12-03T10:00:00+08:00", "...Z", fractional seconds
// allowed) to UTC. nullopt if it does not parse.
std::optional<TimePoint> parse_xs_datetime(std::string_view text);

}  // namespace dcp::sec
