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

#include "bo_global.h"

namespace bo {

// Where the keys of the server are: the private key (server-key-private, or server.key in the
// config directory), its certificate (the same path with .crt) and the file the public key of
// the server is read from (server-key-public; without it: server.pub in the config directory,
// or the certificate of a key of your own)
struct ServerKeys {
  std::string keyPath;
  std::string certPath;
  std::string pubPath;
};

// What 'bo server init' did in the config directory
struct ServerInitResult {
  bool settingsCreated = false;      // bo-server.yml was made; an existing one is kept
  bool clientsDirCreated = false;    // the directory 'clients' was made
  std::vector<std::string> keysMade; // the files of the keys of the server that were made
};

// The configuration of the server: the directory with bo-server.yml, the settings of that
// file and the keys that go with them — the keys of the server itself and the keys of the
// machines that may connect. A relative path in the file is relative to the config directory.
// The server does not use BO_HOME: that is the directory of the client
class BoServerConfig {
public:
  // configDir: the directory of bo-server.yml (the current directory when it is empty)
  explicit BoServerConfig(const std::string &configDir = "");

  // Reads bo-server.yml. Returns false with the error when the file is not found, can not be
  // read or is invalid; the object keeps its values then
  bool load(std::string &error);

  // Makes the directory of the server complete: bo-server.yml (an existing one is kept, then
  // result.settingsCreated is false), the directory 'clients' with the keys of the machines,
  // and the keys of the server; the settings are read into this object. Returns false with
  // the error when something can not be made
  bool init(ServerInitResult &result, std::string &error);

  // ---- the settings

  const std::string &configDir() const {
    return m_configDir; // the directory of bo-server.yml
  }

  const std::string &configPath() const {
    return m_configPath; // bo-server.yml itself
  }

  // 'port': the port to listen on
  int port() const {
    return m_port;
  }

  // 'clients': the directories with the public keys of the machines that may connect. Only
  // these machines may connect, over TLS with the certificate of the key. When there are
  // no keys at all: nobody may connect
  const std::vector<std::string> &clients() const {
    return m_clients;
  }

  // 'allowed-dirs': the directories the clients may work in — the target directory of a
  // client (TARGET_DIR) has to be one of them or inside one of them: only there the files
  // are updated and the remote commands run. A relative path is relative to the config
  // directory. listed: the key is in the file — an empty list lets nobody work anywhere;
  // without the key any directory of the server is allowed
  const std::vector<std::string> &allowedDirs() const {
    return m_allowedDirs;
  }

  bool allowedDirsListed() const {
    return m_allowedDirsListed;
  }

  // May a client work in the directory (its TARGET_DIR)? Without 'allowed-dirs': always.
  // The paths are compared as they are on the disk — absolute, with the symbolic links
  // resolved — so neither '..' nor a link to a directory outside the allowed ones helps
  bool isDirAllowed(const std::string &dir) const;

  // The public keys of the machines that may connect: the sha-256 of every key found in the
  // 'clients' directories (an entry of the list that is a file is read as one keys file).
  // missing: how many entries are neither a directory nor a file. The directories are read
  // every time, so keys can be added without a restart. Returns false with the error when a
  // file can not be read
  bool readClientKeys(std::vector<std::string> &hashes, int &missing, std::string &error) const;

  // ---- the keys of the server

  // Where the keys of the server are
  ServerKeys keys() const;

  // The keys of the server: the missing files are made — server.key, server.crt and
  // server.pub in the config directory (a new key), or the certificate and the public key of
  // the private key of the settings (that key has to exist). Returns false with the error
  bool ensureKeys(std::string &error);

private:
  std::string m_configDir;
  std::string m_configPath;
  int m_port = DEFAULT_PORT;
  std::vector<std::string> m_clients;
  std::string m_privateKeyPath; // 'server-key-private': "" — server.key in the config directory
  std::string m_publicKeyPath;  // 'server-key-public': "" — the certificate, or server.pub in the directory
  std::vector<std::string> m_allowedDirs; // 'allowed-dirs': absolute paths
  bool m_allowedDirsListed = false;       // the key is in the file
};

} // namespace bo
