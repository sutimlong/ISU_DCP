#include "dcp/security/signature.hpp"

#include <libxml/c14n.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlIO.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/sha.h>
#include <openssl/x509.h>

#include <cstring>
#include <memory>

#include "dcp/core/error.hpp"
#include "dcp/core/hash.hpp"

namespace dcp::sec {

namespace {

constexpr const char* kC14n = "http://www.w3.org/TR/2001/REC-xml-c14n-20010315";
constexpr const char* kC14nComments = "http://www.w3.org/TR/2001/REC-xml-c14n-20010315#WithComments";
constexpr const char* kRsaSha256 = "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256";
constexpr const char* kRsaSha1 = "http://www.w3.org/2000/09/xmldsig#rsa-sha1";
constexpr const char* kEnveloped = "http://www.w3.org/2000/09/xmldsig#enveloped-signature";
constexpr const char* kSha1 = "http://www.w3.org/2000/09/xmldsig#sha1";
constexpr const char* kSha256 = "http://www.w3.org/2001/04/xmlenc#sha256";

struct DocDeleter {
  void operator()(xmlDoc* d) const { xmlFreeDoc(d); }
};
using DocPtr = std::unique_ptr<xmlDoc, DocDeleter>;

const xmlChar* X(const char* s) { return reinterpret_cast<const xmlChar*>(s); }

DocPtr parse(const std::string& xml) {
  // No network, no entity substitution, whitespace kept (it is signed).
  return DocPtr(xmlReadMemory(xml.data(), static_cast<int>(xml.size()), "document.xml", nullptr,
                              XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING));
}

bool is(const xmlNode* n, const char* name, const char* ns) {
  return n && n->type == XML_ELEMENT_NODE && xmlStrEqual(n->name, X(name)) && n->ns &&
         xmlStrEqual(n->ns->href, X(ns));
}

bool is_local(const xmlNode* n, const char* name) {
  return n && n->type == XML_ELEMENT_NODE && xmlStrEqual(n->name, X(name));
}

std::vector<xmlNode*> elements(xmlNode* parent) {
  std::vector<xmlNode*> v;
  for (xmlNode* c = parent ? parent->children : nullptr; c; c = c->next) {
    if (c->type == XML_ELEMENT_NODE) v.push_back(c);
  }
  return v;
}

xmlNode* child(xmlNode* parent, const char* name, const char* ns) {
  for (xmlNode* c : elements(parent)) {
    if (is(c, name, ns)) return c;
  }
  return nullptr;
}

std::string text(const xmlNode* n) {
  if (!n) return {};
  xmlChar* s = xmlNodeGetContent(n);
  std::string out = s ? reinterpret_cast<const char*>(s) : "";
  xmlFree(s);
  return out;
}

std::string attr(const xmlNode* n, const char* name) {
  if (!n) return {};
  xmlChar* s = xmlGetProp(n, X(name));
  if (!s) return {};
  std::string out = reinterpret_cast<const char*>(s);
  xmlFree(s);
  return out;
}

std::string strip_space(const std::string& s) {
  std::string out;
  for (char c : s) {
    if (c != ' ' && c != '\t' && c != '\r' && c != '\n') out += c;
  }
  return out;
}

// --- Canonicalization ---------------------------------------------------------

struct Visibility {
  const xmlNode* exclude = nullptr;  // subtree left out (enveloped-signature transform)
  const xmlNode* only = nullptr;     // subtree kept (SignedInfo)
};

bool inside(const xmlNode* n, const xmlNode* top) {
  for (; n; n = n->parent) {
    if (n == top) return true;
  }
  return false;
}

// libxml2 passes namespace nodes as xmlNs* (with `parent` their element);
// every other node, attributes included, has a usable parent chain.
int visible(void* user, xmlNodePtr node, xmlNodePtr parent) {
  const auto* v = static_cast<const Visibility*>(user);
  const xmlNode* n = node->type == XML_NAMESPACE_DECL ? parent : node;
  if (!n) return 1;
  if (v->exclude && inside(n, v->exclude)) return 0;
  if (v->only && !inside(n, v->only)) return 0;
  return 1;
}

std::string c14n(xmlDoc* doc, const Visibility& v, bool with_comments) {
  xmlOutputBufferPtr out = xmlAllocOutputBuffer(nullptr);
  if (!out) throw Error("xml: out of memory");
  const int rc = xmlC14NExecute(doc, visible, const_cast<Visibility*>(&v), XML_C14N_1_0, nullptr,
                                with_comments ? 1 : 0, out);
  std::string s;
  if (rc >= 0) {
    s.assign(reinterpret_cast<const char*>(xmlOutputBufferGetContent(out)), xmlOutputBufferGetSize(out));
  }
  xmlOutputBufferClose(out);
  if (rc < 0) throw Error("xml: canonicalization failed");
  return s;
}

std::string digest_b64(const std::string& data, const EVP_MD* md) {
  unsigned char out[EVP_MAX_MD_SIZE];
  unsigned int n = 0;
  if (EVP_Digest(data.data(), data.size(), out, &n, md, nullptr) != 1) throw Error("digest failed");
  return base64_encode(std::span<const std::uint8_t>(out, n));
}

// --- Tree building ------------------------------------------------------------------

struct Builder {
  xmlDoc* doc;
  static std::string indent(int depth) { return "\n" + std::string(static_cast<std::size_t>(2 * depth), ' '); }
  void ws(xmlNode* parent, int depth) {
    const std::string s = indent(depth);
    xmlAddChild(parent, xmlNewDocText(doc, X(s.c_str())));
  }
  // The new element is written at `depth` (its parent at depth - 1).
  xmlNode* add(xmlNode* parent, xmlNs* ns, const char* name, int depth) {
    ws(parent, depth);
    xmlNode* e = xmlNewDocNode(doc, ns, X(name), nullptr);
    xmlAddChild(parent, e);
    return e;
  }
  xmlNode* leaf(xmlNode* parent, xmlNs* ns, const char* name, int depth, const std::string& value) {
    xmlNode* e = add(parent, ns, name, depth);
    if (!value.empty()) xmlNodeAddContent(e, X(value.c_str()));
    return e;
  }
  xmlNode* method(xmlNode* parent, xmlNs* ns, const char* name, int depth, const char* algorithm) {
    xmlNode* e = add(parent, ns, name, depth);
    xmlNewProp(e, X("Algorithm"), X(algorithm));
    return e;
  }
  void issuer_serial(xmlNode* x509data, xmlNs* ds, int depth, const Certificate& c) {
    xmlNode* is = add(x509data, ds, "X509IssuerSerial", depth);
    leaf(is, ds, "X509IssuerName", depth + 1, c.issuer_name());
    leaf(is, ds, "X509SerialNumber", depth + 1, c.serial_decimal());
    ws(is, depth);
  }
};

std::string serialize(xmlDoc* doc) {
  xmlChar* mem = nullptr;
  int size = 0;
  xmlDocDumpMemoryEnc(doc, &mem, &size, "UTF-8");
  if (!mem) throw Error("xml: serialization failed");
  std::string s(reinterpret_cast<const char*>(mem), static_cast<std::size_t>(size));
  xmlFree(mem);
  return s;
}

std::string rsa_sign(const std::string& data, const std::string& key_pem) {
  std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_mem_buf(key_pem.data(), static_cast<int>(key_pem.size())), BIO_free);
  std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
      PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, const_cast<char*>("")), EVP_PKEY_free);
  if (!key) {
    ERR_clear_error();
    throw Error("signing: cannot read the private key");
  }
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  std::size_t len = 0;
  if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1 ||
      EVP_DigestSign(ctx.get(), nullptr, &len, reinterpret_cast<const unsigned char*>(data.data()), data.size()) != 1) {
    ERR_clear_error();
    throw Error("signing: RSA-SHA256 failed");
  }
  std::vector<std::uint8_t> sig(len);
  if (EVP_DigestSign(ctx.get(), sig.data(), &len, reinterpret_cast<const unsigned char*>(data.data()), data.size()) != 1) {
    ERR_clear_error();
    throw Error("signing: RSA-SHA256 failed");
  }
  sig.resize(len);
  return base64_encode(sig);
}

