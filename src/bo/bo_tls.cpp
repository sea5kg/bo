/**********************************************************************************
 *
 * bo v0.2.3
 *
 * ______
 * ___  /_______    ____________  _______________
 * __  __ \  __ \   __  ___/_  / / /_  __ \  ___/
 * _  /_/ / /_/ /   _(__  )_  /_/ /_  / / / /__
 * /_.___/\____/    /____/ _\__, / /_/ /_/\___/
 *                         /____/
 *
 * MIT License
 *
 * Copyright (c) 2025-2026 Evgenii Sopov
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Original repository: https://github.com/sea5kg/bo
 *
 ***********************************************************************************/

#include "bo_tls.h"

#include "bo/crypto/bo_keys.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace bo {

namespace {

// ---------------------------------------------------------------------
// opaque types and constants of OpenSSL (its headers are not used: the library is loaded at run time)

struct SslMethodSt;
struct X509St;
struct EvpPkeySt;
struct EvpMdSt;
struct EvpPkeyCtxSt;
struct EvpMdCtxSt;
struct BioSt;
struct X509PubkeySt;
struct X509StoreCtxSt;
struct Asn1IntegerSt;
struct Asn1TimeSt;
struct X509NameSt;

typedef SslSt SSL;
typedef SslCtxSt SSL_CTX;
typedef SslMethodSt SSL_METHOD;
typedef X509St X509;
typedef EvpPkeySt EVP_PKEY;
typedef EvpMdSt EVP_MD;
typedef EvpPkeyCtxSt EVP_PKEY_CTX;
typedef EvpMdCtxSt EVP_MD_CTX;
typedef BioSt BIO;
typedef X509PubkeySt X509_PUBKEY;
typedef X509StoreCtxSt X509_STORE_CTX;
typedef Asn1IntegerSt ASN1_INTEGER;
typedef Asn1TimeSt ASN1_TIME;
typedef X509NameSt X509_NAME;

constexpr int SSL_VERIFY_PEER = 0x01;
constexpr int SSL_VERIFY_FAIL_IF_NO_PEER_CERT = 0x02;
constexpr int SSL_VERIFY_NONE = 0;
constexpr int SSL_ERROR_SSL = 1;
constexpr int SSL_ERROR_WANT_READ = 2;
constexpr int SSL_ERROR_WANT_WRITE = 3;
constexpr int SSL_ERROR_SYSCALL = 5;
constexpr int SSL_ERROR_ZERO_RETURN = 6;
constexpr int SSL_CTRL_SET_MIN_PROTO_VERSION = 123; // SSL_CTX_set_min_proto_version is a macro
constexpr int SSL_CTRL_CHAIN_CERT = 89;              // SSL_CTX_add1_chain_cert is a macro
constexpr int TLS1_2_VERSION = 0x0303;
constexpr int EVP_PKEY_RSA = 6;
constexpr int EVP_PKEY_OP_KEYGEN = 1 << 2;
constexpr int EVP_PKEY_CTRL_RSA_KEYGEN_BITS = 0x1000 + 3;
constexpr int MBSTRING_ASC = 0x1000 | 1;
constexpr int MAX_TLS_RECORD = 16 * 1024;

std::mutex g_load_mutex;
bool g_loaded = false;
std::string g_loadError;
std::string g_version;
void *g_sslLib = nullptr;
void *g_cryptoLib = nullptr;

// libssl
const SSL_METHOD *(*g_TLS_server_method)();
const SSL_METHOD *(*g_TLS_client_method)();
SSL_CTX *(*g_SSL_CTX_new)(const SSL_METHOD *);
void (*g_SSL_CTX_free)(SSL_CTX *);
long (*g_SSL_CTX_ctrl)(SSL_CTX *, int, long, void *);
int (*g_SSL_CTX_use_certificate)(SSL_CTX *, X509 *);
int (*g_SSL_CTX_use_PrivateKey)(SSL_CTX *, EVP_PKEY *);
int (*g_SSL_CTX_check_private_key)(const SSL_CTX *);
int (*g_SSL_CTX_set_num_tickets)(SSL_CTX *, size_t);
SSL *(*g_SSL_new)(SSL_CTX *);
void (*g_SSL_free)(SSL *);
int (*g_SSL_set_fd)(SSL *, int);
int (*g_SSL_accept)(SSL *);
int (*g_SSL_connect)(SSL *);
int (*g_SSL_read_ex)(SSL *, void *, size_t, size_t *);
int (*g_SSL_write_ex)(SSL *, const void *, size_t, size_t *);
int (*g_SSL_shutdown)(SSL *);
int (*g_SSL_get_error)(const SSL *, int);
void (*g_SSL_set_verify)(SSL *, int, int (*)(int, void *));
void (*g_SSL_CTX_set_verify)(SSL_CTX *, int, int (*)(int, X509_STORE_CTX *));
X509 *(*g_SSL_get_peer_certificate)(SSL *);

// libcrypto
const char *(*g_OpenSSL_version)(int);
unsigned long (*g_OpenSSL_version_num)();
const EVP_MD *(*g_EVP_sha256)();
int (*g_X509_digest)(const X509 *, const EVP_MD *, unsigned char *, unsigned int *);
void (*g_X509_free)(X509 *);
unsigned long (*g_ERR_get_error)();
unsigned long (*g_ERR_peek_error)();
void (*g_ERR_error_string_n)(unsigned long, char *, size_t);
void (*g_ERR_clear_error)();
EVP_PKEY_CTX *(*g_EVP_PKEY_CTX_new_id)(int, void *);
void (*g_EVP_PKEY_CTX_free)(EVP_PKEY_CTX *);
int (*g_EVP_PKEY_keygen_init)(EVP_PKEY_CTX *);
// EVP_PKEY_CTX_ctrl(ctx, key type, operation, control, int argument, pointer argument);
// EVP_PKEY_CTX_set_rsa_keygen_bits is a macro over this function
int (*g_EVP_PKEY_CTX_ctrl)(EVP_PKEY_CTX *, int, int, int, int, void *);
int (*g_EVP_PKEY_keygen)(EVP_PKEY_CTX *, EVP_PKEY **);
void (*g_EVP_PKEY_free)(EVP_PKEY *);
X509 *(*g_X509_new)();
int (*g_X509_set_version)(X509 *, long);
ASN1_INTEGER *(*g_X509_get_serialNumber)(X509 *);
int (*g_ASN1_INTEGER_set)(ASN1_INTEGER *, long);
int (*g_X509_gmtime_adj)(ASN1_TIME *, long);
ASN1_TIME *(*g_X509_getm_notBefore)(X509 *);
ASN1_TIME *(*g_X509_getm_notAfter)(X509 *);
int (*g_X509_set_pubkey)(X509 *, EVP_PKEY *);
X509_NAME *(*g_X509_get_subject_name)(X509 *);
int (*g_X509_NAME_add_entry_by_txt)(X509_NAME *, const char *, int, const unsigned char *, int, int, int);
int (*g_X509_set_issuer_name)(X509 *, X509_NAME *);
int (*g_X509_sign)(X509 *, EVP_PKEY *, const EVP_MD *);
int (*g_PEM_write_X509)(FILE *, X509 *);
int (*g_PEM_write_PrivateKey)(FILE *, EVP_PKEY *, const void *, unsigned char *, int, void *, void *);
EVP_PKEY *(*g_PEM_read_bio_PrivateKey)(BIO *, EVP_PKEY **, void *, void *);
void (*g_BIO_free)(BIO *);
X509 *(*g_PEM_read_bio_X509)(BIO *, X509 **, void *, void *);
BIO *(*g_BIO_new_mem_buf)(const void *, int);
EVP_PKEY *(*g_PEM_read_bio_PUBKEY)(BIO *, EVP_PKEY **, void *, void *);
int (*g_PEM_write_PUBKEY)(FILE *, EVP_PKEY *);
X509_PUBKEY *(*g_X509_get_X509_PUBKEY)(X509 *);
int (*g_i2d_X509_PUBKEY)(X509_PUBKEY *, unsigned char **);
int (*g_i2d_PUBKEY)(EVP_PKEY *, unsigned char **);
EVP_PKEY *(*g_X509_PUBKEY_get0)(X509_PUBKEY *);
EVP_MD_CTX *(*g_EVP_MD_CTX_new)();
int (*g_EVP_DigestInit_ex)(EVP_MD_CTX *, const EVP_MD *, void *);
int (*g_EVP_DigestUpdate)(EVP_MD_CTX *, const void *, size_t);
int (*g_EVP_DigestFinal_ex)(EVP_MD_CTX *, unsigned char *, unsigned int *);
void (*g_EVP_MD_CTX_free)(EVP_MD_CTX *);

// ---------------------------------------------------------------------
// loading

void *openLibrary(const std::string &name) {
#ifdef _WIN32
  return static_cast<void *>(LoadLibraryA(name.c_str()));
#else
  return dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void *findSymbol(void *lib, const char *name) {
#ifdef _WIN32
  return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(lib), name));
#else
  return dlsym(lib, name);
#endif
}

