#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "bo_tls.h"

namespace bo {

// The security settings of the server
struct ServerSecurity {
  std::shared_ptr<TlsContext> tls;     // TLS is available when the context is set
  std::shared_ptr<TlsContext> tlsMtls; // the same, with a required certificate of the client
  std::string homeDir;
  std::string certPath;
  std::string keyPath;
  std::string fingerprint;   // SHA-256 of the certificate (hex), shown in the welcome
  std::string publicKeyHash; // SHA-256 of the public key of this server (hex)
  std::string authToken;     // a token from BO_AUTH_TOKEN: every session must start with AUTH
  bool requireTls = false;   // BO_REQUIRE_TLS: plain connections are not served

  // The public keys of the clients that may connect (PEM). When the file exists every
  // client has to show the certificate of one of these keys (like authorized_keys of ssh)
  std::string authorizedKeysPath() const {
    return (std::filesystem::path(homeDir) / "authorized_keys").string();
  }

  bool tlsAvailable() const {
    return tls != nullptr && tls->isValid();
  }
};

class BoServer {
public:
  // homeDir: BO_HOME, the directory of the identity of this machine (id.key / id.crt / id.pub)
  BoServer(const std::string &host, int port, const std::string &homeDir);

  // Listen and serve every connection in its own thread (until a fatal error)
  void start();

  // Loads OpenSSL, creates the server certificate if needed, reads BO_AUTH_TOKEN / BO_REQUIRE_TLS.
  // Calls fatal() if TLS is required (BO_REQUIRE_TLS) but is not available
  ServerSecurity initSecurity();

private:
  std::string m_host;
  int m_port;
  std::string m_homeDir;
};

} // namespace bo
