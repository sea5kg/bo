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

#pragma once

#include <string>
#include <vector>

#include "bo/bo_tls_impl.h"
#include "bo/crypto/bo_noise.h"
#include "bo/utils/bo_utils.h"

namespace bo {

struct SslSt;    // SSL of OpenSSL (opaque)
struct SslCtxSt; // SSL_CTX of OpenSSL (opaque)

// What a secure connection gives, whichever implementation is behind it: TLS of OpenSSL (the
// class Tls) or the own crypto of bo (SelfCryptoSession, bo_self_crypto.h). Socket works
// through this interface only
class TlsSession {
public:
  virtual ~TlsSession() = default;

  // > 0: the number of the bytes read, 0: the peer closed the connection, -1: error or timeout
  virtual int read(char *buf, int maxSize) = 0;

  // Returns false if the data (not more than one TLS record, 16 KB) could not be sent completely
  virtual bool write(const char *buf, int size) = 0;

  // SHA-256 of the certificate of the peer, as a hex string
  virtual bool peerFingerprint(std::string &fingerprint) const = 0;

  // SHA-256 of the public key of the peer (hex); with TLS: of the peer's certificate, empty
  // without a peer certificate. With the own crypto: of the static key of the peer
  virtual bool peerPublicKeyHash(std::string &hash) const = 0;

  // Closes the session and frees it; the socket itself stays open
  virtual void shutdown() = 0;

  // Says "no more data from me" and keeps the session for reading. Returns false when the
  // notice could not be sent
  virtual bool closeNotify() = 0;

  virtual bool timedOut() const = 0;
};

// The TLS settings shared by any number of sessions (SSL_CTX): the certificate of a server
// is loaded once here, not for every connection. Or, for the own crypto of bo ('tls-impl:
// self-crypto'), the static key of this side
class TlsContext {
public:
  TlsContext();
  ~TlsContext();
  TlsContext(TlsContext &&other) noexcept;
  TlsContext &operator=(TlsContext &&other) noexcept;
  TlsContext(const TlsContext &) = delete;
  TlsContext &operator=(const TlsContext &) = delete;

  // A server context with the certificate and the key loaded from the files.
  // requireClientCertificate: every client has to show a certificate; it is trusted by
  // the hash of its public key (see Tls::publicKeyHashesFromFile), not by a chain
  static TlsContext createServer(
    const std::string &certPath, const std::string &keyPath, bool requireClientCertificate, std::string &error
  );

  // A client context. With an identity (a certificate and a key) the client shows its
  // certificate when the server asks for it. The certificate of the server is not
  // validated here: it is checked by its fingerprint and its public key
  static TlsContext createClient(const std::string &certPath, const std::string &keyPath, std::string &error);

  // The own crypto of bo with the static key of this side. The side is given to
  // Socket::startTls (the client starts the handshake, the server answers)
  static TlsContext createSelfCrypto(const crypto::X25519KeyPair &ownKey, std::string &error);

  bool isValid() const;

  TlsImpl impl() const {
    return m_impl;
  }

private:
  friend class Tls;
  friend class SelfCryptoSession;
  SslCtxSt *m_ctx;
  TlsImpl m_impl = TlsImpl::openssl;
  crypto::X25519KeyPair m_ownKey; // of the own crypto
};

// The identity of this machine: the private key, a self-signed certificate for TLS
// and the public key (what is copied to the other machines, like ~/.ssh/id_rsa.pub)
struct Identity {
  std::string keyPath;
  std::string certPath;
  std::string pubPath;

  static Identity inDirectory(const std::string &homeDir);
};

// TLS on top of an established connection using OpenSSL loaded at run time
// (dlopen / LoadLibrary): nothing has to be linked against libssl, and without
// the library the rest of bo keeps working. One of the two implementations of
// TlsSession; the other is the own crypto of bo (SelfCryptoSession,
// bo_self_crypto.h)
class Tls : public TlsSession {
public:
  // Loads libssl/libcrypto (once). Returns false and fills the error if they are not available
  static bool load(std::string &error);