std::string directoryOfExecutable() {
  std::string path = executablePath();
  size_t pos = path.find_last_of("\\/");
  return pos == std::string::npos ? "" : path.substr(0, pos);
}

struct LibraryNames {
  const char *ssl;
  const char *crypto;
};

const LibraryNames *libraryNames() {
// Only OpenSSL 3: version 1.1 is not supported any more (it is not maintained since 2023)
#ifdef _WIN32
  static const LibraryNames names[] = {
    {"libssl-3-x64.dll", "libcrypto-3-x64.dll"},
    {"libssl-3.dll", "libcrypto-3.dll"},
    {"libssl-3-arm64.dll", "libcrypto-3-arm64.dll"},
    {nullptr, nullptr},
  };
#elif defined(__APPLE__)
  static const LibraryNames names[] = {
    {"libssl.3.dylib", "libcrypto.3.dylib"},
    {nullptr, nullptr},
  };
#else
  static const LibraryNames names[] = {
    {"libssl.so.3", "libcrypto.so.3"},
    {nullptr, nullptr},
  };
#endif
  return names;
}

template <typename T> bool resolve(T &target, void *lib, const char *name, std::string &missing) {
  target = reinterpret_cast<T>(findSymbol(lib, name));
  if (target == nullptr && !missing.empty()) {
    missing += ", ";
  }
  if (target == nullptr) {
    missing += name;
  }
  return target != nullptr;
}

