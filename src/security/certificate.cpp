#include "dcp/security/certificate.hpp"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

#include "dcp/core/error.hpp"
#include "dcp/core/hash.hpp"

namespace dcp::sec {

namespace fs = std::filesystem;
using namespace std::chrono;

namespace {

template <class T, void (*F)(T*)>
struct Deleter {
  void operator()(T* p) const { F(p); }
};
using X509Ptr = std::unique_ptr<X509, Deleter<X509, X509_free>>;
using PkeyPtr = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY, EVP_PKEY_free>>;
using BioPtr = std::unique_ptr<BIO, Deleter<BIO, BIO_free_all>>;
using BnPtr = std::unique_ptr<BIGNUM, Deleter<BIGNUM, BN_free>>;
using ExtPtr = std::unique_ptr<X509_EXTENSION, Deleter<X509_EXTENSION, X509_EXTENSION_free>>;
using PubkeyPtr = std::unique_ptr<X509_PUBKEY, Deleter<X509_PUBKEY, X509_PUBKEY_free>>;
using BcPtr = std::unique_ptr<BASIC_CONSTRAINTS, Deleter<BASIC_CONSTRAINTS, BASIC_CONSTRAINTS_free>>;
using AkiPtr = std::unique_ptr<AUTHORITY_KEYID, Deleter<AUTHORITY_KEYID, AUTHORITY_KEYID_free>>;
using OctetPtr = std::unique_ptr<ASN1_OCTET_STRING, Deleter<ASN1_OCTET_STRING, ASN1_OCTET_STRING_free>>;

// Collects and clears OpenSSL's error queue.
[[noreturn]] void fail(const std::string& what) {
  std::string detail;
  while (unsigned long e = ERR_get_error()) {
    char buf[256];
    ERR_error_string_n(e, buf, sizeof buf);
    detail += detail.empty() ? ": " : "; ";
    detail += buf;
  }
  throw Error(what + detail);
}

BioPtr mem_bio(std::string_view s) {
  BioPtr b(BIO_new_mem_buf(s.data(), static_cast<int>(s.size())));
  if (!b) fail("BIO_new_mem_buf");
  return b;
}

std::string bio_string(BIO* b) {
  char* data = nullptr;
  const long n = BIO_get_mem_data(b, &data);
  return n > 0 ? std::string(data, static_cast<std::size_t>(n)) : std::string();
}

// SHA-1 over the subjectPublicKey BIT STRING contents, i.e. the DER
// RSAPublicKey (ST 430-2 5.4), base64.
std::string thumbprint(X509_PUBKEY* pk) {
  const unsigned char* data = nullptr;
  int len = 0;
  if (X509_PUBKEY_get0_param(nullptr, &data, &len, nullptr, pk) != 1) fail("X509_PUBKEY_get0_param");
  return sha1_base64(std::span<const std::uint8_t>(data, static_cast<std::size_t>(len)));
}

TimePoint to_time_point(const ASN1_TIME* t) {
  std::tm tm{};
  if (ASN1_TIME_to_tm(t, &tm) != 1) throw Error("certificate: bad validity time");
  const year_month_day ymd{year{tm.tm_year + 1900}, month{static_cast<unsigned>(tm.tm_mon + 1)},
                           day{static_cast<unsigned>(tm.tm_mday)}};
  return sys_days(ymd) + hours(tm.tm_hour) + minutes(tm.tm_min) + seconds(tm.tm_sec);
}

std::time_t to_time_t(TimePoint t) { return static_cast<std::time_t>(t.time_since_epoch().count()); }

std::string entry_utf8(const X509_NAME_ENTRY* e) {
  unsigned char* out = nullptr;
  const int n = ASN1_STRING_to_UTF8(&out, X509_NAME_ENTRY_get_data(e));
  if (n < 0) return {};
  std::string s(reinterpret_cast<char*>(out), static_cast<std::size_t>(n));
  OPENSSL_free(out);
  return s;
}

std::string first_entry(const X509_NAME* name, int nid) {
  const int i = X509_NAME_get_index_by_NID(name, nid, -1);
  return i < 0 ? std::string() : entry_utf8(X509_NAME_get_entry(name, i));
}

// RFC 4514 2.4 value escaping, as Python's cryptography rfc4514_string does
// (ClairMeta compares X509IssuerName with that string).
std::string escape_dn_value(const std::string& v) {
  std::string out;
  for (char c : v) {
    switch (c) {
      case '\\': case '"': case '+': case ',': case ';': case '<': case '>': out += '\\'; out += c; break;
      case '\0': out += "\\00"; break;
      default: out += c;
    }
  }
  if (!out.empty() && (out[0] == '#' || out[0] == ' ')) out.insert(out.begin(), '\\');
  if (!v.empty() && v.back() == ' ') out.insert(out.end() - 1, '\\');
  return out;
}

// RFC 2253 / 4514: RDNs last to first, ',' between RDNs, '+' inside one.
std::string rfc2253(const X509_NAME* name) {
  std::string out;
  int prev_set = -1;
  for (int i = X509_NAME_entry_count(name) - 1; i >= 0; --i) {
    const X509_NAME_ENTRY* e = X509_NAME_get_entry(name, i);
    const int set = X509_NAME_ENTRY_set(e);
    if (!out.empty()) out += set == prev_set ? '+' : ',';
    prev_set = set;
    const ASN1_OBJECT* obj = X509_NAME_ENTRY_get_object(e);
    const char* key = nullptr;
    switch (OBJ_obj2nid(obj)) {
      case NID_commonName: key = "CN"; break;
      case NID_localityName: key = "L"; break;
      case NID_stateOrProvinceName: key = "ST"; break;
      case NID_organizationName: key = "O"; break;
      case NID_organizationalUnitName: key = "OU"; break;
      case NID_countryName: key = "C"; break;
      case NID_streetAddress: key = "STREET"; break;
      case NID_domainComponent: key = "DC"; break;
      case NID_userId: key = "UID"; break;
      case NID_dnQualifier: key = "dnQualifier"; break;
      default: break;
    }
    if (key) {
      out += key;
    } else {
      char oid[128];
      OBJ_obj2txt(oid, sizeof oid, obj, 1);
      out += oid;
    }
    out += '=';
    out += escape_dn_value(entry_utf8(e));
  }
  return out;
}

X509Ptr parse_der(std::span<const std::uint8_t> der) {
  const unsigned char* p = der.data();
  X509Ptr x(d2i_X509(nullptr, &p, static_cast<long>(der.size())));
  if (!x) fail("certificate is not DER X.509");
  if (p != der.data() + der.size()) throw Error("certificate: trailing bytes after the DER structure");
  return x;
}

std::vector<std::uint8_t> to_der(const X509* x) {
  unsigned char* out = nullptr;
  const int n = i2d_X509(x, &out);
  if (n <= 0) fail("i2d_X509");
  std::vector<std::uint8_t> v(out, out + n);
  OPENSSL_free(out);
  return v;
}

PkeyPtr read_private_key(const std::string& pem, const std::string& passphrase) {
  BioPtr b = mem_bio(pem);
  PkeyPtr k(PEM_read_bio_PrivateKey(b.get(), nullptr, nullptr, const_cast<char*>(passphrase.c_str())));
  if (!k) fail("cannot read private key (wrong passphrase?)");
  return k;
}

std::string write_private_key(EVP_PKEY* key, const std::string& passphrase) {
  BioPtr b(BIO_new(BIO_s_mem()));
  const EVP_CIPHER* cipher = passphrase.empty() ? nullptr : EVP_aes_256_cbc();
  // PKCS#8; with a cipher OpenSSL 3 uses PBES2 + PBKDF2 (HMAC-SHA256).
  if (PEM_write_bio_PKCS8PrivateKey(b.get(), key, cipher, passphrase.empty() ? nullptr : passphrase.data(),
                                    static_cast<int>(passphrase.size()), nullptr, nullptr) != 1) {
    fail("PEM_write_bio_PKCS8PrivateKey");
  }
  return bio_string(b.get());
}

bool is_printable_string(std::string_view s) {
  // X.680 PrintableString: A-Z a-z 0-9 space ' ( ) + , - . / : = ?
  static const std::string extra = " '()+,-./:=?";
  return std::all_of(s.begin(), s.end(), [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           extra.find(c) != std::string::npos;
  });
}

void add_name_entry(X509_NAME* name, int nid, const std::string& value) {
  if (X509_NAME_add_entry_by_NID(name, nid, V_ASN1_PRINTABLESTRING,
                                 reinterpret_cast<const unsigned char*>(value.data()),
                                 static_cast<int>(value.size()), -1, 0) != 1) {
    fail("X509_NAME_add_entry_by_NID");
  }
}

void add_ext(X509* x, X509V3_CTX* ctx, int nid, const char* value) {
  ExtPtr e(X509V3_EXT_nconf_nid(nullptr, ctx, nid, value));
  if (!e || X509_add_ext(x, e.get(), -1) != 1) fail(std::string("certificate extension ") + OBJ_nid2sn(nid));
}

struct Made {
  X509Ptr cert;
  PkeyPtr key;
};

// path_len < 0: leaf (CA:FALSE). issuer null: self-signed root.
Made make_certificate(const ChainOptions& o, const std::string& cn, const Made* issuer, int path_len, TimePoint not_before,
                      TimePoint not_after) {
  Made m;
  m.key.reset(EVP_RSA_gen(2048));  // e = 65537
  if (!m.key) fail("RSA key generation");
  m.cert.reset(X509_new());
  X509* x = m.cert.get();
  if (!x || X509_set_version(x, X509_VERSION_3) != 1) fail("X509_new");

  // Serial: random, positive, at most 63 bits (ST 430-2: unsigned, <= 64 bits).
  std::array<unsigned char, 8> rnd{};
  if (RAND_bytes(rnd.data(), static_cast<int>(rnd.size())) != 1) fail("RAND_bytes");
  rnd[0] &= 0x7F;
  rnd[0] |= 0x01;  // never zero, never short
  BnPtr bn(BN_bin2bn(rnd.data(), static_cast<int>(rnd.size()), nullptr));
  if (!bn || !BN_to_ASN1_INTEGER(bn.get(), X509_get_serialNumber(x))) fail("serial number");

  PubkeyPtr pub;
  {
    X509_PUBKEY* p = nullptr;
    if (X509_PUBKEY_set(&p, m.key.get()) != 1) fail("X509_PUBKEY_set");
    pub.reset(p);
  }
  X509_NAME* subject = X509_get_subject_name(x);
  add_name_entry(subject, NID_organizationName, o.organization);
  add_name_entry(subject, NID_organizationalUnitName, o.organizational_unit);
  add_name_entry(subject, NID_commonName, cn);
  add_name_entry(subject, NID_dnQualifier, thumbprint(pub.get()));
  if (X509_set_issuer_name(x, issuer ? X509_get_subject_name(issuer->cert.get()) : subject) != 1) fail("issuer name");

  // ASN1_TIME_set picks UTCTime up to 2049 and GeneralizedTime after (RFC 5280).
  if (!ASN1_TIME_set(X509_getm_notBefore(x), to_time_t(not_before)) ||
      !ASN1_TIME_set(X509_getm_notAfter(x), to_time_t(not_after))) {
    fail("validity");
  }
  if (X509_set_pubkey(x, m.key.get()) != 1) fail("X509_set_pubkey");

  X509V3_CTX ctx;
  X509V3_set_ctx(&ctx, issuer ? issuer->cert.get() : x, x, nullptr, nullptr, 0);
  if (path_len >= 0) {
    const std::string bc = "critical,CA:TRUE,pathlen:" + std::to_string(path_len);
    add_ext(x, &ctx, NID_basic_constraints, bc.c_str());
    add_ext(x, &ctx, NID_key_usage, "critical,keyCertSign");
  } else {
    add_ext(x, &ctx, NID_basic_constraints, "critical,CA:FALSE");
    add_ext(x, &ctx, NID_key_usage, "critical,digitalSignature,keyEncipherment");
  }
  add_ext(x, &ctx, NID_subject_key_identifier, "hash");
  // Key id of the issuer plus the issuer's own issuer name and serial; the
  // root refers to itself (ST 430-2 requires the extension on every certificate).
  add_ext(x, &ctx, NID_authority_key_identifier, "keyid:always,issuer:always");

  if (X509_sign(x, issuer ? issuer->key.get() : m.key.get(), EVP_sha256()) <= 0) fail("X509_sign");
  return m;
}

void write_file(const fs::path& p, const std::string& data, bool secret) {
  if (fs::exists(p)) throw Error("keystore: " + p.string() + " already exists; not overwriting");
#if !defined(_WIN32)
  if (secret) {
    const int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) throw Error("keystore: cannot create " + p.string());
    std::size_t off = 0;
    while (off < data.size()) {
      const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
      if (n <= 0) {
        ::close(fd);
        throw Error("keystore: write failed: " + p.string());
      }
      off += static_cast<std::size_t>(n);
    }
    if (::close(fd) != 0) throw Error("keystore: write failed: " + p.string());
    return;
  }
#endif
  std::ofstream out(p, std::ios::binary);
  if (!out) throw Error("keystore: cannot create " + p.string());
  out << data;
  if (!out) throw Error("keystore: write failed: " + p.string());
  if (secret) fs::permissions(p, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);
}

std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  if (!in) throw Error("keystore: cannot read " + p.string());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

const X509* raw(const Certificate& c) { return c.get(); }
X509* mut(const Certificate& c) { return const_cast<X509*>(c.get()); }  // OpenSSL getters that are not const-correct

std::string label(const Certificate& c, std::size_t index) {
  return "certificate " + std::to_string(index + 1) + " (" + c.common_name() + ")";
}

}  // namespace