  // Are the libraries of OpenSSL loaded already?
  static bool isLoaded();

  // The version of the loaded OpenSSL (for logs), or "not loaded"
  static std::string version();

  // Creates the identity (id.key, id.crt, id.pub) in homeDir if it does not exist yet
  static bool ensureIdentity(const std::string &homeDir, std::string &error);

  // A key with its certificate and its public key in these files (PEM). When the key is missing
  // a new one is made with a self-signed certificate and the public key; when only the public
  // key is missing it is taken from the certificate. Returns false with the error
  static bool ensureKeyFiles(
      const std::string &keyPath, const std::string &certPath, const std::string &pubPath, std::string &error
  );

  // What 'bo config pubkey' shows: the files of the identity (it is created when there is
  // none), the sha-256 of the public key and the public key as PEM. Returns false with the error
  static bool publicKeyReport(const std::string &homeDir, std::string &report, std::string &error);

  // A private key of the server that is not the made identity ('server-key-private' of
  // bo-server.yml). ensurePublicKey: the public key file is made from the private key when it
  // is missing and has to belong to it when it is there. ensureCertificate: the self-signed
  // certificate is made from the key when it is missing and has to belong to it when it is
  // there. Return false with the error
  static bool ensurePublicKey(const std::string &keyPath, const std::string &pubPath, std::string &error);
  static bool ensureCertificate(const std::string &keyPath, const std::string &certPath, std::string &error);

  // SHA-256 of the DER certificate as a hex string
  static bool certificateFingerprint(const std::string &certPath, std::string &fingerprint, std::string &error);

  // The public keys of a file (authorized_keys / known_hosts): PEM "PUBLIC KEY" and
  // "CERTIFICATE" blocks, and the blocks "BO X25519 PUBLIC KEY" of the own crypto; lines
  // outside of the blocks (comments) are ignored.
  // Returns the SHA-256 hashes of the public keys (hex): the hash of the DER
  // SubjectPublicKeyInfo, the same as `openssl pkey -pubin -outform DER | sha256sum`; of a
  // key of X25519: the hash of its 32 bytes. The PEM blocks need the library of OpenSSL;
  // without it the keys of X25519 are read all the same
  static bool publicKeyHashesFromFile(const std::string &path, std::vector<std::string> &hashes, std::string &error);

  // The same for the text of a PEM block ("-----BEGIN PUBLIC KEY-----" or "-----BEGIN CERTIFICATE-----")
  static bool publicKeyHashOfPem(const std::string &pem, std::string &hash);

  Tls();
  ~Tls() override;
  Tls(const Tls &) = delete;
  Tls &operator=(const Tls &) = delete;

  // Prepares a session over the socket using the context.
  // serverSide: the peer starts the handshake. Returns false and fills the error on problems
  bool setup(BoSocketHandle socket, TlsContext &context, bool serverSide, std::string &error);

  // Returns false with the error (a timeout included) if the handshake failed
  bool handshake(std::string &error);

  // > 0: the number of the bytes read, 0: the peer closed the connection, -1: error or timeout
  int read(char *buf, int maxSize) override;

  // Returns false if the data (not more than one TLS record, 16 KB) could not be sent completely
  bool write(const char *buf, int size) override;

  // SHA-256 of the certificate of the peer, as a hex string
  bool peerFingerprint(std::string &fingerprint) const override;

  // SHA-256 of the public key of the peer's certificate, as a hex string (empty without a peer certificate)
  bool peerPublicKeyHash(std::string &hash) const override;

  // Closes the TLS session ("close_notify") and frees it; the socket itself stays open
  void shutdown() override;

  // Says "no more data from me" ("close_notify") and keeps the session for reading.
  // Returns false when the notice could not be sent
  bool closeNotify() override;

  bool timedOut() const override {
    return m_timedOut;
  }

private:
  void release();

  SslSt *m_ssl;
  bool m_serverSide;
  bool m_timedOut;
};

} // namespace bo