bool loadOnce(std::string &error) {
  std::lock_guard<std::mutex> lock(g_load_mutex);
  if (g_loaded) {
    return true;
  }
  if (!g_loadError.empty()) {
    error = g_loadError;
    return false;
  }
  std::string exeDir = directoryOfExecutable();
  std::string tried;
  for (const LibraryNames *names = libraryNames(); names->ssl != nullptr; names++) {
    std::string sslName = names->ssl;
    std::string cryptoName = names->crypto;
    if (!exeDir.empty()) {
      sslName = exeDir + "/" + names->ssl;
      cryptoName = exeDir + "/" + names->crypto;
    }
    void *crypto = openLibrary(cryptoName);
    void *ssl = crypto != nullptr ? openLibrary(sslName) : nullptr;
    if (crypto == nullptr || ssl == nullptr) {
      tried += std::string(tried.empty() ? "" : ", ") + names->ssl;
      if (!exeDir.empty()) {
        // not next to the executable: try the system ones
        crypto = openLibrary(names->crypto);
        ssl = crypto != nullptr ? openLibrary(names->ssl) : nullptr;
#ifdef __APPLE__
        // the OpenSSL of Homebrew is not in the paths of the loader
        static const char *brewDirs[] = {"/opt/homebrew/opt/openssl@3/lib", "/usr/local/opt/openssl@3/lib"};
        for (size_t i = 0; (crypto == nullptr || ssl == nullptr) && i < 2; i++) {
          std::string dir = brewDirs[i];
          crypto = openLibrary(dir + "/" + names->crypto);
          ssl = crypto != nullptr ? openLibrary(dir + "/" + names->ssl) : nullptr;
        }
#endif
      }
    }
    if (crypto == nullptr || ssl == nullptr) {
      continue;
    }
    std::string missing;
    resolve(g_TLS_server_method, ssl, "TLS_server_method", missing);
    resolve(g_TLS_client_method, ssl, "TLS_client_method", missing);
    resolve(g_SSL_CTX_new, ssl, "SSL_CTX_new", missing);
    resolve(g_SSL_CTX_free, ssl, "SSL_CTX_free", missing);
    resolve(g_SSL_CTX_ctrl, ssl, "SSL_CTX_ctrl", missing);
    resolve(g_SSL_CTX_use_certificate, ssl, "SSL_CTX_use_certificate", missing);
    resolve(g_SSL_CTX_use_PrivateKey, ssl, "SSL_CTX_use_PrivateKey", missing);
    resolve(g_SSL_CTX_check_private_key, ssl, "SSL_CTX_check_private_key", missing);
    g_SSL_CTX_set_num_tickets =
      reinterpret_cast<decltype(g_SSL_CTX_set_num_tickets)>(findSymbol(ssl, "SSL_CTX_set_num_tickets"));
    resolve(g_SSL_new, ssl, "SSL_new", missing);
    resolve(g_SSL_free, ssl, "SSL_free", missing);
    resolve(g_SSL_set_fd, ssl, "SSL_set_fd", missing);
    resolve(g_SSL_accept, ssl, "SSL_accept", missing);
    resolve(g_SSL_connect, ssl, "SSL_connect", missing);
    resolve(g_SSL_read_ex, ssl, "SSL_read_ex", missing);
    resolve(g_SSL_write_ex, ssl, "SSL_write_ex", missing);
    resolve(g_SSL_shutdown, ssl, "SSL_shutdown", missing);
    resolve(g_SSL_get_error, ssl, "SSL_get_error", missing);
    resolve(g_SSL_set_verify, ssl, "SSL_set_verify", missing);
    resolve(g_SSL_CTX_set_verify, ssl, "SSL_CTX_set_verify", missing);
    resolve(g_SSL_get_peer_certificate, ssl, "SSL_get1_peer_certificate", missing);
    resolve(g_OpenSSL_version, crypto, "OpenSSL_version", missing);
    resolve(g_OpenSSL_version_num, crypto, "OpenSSL_version_num", missing);
    resolve(g_EVP_sha256, crypto, "EVP_sha256", missing);
    resolve(g_X509_digest, crypto, "X509_digest", missing);
    resolve(g_X509_free, crypto, "X509_free", missing);
    resolve(g_ERR_get_error, crypto, "ERR_get_error", missing);
    resolve(g_ERR_peek_error, crypto, "ERR_peek_error", missing);
    resolve(g_ERR_error_string_n, crypto, "ERR_error_string_n", missing);
    resolve(g_ERR_clear_error, crypto, "ERR_clear_error", missing);
    resolve(g_EVP_PKEY_CTX_new_id, crypto, "EVP_PKEY_CTX_new_id", missing);
    resolve(g_EVP_PKEY_CTX_free, crypto, "EVP_PKEY_CTX_free", missing);
    resolve(g_EVP_PKEY_keygen_init, crypto, "EVP_PKEY_keygen_init", missing);
    resolve(g_EVP_PKEY_CTX_ctrl, crypto, "EVP_PKEY_CTX_ctrl", missing);
    resolve(g_EVP_PKEY_keygen, crypto, "EVP_PKEY_keygen", missing);
    resolve(g_EVP_PKEY_free, crypto, "EVP_PKEY_free", missing);
    resolve(g_X509_new, crypto, "X509_new", missing);
    resolve(g_X509_set_version, crypto, "X509_set_version", missing);
    resolve(g_X509_get_serialNumber, crypto, "X509_get_serialNumber", missing);
    resolve(g_ASN1_INTEGER_set, crypto, "ASN1_INTEGER_set", missing);
    resolve(g_X509_gmtime_adj, crypto, "X509_gmtime_adj", missing);
    resolve(g_X509_getm_notBefore, crypto, "X509_getm_notBefore", missing);
    resolve(g_X509_getm_notAfter, crypto, "X509_getm_notAfter", missing);
    resolve(g_X509_set_pubkey, crypto, "X509_set_pubkey", missing);
    resolve(g_X509_get_subject_name, crypto, "X509_get_subject_name", missing);
    resolve(g_X509_NAME_add_entry_by_txt, crypto, "X509_NAME_add_entry_by_txt", missing);
    resolve(g_X509_set_issuer_name, crypto, "X509_set_issuer_name", missing);
    resolve(g_X509_sign, crypto, "X509_sign", missing);
    resolve(g_PEM_write_X509, crypto, "PEM_write_X509", missing);
    resolve(g_PEM_write_PrivateKey, crypto, "PEM_write_PrivateKey", missing);
    resolve(g_PEM_read_bio_PrivateKey, crypto, "PEM_read_bio_PrivateKey", missing);
    resolve(g_BIO_free, crypto, "BIO_free", missing);
    resolve(g_PEM_read_bio_X509, crypto, "PEM_read_bio_X509", missing);
    resolve(g_BIO_new_mem_buf, crypto, "BIO_new_mem_buf", missing);
    resolve(g_PEM_read_bio_PUBKEY, crypto, "PEM_read_bio_PUBKEY", missing);
    resolve(g_PEM_write_PUBKEY, crypto, "PEM_write_PUBKEY", missing);
    resolve(g_X509_get_X509_PUBKEY, crypto, "X509_get_X509_PUBKEY", missing);
    resolve(g_i2d_X509_PUBKEY, crypto, "i2d_X509_PUBKEY", missing);
    resolve(g_i2d_PUBKEY, crypto, "i2d_PUBKEY", missing);
    resolve(g_X509_PUBKEY_get0, crypto, "X509_PUBKEY_get0", missing);
    resolve(g_EVP_MD_CTX_new, crypto, "EVP_MD_CTX_new", missing);
    resolve(g_EVP_DigestInit_ex, crypto, "EVP_DigestInit_ex", missing);
    resolve(g_EVP_DigestUpdate, crypto, "EVP_DigestUpdate", missing);
    resolve(g_EVP_DigestFinal_ex, crypto, "EVP_DigestFinal_ex", missing);
    resolve(g_EVP_MD_CTX_free, crypto, "EVP_MD_CTX_free", missing);
    if (!missing.empty()) {
      g_loadError = "OpenSSL (" + sslName + ", " + cryptoName + ") does not provide the functions: " + missing;
      error = g_loadError;
      return false;
    }
    g_version = g_OpenSSL_version(0);
    // the version number is 0xMNNFFPPS: M is the major version
    if ((g_OpenSSL_version_num() >> 28) != 3) {
      g_loadError = "OpenSSL 3 is required, but " + sslName + " is " + g_version;
      error = g_loadError;
      return false;
    }
    g_sslLib = ssl;
    g_cryptoLib = crypto;
    g_loaded = true;
    return true;
  }
  g_loadError = "OpenSSL 3 is not available (tried: " + tried + ")";
  error = g_loadError;
  return false;
}

