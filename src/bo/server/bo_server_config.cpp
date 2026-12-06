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

#include "bo_server_config.h"

#include <algorithm>
#include <filesystem>
#include <iostream>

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
    "# The keys of the server itself: by default server.key, server.crt and server.pub are made\n"
    "# in the directory of this file ('bo server init' makes them too). Your own private key\n"
    "# (the public key is made from it when it is missing; the certificate for TLS is made from\n"
    "# it too, the same path with .crt):\n"
    "# server-key-private: D:/bo/keys/server.key\n"
    "# server-key-public: D:/bo/keys/server.pub\n"
    "\n"
    "# The directories the clients may work in: the target directory of a client has to be one\n"
    "# of them or inside one of them — only there the files are updated and the remote commands\n"
    "# run. A relative path is relative to the directory of this file. Without 'allowed-dirs' a\n"
    "# client may name any directory of this server (the system directories too): better list\n"
    "# the directories of your projects. An empty list lets nobody work anywhere.\n"
    "# allowed-dirs:\n"
    "#   - C:/develop\n"
    "#   - D:/projects\n";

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
    } else if (key == "require_tls") {
      // TLS is always on now: the key of the old settings is taken, but does nothing
      std::cout << "WARNING: 'require_tls' in " << m_configPath << " is ignored: TLS is always used now\n";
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
      } else if (value.isScalar() && !trim(value.scalar).empty()) {
        // one directory without a list: the same as a list with one path
        std::cout << "NOTE: 'clients' in " << m_configPath << " is one directory; several go as a list:\n"
                  << "      clients:\n        - " << trim(value.scalar) << "\n        - D:/bo/keys\n";
        clients.push_back(absolutePath(m_configDir, trim(value.scalar)));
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
    } else {
      error = "Unknown key '" + key + "' in " + m_configPath +
              " (allowed: port, clients, server-key-private, server-key-public, allowed-dirs)";
      return false;
    }
  }
  if (privateKeyPath.empty() && !publicKeyPath.empty()) {
    error = "'server-key-public' in " + m_configPath + " goes only together with 'server-key-private'";
    return false;
  }
  if (!clientsListed) {
    clients.push_back(absolutePath(m_configDir, "clients")); // the default of 'bo server init'
  }
  m_port = port;
  m_clients = clients;
  m_privateKeyPath = privateKeyPath;
  m_publicKeyPath = publicKeyPath;
  m_allowedDirs = allowedDirs;
  m_allowedDirsListed = allowedDirsListed;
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

bool BoServerConfig::readClientKeys(std::vector<std::string> &hashes, int &missing, std::string &error) const {
  hashes.clear();
  missing = 0;
  std::vector<std::string> files;
  for (const std::string &client : m_clients) {
    if (isDir(client)) {
      std::vector<std::string> ofDir = filesInDir(client);
      files.insert(files.end(), ofDir.begin(), ofDir.end());
    } else if (isFile(client)) {
      files.push_back(client);
    } else {
      missing++;
    }
  }
  for (const std::string &file : files) {
    std::vector<std::string> ofFile;
    if (!Tls::publicKeyHashesFromFile(file, ofFile, error)) {
      return false;
    }
    hashes.insert(hashes.end(), ofFile.begin(), ofFile.end());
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

bool BoServerConfig::ensureKeys(std::string &error) {
  ServerKeys keys = this->keys();
  if (m_privateKeyPath.empty()) {
    return Tls::ensureKeyFiles(keys.keyPath, keys.certPath, keys.pubPath, error);
  }
  if (!isFile(keys.keyPath)) {
    error = "The private key of the server is not found: " + keys.keyPath;
    return false;
  }
  bool ok = m_publicKeyPath.empty() || Tls::ensurePublicKey(keys.keyPath, keys.pubPath, error);
  return ok && Tls::ensureCertificate(keys.keyPath, keys.certPath, error);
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