// --- Certificate -----------------------------------------------------------

Certificate Certificate::from_der(std::span<const std::uint8_t> der) {
  X509Ptr x = parse_der(der);
  Certificate c;
  c.der_.assign(der.begin(), der.end());
  // ST 430-2 6.2 step 1: DER only. Re-encoding a BER certificate changes it.
  if (to_der(x.get()) != c.der_) throw Error("certificate is not DER encoded");
  c.x_ = std::shared_ptr<x509_st>(x.release(), X509_free);
  return c;
}

std::vector<Certificate> Certificate::from_pem(std::string_view pem) {
  BioPtr b = mem_bio(pem);
  std::vector<Certificate> out;
  while (X509* raw_cert = PEM_read_bio_X509(b.get(), nullptr, nullptr, nullptr)) {
    X509Ptr x(raw_cert);
    const auto der = to_der(x.get());
    out.push_back(from_der(der));
  }
  ERR_clear_error();  // the read past the last certificate leaves PEM_R_NO_START_LINE
  if (out.empty()) throw Error("no PEM certificate found");
  return out;
}

std::string Certificate::pem() const {
  BioPtr b(BIO_new(BIO_s_mem()));
  if (PEM_write_bio_X509(b.get(), mut(*this)) != 1) fail("PEM_write_bio_X509");
  return bio_string(b.get());
}