std::string lastErrorText() {
  if (!g_loaded) {
    return "OpenSSL is not loaded";
  }
  unsigned long code = g_ERR_get_error();
  if (code == 0) {
    return "connection error";
  }
  char buf[256] = {0};
  g_ERR_error_string_n(code, buf, sizeof(buf) - 1);
  return std::string(buf);
}

std::string toHex(const unsigned char *data, unsigned int len) {
  std::string out;
  static const char *digits = "0123456789abcdef";
  for (unsigned int i = 0; i < len; i++) {
    out += digits[data[i] >> 4];
    out += digits[data[i] & 0x0F];
  }
  return out;
}

bool digestOfCertificate(X509 *cert, std::string &fingerprint) {
  unsigned char md[32] = {0};
  unsigned int len = 0;
  if (!g_X509_digest(cert, g_EVP_sha256(), md, &len) || len == 0) {
    return false;
  }
  fingerprint = toHex(md, len);
  return true;
}

std::string sha256Hex(const unsigned char *data, size_t len) {
  EVP_MD_CTX *ctx = g_EVP_MD_CTX_new();
  unsigned char md[32] = {0};
  unsigned int mdLen = 0;
  bool ok = ctx != nullptr && g_EVP_DigestInit_ex(ctx, g_EVP_sha256(), nullptr) == 1 &&
            g_EVP_DigestUpdate(ctx, data, len) == 1 && g_EVP_DigestFinal_ex(ctx, md, &mdLen) == 1;
  if (ctx != nullptr) {
    g_EVP_MD_CTX_free(ctx);
  }
  return ok ? toHex(md, mdLen) : "";
}

template <typename T> std::string hashOfSpki(int (*encode)(T, unsigned char **), T key) {
  int len = encode(key, nullptr);
  if (len <= 0) {
    return "";
  }
  std::vector<unsigned char> der(static_cast<size_t>(len));
  unsigned char *pos = der.data();
  if (encode(key, &pos) != len) {
    return "";
  }
  return sha256Hex(der.data(), der.size());
}

std::string publicKeyHashOfCert(X509 *cert) {
  X509_PUBKEY *key = g_X509_get_X509_PUBKEY(cert);
  return key != nullptr ? hashOfSpki<X509_PUBKEY *>(g_i2d_X509_PUBKEY, key) : "";
}

std::string publicKeyHashOfKey(EVP_PKEY *key) {
  return key != nullptr ? hashOfSpki<EVP_PKEY *>(g_i2d_PUBKEY, key) : "";
}

// one PEM block of the text starting at pos, or an empty string
std::string nextPemBlock(const std::string &text, size_t &pos, std::string &type) {
  size_t begin = text.find("-----BEGIN ", pos);
  if (begin == std::string::npos) {
    return "";
  }
  size_t end = text.find("-----END ", begin);
  if (end == std::string::npos) {
    return "";
  }
  end = text.find("-----", end + 5);
  if (end == std::string::npos) {
    return "";
  }
  end += 5;
  if (end < text.size() && text[end] == '\r') {
    end++;
  }
  if (end < text.size() && text[end] == '\n') {
    end++;
  }
  size_t typeEnd = text.find("-----", begin + 11);
  type = typeEnd == std::string::npos ? "" : text.substr(begin + 11, typeEnd - begin - 11);
  pos = end;
  return text.substr(begin, end - begin);
}

// the chain of the client certificate is not validated: the public key is checked instead
int acceptAnyCertificate(int, X509_STORE_CTX *) {
  return 1;
}

} // namespace

