#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "bo_tls.h"
#include "bo_global.h"

namespace bo {

// The settings of the server: bo-server.yml in the config directory ('bo server init'
// creates the default one). A relative path in the file is relative to this directory
struct ServerSettings {
  std::string configDir;   // the directory of bo-server.yml
  std::string configPath;  // bo-server.yml itself
  int port = DEFAULT_PORT; // 'port': the port to listen on
  bool requireTls = false; // 'require_tls': plain connections are not served
  // 'clients': the file with the public keys of the machines that may connect (PEM, like
  // authorized_keys of ssh). An empty file: nobody may connect. A missing file: any client
  std::string clientsPath;
};

// Reads bo-server.yml from configDir (the current directory when it is empty).
// Returns false with the error when the file is not found, can not be read or is invalid
bool loadServerSettings(const std::string &configDir, ServerSettings &settings, std::string &error);

// Creates the default bo-server.yml and an empty keys file (auth_keys) in configDir.
// Returns false with the error when bo-server.yml already exists or can not be written
bool initServerSettings(const std::string &configDir, ServerSettings &settings, std::string &error);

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

  // The public keys of the clients that may connect (PEM): 'clients' of bo-server.yml.
  // When the file exists every client has to show the certificate of one of these keys
  std::string clientsPath;

  bool tlsAvailable() const {
    return tls != nullptr && tls->isValid();
  }
};

class BoServer {
public:
  // homeDir: BO_HOME, the directory of the identity of this machine (id.key / id.crt / id.pub)
  BoServer(const std::string &host, const ServerSettings &settings, const std::string &homeDir);

  // Listen and serve every connection in its own thread (until a fatal error)
  void start();

  // Loads OpenSSL, creates the server certificate if needed, reads BO_AUTH_TOKEN.
  // BO_REQUIRE_TLS switches TLS on even when 'require_tls' is off in the config.
  // Calls fatal() if TLS is required but is not available
  ServerSecurity initSecurity();

private:
  std::string m_host;
  ServerSettings m_settings;
  std::string m_homeDir;
};

} // namespace bo
