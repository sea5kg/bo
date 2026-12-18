/**********************************************************************************
 *
 * bo v0.2.2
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

#include "bo_server_config.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>

#include "bo/crypto/bo_keys.h"
#include "bo/bo_tls.h"
#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

// the path from the settings as the server uses it: relative to the directory of the settings
std::string absolutePath(const std::string &configDir, const std::string &path) {
  fs::path full = fs::u8path(path);
  if (!full.is_absolute()) {
    full = fs::u8path(configDir) / full;
  }
  return full.lexically_normal().u8string();
}

// the absolute path of the directory ('.' when it is empty)
std::string absoluteDir(const std::string &dir) {
  std::error_code ec;
  fs::path path = fs::absolute(fs::u8path(dir.empty() ? "." : dir), ec);
  return ec ? dir : path.lexically_normal().u8string();
}

// the regular files of the directory, sorted by name
std::vector<std::string> filesInDir(const std::string &dir) {
  std::vector<std::string> files;
  std::error_code ec;
  fs::directory_iterator it(fs::u8path(dir), ec);
  fs::directory_iterator end;
  while (!ec && it != end) {
    if (it->is_regular_file(ec)) {
      files.push_back(it->path().u8string());
    }
    it.increment(ec);
  }
  std::sort(files.begin(), files.end());
  return files;
}

// the certificate that goes with a private key: the same path with the extension .crt
std::string certificatePathFor(const std::string &keyPath) {
  fs::path cert = fs::u8path(keyPath);
  if (cert.has_extension()) {
    cert.replace_extension(".crt");
  } else {
    cert += ".crt";
  }
  return cert.u8string();
}

// The path as the allowed directories are compared: absolute, with the symbolic links
// resolved where the path exists already (weakly_canonical), '/' as the separator; on
// windows the letters are not significant
std::string canonicalPath(const std::string &path) {
  std::error_code ec;
  fs::path absolute = fs::absolute(fs::u8path(path), ec);
  if (ec) {
    absolute = fs::u8path(path);
  }
  std::error_code ec2;
  fs::path canonical = fs::weakly_canonical(absolute, ec2);
  fs::path result = ec2 ? absolute.lexically_normal() : canonical;
  std::string key = result.generic_u8string();
#ifdef _WIN32
  key = toLower(key);
#endif
  return key;
}

// the same without a '/' at the end (the root of the filesystem keeps it)
std::string dirKey(const std::string &path) {
  std::string key = canonicalPath(path);
  if (key.size() > 1 && key.back() == '/' && fs::u8path(key).has_relative_path()) {
    key.pop_back();
  }
  return key;
}

// Is target the directory root itself or inside it?
bool isInside(const std::string &target, const std::string &root) {
  if (target == root) {
    return true;
  }
  if (target.compare(0, root.size(), root) != 0 || target.size() <= root.size()) {
    return false;
  }
  // the beginning of target is root: inside only when a component of the path ends there
  // ("/opt/bo2" is not inside "/opt/bo")
  return root.back() == '/' || target[root.size()] == '/';
}

// 'remote-ps' and 'remote-kill' of 'rights': none, bo or all
bool parseScope(const YamlValue &value, RemoteScope &scope) {
  if (!value.isScalar()) {
    return false;
  }
  std::string text = toLower(trim(value.scalar));
  if (text == "none") {
    scope = RemoteScope::None;
  } else if (text == "bo") {
    scope = RemoteScope::Bo;
  } else if (text == "all") {
    scope = RemoteScope::All;
  } else {
    return false;
  }
  return true;
}

// 'remote-run' of 'rights': true or false
bool parseFlag(const YamlValue &value, bool &flag) {
  if (!value.isScalar()) {
    return false;
  }
  std::string text = toLower(trim(value.scalar));
  if (text != "true" && text != "false") {
    return false;
  }
  flag = text == "true";
  return true;
}

// The rights as one section of 'rights' gives them: a field that is not there is not set, it
// comes from 'default' then
struct RightsFields {
  std::optional<bool> run;
  std::optional<RemoteScope> ps;
  std::optional<RemoteScope> kill;
};

// One section of 'rights': 'default', or a machine in 'clients'. where names the place for
// the messages: "'default' of 'rights'" or "'build-bot' of 'clients' in 'rights'"
bool parseRights(
    const YamlValue &section, const std::string &where, const std::string &configPath, RightsFields &fields,
    std::string &error
) {
  if (section.isNull()) {
    return true; // nothing is said: the values that are not said stay as they are
  }
  if (!section.isMap()) {
    error = where + " (" + configPath + ") must be the mapping with remote-run, remote-ps and remote-kill";
    return false;
  }
  for (const auto &item : section.map) {
    bool flag = false;
    RemoteScope scope = RemoteScope::None;
    if (item.first == "remote-run") {
      if (!parseFlag(item.second, flag)) {
        error = "'remote-run' in " + where + " (" + configPath + ") must be true or false";
        return false;
      }
      fields.run = flag;
    } else if (item.first == "remote-ps" || item.first == "remote-kill") {
      if (!parseScope(item.second, scope)) {
        error = "'" + item.first + "' in " + where + " (" + configPath + ") must be none, bo or all";
        return false;
      }
      (item.first == "remote-ps" ? fields.ps : fields.kill) = scope;
    } else {
      error = "Unknown key '" + item.first + "' in " + where + " (" + configPath +
              ") (allowed: remote-run, remote-ps, remote-kill)";
      return false;
    }
  }
  return true;
}

RemoteRights rightsOfFields(const RightsFields &fields, const RemoteRights &fallback) {
  RemoteRights rights;
  rights.run = fields.run.value_or(fallback.run);
  rights.ps = fields.ps.value_or(fallback.ps);
  rights.kill = fields.kill.value_or(fallback.kill);
  return rights;
}

const char *DEFAULT_SETTINGS_TEXT =
    "# bo-server.yml: the settings of 'bo server' and of the windows service\n"
    "\n"
    "# the port to listen on\n"
    "port: 4319\n"
    "\n"
    "# the directories with the public keys of the machines that may connect: one file per\n"
    "# machine ('bo config pubkey' on a machine prints its key). A relative path is relative\n"
    "# to the directory of this file. The connection is always TLS with the certificate of the\n"
    "# machine: a machine whose key is not there is refused. No keys: nobody may connect.\n"
    "clients:\n"
    "  - ./clients\n"
    "\n"
    "# The implementation of the secure connection: openssl is TLS of the library of OpenSSL,\n"
    "# loaded at run time (the default); self-crypto is the own crypto of bo, no library is\n"
    "# needed for it, and the clients prove a key of X25519. The two do not understand each\n"
    "# other: a client names the same one in its config (tls_impl).\n"
    "# tls-impl: openssl\n"
    "\n"
    "# The keys of the server itself: by default server.key, server.crt and server.pub are made\n"
    "# in the directory of this file ('bo server init' makes them too). Your own private key\n"
    "# (the public key is made from it when it is missing; the certificate for TLS is made from\n"
    "# it too, the same path with .crt):\n"
    "# server-key-private: D:/bo/keys/server.key\n"
    "# server-key-public: D:/bo/keys/server.pub\n"
    "\n"
    "# The keys of the server for the own crypto ('tls-impl: self-crypto'): by default\n"
    "# server-x25519.key and server-x25519.pub are made in the directory of this file too.\n"
    "# Your own private key of X25519 (the public key is made from it when it is missing):\n"
    "# server-key-private-x25519: D:/bo/keys/server-x25519.key\n"
    "# server-key-public-x25519: D:/bo/keys/server-x25519.pub\n"
    "\n"
    "# The directories the clients may work in: the target directory of a client has to be one\n"
    "# of them or inside one of them: only there the files are updated and the remote commands\n"
    "# run. A relative path is relative to the directory of this file. Without 'allowed-dirs' a\n"
    "# client may name any directory of this server (the system directories too): better list\n"
    "# the directories of your projects. An empty list lets nobody work anywhere.\n"
    "# allowed-dirs:\n"
    "#   - C:/develop\n"
    "#   - D:/projects\n"
    "\n"
    "# What the clients may do besides the synchronization. Without 'rights' everything is\n"
    "# allowed to every client, except stopping processes: 'bo remote kill-process' needs\n"
    "# 'remote-kill' in 'rights'. 'default' is for the machines that are not named in 'clients';\n"
    "# a machine there is named by the file of its key (build-bot is build-bot.pub):\n"
    "# rights:\n"
    "#   default:\n"
    "#     remote-run: true     # 'bo remote run' (also with -b)\n"
    "#     remote-ps: bo        # none | bo (only what bo started) | all (every process)\n"
    "#     remote-kill: none    # none | bo (only what bo started) | all ('bo remote kill-process')\n"
    "#   clients:\n"
    "#     build-bot:\n"
    "#       remote-ps: all\n";

} // namespace

// ---------------------------------------------------------------------
// the settings

BoServerConfig::BoServerConfig(const std::string &configDir) : m_configDir(absoluteDir(configDir)) {
  m_configPath = (fs::u8path(m_configDir) / "bo-server.yml").u8string();
}

bool BoServerConfig::load(std::string &error) {
  std::string content;
  if (!readFile(m_configPath, content)) {
    error = "bo-server.yml is not found in " + m_configDir + " (or can not be read)";
    return false;
  }
  bool clientsListed = false; // 'clients' is in the file: an empty list means "nobody"
  bool allowedDirsListed = false; // 'allowed-dirs' is in the file: an empty list means "nobody"
  std::vector<std::string> allowedDirs;
  bool rightsListed = false; // 'rights' is in the file
  RightsFields defaultFields;
  std::map<std::string, RightsFields> clientFields;
  YamlValue root;
  std::string yamlError;
  if (!yamlParse(content, root, yamlError) || !root.isMap()) {
    error = m_configPath + " is not a YAML mapping: " + yamlError;
    return false;
  }
  int port = DEFAULT_PORT;
  std::vector<std::string> clients;
  std::string privateKeyPath;
  std::string publicKeyPath;
  std::string privateKeyPathX25519;
  std::string publicKeyPathX25519;
  TlsImpl tlsImpl = TlsImpl::openssl;
  for (const auto &item : root.map) {
    const std::string &key = item.first;
    const YamlValue &value = item.second;
    long long number = 0;
    if (key == "port") {
      if (!value.isScalar() || !value.toLongLong(number) || number < 1 || number > 65535) {
        error = "'port' in " + m_configPath + " must be a number from 1 to 65535";
        return false;
      }
      port = static_cast<int>(number);
    } else if (key == "server-key-private" || key == "server-key-public") {
      if (!value.isScalar() || trim(value.scalar).empty()) {
        error = "'" + key + "' in " + m_configPath + " must be the path of the key";
        return false;
      }
      std::string path = absolutePath(m_configDir, trim(value.scalar));
      if (key == "server-key-private") {
        privateKeyPath = path;
      } else {
        publicKeyPath = path;
      }
    } else if (key == "clients") {
      clientsListed = true;
      if (value.isSequence()) {
        for (const YamlValue &item : value.seq) {
          if (!item.isScalar() || trim(item.scalar).empty()) {
            error = "'clients' in " + m_configPath + " has an empty path";
            return false;
          }
          clients.push_back(absolutePath(m_configDir, trim(item.scalar)));
        }
      } else {
        error = "'clients' in " + m_configPath + " must be the list of the directories with the keys";
        return false;
      }
    } else if (key == "allowed-dirs") {
      allowedDirsListed = true;
      if (value.isSequence()) {
        for (const YamlValue &item : value.seq) {
          if (!item.isScalar() || trim(item.scalar).empty()) {
            error = "'allowed-dirs' in " + m_configPath + " has an empty path";
            return false;
          }
          allowedDirs.push_back(absolutePath(m_configDir, trim(item.scalar)));
        }
      } else if (value.isScalar() && (trim(value.scalar).empty() || trim(value.scalar) == "[]")) {
        // an empty list: nobody may work anywhere
      } else if (value.isScalar()) {
        // one directory without a list: the same as a list with one path
        std::cout << "NOTE: 'allowed-dirs' in " << m_configPath << " is one directory; several go as a list:\n"
                  << "      allowed-dirs:\n        - " << trim(value.scalar) << "\n        - D:/projects\n";
        allowedDirs.push_back(absolutePath(m_configDir, trim(value.scalar)));
      } else {
        error = "'allowed-dirs' in " + m_configPath + " must be the list of the directories the clients may work in";
        return false;
      }
    } else if (key == "rights") {
      rightsListed = true;
      if (!value.isMap()) {
        error = "'rights' in " + m_configPath + " must be the mapping with 'default' and 'clients'";
        return false;
      }
      for (const auto &section : value.map) {
        if (section.first == "default") {
          if (!parseRights(section.second, "'default' of 'rights'", m_configPath, defaultFields, error)) {
            return false;
          }
        } else if (section.first == "clients") {
          if (section.second.isNull()) {
            continue; // no machine is named
          }
          if (!section.second.isMap()) {
            error = "'clients' of 'rights' in " + m_configPath + " must be the mapping of the machines";
            return false;
          }
          for (const auto &machine : section.second.map) {
            RightsFields fields;
            if (!parseRights(machine.second, "'" + machine.first + "' of 'clients' in 'rights'", m_configPath, fields,
                             error)) {
              return false;
            }
            clientFields[machine.first] = fields;
          }
        } else {
          error = "Unknown key '" + section.first + "' in 'rights' of " + m_configPath + " (allowed: default, clients)";
          return false;
        }
      }
    } else if (key == "server-key-private-x25519" || key == "server-key-public-x25519") {
      if (!value.isScalar() || trim(value.scalar).empty()) {
        error = "'" + key + "' in " + m_configPath + " must be the path of the key";
        return false;
      }
      std::string path = absolutePath(m_configDir, trim(value.scalar));
      if (key == "server-key-private-x25519") {
        privateKeyPathX25519 = path;
      } else {
        publicKeyPathX25519 = path;
      }
    } else if (key == "tls-impl") {
      std::string reason;
      if (!value.isScalar() || !parseTlsImpl(trim(value.scalar), tlsImpl, reason)) {
        error = "'tls-impl' in " + m_configPath + " " + (reason.empty() ? "must be openssl or self-crypto" : reason);
        return false;
      }
    } else {
      error = "Unknown key '" + key + "' in " + m_configPath +
              " (allowed: port, clients, server-key-private, server-key-public, server-key-private-x25519, "
              "server-key-public-x25519, allowed-dirs, rights, tls-impl)";
      return false;
    }
  }
  if (privateKeyPath.empty() && !publicKeyPath.empty()) {
    error = "'server-key-public' in " + m_configPath + " goes only together with 'server-key-private'";
    return false;
  }
  if (privateKeyPathX25519.empty() && !publicKeyPathX25519.empty()) {
    error =
        "'server-key-public-x25519' in " + m_configPath + " goes only together with 'server-key-private-x25519'";
    return false;
  }
  if (!clientsListed) {
    clients.push_back(absolutePath(m_configDir, "clients")); // the default of 'bo server init'
  }
  m_port = port;
  m_tlsImpl = tlsImpl;
  m_clients = clients;
  m_privateKeyPath = privateKeyPath;
  m_publicKeyPath = publicKeyPath;
  m_privateKeyPathX25519 = privateKeyPathX25519;
  m_publicKeyPathX25519 = publicKeyPathX25519;
  m_allowedDirs = allowedDirs;
  m_allowedDirsListed = allowedDirsListed;
  RemoteRights builtIn; // a field that is nowhere: the command may be run, only the processes
                       // of bo may be seen, nothing may be killed
  m_defaultRights = rightsOfFields(defaultFields, builtIn);
  m_clientRights.clear();
  for (const auto &item : clientFields) {
    m_clientRights[item.first] = rightsOfFields(item.second, m_defaultRights);
  }
  m_rightsListed = rightsListed;
  return true;
}

bool BoServerConfig::isDirAllowed(const std::string &dir) const {
  if (!m_allowedDirsListed) {
    return true; // the key is not in the file: any directory is allowed
  }
  std::string target = dirKey(dir);
  for (const std::string &allowed : m_allowedDirs) {
    if (isInside(target, dirKey(allowed))) {
      return true;
    }
  }
  return false;
}

RemoteRights BoServerConfig::rightsOf(const std::string &clientName) const {
  if (!m_rightsListed) {
    // Without 'rights' everything is allowed — but stopping processes only when it is said
    // so: no client gets that by accident
    RemoteRights all;
    all.ps = RemoteScope::All;
    all.kill = RemoteScope::None;
    return all;
  }
  auto found = m_clientRights.find(clientName);
  return found != m_clientRights.end() ? found->second : m_defaultRights;
}

bool BoServerConfig::readClientKeys(std::vector<std::string> &hashes, int &missing, std::string &error) const {
  std::vector<ClientKey> keys;
  if (!readClientKeys(keys, missing, error)) {
    return false;
  }
  hashes.clear();
  for (const ClientKey &key : keys) {
    hashes.push_back(key.hash);
  }
  return true;
}

bool BoServerConfig::readClientKeys(std::vector<ClientKey> &keys, int &missing, std::string &error) const {
  keys.clear();
  missing = 0;
  std::vector<std::string> files;
  for (const std::string &client : m_clients) {
    if (isDir(client)) {
      std::vector<std::string> ofDir = filesInDir(client);
      files.insert(files.end(), ofDir.begin(), ofDir.end());
    } else {
      missing++; // there is no such directory
    }
  }
  for (const std::string &file : files) {
    std::string name = fs::path(file).stem().u8string(); // the machine is named by its file
    std::vector<std::string> ofFile; // the PEM keys of openssl and the keys of X25519, alike
    if (!Tls::publicKeyHashesFromFile(file, ofFile, error)) {
      return false;
    }
    for (const std::string &hash : ofFile) {
      keys.push_back({hash, name});
    }
  }
  return true;
}

// ---------------------------------------------------------------------
// the keys of the server

ServerKeys BoServerConfig::keys() const {
  fs::path dir = fs::u8path(m_configDir);
  ServerKeys keys;
  if (m_privateKeyPath.empty()) {
    // the keys of the server next to its settings
    keys.keyPath = (dir / "server.key").u8string();
    keys.certPath = (dir / "server.crt").u8string();
    keys.pubPath = (dir / "server.pub").u8string();
    return keys;
  }
  keys.keyPath = m_privateKeyPath;
  keys.certPath = certificatePathFor(keys.keyPath);
  keys.pubPath = m_publicKeyPath.empty() ? keys.certPath : m_publicKeyPath;
  return keys;
}

crypto::X25519KeyFiles BoServerConfig::keysX25519() const {
  crypto::X25519KeyFiles keys;
  if (m_privateKeyPathX25519.empty()) {
    fs::path dir = fs::u8path(m_configDir); // the keys for the own crypto next to the settings
    keys.keyPath = (dir / "server-x25519.key").u8string();
    keys.pubPath = (dir / "server-x25519.pub").u8string();
    return keys;
  }
  keys.keyPath = m_privateKeyPathX25519;
  keys.pubPath = m_publicKeyPathX25519.empty() ? m_privateKeyPathX25519 + ".pub" : m_publicKeyPathX25519;
  return keys;
}

bool BoServerConfig::ensureKeys(std::string &error) {
  ServerKeys keys = this->keys();
  if (m_tlsImpl == TlsImpl::selfCrypto && !Tls::isLoaded()) {
    // The keys of openssl are of no use for this server, and the library is not there to make
    // or read them: the keys for the own crypto are made below all the same
  } else if (m_privateKeyPath.empty()) {
    if (!Tls::ensureKeyFiles(keys.keyPath, keys.certPath, keys.pubPath, error)) {
      return false;
    }
  } else {
    // the private key of the settings has to exist; the certificate and the public key of the
    // given places are made from it when they are missing
    if (!isFile(keys.keyPath)) {
      error = "The private key of the server is not found: " + keys.keyPath;
      return false;
    }
    if (!m_publicKeyPath.empty() && !Tls::ensurePublicKey(keys.keyPath, keys.pubPath, error)) {
      return false;
    }
    if (!Tls::ensureCertificate(keys.keyPath, keys.certPath, error)) {
      return false;
    }
  }
  // the keys for the own crypto
  crypto::X25519KeyFiles own = keysX25519();
  if (!m_privateKeyPathX25519.empty() && !isFile(own.keyPath)) {
    error = "The private key of the server for the own crypto is not found: " + own.keyPath;
    return false;
  }
  crypto::X25519KeyPair pair;
  return crypto::ensureKeyPair(own, pair, error);
}

// ---------------------------------------------------------------------
// 'bo server init'

bool BoServerConfig::init(ServerInitResult &result, std::string &error) {
  if (!makeDirs(m_configDir)) {
    error = "Could not create the directory " + m_configDir;
    return false;
  }
  if (!isFile(m_configPath)) { // an existing one is kept
    if (!writeFile(m_configPath, DEFAULT_SETTINGS_TEXT)) {
      error = "Could not write " + m_configPath;
      return false;
    }
    result.settingsCreated = true;
  }
  std::string clientsDir = (fs::u8path(m_configDir) / "clients").u8string();
  if (!isDir(clientsDir)) {
    if (!makeDirs(clientsDir)) {
      error = "Could not create the directory " + clientsDir;
      return false;
    }
    result.clientsDirCreated = true;
  }
  if (!load(error)) {
    return false;
  }
  // what is made is known by the files that were not there before
  ServerKeys keys = this->keys();
  std::vector<std::string> files = {keys.keyPath, keys.certPath, keys.pubPath};
  std::vector<bool> before;
  for (const std::string &file : files) {
    before.push_back(isFile(file));
  }
  crypto::X25519KeyFiles own = this->keysX25519();
  files.push_back(own.keyPath);
  files.push_back(own.pubPath);
  for (size_t i = 3; i < files.size(); i++) {
    before.push_back(isFile(files[i]));
  }
  if (!ensureKeys(error)) {
    return false;
  }
  for (size_t i = 0; i < files.size(); i++) {
    if (!before[i] && isFile(files[i])) {
      result.keysMade.push_back(files[i]);
    }
  }
  return true;
}

} // namespace bo