// ---------------------------------------------------------------------
// static: loading, certificates

bool Tls::load(std::string &error) {
  return loadOnce(error);
}

std::string Tls::version() {
  std::string error;
  if (!loadOnce(error)) {
    return "not loaded";
  }
  return g_version;
}

// The files of an identity are read by bo and given to openssl from memory: the file functions
// of openssl take the paths in the code page of the system, the paths of bo are utf-8

// a read-only bio over the content of the file; the content must live as long as the bio is used
bool fileBio(const std::string &path, std::string &content, BIO *&bio) {
  bio = nullptr;
  if (!readFile(path, content)) {
    return false;
  }
  bio = g_BIO_new_mem_buf(content.data(), static_cast<int>(content.size()));
  return bio != nullptr;
}

// the certificate from the file and the chain after it (like SSL_CTX_use_certificate_chain_file)
bool useCertificate(SSL_CTX *ctx, const std::string &certPath) {
  std::string pem;
  BIO *bio = nullptr;
  if (!fileBio(certPath, pem, bio)) {
    return false;
  }
  X509 *cert = g_PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
  bool ok = cert != nullptr && g_SSL_CTX_use_certificate(ctx, cert) == 1;
  while (ok) {
    X509 *chainCert = g_PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
    if (chainCert == nullptr) {
      break; // the end of the file
    }
    ok = g_SSL_CTX_ctrl(ctx, SSL_CTRL_CHAIN_CERT, 1, chainCert) == 1;
    g_X509_free(chainCert);
  }
  if (ok) {
    g_ERR_clear_error(); // the end of the file is reported as an error by PEM_read_bio_X509
  }
  g_BIO_free(bio);
  if (cert != nullptr) {
    g_X509_free(cert);
  }
  return ok;
}

bool usePrivateKey(SSL_CTX *ctx, const std::string &keyPath) {
  std::string pem;
  BIO *bio = nullptr;
  if (!fileBio(keyPath, pem, bio)) {
    return false;
  }
  EVP_PKEY *key = g_PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr);
  g_BIO_free(bio);
  bool ok = key != nullptr && g_SSL_CTX_use_PrivateKey(ctx, key) == 1;
  if (key != nullptr) {
    g_EVP_PKEY_free(key);
  }
  return ok;
}

bool Tls::publicKeyReport(const std::string &homeDir, std::string &report, std::string &error) {
  if (!ensureIdentity(homeDir, error)) {
    return false;
  }
  Identity identity = Identity::inDirectory(homeDir);
  std::vector<std::string> hashes;
  std::string publicKey;
  if (
    !readFile(identity.pubPath, publicKey) || !publicKeyHashesFromFile(identity.pubPath, hashes, error) ||
    hashes.empty()
  ) {
    error = "Could not read the public key " + identity.pubPath + ": " + error;
    return false;
  }
  report = "Identity: " + identity.keyPath + " (the private key: keep it secret)\n"
           "Public key: " + identity.pubPath + "\n"
           "Public key sha256: " + hashes[0] + "\n\n" +
           publicKey;
  return true;
}

// a self-signed certificate for the key (valid for 10 years, CN = bo); nullptr when it fails
X509 *newSelfSignedCertificate(EVP_PKEY *pkey) {
  X509 *cert = g_X509_new();
  if (cert == nullptr) {
    return nullptr;
  }
  long serial = static_cast<long>(std::time(nullptr)) * 1000 + (std::clock() % 1000);
  g_X509_set_version(cert, 2);
  g_ASN1_INTEGER_set(g_X509_get_serialNumber(cert), serial);
  g_X509_gmtime_adj(g_X509_getm_notBefore(cert), 0);
  g_X509_gmtime_adj(g_X509_getm_notAfter(cert), 10L * 365 * 24 * 60 * 60);
  X509_NAME *name = g_X509_get_subject_name(cert);
  const unsigned char *commonName = reinterpret_cast<const unsigned char *>("bo");
  if (
    g_X509_set_pubkey(cert, pkey) != 1 ||
    g_X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, commonName, -1, -1, 0) != 1 ||
    g_X509_set_issuer_name(cert, name) != 1 || g_X509_sign(cert, pkey, g_EVP_sha256()) <= 0
  ) {
    g_X509_free(cert);
    return nullptr;
  }
  return cert;
}

// the private key of the file (PEM "PRIVATE KEY"); nullptr with the error
EVP_PKEY *loadPrivateKeyFile(const std::string &keyPath, std::string &error) {
  std::string pem;
  BIO *bio = nullptr;
  EVP_PKEY *key = fileBio(keyPath, pem, bio) ? g_PEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr) : nullptr;
  if (bio != nullptr) {
    g_BIO_free(bio);
  }
  if (key == nullptr) {
    error = "Could not read the private key " + keyPath + ": " + lastErrorText();
  }
  return key;
}

bool Tls::ensurePublicKey(const std::string &keyPath, const std::string &pubPath, std::string &error) {
  if (!loadOnce(error)) {
    return false;
  }
  EVP_PKEY *key = loadPrivateKeyFile(keyPath, error);
  if (key == nullptr) {
    return false;
  }
  std::string hash = publicKeyHashOfKey(key);
  bool ok = true;
  if (isFile(pubPath)) {
    std::string published;
    std::string ofFile;
    readFile(pubPath, published);
    if (!publicKeyHashOfPem(published, ofFile) || ofFile != hash) {
      error = "The public key " + pubPath + " does not belong to the private key " + keyPath;
      ok = false;
    }
  } else {
    FILE *f = openFile(pubPath, "wb");
    ok = f != nullptr;
    if (ok) {
      ok = g_PEM_write_PUBKEY(f, key) == 1;
      std::fclose(f);
    }
    if (!ok) {
      error = "Could not write the public key " + pubPath;
    }
  }
  g_EVP_PKEY_free(key);
  return ok;
}

