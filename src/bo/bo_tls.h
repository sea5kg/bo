/**********************************************************************************
 *
 * bo v0.2.1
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

#include "bo/utils/bo_utils.h"

namespace bo {

struct SslSt;    // SSL of OpenSSL (opaque)
struct SslCtxSt; // SSL_CTX of OpenSSL (opaque)

// The TLS settings shared by any number of sessions (SSL_CTX): the certificate of a server
// is loaded once here, not for every connection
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

  bool isValid() const {
    return m_ctx != nullptr;
  }

private:
  friend class Tls;
  SslCtxSt *m_ctx;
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
// the library the rest of bo keeps working
class Tls {
public:
  // Loads libssl/libcrypto (once). Returns false and fills the error if they are not available
  static bool load(std::string &error);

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
  // "CERTIFICATE" blocks, lines outside of the blocks (comments) are ignored.
  // Returns the SHA-256 hashes of the public keys (hex): the hash of the DER
  // SubjectPublicKeyInfo, the same as `openssl pkey -pubin -outform DER | sha256sum`
  static bool publicKeyHashesFromFile(const std::string &path, std::vector<std::string> &hashes, std::string &error);

  // The same for the text of a PEM block ("-----BEGIN PUBLIC KEY-----" or "-----BEGIN CERTIFICATE-----")
  static bool publicKeyHashOfPem(const std::string &pem, std::string &hash);

  Tls();
  ~Tls();
  Tls(const Tls &) = delete;
  Tls &operator=(const Tls &) = delete;

  // Prepares a session over the socket using the context.
  // serverSide: the peer starts the handshake. Returns false and fills the error on problems
  bool setup(BoSocketHandle socket, TlsContext &context, bool serverSide, std::string &error);

  // Returns false with the error (a timeout included) if the handshake failed
  bool handshake(std::string &error);

  // > 0: the number of the bytes read, 0: the peer closed the connection, -1: error or timeout
  int read(char *buf, int maxSize);

  // Returns false if the data (not more than one TLS record, 16 KB) could not be sent completely
  bool write(const char *buf, int size);

  // SHA-256 of the certificate of the peer, as a hex string
  bool peerFingerprint(std::string &fingerprint) const;

  // SHA-256 of the public key of the peer's certificate, as a hex string (empty without a peer certificate)
  bool peerPublicKeyHash(std::string &hash) const;

  // Closes the TLS session ("close_notify") and frees it; the socket itself stays open
  void shutdown();

  // Says "no more data from me" ("close_notify") and keeps the session for reading.
  // Returns false when the notice could not be sent
  bool closeNotify();

  bool timedOut() const {
    return m_timedOut;
  }

private:
  void release();

  SslSt *m_ssl;
  bool m_serverSide;
  bool m_timedOut;
};

} // namespace bo
