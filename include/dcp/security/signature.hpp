#pragma once
#include <string>
#include <vector>

#include "dcp/core/finding.hpp"
#include "dcp/security/certificate.hpp"

// Enveloped XML-DSig for CPLs and PKLs, as SMPTE ST 429-7:2006 6.12/6.13 and
// ST 429-8:2007 constrain it:
//   - <Signer>: one ds:X509Data with one ds:X509IssuerSerial (RFC 2253 name);
//   - <ds:Signature>: Reference URI="", one enveloped-signature Transform,
//     SHA-1 DigestMethod, inclusive C14N 1.0 without comments,
//     RSA-SHA256 SignatureMethod (RFC 4051), no ds:Object;
//   - KeyInfo: the whole chain, one ds:X509Data (X509IssuerSerial +
//     X509Certificate) per certificate, leaf first (ST 430-3 8.4 allows any
//     order; ClairMeta and several servers read the first one as the signer).
// Canonicalization uses libxml2's C14N (MIT) and signatures OpenSSL, so no
// xmlsec dependency; xmlsec1 --verify agrees with the output (tested).

namespace dcp::sec {

inline constexpr const char* kDsigNamespace = "http://www.w3.org/2000/09/xmldsig#";

// Signs a CPL or PKL document (UTF-8 text from write_cpl()/write_pkl()). The
// root's last child element must be ReelList or AssetList; Signer and
// ds:Signature are added after it, with the "dsig" prefix declared on the
// root. Everything else is kept byte for byte where the serializer allows.
// Throws dcp::Error if the document is already signed or not of that shape.
std::string sign_document(const std::string& xml, const SigningIdentity& signer);

struct SignatureReport {
  bool is_signed = false;           // Signer or Signature present
  std::vector<Certificate> chain;   // KeyInfo certificates, as listed
  std::vector<Finding> findings;    // SIG-* and CERT-* (check_chain at IssueDate)
};

// Checks the signature of a CPL or PKL. Rule ids:
//   SIG-PARSE      document is not well-formed XML
//   SIG-STRUCTURE  Signer without Signature (or the reverse), missing or extra
//                  elements, ds:Object present
//   SIG-ALGORITHM  a method other than the ST 429-7 6.13 ones
//   SIG-DIGEST     the document's digest does not match DigestValue
//   SIG-VALUE      SignatureValue does not verify with the signer's key
//   SIG-SIGNER     Signer does not identify a certificate in KeyInfo
//   SIG-KEYINFO    X509IssuerSerial does not match its certificate, or a
//                  certificate does not decode (warning: chain not leaf first)
// plus check_chain() findings (role "CS", at the document's IssueDate).
SignatureReport verify_document_signature(const std::string& xml);

}  // namespace dcp::sec