std::string Certificate::subject_name() const { return rfc2253(X509_get_subject_name(raw(*this))); }
std::string Certificate::issuer_name() const { return rfc2253(X509_get_issuer_name(raw(*this))); }

std::string Certificate::serial_decimal() const {
  BnPtr bn(ASN1_INTEGER_to_BN(X509_get0_serialNumber(raw(*this)), nullptr));
  if (!bn) fail("serial number");
  char* s = BN_bn2dec(bn.get());
  std::string out(s);
  OPENSSL_free(s);
  return out;
}

std::string Certificate::common_name() const { return first_entry(X509_get_subject_name(raw(*this)), NID_commonName); }
std::string Certificate::organization() const {
  return first_entry(X509_get_subject_name(raw(*this)), NID_organizationName);
}
std::string Certificate::dn_qualifier() const { return first_entry(X509_get_subject_name(raw(*this)), NID_dnQualifier); }

std::string Certificate::public_key_thumbprint() const {
  const ASN1_BIT_STRING* bits = X509_get0_pubkey_bitstr(raw(*this));
  if (!bits) fail("no public key");
  return sha1_base64(std::span<const std::uint8_t>(ASN1_STRING_get0_data(bits),
                                                   static_cast<std::size_t>(ASN1_STRING_length(bits))));
}

