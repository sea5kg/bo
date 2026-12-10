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

#include <atomic>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "bo_global.h"
#include "bo_tls.h"
#include "bo/server/bo_server_cache_files.h"
#include "bo/server/bo_server_config.h"
#include "bo/server/bo_server_processes.h"

namespace bo {

// The security settings of the server: every connection is TLS and the client has to show
// the certificate of a machine whose key is in the clients directories
struct ServerSecurity {
  std::shared_ptr<TlsContext> tls; // the context with a required certificate of the client
  std::string certPath;
  std::string keyPath;
  std::string fingerprint;   // SHA-256 of the certificate (hex)
  std::string publicKeyHash; // SHA-256 of the public key of this server (hex)

  // The configuration of the server. The 'clients' directories of it are read on every
  // connection (readClientKeys), so keys can be added without a restart
  BoServerConfig config;

  // The cache of the files of the server: every file received or deleted goes into it
  std::shared_ptr<BoServerCacheFiles> cacheFiles;

  // The processes the server started in the background (RUN_COMMAND_NOWAIT)
  std::shared_ptr<BoServerProcesses> processes;

  bool tlsAvailable() const {
    return tls != nullptr && tls->isValid();
  }
};

class BoServer {
public:
  // The keys of the server are made (when there are none) in config.configDir()
  BoServer(const std::string &host, const BoServerConfig &config);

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

  // Loads OpenSSL, makes the keys of the server (or the certificate of the key of the
  // settings) when they are missing.
  // Calls fatal() when TLS is not available: without it the server can not work
  ServerSecurity initSecurity();

  // Opens the cache of the files (bo-server-cache-files.sqlite next to the settings); calls
  // fatal() when it can not be done: the server does not work without the cache
  std::shared_ptr<BoServerCacheFiles> openCacheFiles();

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
  BoServerConfig m_config;
  // the cache of the files: opened in start(), shared with the connections
  std::shared_ptr<BoServerCacheFiles> m_cacheFiles = std::make_shared<BoServerCacheFiles>();
  std::atomic<bool> m_stopping{false};
  std::shared_ptr<Connections> m_connections = std::make_shared<Connections>();
};

} // namespace bo
