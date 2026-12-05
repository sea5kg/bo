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

#include "bo_server.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "bo_global.h"
#include "bo_process.h"
#include "bo_socket.h"
#include "bo_tls.h"
#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

std::mutex g_log_mutex;

void log(const std::string &message) {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  std::cout << message << std::endl;
}

// an error inside a connection: the client gets FAILED and the connection is closed
class HandlerError : public std::runtime_error {
public:
  explicit HandlerError(const std::string &message) : std::runtime_error(message) {
  }
};

// the outcome of receiving one file
enum class FileResult { Accepted, WrongMd5, Skipped };

// Moving a received file into place is retried: on windows the target is often locked
// for a moment (an antivirus, an indexer, an editor)
constexpr int REPLACE_ATTEMPTS = 5;
constexpr int REPLACE_PAUSE_MS[REPLACE_ATTEMPTS - 1] = {500, 1000, 2000, 4000};

// ---------------------------------------------------------------------
// the settings of the server (bo-server.yml)

// the path from the settings as the server uses it: relative to the directory of the settings
std::string absolutePath(const std::string &configDir, const std::string &path) {
  fs::path full = fs::u8path(path);
  if (!full.is_absolute()) {
    full = fs::u8path(configDir) / full;
  }
  return full.lexically_normal().u8string();
}