TimePoint Certificate::not_before() const { return to_time_point(X509_get0_notBefore(raw(*this))); }
TimePoint Certificate::not_after() const { return to_time_point(X509_get0_notAfter(raw(*this))); }

bool Certificate::is_ca() const {
  int crit = 0;
  BcPtr bc(static_cast<BASIC_CONSTRAINTS*>(X509_get_ext_d2i(raw(*this), NID_basic_constraints, &crit, nullptr)));
  return bc && bc->ca;
}

// --- Generation and keystore ----------------------------------------------------

GeneratedChain generate_chain(const ChainOptions& o) {
  for (const auto* s : {&o.organization, &o.organizational_unit, &o.entity}) {
    if (s->empty() || !is_printable_string(*s)) {
      throw Error("certificate name '" + *s + "' must be a non-empty PrintableString (A-Z a-z 0-9 space '()+,-./:=?)");
    }
  }
  if (o.validity_days < 3) throw Error("certificate validity must be at least 3 days");

  // A day back, so an IssueDate read without its time zone (ClairMeta does)
  // still falls inside the validity period anywhere from UTC-12 to UTC+14.
  const TimePoint nb = o.not_before.value_or(floor<seconds>(system_clock::now()) - days(1));
  // Some players store times in a signed 32-bit time_t (overflow 2038-01-19).
  const TimePoint cap = sys_days(year{2038} / January / 1);
  const TimePoint root_end = std::min(nb + days(o.validity_days), cap);
  if (root_end <= nb + days(2)) throw Error("certificate validity would end before it starts (start too close to 2038)");

  // Children end earlier than parents (ST 430-2 6.2 step 18).
  Made root = make_certificate(o, "." + o.entity + ".ROOT", nullptr, 1, nb, root_end);
  Made inter = make_certificate(o, "." + o.entity + ".INTERMEDIATE", &root, 0, nb, root_end - days(1));
  Made leaf = make_certificate(o, "CS." + o.entity + ".LEAF", &inter, -1, nb, root_end - days(2));

  GeneratedChain g;
  for (Made* m : {&leaf, &inter, &root}) g.signer.chain.push_back(Certificate::from_der(to_der(m->cert.get())));
  g.signer.private_key_pem = write_private_key(leaf.key.get(), "");
  g.intermediate_key_pem = write_private_key(inter.key.get(), "");
  g.root_key_pem = write_private_key(root.key.get(), "");
  return g;
}

void save_keystore(const fs::path& dir, const GeneratedChain& chain, const std::string& passphrase) {
  if (chain.signer.chain.size() != 3) throw Error("keystore: expected a chain of three certificates");
  fs::create_directories(dir);
#if !defined(_WIN32)
  fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace);