// Base64 in 64-character lines without indentation, the layout xmlsec
// writes; some readers only strip line feeds before decoding.
std::string wrap(const std::string& b64) {
  std::string out;
  for (std::size_t i = 0; i < b64.size(); i += 64) {
    if (i) out += '\n';
    out += b64.substr(i, 64);
  }
  return out;
}

}  // namespace

std::string sign_document(const std::string& xml, const SigningIdentity& signer) {
  if (signer.chain.empty()) throw Error("signing: no certificate chain");
  DocPtr doc = parse(xml);
  if (!doc) throw Error("signing: document is not well-formed XML");
  xmlNode* root = xmlDocGetRootElement(doc.get());
  const std::vector<xmlNode*> kids = elements(root);
  if (kids.empty()) throw Error("signing: empty document");
  xmlNode* last = kids.back();
  if (!is_local(last, "ReelList") && !is_local(last, "AssetList")) {
    throw Error("signing: the root's last element must be ReelList (CPL) or AssetList (PKL); already signed?");
  }
  // Drop the whitespace after ReelList/AssetList; it is written again below.
  for (xmlNode* n = last->next; n;) {
    xmlNode* next = n->next;
    if (n->type != XML_TEXT_NODE || !xmlIsBlankNode(n)) throw Error("signing: unexpected content after ReelList/AssetList");
    xmlUnlinkNode(n);
    xmlFreeNode(n);
    n = next;
  }

  xmlNs* ds = xmlSearchNsByHref(doc.get(), root, X(kDsigNamespace));
  if (!ds) ds = xmlNewNs(root, X(kDsigNamespace), X("dsig"));
  if (!ds) throw Error("signing: cannot declare the dsig namespace prefix");
  Builder b{doc.get()};
  const Certificate& leaf = signer.chain.front();

  // <Signer> (in the document's own namespace).
  xmlNode* signer_el = b.add(root, root->ns, "Signer", 1);
  xmlNode* sd = b.add(signer_el, ds, "X509Data", 2);
  b.issuer_serial(sd, ds, 3, leaf);
  b.ws(sd, 2);
  b.ws(signer_el, 1);

  // <dsig:Signature>
  xmlNode* sig = b.add(root, ds, "Signature", 1);
  xmlNode* si = b.add(sig, ds, "SignedInfo", 2);
  b.method(si, ds, "CanonicalizationMethod", 3, kC14n);
  b.method(si, ds, "SignatureMethod", 3, kRsaSha256);
  xmlNode* ref = b.add(si, ds, "Reference", 3);
  xmlNewProp(ref, X("URI"), X(""));
  xmlNode* tr = b.add(ref, ds, "Transforms", 4);
  b.method(tr, ds, "Transform", 5, kEnveloped);
  b.ws(tr, 4);
  b.method(ref, ds, "DigestMethod", 4, kSha1);
  xmlNode* digest = b.add(ref, ds, "DigestValue", 4);
  b.ws(ref, 3);
  b.ws(si, 2);
  xmlNode* value = b.add(sig, ds, "SignatureValue", 2);
  xmlNode* ki = b.add(sig, ds, "KeyInfo", 2);
  for (const Certificate& c : signer.chain) {
    xmlNode* xd = b.add(ki, ds, "X509Data", 3);
    b.issuer_serial(xd, ds, 4, c);
    b.leaf(xd, ds, "X509Certificate", 4, wrap(base64_encode(c.der())));
    b.ws(xd, 3);
  }
  b.ws(ki, 2);
  b.ws(sig, 1);
  b.ws(root, 0);

  // Reference digest: whole document minus the Signature element.
  Visibility enveloped{sig, nullptr};
  xmlNodeAddContent(digest, X(digest_b64(c14n(doc.get(), enveloped, false), EVP_sha1()).c_str()));

  Visibility signed_info{nullptr, si};
  const std::string sv = rsa_sign(c14n(doc.get(), signed_info, false), signer.private_key_pem);
  xmlNodeAddContent(value, X(wrap(sv).c_str()));
  return serialize(doc.get());
}