bool Tls::ensureCertificate(const std::string &keyPath, const std::string &certPath, std::string &error) {
  if (!loadOnce(error)) {
    return false;
  }
  EVP_PKEY *key = loadPrivateKeyFile(keyPath, error);
  if (key == nullptr) {
    return false;
  }
  std::string hash = publicKeyHashOfKey(key);
  bool ok = true;
  if (isFile(certPath)) {
    std::string published;
    std::string ofCert;
    readFile(certPath, published);
    if (!publicKeyHashOfPem(published, ofCert) || ofCert != hash) {
      error = "The certificate " + certPath + " does not belong to the private key " + keyPath;
      ok = false;
    }
  } else {
    X509 *cert = newSelfSignedCertificate(key);
    ok = cert != nullptr;
    if (ok) {
      FILE *f = openFile(certPath, "wb");
      ok = f != nullptr;
      if (ok) {
        ok = g_PEM_write_X509(f, cert) == 1;
        std::fclose(f);
      }
      if (!ok) {
        error = "Could not write the certificate " + certPath;
      }
    } else {
      error = "Could not make a certificate for the key " + keyPath + ": " + lastErrorText();
    }
    if (cert != nullptr) {
      g_X509_free(cert);
    }
  }
  g_EVP_PKEY_free(key);
  return ok;
}

bool Tls::certificateFingerprint(const std::string &certPath, std::string &fingerprint, std::string &error) {
  if (!loadOnce(error)) {
    return false;
  }
  std::string pem;
  BIO *bio = nullptr;
  if (!fileBio(certPath, pem, bio)) {
    error = "Could not open the certificate " + certPath;
    return false;
  }
  X509 *cert = g_PEM_read_bio_X509(bio, nullptr, nullptr, nullptr);
  g_BIO_free(bio);
  if (cert == nullptr) {
    error = "Could not read the certificate " + certPath + ": " + lastErrorText();
    return false;
  }
  bool ok = digestOfCertificate(cert, fingerprint);
  g_X509_free(cert);
  if (!ok) {
    error = "Could not calculate the fingerprint of " + certPath;
  }
  return ok;
}

Identity Identity::inDirectory(const std::string &homeDir) {
  Identity identity;
  identity.keyPath = (fs::u8path(homeDir) / "id.key").u8string();
  identity.certPath = (fs::u8path(homeDir) / "id.crt").u8string();
  identity.pubPath = (fs::u8path(homeDir) / "id.pub").u8string();
  return identity;
}

bool writePublicKeyFile(const std::string &pubPath, X509 *cert) {
  EVP_PKEY *key = g_X509_PUBKEY_get0(g_X509_get_X509_PUBKEY(cert));
  FILE *f = key != nullptr ? openFile(pubPath, "wb") : nullptr;
  if (f == nullptr) {
    return false;
  }
  bool ok = g_PEM_write_PUBKEY(f, key) == 1;
  std::fclose(f);
  return ok;
}

bool Tls::ensureIdentity(const std::string &homeDir, std::string &error) {
  Identity identity = Identity::inDirectory(homeDir);
  return ensureKeyFiles(identity.keyPath, identity.certPath, identity.pubPath, error);
}

bool Tls::ensureKeyFiles(
  const std::string &keyPath, const std::string &certPath, const std::string &pubPath, std::string &error
) {
  if (!loadOnce(error)) {
    return false; // the files of an existing identity are read with the library too
  }
  if (isFile(keyPath) && isFile(certPath)) {
    if (isFile(pubPath)) {
      return true;
    }
    // the public key file was lost: it is the same key as in the certificate
    std::string pem;
    BIO *bio = nullptr;
    X509 *cert = fileBio(certPath, pem, bio) ? g_PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) : nullptr;
    if (bio != nullptr) {
      g_BIO_free(bio);
    }
    bool ok = cert != nullptr && writePublicKeyFile(pubPath, cert);
    if (cert != nullptr) {
      g_X509_free(cert);
    }
    if (!ok) {
      error = "Could not restore " + pubPath;
    }
    return ok;
  }
  if (!loadOnce(error)) {
    return false;
  }
  EVP_PKEY *pkey = nullptr;
  EVP_PKEY_CTX *pctx = g_EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
  bool keyOk =
    pctx != nullptr && g_EVP_PKEY_keygen_init(pctx) > 0 &&
    g_EVP_PKEY_CTX_ctrl(pctx, EVP_PKEY_RSA, EVP_PKEY_OP_KEYGEN, EVP_PKEY_CTRL_RSA_KEYGEN_BITS, 2048, nullptr) > 0 &&
    g_EVP_PKEY_keygen(pctx, &pkey) > 0 && pkey != nullptr;
  if (!keyOk) {
    if (pctx != nullptr) {
      g_EVP_PKEY_CTX_free(pctx);
    }
    error = "Could not generate the key: " + lastErrorText();
    return false;
  }
  g_EVP_PKEY_CTX_free(pctx);

  X509 *cert = newSelfSignedCertificate(pkey);
  bool ok = cert != nullptr;
  if (ok) {
    FILE *f = openFile(keyPath, "wb");
    ok = f != nullptr;
    if (ok) {
      ok = g_PEM_write_PrivateKey(f, pkey, nullptr, nullptr, 0, nullptr, nullptr) == 1;
      std::fclose(f);
      setFileMode(keyPath, 0600);
    }
  }
  if (ok) {
    FILE *f = openFile(certPath, "wb");
    ok = f != nullptr;
    if (ok) {
      ok = g_PEM_write_X509(f, cert) == 1;
      std::fclose(f);
    }
  }
  if (ok) {
    ok = writePublicKeyFile(pubPath, cert);
  }
  if (cert != nullptr) {
    g_X509_free(cert);
  }
  g_EVP_PKEY_free(pkey);
  if (!ok) {
    error = "Could not create the keys " + keyPath + ": " + lastErrorText();
    removeFile(keyPath);
    removeFile(certPath);
    removeFile(pubPath);
    return false;
  }
  return true;
}