#endif
  const auto key = [&](const std::string& pem) {
    PkeyPtr k = read_private_key(pem, "");
    return write_private_key(k.get(), passphrase);
  };
  // Check everything first, then write (nothing is overwritten).
  const std::string leaf_key = key(chain.signer.private_key_pem);
  const std::string inter_key = key(chain.intermediate_key_pem);
  const std::string root_key = key(chain.root_key_pem);
  for (const char* n : {"leaf.pem", "intermediate.pem", "root.pem", "leaf.key", "intermediate.key", "root.key"}) {
    if (fs::exists(dir / n)) throw Error("keystore: " + (dir / n).string() + " already exists; not overwriting");
  }
  write_file(dir / "leaf.pem", chain.signer.chain[0].pem(), false);
  write_file(dir / "intermediate.pem", chain.signer.chain[1].pem(), false);
  write_file(dir / "root.pem", chain.signer.chain[2].pem(), false);
  write_file(dir / "leaf.key", leaf_key, true);
  write_file(dir / "intermediate.key", inter_key, true);
  write_file(dir / "root.key", root_key, true);
}

bool keystore_exists(const fs::path& dir) {
  return fs::is_regular_file(dir / "leaf.pem") && fs::is_regular_file(dir / "leaf.key");
}

SigningIdentity load_signer(const fs::path& dir, const std::string& passphrase) {
  SigningIdentity id;
  std::vector<Certificate> certs;
  for (const char* n : {"leaf.pem", "intermediate.pem", "root.pem"}) {
    for (auto& c : Certificate::from_pem(read_file(dir / n))) certs.push_back(std::move(c));
  }
  id.chain = order_leaf_first(certs);
  PkeyPtr key = read_private_key(read_file(dir / "leaf.key"), passphrase);
  if (X509_check_private_key(raw(id.chain.front()), key.get()) != 1) {
    ERR_clear_error();
    throw Error("keystore: leaf.key does not belong to the leaf certificate");
  }
  id.private_key_pem = write_private_key(key.get(), "");
  return id;
}

// --- Validation ------------------------------------------------------------------

std::vector<Certificate> order_leaf_first(std::vector<Certificate> chain) {
  const std::size_t n = chain.size();
  if (n == 0) throw Error("empty certificate chain");
  for (std::size_t i = 0; i < n; ++i) {
    for (std::size_t j = i + 1; j < n; ++j) {
      if (chain[i] == chain[j]) throw Error("certificate chain lists the same certificate twice");
    }
  }
  // parent[i]: the other certificate whose subject is i's issuer.
  std::vector<int> parent(n, -1);
  std::vector<bool> is_parent(n, false);
  for (std::size_t i = 0; i < n; ++i) {
    for (std::size_t j = 0; j < n; ++j) {
      if (i != j && X509_NAME_cmp(X509_get_issuer_name(raw(chain[i])), X509_get_subject_name(raw(chain[j]))) == 0) {
        if (parent[i] >= 0) throw Error("certificate chain is ambiguous (two possible issuers)");
        parent[i] = static_cast<int>(j);
        is_parent[j] = true;
      }
    }
  }
  int leaf = -1;
  for (std::size_t i = 0; i < n; ++i) {
    if (!is_parent[i]) {
      if (leaf >= 0) throw Error("certificates do not form a single chain");
      leaf = static_cast<int>(i);
    }
  }
  if (leaf < 0) throw Error("certificate chain has a loop");
  std::vector<Certificate> out;
  for (int i = leaf; i >= 0 && out.size() <= n; i = parent[static_cast<std::size_t>(i)]) {
    out.push_back(chain[static_cast<std::size_t>(i)]);
  }
  if (out.size() != n) throw Error("certificates do not form a single chain");
  return out;
}