SignatureReport verify_document_signature(const std::string& xml) {
  SignatureReport r;
  auto add = [&](const char* rule, Level level, const std::string& msg) { r.findings.push_back({rule, level, msg}); };
  DocPtr doc = parse(xml);
  if (!doc) {
    add("SIG-PARSE", Level::Error, "document is not well-formed XML");
    return r;
  }
  xmlNode* root = xmlDocGetRootElement(doc.get());
  xmlNode* signer = nullptr;
  xmlNode* sig = nullptr;
  for (xmlNode* c : elements(root)) {
    if (is_local(c, "Signer") && c->ns == root->ns) signer = c;
    if (is(c, "Signature", kDsigNamespace)) sig = c;
  }
  r.is_signed = signer || sig;
  if (!r.is_signed) return r;
  if (!signer || !sig) {
    add("SIG-STRUCTURE", Level::Error, signer ? "Signer without ds:Signature" : "ds:Signature without Signer");
    if (!sig) return r;
  }

  // SignedInfo and its methods.
  xmlNode* si = child(sig, "SignedInfo", kDsigNamespace);
  xmlNode* value = child(sig, "SignatureValue", kDsigNamespace);
  xmlNode* ki = child(sig, "KeyInfo", kDsigNamespace);
  if (child(sig, "Object", kDsigNamespace)) add("SIG-STRUCTURE", Level::Error, "ds:Object must not be present");
  if (!si || !value || !ki) {
    add("SIG-STRUCTURE", Level::Error, "ds:Signature needs SignedInfo, SignatureValue and KeyInfo");
    return r;
  }
  const std::string c14n_alg = attr(child(si, "CanonicalizationMethod", kDsigNamespace), "Algorithm");
  const std::string sig_alg = attr(child(si, "SignatureMethod", kDsigNamespace), "Algorithm");
  bool can_check = true;
  if (c14n_alg != kC14n) {
    add("SIG-ALGORITHM", Level::Error, "CanonicalizationMethod is '" + c14n_alg + "', ST 429-7 requires " + kC14n);
    can_check = c14n_alg == kC14nComments;
  }
  const EVP_MD* sig_md = nullptr;
  if (sig_alg == kRsaSha256) {
    sig_md = EVP_sha256();
  } else {
    add("SIG-ALGORITHM", Level::Error, "SignatureMethod is '" + sig_alg + "', ST 429-7 requires " + kRsaSha256);
    if (sig_alg == kRsaSha1) sig_md = EVP_sha1();
  }
  std::vector<xmlNode*> refs;
  for (xmlNode* c : elements(si)) {
    if (is(c, "Reference", kDsigNamespace)) refs.push_back(c);
  }
  const EVP_MD* digest_md = nullptr;
  xmlNode* ref = refs.size() == 1 ? refs[0] : nullptr;
  if (!ref) {
    add("SIG-STRUCTURE", Level::Error, "SignedInfo must hold exactly one Reference");
  } else {
    if (!xmlHasProp(ref, X("URI")) || !attr(ref, "URI").empty()) {
      add("SIG-STRUCTURE", Level::Error, "Reference URI must be \"\" (enveloped signature over the whole document)");
    }
    std::vector<std::string> transforms;
    for (xmlNode* t : elements(child(ref, "Transforms", kDsigNamespace))) transforms.push_back(attr(t, "Algorithm"));
    if (transforms.size() != 1 || transforms[0] != kEnveloped) {
      add("SIG-ALGORITHM", Level::Error, std::string("Reference must have exactly one Transform, ") + kEnveloped);
      can_check = can_check && transforms.size() == 1 && transforms[0] == kEnveloped;
    }
    const std::string dm = attr(child(ref, "DigestMethod", kDsigNamespace), "Algorithm");
    if (dm == kSha1) {
      digest_md = EVP_sha1();
    } else {
      add("SIG-ALGORITHM", Level::Error, "DigestMethod is '" + dm + "', ST 429-7 requires " + kSha1);
      if (dm == kSha256) digest_md = EVP_sha256();
    }
  }

  // Digest of the document without ds:Signature (Reference URI="" drops comments).
  if (ref && digest_md && can_check) {
    const std::string want = strip_space(text(child(ref, "DigestValue", kDsigNamespace)));
    Visibility enveloped{sig, nullptr};
    if (digest_b64(c14n(doc.get(), enveloped, false), digest_md) != want) {
      add("SIG-DIGEST", Level::Error, "document digest does not match DigestValue (the document was changed after signing)");
    }
  }

  // KeyInfo certificates.
  std::vector<std::pair<xmlNode*, Certificate>> listed;
  for (xmlNode* xd : elements(ki)) {
    if (!is(xd, "X509Data", kDsigNamespace)) continue;
    xmlNode* cert_el = child(xd, "X509Certificate", kDsigNamespace);
    xmlNode* is_el = child(xd, "X509IssuerSerial", kDsigNamespace);
    if (!cert_el || !is_el) {
      add("SIG-KEYINFO", Level::Error, "each KeyInfo X509Data needs X509IssuerSerial and X509Certificate");
      if (!cert_el) continue;
    }
    try {
      const auto der = base64_decode(strip_space(text(cert_el)));
      Certificate c = Certificate::from_der(der);
      if (is_el) {
        const std::string name = text(child(is_el, "X509IssuerName", kDsigNamespace));
        const std::string serial = strip_space(text(child(is_el, "X509SerialNumber", kDsigNamespace)));
        if (name != c.issuer_name()) {
          add("SIG-KEYINFO", Level::Error, "X509IssuerName '" + name + "' differs from the certificate's issuer '" +
                                               c.issuer_name() + "'");
        }
        if (serial != c.serial_decimal()) {
          add("SIG-KEYINFO", Level::Error, "X509SerialNumber " + serial + " differs from the certificate's " + c.serial_decimal());
        }
      }
      listed.emplace_back(xd, c);
      r.chain.push_back(std::move(c));
    } catch (const Error& e) {
      add("CERT-PARSE", Level::Error, std::string("KeyInfo certificate does not decode: ") + e.what());
    }
  }
  if (r.chain.empty()) {
    add("SIG-KEYINFO", Level::Error, "KeyInfo carries no certificate");
    return r;
  }

  // Signer -> certificate.
  const Certificate* leaf = nullptr;
  if (signer) {
    const std::vector<xmlNode*> sd = elements(signer);
    xmlNode* is_el = sd.size() == 1 && is(sd[0], "X509Data", kDsigNamespace)
                         ? child(sd[0], "X509IssuerSerial", kDsigNamespace) : nullptr;
    if (!is_el) {
      add("SIG-SIGNER", Level::Error, "Signer must hold one ds:X509Data with one ds:X509IssuerSerial");
    } else {
      const std::string name = text(child(is_el, "X509IssuerName", kDsigNamespace));
      const std::string serial = strip_space(text(child(is_el, "X509SerialNumber", kDsigNamespace)));
      for (const Certificate& c : r.chain) {
        if (c.issuer_name() == name && c.serial_decimal() == serial) leaf = &c;
      }
      if (!leaf) add("SIG-SIGNER", Level::Error, "Signer (" + name + ", " + serial + ") is not a KeyInfo certificate");
    }
  }
  if (leaf && !(*leaf == r.chain.front())) {
    add("SIG-KEYINFO", Level::Warning,
        "KeyInfo does not list the signer's certificate first (ST 430-3 allows any order; ClairMeta and some servers do not)");
  } else if (leaf) {
    try {
      if (order_leaf_first(r.chain) != r.chain) {
        add("SIG-KEYINFO", Level::Warning, "KeyInfo is not ordered leaf to root (ClairMeta expects that order)");
      }
    } catch (const Error&) {
      // check_chain reports it.
    }
  }

  // SignatureValue over the canonical SignedInfo.
  if (leaf && sig_md && can_check) {
    std::vector<std::uint8_t> sv;
    try {
      sv = base64_decode(strip_space(text(value)));
    } catch (const Error&) {
      add("SIG-VALUE", Level::Error, "SignatureValue is not base64");
    }
    Visibility signed_info{nullptr, si};
    const std::string data = c14n(doc.get(), signed_info, c14n_alg == kC14nComments);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    const bool ok = !sv.empty() && ctx &&
                    EVP_DigestVerifyInit(ctx.get(), nullptr, sig_md, nullptr, X509_get0_pubkey(leaf->get())) == 1 &&
                    EVP_DigestVerify(ctx.get(), sv.data(), sv.size(), reinterpret_cast<const unsigned char*>(data.data()),
                                     data.size()) == 1;
    ERR_clear_error();
    if (!ok && !sv.empty()) add("SIG-VALUE", Level::Error, "SignatureValue does not verify with the signer's public key");
  }

  std::optional<TimePoint> at;
  for (xmlNode* c : elements(root)) {
    if (is_local(c, "IssueDate") && c->ns == root->ns) at = parse_xs_datetime(text(c));
  }
  for (auto& f : check_chain(r.chain, at, "CS")) r.findings.push_back(std::move(f));
  return r;
}

}  // namespace dcp::sec