std::string joinPaths(const std::vector<std::string> &paths) {
  std::string out;
  for (const std::string &path : paths) {
    out += out.empty() ? "" : ", ";
    out += path;
  }
  return out;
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

// The keys of the clients: an entry of the list is a directory (all its files are read, a
// file without a PEM block gives nothing) or one file. Returns false with the error when a
// file can not be read; missing counts the entries that are neither a directory nor a file
bool readKeys(
    const std::vector<std::string> &clients, std::vector<std::string> &hashes, int &missing, std::string &error
) {
  hashes.clear();
  missing = 0;
  std::vector<std::string> files;
  for (const std::string &client : clients) {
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
    "# server-key-public: D:/bo/keys/server.pub\n";

// the absolute path of the directory ('.' when it is empty)
std::string absoluteDir(const std::string &dir) {
  std::error_code ec;
  fs::path path = fs::absolute(fs::u8path(dir.empty() ? "." : dir), ec);
  return ec ? dir : path.lexically_normal().u8string();
}

} // namespace

bool loadServerSettings(const std::string &configDir, ServerSettings &settings, std::string &error) {
  ServerSettings result;
  result.configDir = absoluteDir(configDir);
  result.configPath = (fs::u8path(result.configDir) / "bo-server.yml").u8string();
  std::string content;
  if (!readFile(result.configPath, content)) {
    error = "bo-server.yml is not found in " + result.configDir + " (or can not be read)";
    return false;
  }
  bool clientsListed = false; // 'clients' is in the file: an empty list means "nobody"
  YamlValue root;
  std::string yamlError;
  if (!yamlParse(content, root, yamlError) || !root.isMap()) {
    error = result.configPath + " is not a YAML mapping: " + yamlError;
    return false;
  }
  for (const auto &item : root.map) {
    const std::string &key = item.first;
    const YamlValue &value = item.second;
    long long number = 0;
    if (key == "port") {
      if (!value.isScalar() || !value.toLongLong(number) || number < 1 || number > 65535) {
        error = "'port' in " + result.configPath + " must be a number from 1 to 65535";
        return false;
      }
      result.port = static_cast<int>(number);
    } else if (key == "require_tls") {
      // TLS is always on now: the key of the old settings is taken, but does nothing
      std::cout << "WARNING: 'require_tls' in " << result.configPath << " is ignored: TLS is always used now\n";
    } else if (key == "server-key-private" || key == "server-key-public") {
      if (!value.isScalar() || trim(value.scalar).empty()) {
        error = "'" + key + "' in " + result.configPath + " must be the path of the key";
        return false;
      }
      std::string path = absolutePath(result.configDir, trim(value.scalar));
      if (key == "server-key-private") {
        result.privateKeyPath = path;
      } else {
        result.publicKeyPath = path;
      }
    } else if (key == "clients") {
      clientsListed = true;
      if (value.isSequence()) {
        for (const YamlValue &item : value.seq) {
          if (!item.isScalar() || trim(item.scalar).empty()) {
            error = "'clients' in " + result.configPath + " has an empty path";
            return false;
          }
          result.clients.push_back(absolutePath(result.configDir, trim(item.scalar)));
        }
      } else if (value.isScalar() && !trim(value.scalar).empty()) {
        // one directory without a list: the same as a list with one path
        std::cout << "NOTE: 'clients' in " << result.configPath << " is one directory; several go as a list:\n"
                  << "      clients:\n        - " << trim(value.scalar) << "\n        - D:/bo/keys\n";
        result.clients.push_back(absolutePath(result.configDir, trim(value.scalar)));
      } else {
        error = "'clients' in " + result.configPath + " must be the list of the directories with the keys";
        return false;
      }
    } else {
      error = "Unknown key '" + key + "' in " + result.configPath +
              " (allowed: port, clients, server-key-private, server-key-public)";
      return false;
    }
  }
  if (result.privateKeyPath.empty() && !result.publicKeyPath.empty()) {
    error = "'server-key-public' in " + result.configPath + " goes only together with 'server-key-private'";
    return false;
  }
  if (!clientsListed) {
    result.clients.push_back(absolutePath(result.configDir, "clients")); // the default of 'bo server init'
  }
  settings = result;
  return true;
}

ServerKeys serverKeysOf(const ServerSettings &settings) {
  fs::path dir = fs::u8path(settings.configDir);
  ServerKeys keys;
  if (settings.privateKeyPath.empty()) {
    // the keys of the server next to its settings
    keys.keyPath = (dir / "server.key").u8string();
    keys.certPath = (dir / "server.crt").u8string();
    keys.pubPath = (dir / "server.pub").u8string();
    return keys;
  }
  keys.keyPath = settings.privateKeyPath;
  keys.certPath = certificatePathFor(keys.keyPath);
  keys.pubPath = settings.publicKeyPath.empty() ? keys.certPath : settings.publicKeyPath;
  return keys;
}

bool ensureServerKeys(const ServerSettings &settings, std::string &error) {
  ServerKeys keys = serverKeysOf(settings);
  if (settings.privateKeyPath.empty()) {
    return Tls::ensureKeyFiles(keys.keyPath, keys.certPath, keys.pubPath, error);
  }
  if (!isFile(keys.keyPath)) {
    error = "The private key of the server is not found: " + keys.keyPath;
    return false;
  }
  bool ok = settings.publicKeyPath.empty() || Tls::ensurePublicKey(keys.keyPath, keys.pubPath, error);
  return ok && Tls::ensureCertificate(keys.keyPath, keys.certPath, error);
}

std::string oldIdentityNote(const ServerSettings &settings) {
  ServerKeys keys = serverKeysOf(settings);
  Identity old = Identity::inDirectory(settings.configDir);
  if (!settings.privateKeyPath.empty() || isFile(keys.keyPath) || !isFile(old.keyPath)) {
    return "";
  }
  return "WARNING: " + old.keyPath + " is the key of the server of the first v0.2.0 builds, it is not used any "
         "more: a new key is made (server.key, server.crt, server.pub). To keep the old one, stop the server, "
         "remove the made files and rename id.key, id.crt, id.pub to server.key, server.crt, server.pub";
}

bool initServerSettings(const std::string &configDir, InitResult &result, std::string &error) {
  std::string dir = absoluteDir(configDir);
  std::string configPath = (fs::u8path(dir) / "bo-server.yml").u8string();
  if (!makeDirs(dir)) {
    error = "Could not create the directory " + dir;
    return false;
  }
  if (!isFile(configPath)) { // an existing one is kept
    if (!writeFile(configPath, DEFAULT_SETTINGS_TEXT)) {
      error = "Could not write " + configPath;
      return false;
    }
    result.settingsCreated = true;
  }
  std::string keysDir = (fs::u8path(dir) / "clients").u8string();
  if (!isDir(keysDir)) {
    if (!makeDirs(keysDir)) {
      error = "Could not create the directory " + keysDir;
      return false;
    }
    result.clientsDirCreated = true;
  }
  if (!loadServerSettings(dir, result.settings, error)) {
    return false;
  }
  // what is made is known by the files that were not there before
  ServerKeys keys = serverKeysOf(result.settings);
  result.note = oldIdentityNote(result.settings);
  std::vector<std::string> files = {keys.keyPath, keys.certPath, keys.pubPath};
  std::vector<bool> before;
  for (const std::string &file : files) {
    before.push_back(isFile(file));
  }
  if (!ensureServerKeys(result.settings, error)) {
    return false;
  }
  for (size_t i = 0; i < files.size(); i++) {
    if (!before[i] && isFile(files[i])) {
      result.keysMade.push_back(files[i]);
    }
  }
  return true;
}

// ---------------------------------------------------------------------
// BoServer

namespace {

// set by a signal handler (SIGTERM, SIGINT): the accept loop looks at it
volatile std::sig_atomic_t g_stopRequested = 0;

// how long the connections get to finish by themselves, and then after they are closed
constexpr int FINISH_SECONDS = 5;
constexpr int CLOSE_SECONDS = 3;

// the TLS handshake has to come soon: a connection that sends no ClientHello (a port scanner,
// a client of the old protocol) does not hold its thread for the whole session timeout
constexpr int HANDSHAKE_TIMEOUT = 30;

// A connection thread normally starts at once. When it has not started after this many
// seconds, the connection is given to a new thread (the first one to wake up serves it, the
// other one goes away): the client is waiting for the handshake all this time
constexpr int THREAD_START_SECONDS = 5;
constexpr int THREAD_START_RESTARTS = 3;

// what the log says about the machines that may connect
std::string clientsSummary(const std::vector<std::string> &clients) {
  if (clients.empty()) {
    return "Clients: nobody is accepted (no clients in bo-server.yml): list the directories under 'clients'";
  }
  std::string list = joinPaths(clients);
  std::string error;
  std::vector<std::string> keys;
  int missing = 0;
  if (!readKeys(clients, keys, missing, error)) {
    return "Clients: a file with the keys can not be read: " + error;
  }
  if (keys.empty()) {
    std::string why = missing == static_cast<int>(clients.size())
                          ? "there is no clients directory " + list
                          : list + " " + (clients.size() == 1 ? "has" : "have") + " no keys";
    return "Clients: nobody is accepted (" + why + "): put the public keys of the machines there, one file per "
           "machine ('bo config pubkey' on a machine prints its key)";
  }
  return "Clients: only the " + std::to_string(keys.size()) + " public key(s) of " + list +
         " (or their certificates) are accepted";
}

std::string parentPath(const std::string &path) {
  size_t pos = path.find_last_of("/\\");
  return pos == std::string::npos ? "" : path.substr(0, pos);
}

bool parseInteger(const std::string &text, long long &value) {
  std::string s = trim(text);
  if (s.empty()) {
    return false;
  }
  size_t pos = (s[0] == '-' || s[0] == '+') ? 1 : 0;
  if (pos >= s.size()) {
    return false;
  }
  for (size_t i = pos; i < s.size(); i++) {
    if (s[i] < '0' || s[i] > '9') {
      return false;
    }
  }
  try {
    value = std::stoll(s);
  } catch (const std::exception &) {
    return false;
  }
  return true;
}

bool validateCache(const YamlValue &cache, std::string &error) {
  if (!cache.isMap()) {
    error = "Cache must be a mapping";
    return false;
  }
  for (const auto &item : cache.map) {
    const YamlValue *info = &item.second;
    const YamlValue *requiredSync = info->isMap() ? info->find("required_sync") : nullptr;
    if (
      requiredSync == nullptr || !requiredSync->isScalar() ||
      (requiredSync->scalar != "UPDATE" && requiredSync->scalar != "DELETE")
    ) {
      error = "Invalid cache entry: '" + item.first + "'";
      return false;
    }
    if (requiredSync->scalar == "UPDATE") {
      const YamlValue *md5 = info->find("md5");
      const YamlValue *size = info->find("size");
      long long sizeValue = -1;
      if (md5 == nullptr || !md5->isScalar() || size == nullptr || !size->toLongLong(sizeValue) || sizeValue < 0) {
        error = "Cache entry without md5/size: '" + item.first + "'";
        return false;
      }
    }
  }
  return true;
}

std::vector<std::string> buildLaunchCommand(const std::vector<std::string> &cmds) {
  std::vector<std::string> launch;
#if defined(_WIN32)
  launch.push_back("cmd");
  launch.push_back("/c");
  for (const std::string &arg : cmds) {
    launch.push_back(arg);
  }
#elif defined(__linux__)
  launch.push_back("sh");
  launch.push_back("-c");
  launch.push_back(shellCommandLine(cmds));
#else
  launch = cmds;
#endif
  return launch;
}

// One connection of a client: the protocol of bo (see docs/PROTOCOL.md)
class BoServerSocketHandler {
public:
  BoServerSocketHandler(Socket &&socket, const std::string &peer, const ServerSecurity &security)
      : m_socket(std::move(socket)), m_peer(peer), m_security(security) {
  }

  void run() {
    try {
      if (!establishTls()) {
        return;
      }
      m_socket.setTimeouts(SERVER_SOCKET_TIMEOUT);
      std::string welcome = std::string("Welcome to bo server (") + WSJCPP_APP_VERSION + ")\nTARGET_DIR? ";
      if (!m_socket.sendAll(welcome)) {
        log("Failed to send the welcome message to " + m_peer);
        return;
      }
      serve();
    } catch (const std::exception &err) {
      log("ERROR in connection handler (" + m_peer + "): " + err.what());
      m_socket.sendAll("FAILED");
    }
    // let the peer read the last answer (for example the reason of a rejection) before the
    // connection is closed: a client that has already sent its next command would otherwise
    // get a reset instead of the answer
    m_socket.closeGraceful(1);
  }

private:
  Socket m_socket;
  std::string m_peer;
  ServerSecurity m_security;
  std::string m_targetDir;
  std::string m_subDir;
  std::string m_cacheMd5;
  long long m_cacheSize = 0;
  bool m_hasTargetDir = false;
  bool m_hasCacheParams = false;
  size_t m_sendBuffer = SEND_BUFFER;
  YamlValue m_cache;

  void serve() {
    for (;;) {
      std::string name;
      std::string value;
      int r = readCommand(name, value);
      if (r == 0) {
        log("Disconnected " + m_peer);
        return;
      }
      if (name.empty()) {
        log("Empty command from " + m_peer + ", close connection");
        return;
      }
      bool next;
      if (name == "TARGET_DIR") {
        next = onTargetDir(value);
      } else if (name == "SUB_DIR") {
        next = onSubDir(value);
      } else if (name == "CACHE_MD5") {
        next = onCacheMd5(value);
      } else if (name == "CACHE_SIZE") {
        next = onCacheSize(value);
      } else if (name == "SEND_BUFFER_SIZE") {
        next = onSendBufferSize(value);
      } else if (name == "CACHE_SEND") {
        next = onCacheSend();
      } else if (name == "ACTION_REQUEST") {
        next = onActionRequest();
      } else if (name == "RUN_COMMAND") {
        next = onRunCommand(value);
      } else {
        log("Unknown command '" + name + "' from " + m_peer);
        m_socket.sendAll("\n '" + name + "' unknown command\n\n");
        return;
      }
      if (!next) {
        log("Command '" + name + "' is failed, close connection " + m_peer);
        return;
      }
    }
  }

  // 1: a command is read, 0: the client closed the connection; throws on errors
  int readCommand(std::string &name, std::string &value) {
    std::string line;
    int r = m_socket.readLine(line, MAX_COMMAND_LENGTH);
    if (r == 0) {
      return 0;
    }
    if (r < 0) {
      if (m_socket.tooLongLine()) {
        throw HandlerError("Command is too long (more than " + std::to_string(MAX_COMMAND_LENGTH) + " bytes)");
      }
      throw HandlerError(m_socket.timedOut() ? "Timeout: the client is silent too long" : "Socket error");
    }
    line = trim(line);
    size_t n = 0;
    while (n < line.size() && (std::isalnum(static_cast<unsigned char>(line[n])) != 0 || line[n] == '_')) {
      n++;
    }
    name = line.substr(0, n);
    value = trim(line.substr(n));
    log("Command from " + m_peer + ": " + line.substr(0, 200));
    return 1;
  }

  // The connection is TLS from its first byte, and the client has to show the certificate of
  // its key: the key has to be in the clients directories, which are read on every
  // connection. A client
  // that is not accepted gets FAILED with the reason (the client shows its key and where to
  // add it) — nothing else is answered to it
  bool establishTls() {
    m_socket.setTimeouts(HANDSHAKE_TIMEOUT);
    std::string error;
    if (!m_socket.startTls(*m_security.tls, true, error)) {
      std::string list = joinPaths(m_security.clients);
      log(
        "TLS with " + m_peer + " failed: " + error + " (a client certificate is required: 'bo config pubkey' on the "
        "machine prints the key that has to be in " + list + ")"
      );
      return false;
    }
    std::string hash;
    std::vector<std::string> authorized;
    int missing = 0;
    bool shown = m_socket.peerPublicKeyHash(hash);
    bool loaded = readKeys(m_security.clients, authorized, missing, error);
    if (shown && loaded && std::find(authorized.begin(), authorized.end(), hash) != authorized.end()) {
      log("TLS established with " + m_peer + ", the client public key sha256 " + hash);
      return true;
    }
    std::string list = joinPaths(m_security.clients);
    std::string why = !shown             ? "no certificate was shown"
                      : !loaded          ? error
                      : authorized.empty() ? "there are no keys in " + (list.empty() ? "bo-server.yml" : list)
                                          : "the key is not in " + list;
    log(
      "Rejected " + m_peer + ": the public key of the client (" + (hash.empty() ? "none" : "sha256 " + hash) +
      ") is not accepted: " + why
    );
    m_socket.sendAll("FAILED the public key of this client is not in the keys file of the server");
    return false;
  }

  bool reply(const std::string &text) {
    if (!m_socket.sendAll(text)) {
      throw HandlerError("Could not send the reply to " + m_peer);
    }
    return true;
  }

  bool onTargetDir(const std::string &value) {
    m_targetDir = value;
    m_hasTargetDir = true;
    return reply("ACCEPTED " + value);
  }

  bool onSubDir(const std::string &value) {
    m_subDir = value;
    return reply("ACCEPTED " + value);
  }

  bool onCacheMd5(const std::string &value) {
    m_cacheMd5 = value;
    m_hasCacheParams = m_hasCacheParams || !value.empty();
    return reply("ACCEPTED " + value);
  }

  bool onCacheSize(const std::string &value) {
    if (!parseInteger(value, m_cacheSize)) {
      throw HandlerError("CACHE_SIZE is not a number: '" + value + "'");
    }
    return reply("ACCEPTED " + std::to_string(m_cacheSize));
  }

  bool onSendBufferSize(const std::string &value) {
    long long size = 0;
    if (!parseInteger(value, size)) {
      throw HandlerError("SEND_BUFFER_SIZE is not a number: '" + value + "'");
    }
    m_sendBuffer = static_cast<size_t>(std::max<long long>(1, size));
    return reply("ACCEPTED " + std::to_string(m_sendBuffer));
  }

  // Moves the file into place: up to REPLACE_ATTEMPTS times with growing pauses.
  // Returns an empty string on success, the reason of the last failure otherwise
  std::string moveIntoPlace(const std::string &from, const std::string &to) {
    std::string error;
    for (int attempt = 1; attempt <= REPLACE_ATTEMPTS; attempt++) {
      if (replaceFile(from, to, error)) {
        return "";
      }
      if (attempt < REPLACE_ATTEMPTS) {
        log("Could not move the file to " + to + " (attempt " + std::to_string(attempt) + " of " +
            std::to_string(REPLACE_ATTEMPTS) + "): " + error);
        std::this_thread::sleep_for(std::chrono::milliseconds(REPLACE_PAUSE_MS[attempt - 1]));
      }
    }
    return error;
  }

  // reads size bytes and throws them away: the answer to a file comes only after all its bytes
  void discardData(long long size) {
    long long received = 0;
    while (received < size) {
      std::string chunk;
      size_t n = static_cast<size_t>(std::min<long long>(static_cast<long long>(m_sendBuffer), size - received));
      int r = m_socket.readSome(chunk, n);
      if (r <= 0) {
        if (r < 0 && m_socket.timedOut()) {
          throw HandlerError("Timeout while receiving a file");
        }
        break; // the client closed the connection or it broke: the md5 of the file will not match
      }
      received += static_cast<long long>(chunk.size());
    }
  }

  // the file can not be written on this server: the client is told and goes on with the other files
  FileResult skipFile(const std::string &path, const std::string &reason) {
    log("SKIPPED " + path + ": " + reason);
    reply("SKIPPED " + reason);
    return FileResult::Skipped;
  }

  // Receives size bytes, checks md5. The data is written to a temporary file that
  // is moved to finalPath only when the md5 is correct. Replies ACCEPTED or WRONG_MD5,
  // or SKIPPED with the reason when the file could not be written on this server
  FileResult receiveFile(const std::string &finalPath, const std::string &expectedMd5, long long size) {
    std::string dir = parentPath(finalPath);
    std::string error;
    std::string tmp;
    if (!dir.empty() && !makeDirs(dir)) {
      error = "could not create the directory " + dir;
    } else {
      tmp = createTempFile(dir, ".bo-", ".tmp", error);
    }
    if (tmp.empty()) {
      // the data of the file is on the way already: it must be read before the client sees the answer
      discardData(size);
      return skipFile(finalPath, error);
    }
    unsigned int mode = 0644;
    fileMode(finalPath, mode); // keeps the mode of the existing file
    bool ok = false;
    try {
      {
        std::ofstream f(fs::u8path(tmp), std::ios::binary | std::ios::trunc);
        if (!f) {
          discardData(size);
          removeFile(tmp);
          return skipFile(finalPath, "could not open the temporary file " + tmp);
        }
        long long received = 0;
        while (received < size) {
          std::string chunk;
          size_t n = static_cast<size_t>(std::min<long long>(static_cast<long long>(m_sendBuffer), size - received));
          int r = m_socket.readSome(chunk, n);
          if (r <= 0) {
            if (r < 0 && m_socket.timedOut()) {
              throw HandlerError("Timeout while receiving a file");
            }
            break; // the client closed the connection or it broke: the md5 of the file will not match
          }
          f.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
          received += static_cast<long long>(chunk.size());
        }
      }
      std::string md5;
      ok = md5_of_file(tmp, md5) && md5 == expectedMd5;
      if (ok) {
        setFileMode(tmp, mode);
        std::string moveError = moveIntoPlace(tmp, finalPath);
        if (!moveError.empty()) {
          removeFile(tmp);
          return skipFile(finalPath, "could not replace the file: " + moveError);
        }
      } else {
        log("WRONG_MD5: expected " + expectedMd5 + ", got " + md5);
      }
    } catch (...) {
      removeFile(tmp);
      throw;
    }
    if (!ok) {
      removeFile(tmp);
      reply("WRONG_MD5");
      return FileResult::WrongMd5;
    }
    reply("ACCEPTED");
    return FileResult::Accepted;
  }

  bool onCacheSend() {
    if (!reply("ACCEPTED")) {
      return false;
    }
    if (!m_hasCacheParams) {
      throw HandlerError("CACHE_SEND requires CACHE_MD5 and CACHE_SIZE before");
    }
    std::string error;
    std::string tmp = createTempFile("", "bo-cache-", ".yaml", error);
    if (tmp.empty()) {
      throw HandlerError(error);
    }
    FileResult received = FileResult::WrongMd5;
    try {
      received = receiveFile(tmp, m_cacheMd5, m_cacheSize);
    } catch (...) {
      removeFile(tmp);
      throw;
    }
    bool valid = false;
    std::string content;
    std::string yamlError;
    if (received == FileResult::Accepted && readFile(tmp, content)) {
      valid = yamlParse(content, m_cache, yamlError) && validateCache(m_cache, yamlError);
    }
    removeFile(tmp);
    if (received != FileResult::Accepted) {
      log("The cache file is corrupted, close connection " + m_peer);
      return false;
    }
    if (!valid) {
      log("Invalid cache from " + m_peer + ": " + yamlError);
      return reply("FAILED") && false;
    }
    return true;
  }

  bool onActionRequest() {
    if (!m_cache.map.empty() && !m_hasTargetDir) {
      throw HandlerError("ACTION_REQUEST requires TARGET_DIR before");
    }
    for (const auto &item : m_cache.map) {
      const std::string &path = item.first;
      const YamlValue &info = item.second;
      std::string requiredSync = info.find("required_sync")->scalar;
      std::string full;
      std::string error;
      if (!safeJoin(m_targetDir, path, full, error)) {
        throw HandlerError(error);
      }
      if (requiredSync == "DELETE") {
        if (isFile(full)) {
          std::error_code ec;
          fs::remove(full, ec);
          if (ec) {
            throw HandlerError("Could not delete " + full);
          }
        }
        removeEmptyDirs(parentPath(full), m_targetDir);
        log("Deleted " + path);
        if (!reply("ACTION_DELETED " + path)) {
          return false;
        }
      } else {
        long long size = 0;
        info.find("size")->toLongLong(size);
        if (!reply("ACTION_SEND_ME_FILE " + path)) {
          return false;
        }
        FileResult received = receiveFile(full, info.find("md5")->scalar, size);
        if (received == FileResult::WrongMd5) {
          log("Failed to receive " + path + ", close connection " + m_peer);
          return false;
        }
        // Skipped: the file stays in the cache of the client, it will be sent again by the next sync
      }
      std::string name;
      std::string value;
      if (readCommand(name, value) == 0) {
        return false;
      }
    }
    return reply("ACTIONS_COMPLETED");
  }

  // Sends one line of the output and waits for the next request of the client
  bool sendOutputLine(const std::string &line) {
    if (!m_socket.sendAll("OUTPUT " + line)) {
      return false;
    }
    std::string name;
    std::string value;
    return readCommand(name, value) != 0;
  }

  bool onRunCommand(const std::string &value) {
    std::vector<std::string> cmds;
    bool isStringArray = false;
    if (!jsonParseStringArray(value, cmds, isStringArray)) {
      throw HandlerError("RUN_COMMAND is not valid JSON: '" + value.substr(0, 100) + "'");
    }
    std::string echo = "ACCEPTED " + pythonListRepr(cmds);
    if (!reply(echo.substr(0, 9 + 200))) {
      return false;
    }
    std::string name;
    std::string value2;
    if (readCommand(name, value2) == 0) {
      return false;
    }
    if (name != "OUTPUT_REQUEST") {
      return reply("FAILED") && false;
    }
    if (!isStringArray || cmds.empty()) {
      return reply("OUTPUT_FAILED command must be a non-empty array of strings") && false;
    }
    if (!m_hasTargetDir) {
      throw HandlerError("RUN_COMMAND requires TARGET_DIR before");
    }
    std::vector<std::string> launch = buildLaunchCommand(cmds);
    std::string cwd;
    std::string error;
    if (!safeJoin(m_targetDir, m_subDir, cwd, error)) {
      return reply("OUTPUT_FAILED " + error) && false;
    }
    if (!isDir(cwd)) {
      return reply("OUTPUT_FAILED " + cwd + " - not found directory") && false;
    }
    std::string launchRepr = pythonListRepr(launch);
    if (
      !sendOutputLine(">>>> Directory: " + cwd + "\n") || !sendOutputLine(">>>> Command: " + launchRepr + "\n") ||
      !sendOutputLine(">>>> Output: " + launchRepr + "\n")
    ) {
      return false;
    }
    Process process;
    if (!process.start(launch, cwd, error)) {
      return reply("OUTPUT_FAILED " + error) && false;
    }
    bool connected = true;
    std::string line;
    while (process.readLine(line)) {
      if (connected && !sendOutputLine(line)) {
        connected = false; // the client is gone: the process is killed below
      }
    }
    int status = process.wait();
    log("Command finished in " + cwd + " with the status " + std::to_string(status));
    return connected && reply("OUTPUT_FINISHED " + std::to_string(status));
  }
};

} // namespace

// ---------------------------------------------------------------------
// BoServer

ServerSecurity BoServer::initSecurity() {
  ServerSecurity security;
  std::error_code cwdError;
  fs::path cwd = fs::current_path(cwdError);
  log("Working directory: " + (cwdError ? std::string("(unknown)") : cwd.u8string()));
  std::string executable = executablePath();
  if (!executable.empty()) {
    log("Executable: " + executable);
  }
  log("Settings: " + m_settings.configPath);
  security.clients = m_settings.clients;
  std::string error;
  if (!Tls::load(error)) {
    fatal(31, "TLS is required, but it is not available: " + error);
  }
  ServerKeys keys = serverKeysOf(m_settings);
  std::string note = oldIdentityNote(m_settings);
  if (!note.empty()) {
    log(note);
  }
  if (!ensureServerKeys(m_settings, error)) {
    fatal(31, "The keys of the server: " + error);
  }
  security.keyPath = keys.keyPath;
  security.certPath = keys.certPath;
  // the files are read once: the context with a required certificate of the client
  TlsContext context = TlsContext::createServer(security.certPath, security.keyPath, true, error);
  std::vector<std::string> hashes;
  if (
    !context.isValid() || !Tls::certificateFingerprint(security.certPath, security.fingerprint, error) ||
    !Tls::publicKeyHashesFromFile(keys.pubPath, hashes, error) || hashes.empty()
  ) {
    fatal(31, "The certificate of this server could not be loaded (" + security.certPath + "): " + error);
  }
  security.publicKeyHash = hashes[0];
  security.tls = std::make_shared<TlsContext>(std::move(context));
  log(
    "TLS: " + Tls::version() + ", the private key " + security.keyPath + ", the certificate " + security.certPath +
    " (certificate sha256 " + security.fingerprint + ", public key sha256 " + security.publicKeyHash + ")"
  );
  log("TLS is required: every client has to show the certificate of its key");
  log(clientsSummary(security.clients));
  return security;
}

BoServer::BoServer(const std::string &host, const ServerSettings &settings) : m_host(host), m_settings(settings) {
}

void BoServer::start() {
  ServerSecurity security = initSecurity();
  BoSocketHandle srv = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (srv == BO_INVALID_SOCKET) {
    fatal(20, "Socket creation failed");
  }
  int opt = 1;
  setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&opt), sizeof(opt));

  sockaddr_in addr;
  std::memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = INADDR_ANY;
  addr.sin_port = htons(static_cast<uint16_t>(m_settings.port));

  if (::bind(srv, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
    fatal(20, "Bind failed, error " + std::to_string(SOCKET_ERRNO));
  }
  if (::listen(srv, 10) < 0) {
    fatal(21, "Listen failed");
  }
  log("Start service listening " + m_host + ":" + std::to_string(m_settings.port));

  // The listening socket is closed when the loop is left (and with an exception too)
  Socket listener = Socket::fromHandle(srv);
  std::shared_ptr<Connections> connections = m_connections;
  for (;;) {
    // the loop comes here at least 5 times a second: the connections whose thread has not
    // started yet are looked after
    restartStalled(connections, security);
    if (m_stopping.load() || g_stopRequested != 0) {
      break;
    }
    // A short wait: the loop looks at the stop request at least 5 times a second, and the
    // listening socket is never closed from another thread
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(srv, &readSet);
    timeval wait;
    wait.tv_sec = 0;
    wait.tv_usec = 200 * 1000;
#ifdef _WIN32
    int ready = ::select(0, &readSet, nullptr, nullptr, &wait);
#else
    int ready = ::select(static_cast<int>(srv) + 1, &readSet, nullptr, nullptr, &wait);
#endif
    if (ready <= 0) {
      continue; // nothing to accept (a signal may interrupt the wait)
    }
    sockaddr_in cli;
    std::memset(&cli, 0, sizeof(cli));
    socklen_t len = sizeof(cli);
    BoSocketHandle cliSock = ::accept(srv, reinterpret_cast<sockaddr *>(&cli), &len);
    if (cliSock == BO_INVALID_SOCKET) {
      log("Accept failed");
      continue;
    }
    char ip[64] = {0};
    inet_ntop(AF_INET, &cli.sin_addr, ip, sizeof(ip));
    std::string peer = std::string(ip) + ":" + std::to_string(ntohs(cli.sin_port));
    log("Connected from " + peer);
    Connections::Pending pending;
    pending.started = std::make_shared<std::atomic<bool>>(false);
    pending.acceptedAt = std::chrono::steady_clock::now();
    pending.peer = peer;
    {
      std::lock_guard<std::mutex> lock(connections->mutex);
      connections->handles.insert(cliSock);
      connections->pending[cliSock] = pending;
    }
    std::thread(&BoServer::serve, connections, pending.started, cliSock, peer, security).detach();
  }
  log("Stopped listening " + m_host + ":" + std::to_string(m_settings.port));
  listener.close(); // new connections are refused from now on
  finishConnections();
  log("Server stopped");
}

// one connection in its own thread: the handler closes the socket at the end.
// The thread may have been started again by restartStalled(): only the first one to
// wake up takes the connection
void BoServer::serve(
    const std::shared_ptr<Connections> &connections, const std::shared_ptr<std::atomic<bool>> &started,
    BoSocketHandle socket, const std::string &peer, const ServerSecurity &security
) {
  bool expected = false;
  if (!started->compare_exchange_strong(expected, true)) {
    return; // another thread has taken this connection
  }
  {
    std::lock_guard<std::mutex> lock(connections->mutex);
    connections->pending.erase(socket);
  }
  {
    BoServerSocketHandler handler(Socket::fromHandle(socket), peer, security);
    handler.run();
  }
  std::lock_guard<std::mutex> lock(connections->mutex);
  connections->handles.erase(socket);
}

// A thread that did not start (it was seen under wine: once in a hundred process starts
// the first created thread never ran) gets the connection started again
void BoServer::restartStalled(const std::shared_ptr<Connections> &connections, const ServerSecurity &security) {
  std::vector<std::pair<BoSocketHandle, std::shared_ptr<std::atomic<bool>>>> again;
  {
    std::lock_guard<std::mutex> lock(connections->mutex);
    auto now = std::chrono::steady_clock::now();
    for (auto &item : connections->pending) {
      if (now - item.second.acceptedAt < std::chrono::seconds(THREAD_START_SECONDS)) {
        continue;
      }
      if (item.second.restarts >= THREAD_START_RESTARTS) {
        continue;
      }
      item.second.restarts++;
      item.second.acceptedAt = now;
      log(
        "The thread of the connection from " + item.second.peer + " has not started in " +
        std::to_string(THREAD_START_SECONDS) + " seconds: started again (" + std::to_string(item.second.restarts) + ")"
      );
      again.emplace_back(item.first, item.second.started);
    }
  }
  for (const auto &item : again) {
    std::thread(&BoServer::serve, connections, item.second, item.first, std::string(), security).detach();
  }
}

// The connections get FINISH_SECONDS to finish by themselves; those that are still open
// (a client keeps its connection without talking) are closed, with CLOSE_SECONDS more to
// notice it
void BoServer::finishConnections() {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(FINISH_SECONDS);
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(m_connections->mutex);
      if (m_connections->handles.empty()) {
        return;
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  std::vector<BoSocketHandle> left;
  {
    std::lock_guard<std::mutex> lock(m_connections->mutex);
    left.assign(m_connections->handles.begin(), m_connections->handles.end());
  }
  log("Closing " + std::to_string(left.size()) + " connection(s) that are still open");
  for (BoSocketHandle socket : left) {
#ifdef _WIN32
    ::shutdown(socket, SD_BOTH);
#else
    ::shutdown(socket, SHUT_RDWR);
#endif
  }
  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(CLOSE_SECONDS);
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(m_connections->mutex);
      if (m_connections->handles.empty()) {
        return;
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      return; // the threads are detached: they end with the process
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
}

void BoServer::stop() {
  m_stopping.store(true);
}

void BoServer::requestStop(int signal) {
  (void)signal;
  g_stopRequested = 1;
}

} // namespace bo
