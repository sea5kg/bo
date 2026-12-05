/**********************************************************************************
 *
 * bo v0.2.0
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

#include <atomic>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "bo_tls.h"
#include "bo_global.h"

namespace bo {

// The settings of the server: bo-server.yml in the config directory ('bo server init'
// creates the default one). A relative path in the file is relative to this directory.
// The keys of the server (server.key, server.crt, server.pub) live in the same directory: the
// server does not use BO_HOME, that is the directory of the client
struct ServerSettings {
  std::string configDir;   // the directory of bo-server.yml
  std::string configPath;  // bo-server.yml itself
  int port = DEFAULT_PORT; // 'port': the port to listen on
  // 'clients': the directories with the public keys of the machines that may connect (PEM
  // blocks, one file per machine, like authorized_keys of ssh): a list of paths, a relative
  // path is relative to configDir. An entry that is a file is read as one keys file. Only
  // these machines may connect, over TLS with the certificate of the key. When there are
  // no keys at all: nobody may connect
  std::vector<std::string> clients;
  // 'server-key-private': the private key of the server (PEM) in a file of your own. Empty:
  // server.key, server.crt and server.pub in configDir, made when they are missing. The
  // certificate is the same path with the extension .crt; when there is none, a self-signed
  // one is made from the key
  std::string privateKeyPath;
  // 'server-key-public': the public key of the server (PEM). Empty: it is taken from the
  // certificate. Given: the file is made from the private key when it is missing and has to
  // belong to it when it is there
  std::string publicKeyPath;
};

// Reads bo-server.yml from configDir (the current directory when it is empty).
// Returns false with the error when the file is not found, can not be read or is invalid
bool loadServerSettings(const std::string &configDir, ServerSettings &settings, std::string &error);

// Where the keys of the server are: the private key (server-key-private, or server.key in the
// config directory), its certificate (the same path with .crt) and the file the public key of
// the server is read from (server-key-public; without it: server.pub in the config directory,
// or the certificate of a key of your own)
struct ServerKeys {
  std::string keyPath;
  std::string certPath;
  std::string pubPath;
};

ServerKeys serverKeysOf(const ServerSettings &settings);

// The keys of the server: the missing files are made — server.key, server.crt and server.pub
// in the config directory (a new key), or the certificate and the public key of the private key
// of the settings (that key has to exist). Returns false with the error
bool ensureServerKeys(const ServerSettings &settings, std::string &error);

// Not empty when the config directory has id.key of the first v0.2.0 builds and no server.key:
// the server does not use id.key any more and will make a new key, so the old one has to be
// renamed by hand (the text says how)
std::string oldIdentityNote(const ServerSettings &settings);

// What 'bo server init' did in the config directory
struct InitResult {
  ServerSettings settings;
  bool settingsCreated = false;      // bo-server.yml was made; an existing one is kept
  bool clientsDirCreated = false;    // the directory 'clients' was made
  std::vector<std::string> keysMade; // the files of the keys of the server that were made
  std::string note; // not empty when id.key of the first v0.2.0 builds has to be renamed (oldIdentityNote)
};

// Makes the directory of the server complete: bo-server.yml (an existing one is kept, then
// settingsCreated is false), the directory 'clients' with the keys of the machines, and the
// keys of the server. Returns false with the error when something can not be made. The
// message of oldIdentityNote — taken before the keys were made — is in result.note
bool initServerSettings(const std::string &configDir, InitResult &result, std::string &error);

// The security settings of the server: every connection is TLS and the client has to show
// the certificate of a machine whose key is in the clients directories
struct ServerSecurity {
  std::shared_ptr<TlsContext> tls; // the context with a required certificate of the client
  std::string certPath;
  std::string keyPath;
  std::string fingerprint;   // SHA-256 of the certificate (hex)
  std::string publicKeyHash; // SHA-256 of the public key of this server (hex)

  // The public keys of the machines that may connect (PEM): 'clients' of bo-server.yml.
  // The directories are read on every connection, so keys can be added without a restart
  std::vector<std::string> clients;

  bool tlsAvailable() const {
    return tls != nullptr && tls->isValid();
  }
};

class BoServer {
public:
  // The identity of the server is made (when there is none) in settings.configDir
  BoServer(const std::string &host, const ServerSettings &settings);

  // Listen and serve every connection in its own thread, until stop() is called: then the
  // listening ends, the connections get some seconds to finish and the function returns.
  // Calls fatal() when the port can not be listened on
  void start();

  // Stops the server: start() returns after the connections are done. May be called from
  // another thread (the service manager) — and from a signal handler through requestStop()
  void stop();

  // The same for a signal handler (the signature of one: it may be given to std::signal):
  // only sets a flag that start() looks at
  static void requestStop(int signal = 0);

  // Loads OpenSSL, creates the identity (or the certificate of the key of the settings) if
  // needed.
  // Calls fatal() when TLS is not available: without it the server can not work
  ServerSecurity initSecurity();

private:
  // The connections being served: shared with the connection threads, so that a thread that
  // is still running when the server is gone does not touch the server
  struct Connections {
    // a connection that is accepted, but its thread has not started yet
    struct Pending {
      std::shared_ptr<std::atomic<bool>> started; // set by the one thread that takes the connection
      std::chrono::steady_clock::time_point acceptedAt;
      int restarts = 0;
      std::string peer;
    };

    std::mutex mutex;
    std::map<BoSocketHandle, Pending> pending;
    std::set<BoSocketHandle> handles;
  };

  static void serve(
      const std::shared_ptr<Connections> &connections, const std::shared_ptr<std::atomic<bool>> &started,
      BoSocketHandle socket, const std::string &peer, const ServerSecurity &security
  );
  // starts the thread of a connection again when it has not started in time
  static void restartStalled(const std::shared_ptr<Connections> &connections, const ServerSecurity &security);
  void finishConnections();

  std::string m_host;
  ServerSettings m_settings;
  std::atomic<bool> m_stopping{false};
  std::shared_ptr<Connections> m_connections = std::make_shared<Connections>();
};

} // namespace bo