std::vector<Finding> check_chain(const std::vector<Certificate>& input, std::optional<TimePoint> at,
                                 std::string_view desired_role) {
  std::vector<Finding> f;
  auto add = [&](const char* rule, Level level, const std::string& msg) { f.push_back({rule, level, msg}); };
  if (input.empty()) {
    add("CERT-CHAIN-LENGTH", Level::Error, "no certificates");
    return f;
  }
  std::vector<Certificate> chain;
  try {
    chain = order_leaf_first(input);
  } catch (const Error& e) {
    add("CERT-ISSUER", Level::Error, e.what());
    chain = input;
  }

  const TimePoint now = floor<seconds>(system_clock::now());
  const TimePoint int32_end = TimePoint(seconds(2147483647));

  for (std::size_t i = 0; i < chain.size(); ++i) {
    const Certificate& c = chain[i];
    const X509* x = raw(c);
    const std::string who = label(c, i);
    const bool leaf = i == 0;

    // Step 2
    if (X509_get_version(x) != X509_VERSION_3) add("CERT-VERSION", Level::Error, who + ": not an X.509 v3 certificate");

    // Step 3/4: extensions.
    bool has_bc = false, has_ku = false, has_ski = false, has_aki = false;
    for (int k = 0; k < X509_get_ext_count(x); ++k) {
      X509_EXTENSION* e = X509_get_ext(x, k);
      const int nid = OBJ_obj2nid(X509_EXTENSION_get_object(e));
      switch (nid) {
        case NID_basic_constraints: has_bc = true; break;
        case NID_key_usage: has_ku = true; break;
        case NID_subject_key_identifier: has_ski = true; break;
        case NID_authority_key_identifier: has_aki = true; break;
        default:
          if (X509_EXTENSION_get_critical(e)) {
            char oid[128];
            OBJ_obj2txt(oid, sizeof oid, X509_EXTENSION_get_object(e), 1);
            add("CERT-EXTENSION", Level::Error, who + ": unrecognized critical extension " + oid);
          }
      }
    }
    if (!has_bc) add("CERT-EXTENSION", Level::Error, who + ": BasicConstraints is missing");
    if (!has_ku) add("CERT-EXTENSION", Level::Error, who + ": KeyUsage is missing");
    if (!has_aki) add("CERT-EXTENSION", Level::Error, who + ": AuthorityKeyIdentifier is missing");
    if (!has_ski) {
      add("CERT-EXTENSION", Level::Warning,
          who + ": SubjectKeyIdentifier is missing (ClairMeta and some servers require it)");
    }

    // Step 4: names. ST 430-2 5.3: O, OU, CN, dnQualifier, once each, PrintableString.
    for (const X509_NAME* name : {X509_get_subject_name(x), X509_get_issuer_name(x)}) {
      const char* which = name == X509_get_subject_name(x) ? "subject" : "issuer";
      int counts[4] = {0, 0, 0, 0};
      for (int k = 0; k < X509_NAME_entry_count(name); ++k) {
        const X509_NAME_ENTRY* e = X509_NAME_get_entry(name, k);
        const int nid = OBJ_obj2nid(X509_NAME_ENTRY_get_object(e));
        const int idx = nid == NID_organizationName ? 0 : nid == NID_organizationalUnitName ? 1
                      : nid == NID_commonName ? 2 : nid == NID_dnQualifier ? 3 : -1;
        if (idx < 0) {
          char oid[128];
          OBJ_obj2txt(oid, sizeof oid, X509_NAME_ENTRY_get_object(e), 0);
          add("CERT-NAME", Level::Error, who + ": " + which + " has attribute " + oid + " (only O, OU, CN, dnQualifier)");
          continue;
        }
        ++counts[idx];
        if (ASN1_STRING_type(X509_NAME_ENTRY_get_data(e)) != V_ASN1_PRINTABLESTRING) {
          add("CERT-NAME", Level::Error, who + ": " + which + " attribute is not a PrintableString");
        }
      }
      static const char* names[4] = {"O", "OU", "CN", "dnQualifier"};
      for (int k = 0; k < 4; ++k) {
        if (counts[k] != 1) {
          add("CERT-NAME", Level::Error,
              who + ": " + which + " has " + std::to_string(counts[k]) + " " + names[k] + " attributes (1 required)");
        }
      }
    }

    // Serial (issuer rule; reported as a warning, as 6.2 says validators need not check it).
    {
      const ASN1_INTEGER* s = X509_get0_serialNumber(x);
      std::uint64_t v = 0;
      if (ASN1_STRING_type(s) == V_ASN1_NEG_INTEGER || ASN1_INTEGER_get_uint64(&v, s) != 1) {
        ERR_clear_error();
        add("CERT-SERIAL", Level::Warning, who + ": serial number is negative or longer than 64 bits");
      }
    }

    // Step 5/6.
    int crit = 0;
    BcPtr bc(static_cast<BASIC_CONSTRAINTS*>(X509_get_ext_d2i(x, NID_basic_constraints, &crit, nullptr)));
    const bool ca = bc && bc->ca;
    if (bc) {
      if (ca && (!bc->pathlen || ASN1_INTEGER_get(bc->pathlen) < 0)) {
        add("CERT-BASIC-CONSTRAINTS", Level::Error, who + ": CA without a PathLenConstraint >= 0");
      }
      if (!ca && bc->pathlen && ASN1_INTEGER_get(bc->pathlen) != 0) {
        add("CERT-BASIC-CONSTRAINTS", Level::Error, who + ": not a CA but has a non-zero PathLenConstraint");
      }
    }
    if (leaf && ca) add("CERT-BASIC-CONSTRAINTS", Level::Error, who + ": the signer (leaf) certificate is a CA");
    if (!leaf && !ca) add("CERT-BASIC-CONSTRAINTS", Level::Error, who + ": issuer certificate is not a CA");
    if (has_ku) {
      const std::uint32_t ku = X509_get_key_usage(mut(c));
      if (ca) {
        if (!(ku & KU_KEY_CERT_SIGN)) add("CERT-KEY-USAGE", Level::Error, who + ": CA without keyCertSign");
        if (ku & ~static_cast<std::uint32_t>(KU_KEY_CERT_SIGN | KU_CRL_SIGN)) {
          add("CERT-KEY-USAGE", Level::Error, who + ": CA KeyUsage allows more than keyCertSign and cRLSign");
        }
      } else {
        if (ku & (KU_KEY_CERT_SIGN | KU_CRL_SIGN)) {
          add("CERT-KEY-USAGE", Level::Error, who + ": leaf certificate has keyCertSign or cRLSign");
        }
        if (!(ku & (KU_DIGITAL_SIGNATURE | KU_KEY_ENCIPHERMENT))) {
          add("CERT-KEY-USAGE", Level::Error, who + ": leaf certificate has neither digitalSignature nor keyEncipherment");
        } else if ((ku & (KU_DIGITAL_SIGNATURE | KU_KEY_ENCIPHERMENT)) != (KU_DIGITAL_SIGNATURE | KU_KEY_ENCIPHERMENT)) {
          add("CERT-KEY-USAGE", Level::Warning,
              who + ": leaf certificate lacks digitalSignature or keyEncipherment (ClairMeta expects both)");
        }
      }
    }

    // Step 7.
    const std::string subj_o = first_entry(X509_get_subject_name(x), NID_organizationName);
    const std::string iss_o = first_entry(X509_get_issuer_name(x), NID_organizationName);
    if (subj_o.empty() || subj_o != iss_o) {
      add("CERT-ORGANIZATION", Level::Error, who + ": subject O '" + subj_o + "' differs from issuer O '" + iss_o + "'");
    }

    // Step 8: CommonName "<roles>.<entity>".
    const std::string cn = c.common_name();
    const auto dot = cn.find('.');
    if (dot == std::string::npos) {
      add("CERT-ROLE", Level::Error, who + ": CommonName has no '.' between roles and entity name");
    } else {
      std::vector<std::string> roles;
      std::istringstream rs(cn.substr(0, dot));
      for (std::string r; rs >> r;) roles.push_back(r);
      if (!ca) {
        if (roles.empty()) add("CERT-ROLE", Level::Error, who + ": leaf CommonName has no role");
        if (!desired_role.empty() && std::find(roles.begin(), roles.end(), desired_role) == roles.end()) {
          add("CERT-ROLE", Level::Error, who + ": leaf CommonName lacks the " + std::string(desired_role) + " role");
        }
        if (roles.size() > 1) {
          add("CERT-ROLE", Level::Warning, who + ": leaf has several roles (DCI DCSS 9.4.3.5 expects one; ClairMeta rejects it)");
        }
      } else if (!roles.empty()) {
        add("CERT-ROLE", Level::Warning, who + ": CA CommonName carries roles (ClairMeta rejects this)");
      }
    }

    // Step 9 and validity encoding.
    TimePoint nb{}, na{};
    try {
      nb = c.not_before();
      na = c.not_after();
    } catch (const Error& e) {
      add("CERT-VALIDITY", Level::Error, who + ": " + e.what());
    }
    if (at && (*at < nb || *at > na)) {
      add("CERT-VALIDITY", Level::Error, who + ": the document's IssueDate is outside the certificate's validity");
    }
    if (now > na) add("CERT-VALIDITY", Level::Warning, who + ": certificate has expired");
    if (na >= int32_end) {
      add("CERT-VALIDITY", Level::Warning, who + ": validity ends after 2038-01-19 (signed 32-bit time overflow on some players)");
    } else if (na >= now + days(3650)) {
      add("CERT-VALIDITY", Level::Warning, who + ": validity ends more than 10 years from now (ClairMeta rejects this)");
    }
    for (const ASN1_TIME* t : {X509_get0_notBefore(x), X509_get0_notAfter(x)}) {
      const int y = static_cast<int>(year_month_day(floor<days>(to_time_point(t))).year());
      const int want = y < 2050 ? V_ASN1_UTCTIME : V_ASN1_GENERALIZEDTIME;
      if (ASN1_STRING_type(t) != want) {
        add("CERT-VALIDITY", Level::Warning, who + ": validity time encoding breaks RFC 5280 (UTCTime until 2049)");
      }
    }

    // Step 10.
    const X509_ALGOR* outer = nullptr;
    X509_get0_signature(nullptr, &outer, x);
    if (X509_get_signature_nid(x) != NID_sha256WithRSAEncryption) {
      add("CERT-ALGORITHM", Level::Error, who + ": signature algorithm is not sha256WithRSAEncryption");
    } else if (X509_ALGOR_cmp(outer, X509_get0_tbs_sigalg(x)) != 0) {
      add("CERT-ALGORITHM", Level::Error, who + ": signature algorithms inside and outside the body differ");
    }

    // Step 11.
    EVP_PKEY* pk = X509_get0_pubkey(x);
    if (!pk || EVP_PKEY_get_base_id(pk) != EVP_PKEY_RSA) {
      add("CERT-KEY", Level::Error, who + ": public key is not RSA");
    } else {
      BIGNUM* e = nullptr;
      const bool e_ok = EVP_PKEY_get_bn_param(pk, OSSL_PKEY_PARAM_RSA_E, &e) == 1 && BN_is_word(e, 65537);
      BN_free(e);
      if (EVP_PKEY_get_bits(pk) != 2048 || !e_ok) {
        add("CERT-KEY", Level::Error, who + ": RSA key is not 2048 bits with exponent 65537");
      }
    }

    // Step 13.
    if (c.dn_qualifier() != c.public_key_thumbprint()) {
      add("CERT-DN-QUALIFIER", Level::Error, who + ": dnQualifier is not the public key thumbprint " + c.public_key_thumbprint());
    }

    // Steps 14, 15, 17, 18 against the issuer (itself for the root).
    const bool last = i + 1 == chain.size();
    const Certificate& issuer = last ? c : chain[i + 1];
    if (last && X509_NAME_cmp(X509_get_issuer_name(x), X509_get_subject_name(x)) != 0) {
      add("CERT-ISSUER", Level::Error, who + ": the chain does not end with a self-signed root");
      continue;
    }
    if (!last && X509_NAME_cmp(X509_get_issuer_name(x), X509_get_subject_name(raw(issuer))) != 0) {
      add("CERT-ISSUER", Level::Error, who + ": issuer name is not the next certificate's subject");
    }
    if (has_aki) {
      AkiPtr aki(static_cast<AUTHORITY_KEYID*>(X509_get_ext_d2i(x, NID_authority_key_identifier, &crit, nullptr)));
      OctetPtr issuer_ski(static_cast<ASN1_OCTET_STRING*>(
          X509_get_ext_d2i(raw(issuer), NID_subject_key_identifier, &crit, nullptr)));
      std::vector<std::uint8_t> want;
      if (issuer_ski) {
        want.assign(ASN1_STRING_get0_data(issuer_ski.get()),
                    ASN1_STRING_get0_data(issuer_ski.get()) + ASN1_STRING_length(issuer_ski.get()));
      } else {
        const ASN1_BIT_STRING* bits = X509_get0_pubkey_bitstr(raw(issuer));
        const auto h = sha1(std::span<const std::uint8_t>(ASN1_STRING_get0_data(bits),
                                                          static_cast<std::size_t>(ASN1_STRING_length(bits))));
        want.assign(h.begin(), h.end());
      }
      if (!aki || !aki->keyid) {
        add("CERT-ISSUER", Level::Error, who + ": AuthorityKeyIdentifier has no key identifier");
      } else if (std::vector<std::uint8_t>(ASN1_STRING_get0_data(aki->keyid),
                                           ASN1_STRING_get0_data(aki->keyid) + ASN1_STRING_length(aki->keyid)) != want) {
        add("CERT-ISSUER", Level::Error, who + ": AuthorityKeyIdentifier does not identify the issuer's key");
      }
    }
    if (X509_verify(mut(c), X509_get0_pubkey(raw(issuer))) != 1) {
      ERR_clear_error();
      add("CERT-SIGNATURE", Level::Error, who + ": certificate signature does not verify with the issuer's key");
    }
    if (!last) {
      try {
        if (nb < issuer.not_before() || na > issuer.not_after()) {
          add("CERT-VALIDITY", Level::Error, who + ": validity is not inside the issuer's validity");
        }
      } catch (const Error&) {
      }
    }
  }

  if (chain.size() < 3) {
    add("CERT-CHAIN-LENGTH", Level::Warning,
        "chain has " + std::to_string(chain.size()) + " certificates; ST 430-2 recommends at least 3");
  }
  return f;
}

std::optional<TimePoint> parse_xs_datetime(std::string_view text) {
  static const std::regex re(R"(^\s*(\d{4})-(\d{2})-(\d{2})T(\d{2}):(\d{2}):(\d{2})(\.\d+)?(Z|[+-]\d{2}:\d{2})?\s*$)");
  std::match_results<std::string_view::const_iterator> m;
  if (!std::regex_match(text.begin(), text.end(), m, re)) return std::nullopt;
  auto num = [&](std::size_t k) { return std::stoi(m[k].str()); };
  const year_month_day ymd{year{num(1)}, month{static_cast<unsigned>(num(2))}, day{static_cast<unsigned>(num(3))}};
  if (!ymd.ok() || num(4) > 24 || num(5) > 59 || num(6) > 60) return std::nullopt;
  TimePoint t = sys_days(ymd) + hours(num(4)) + minutes(num(5)) + seconds(num(6));
  if (m[8].matched && m[8].str() != "Z") {
    const std::string z = m[8].str();
    const auto off = hours(std::stoi(z.substr(1, 2))) + minutes(std::stoi(z.substr(4, 2)));
    t = z[0] == '+' ? t - off : t + off;  // local = UTC + offset
  }
  return t;
}

}  // namespace dcp::sec