bool Tls::publicKeyHashOfPem(const std::string &pem, std::string &hash) {
  hash.clear();
  std::string error;
  if (!loadOnce(error)) {
    return false; // the library may not be loaded in this process yet ('bo config pubkey')
  }
  if (!pem.empty() && pem.find("-----BEGIN CERTIFICATE-----") != std::string::npos) {
    BIO *bio = g_BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
    X509 *cert = bio != nullptr ? g_PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) : nullptr;
    if (bio != nullptr) {
      g_BIO_free(bio);
    }
    if (cert == nullptr) {
      return false;
    }
    hash = publicKeyHashOfCert(cert);
    g_X509_free(cert);
    return !hash.empty();
  }
  BIO *bio = g_BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size()));
  EVP_PKEY *key = bio != nullptr ? g_PEM_read_bio_PUBKEY(bio, nullptr, nullptr, nullptr) : nullptr;
  if (bio != nullptr) {
    g_BIO_free(bio);
  }
  if (key == nullptr) {
    return false;
  }
  hash = publicKeyHashOfKey(key);
  g_EVP_PKEY_free(key);
  return !hash.empty();
}

bool Tls::isLoaded() {
  return g_loaded;
}

bool Tls::publicKeyHashesFromFile(const std::string &path, std::vector<std::string> &hashes, std::string &error) {
  hashes.clear();
  std::string text;
  if (!readFile(path, text)) {
    error = "Could not read " + path;
    return false;
  }
  // the keys of X25519 for the own crypto: they do not need the library
  for (const std::array<uint8_t, 32> &publicKey : crypto::publicKeysInText(text)) {
    hashes.push_back(crypto::fingerprintOf(publicKey));
  }
  if (!loadOnce(error)) {
    error.clear(); // the library is not there: the PEM blocks can not be read, the rest can
    return true;
  }
  size_t pos = 0;
  for (;;) {
    std::string type;
    std::string block = nextPemBlock(text, pos, type);
    if (block.empty()) {
      break;
    }
    if (type != "PUBLIC KEY" && type != "CERTIFICATE") {
      continue; // a block of another kind is ignored
    }
    std::string hash;
    if (Tls::publicKeyHashOfPem(block, hash)) {
      hashes.push_back(hash);
    }
  }
  return true;
}

// ---------------------------------------------------------------------
// TlsContext

TlsContext::TlsContext() : m_ctx(nullptr), m_impl(TlsImpl::openssl) {
}

bool TlsContext::isValid() const {
  return m_impl == TlsImpl::selfCrypto ? m_ownKey.publicKey != std::array<uint8_t, 32>{}
                                       : m_ctx != nullptr;
}

TlsContext TlsContext::createSelfCrypto(const crypto::X25519KeyPair &ownKey, std::string &error) {
  TlsContext context;
  if (ownKey.publicKey != crypto::x25519PublicKey(ownKey.privateKey)) {
    error = "The key pair is not one: the public key is not of the private one";
    return context;
  }
  context.m_impl = TlsImpl::selfCrypto;
  context.m_ownKey = ownKey;
  return context;
}

TlsContext::~TlsContext() {
  if (m_ctx != nullptr && g_loaded) {
    g_SSL_CTX_free(m_ctx);
  }
}

TlsContext::TlsContext(TlsContext &&other) noexcept
    : m_ctx(other.m_ctx), m_impl(other.m_impl), m_ownKey(std::move(other.m_ownKey)) {
  other.m_ctx = nullptr;
  other.m_impl = TlsImpl::openssl;
}

TlsContext &TlsContext::operator=(TlsContext &&other) noexcept {
  if (this != &other) {
    if (m_ctx != nullptr && g_loaded) {
      g_SSL_CTX_free(m_ctx);
    }
    m_ctx = other.m_ctx;
    m_impl = other.m_impl;
    m_ownKey = std::move(other.m_ownKey);
    other.m_ctx = nullptr;
    other.m_impl = TlsImpl::openssl;
  }
  return *this;
}

TlsContext TlsContext::createServer(
  const std::string &certPath, const std::string &keyPath, bool requireClientCertificate, std::string &error
) {
  TlsContext context;
  if (!loadOnce(error)) {
    return context;
  }
  context.m_ctx = g_SSL_CTX_new(g_TLS_server_method());
  if (context.m_ctx == nullptr) {
    error = "Could not create the TLS context: " + lastErrorText();
    return context;
  }
  g_SSL_CTX_ctrl(context.m_ctx, SSL_CTRL_SET_MIN_PROTO_VERSION, TLS1_2_VERSION, nullptr);
  if (requireClientCertificate) {
    g_SSL_CTX_set_verify(context.m_ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, acceptAnyCertificate);
  }
  if (!useCertificate(context.m_ctx, certPath)) {
    error = "Could not load the certificate " + certPath + ": " + lastErrorText();
  } else if (!usePrivateKey(context.m_ctx, keyPath) || !g_SSL_CTX_check_private_key(context.m_ctx)) {
    error = "Could not load the key " + keyPath + ": " + lastErrorText();
  } else {
    if (g_SSL_CTX_set_num_tickets != nullptr) {
      g_SSL_CTX_set_num_tickets(context.m_ctx, 0); // no session tickets: the client never has to read while writing
    }
    return context;
  }
  g_SSL_CTX_free(context.m_ctx);
  context.m_ctx = nullptr;
  return context;
}

