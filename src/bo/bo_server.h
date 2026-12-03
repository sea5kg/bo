/**********************************************************************************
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
  bool requireTls = false;   // require_tls of the settings (or BO_REQUIRE_TLS): plain connections are not served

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

  // Loads OpenSSL, creates the server certificate if needed.
  // BO_REQUIRE_TLS switches TLS on even when 'require_tls' is off in the config.
  // Calls fatal() if TLS is required but is not available
  ServerSecurity initSecurity();

private:
  std::string m_host;
  ServerSettings m_settings;
  std::string m_homeDir;
};

} // namespace bo
