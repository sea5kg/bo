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

#include <map>
#include <string>
#include <vector>

#include "bo/bo_tls_impl.h"
#include "bo/crypto/bo_keys.h"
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

// What processes a right is for ('remote-ps', 'remote-kill' of 'rights')
enum class RemoteScope { None, Bo, All };

// The rights of a client for the commands that work on the server itself ('rights' of the
// settings)
struct RemoteRights {
  bool run = true;                      // 'bo remote run' (also in the background)
  RemoteScope ps = RemoteScope::Bo;     // 'bo remote ps': the processes bo started, or all of them
  RemoteScope kill = RemoteScope::None; // 'bo remote kill-process' — a command to come
};

// A key of a machine in the clients directories: the sha-256 of the key and the name of the
// file it lies in, without the extension ('build-bot.pub' is 'build-bot')
struct ClientKey {
  std::string hash;
  std::string name;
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

  // 'tls-impl': the implementation of the secure connection — TLS of the library of OpenSSL
  // (the default without the key) or the own crypto of bo. A client has to use the same one
  // ('tls_impl' of its config): the two do not understand each other
  TlsImpl tlsImpl() const {
    return m_tlsImpl;
  }

  // 'clients': the directories with the public keys of the machines that may connect — a list
  // (one file per machine). Only these machines may connect, over TLS with the certificate
  // of the key. When there are no keys at all: nobody may connect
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
  // 'clients' directories. missing: how many of the directories do not exist. They are read
  // every time, so keys can be added without a restart. Returns false with the error when a
  // file can not be read
  bool readClientKeys(std::vector<std::string> &hashes, int &missing, std::string &error) const;

  // The same with the name of the file every key lies in
  bool readClientKeys(std::vector<ClientKey> &keys, int &missing, std::string &error) const;

  // ---- the rights

  // 'rights': what the clients may do besides the synchronization. Without the key in the
  // file everything is allowed to every client — except stopping processes: 'bo remote
  // kill-process' works only when 'rights' allows it. 'default' of it is for the machines that are
  // not named in 'clients' of it; a machine there is named by the file of its key in the
  // clients directories ('build-bot' is build-bot.pub). Unlike the keys the rights are read
  // once, with the settings
  bool rightsListed() const {
    return m_rightsListed;
  }

  // The rights of the client whose key lies in the file with this name. A name that is not
  // in 'rights' (or ""): the rights of 'default'. Without 'rights': everything is allowed,
  // but nothing may be stopped
  RemoteRights rightsOf(const std::string &clientName) const;

  // What 'rights' says: the rights of 'default' and of the named machines (by the name of
  // the file of the key)
  const RemoteRights &defaultRights() const {
    return m_defaultRights;
  }
  const std::map<std::string, RemoteRights> &clientRights() const {
    return m_clientRights;
  }

  // ---- the keys of the server

  // Where the keys of the server are
  ServerKeys keys() const;

  // Where the keys for the own crypto ('tls-impl: self-crypto') are: server-x25519.key and
  // server-x25519.pub in the config directory, or the files of 'server-key-private-x25519'
  // and 'server-key-public-x25519' (the public key of X25519 is made from the private one
  // when the file is not named)
  crypto::X25519KeyFiles keysX25519() const;

  // The keys of the server: the missing files are made — server.key, server.crt and
  // server.pub in the config directory (a new key), or the certificate and the public key of
  // the private key of the settings (that key has to exist). The keys for the own crypto are
  // made too: a private key of your own has to exist, its public key is made from it when it
  // is missing. Returns false with the error
  bool ensureKeys(std::string &error);

private:
  std::string m_configDir;
  std::string m_configPath;
  int m_port = DEFAULT_PORT;
  TlsImpl m_tlsImpl = TlsImpl::openssl; // 'tls-impl'
  std::vector<std::string> m_clients;
  std::string m_privateKeyPath; // 'server-key-private': "" — server.key in the config directory
  std::string m_publicKeyPath;  // 'server-key-public': "" — the certificate, or server.pub in the directory
  std::string m_privateKeyPathX25519; // 'server-key-private-x25519': "" — server-x25519.key in the config directory
  std::string m_publicKeyPathX25519;  // 'server-key-public-x25519': "" — next to the private key
  std::vector<std::string> m_allowedDirs; // 'allowed-dirs': absolute paths
  bool m_allowedDirsListed = false;       // the key is in the file
  bool m_rightsListed = false;            // 'rights' is in the file
  RemoteRights m_defaultRights;           // 'default' of 'rights'
  std::map<std::string, RemoteRights> m_clientRights; // 'clients' of 'rights': by the name of the file of the key
};

} // namespace bo