TlsContext TlsContext::createClient(const std::string &certPath, const std::string &keyPath, std::string &error) {
  TlsContext context;
  if (!loadOnce(error)) {
    return context;
  }
  context.m_ctx = g_SSL_CTX_new(g_TLS_client_method());
  if (context.m_ctx == nullptr) {
    error = "Could not create the TLS context: " + lastErrorText();
    return context;
  }
  g_SSL_CTX_ctrl(context.m_ctx, SSL_CTRL_SET_MIN_PROTO_VERSION, TLS1_2_VERSION, nullptr);
  if (certPath.empty()) {
    return context; // without an identity: no certificate is shown to the server
  }
  if (
    !useCertificate(context.m_ctx, certPath) ||
    !usePrivateKey(context.m_ctx, keyPath) ||
    !g_SSL_CTX_check_private_key(context.m_ctx)
  ) {
    error = "Could not load the identity " + certPath + ": " + lastErrorText();
    context = TlsContext();
  }
  return context;
}

// ---------------------------------------------------------------------
// Tls

Tls::Tls() : m_ssl(nullptr), m_serverSide(false), m_timedOut(false) {
}

Tls::~Tls() {
  release();
}

void Tls::release() {
  if (m_ssl != nullptr && g_loaded) {
    g_SSL_shutdown(m_ssl); // best effort: sends "close_notify" once
    g_SSL_free(m_ssl);
  }
  m_ssl = nullptr;
}

bool Tls::setup(BoSocketHandle socket, TlsContext &context, bool serverSide, std::string &error) {
  if (!loadOnce(error)) {
    return false;
  }
  m_serverSide = serverSide;
  if (!context.isValid()) {
    error = "The TLS context is not created";
    return false;
  }
  m_ssl = g_SSL_new(context.m_ctx);
  if (m_ssl == nullptr) {
    error = "Could not create the TLS session: " + lastErrorText();
    return false;
  }
  if (!g_SSL_set_fd(m_ssl, static_cast<int>(socket))) {
    error = "Could not attach the TLS session to the socket: " + lastErrorText();
    release();
    return false;
  }
  if (!serverSide) {
    // the certificate of the server is checked by its fingerprint and public key instead
    // (on the server the verify mode of the context must stay: it requests the client certificate)
    g_SSL_set_verify(m_ssl, SSL_VERIFY_NONE, nullptr);
  }
  return true;
}

bool Tls::handshake(std::string &error) {
  g_ERR_clear_error();
  int r = m_serverSide ? g_SSL_accept(m_ssl) : g_SSL_connect(m_ssl);
  if (r == 1) {
    return true;
  }
  int err = g_SSL_get_error(m_ssl, r);
  if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
    m_timedOut = true; // the socket is blocking with a timeout: this can only be the timeout
    error = "TLS handshake timed out";
  } else {
    error = "TLS handshake failed: " + lastErrorText();
  }
  return false;
}

int Tls::read(char *buf, int maxSize) {
  m_timedOut = false;
  if (m_ssl == nullptr || maxSize <= 0) {
    return -1;
  }
  size_t n = 0;
  if (g_SSL_read_ex(m_ssl, buf, static_cast<size_t>(maxSize), &n) == 1) {
    return static_cast<int>(n);
  }
  int err = g_SSL_get_error(m_ssl, 0);
  if (err == SSL_ERROR_ZERO_RETURN) {
    return 0; // "close_notify" from the peer
  }
  if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
    m_timedOut = true; // the socket is blocking with a timeout: this can only be the timeout
    return -1;
  }
  if (err == SSL_ERROR_SYSCALL) {
    return 0; // the peer just closed the connection
  }
  if (err == SSL_ERROR_SSL) {
    // openssl 3 reports a connection closed without "close_notify" as SSL_R_UNEXPECTED_EOF_WHILE_READING
    if ((g_ERR_peek_error() & 0xFFF) == 294) {
      return 0;
    }
  }
  return -1;
}

bool Tls::write(const char *buf, int size) {
  m_timedOut = false;
  if (size <= 0) {
    return size == 0;
  }
  if (m_ssl == nullptr || size > MAX_TLS_RECORD) {
    return false;
  }
  size_t written = 0;
  if (g_SSL_write_ex(m_ssl, buf, static_cast<size_t>(size), &written) == 1) {
    return written == static_cast<size_t>(size); // a blocking socket: everything is sent at once
  }
  int err = g_SSL_get_error(m_ssl, 0);
  if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
    m_timedOut = true;
  }
  return false;
}

bool Tls::peerPublicKeyHash(std::string &hash) const {
  hash.clear();
  if (m_ssl == nullptr) {
    return false;
  }
  X509 *cert = g_SSL_get_peer_certificate(m_ssl);
  if (cert == nullptr) {
    return false; // the peer did not show a certificate
  }
  hash = publicKeyHashOfCert(cert);
  g_X509_free(cert);
  return !hash.empty();
}

bool Tls::closeNotify() {
  if (m_ssl == nullptr) {
    return false;
  }
  m_timedOut = false;
  // once: the notice is sent (0), or the peer has sent its own one already (1)
  return g_SSL_shutdown(m_ssl) >= 0;
}

void Tls::shutdown() {
  release();
}

bool Tls::peerFingerprint(std::string &fingerprint) const {
  if (m_ssl == nullptr) {
    return false;
  }
  X509 *cert = g_SSL_get_peer_certificate(m_ssl);
  if (cert == nullptr) {
    return false;
  }
  bool ok = digestOfCertificate(cert, fingerprint);
  g_X509_free(cert);
  return ok;
}

} // namespace bo
