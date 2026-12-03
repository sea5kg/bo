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
#include "bo_utils.h"
#include "bo_yaml.h"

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

const char *DEFAULT_SETTINGS_TEXT =
    "# bo-server.yml: the settings of 'bo server' and of the windows service\n"
    "\n"
    "# the port to listen on\n"
    "port: 4319\n"
    "\n"
    "# plain connections are not served: every client has to switch to TLS\n"
    "require_tls: true\n"
    "\n"
    "# the file with the public keys of the machines that may connect ('bo config pubkey' on\n"
    "# a machine prints its key). A relative path is relative to the directory of this file.\n"
    "# An empty file: nobody may connect. A missing file: any client may connect.\n"
    "clients: ./auth_keys\n";

// the absolute path of the directory ('.' when it is empty)
std::string absoluteDir(const std::string &dir) {
  std::error_code ec;
  fs::path path = fs::absolute(fs::u8path(dir.empty() ? "." : dir), ec);
  return ec ? dir : path.lexically_normal().u8string();
}

// a boolean of the settings: true/false, yes/no, on/off, 1/0
bool parseSettingsBool(const std::string &text, bool &value) {
  std::string s = toLower(trim(text));
  if (s == "true" || s == "yes" || s == "on" || s == "1") {
    value = true;
    return true;
  }
  if (s == "false" || s == "no" || s == "off" || s == "0") {
    value = false;
    return true;
  }
  return false;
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
      if (!value.isScalar() || !parseSettingsBool(value.scalar, result.requireTls)) {
        error = "'require_tls' in " + result.configPath + " must be true or false";
        return false;
      }
    } else if (key == "clients") {
      if (!value.isScalar() || trim(value.scalar).empty()) {
        error = "'clients' in " + result.configPath + " must be the path of the keys file";
        return false;
      }
      result.clientsPath = trim(value.scalar);
    } else {
      error = "Unknown key '" + key + "' in " + result.configPath + " (allowed: port, require_tls, clients)";
      return false;
    }
  }
  if (result.clientsPath.empty()) {
    result.clientsPath = "auth_keys"; // the default of 'bo server init'
  }
  fs::path clients = fs::u8path(result.clientsPath);
  if (!clients.is_absolute()) { // relative to the directory of the config
    clients = fs::u8path(result.configDir) / clients;
  }
  result.clientsPath = clients.lexically_normal().u8string();
  settings = result;
  return true;
}

bool initServerSettings(const std::string &configDir, ServerSettings &settings, std::string &error) {
  std::string dir = absoluteDir(configDir);
  std::string configPath = (fs::u8path(dir) / "bo-server.yml").u8string();
  if (isFile(configPath)) {
    error = configPath + " already exists and is not changed";
    return false;
  }
  if (!makeDirs(dir)) {
    error = "Could not create the directory " + dir;
    return false;
  }
  if (!writeFile(configPath, DEFAULT_SETTINGS_TEXT)) {
    error = "Could not write " + configPath;
    return false;
  }
  std::string keysPath = (fs::u8path(dir) / "auth_keys").u8string();
  if (!isFile(keysPath) && !writeFile(keysPath, "")) {
    error = "Could not create " + keysPath;
    return false;
  }
  return loadServerSettings(dir, settings, error);
}

// ---------------------------------------------------------------------
// BoServer

namespace {

// set by a signal handler (SIGTERM, SIGINT): the accept loop looks at it
volatile std::sig_atomic_t g_stopRequested = 0;

// how long the connections get to finish by themselves, and then after they are closed
constexpr int FINISH_SECONDS = 5;
constexpr int CLOSE_SECONDS = 3;

// what the log says about the machines that may connect
std::string clientsSummary(const std::string &keysPath) {
  std::string error;
  std::vector<std::string> keys;
  if (!isFile(keysPath)) {
    return "Clients: any client is accepted (there is no " + keysPath + ")";
  }
  if (!Tls::publicKeyHashesFromFile(keysPath, keys, error)) {
    return "Clients: the keys file " + keysPath + " can not be read: " + error;
  }
  if (keys.empty()) {
    return "Clients: nobody is accepted (" + keysPath + " is empty): add the public keys of the machines "
           "('bo config pubkey' on them prints a key)";
  }
  return "Clients: only the " + std::to_string(keys.size()) + " public key(s) of " + keysPath +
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
      m_socket.setTimeouts(SERVER_SOCKET_TIMEOUT);
      std::string welcome = std::string("Welcome to bo server (") + WSJCPP_APP_VERSION + ")\n";
      if (m_security.tlsAvailable()) {
        welcome += "TLS " + m_security.fingerprint + "\n";
        if (isFile(m_security.clientsPath)) {
          welcome += "MTLS\n";
        }
      }
      welcome += "TARGET_DIR? ";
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
      if (!allowed(name)) {
        return;
      }
      bool next;
      if (name == "STARTTLS") {
        next = onStartTls();
      } else if (name == "TARGET_DIR") {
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

  // TLS may be required before any other command
  bool allowed(const std::string &name) {
    if (m_security.requireTls && !m_socket.isTls() && name != "STARTTLS") {
      log("Rejected '" + name + "' from " + m_peer + ": TLS is required");
      m_socket.sendAll("FAILED");
      return false;
    }
    return true;
  }

  bool onStartTls() {
    if (!m_security.tlsAvailable() || m_socket.isTls()) {
      return reply("FAILED") && false;
    }
    if (!reply("OK")) {
      return false;
    }
    // with the keys file the client has to show the certificate of one of its public keys
    std::string authorizedPath = m_security.clientsPath;
    bool clientCertificate = isFile(authorizedPath);
    std::string error;
    std::vector<std::string> authorized;
    if (clientCertificate && !Tls::publicKeyHashesFromFile(authorizedPath, authorized, error)) {
      log("Rejected " + m_peer + ": " + error);
      return false;
    }
    TlsContext *context = clientCertificate ? m_security.tlsMtls.get() : m_security.tls.get();
    if (!m_socket.startTls(*context, true, error)) {
      log(
        "TLS with " + m_peer + " failed: " + error +
        (clientCertificate ? " (a client certificate is required: is its public key in " + authorizedPath + " ?)" : "")
      );
      return false;
    }
    if (clientCertificate) {
      std::string hash;
      if (
        !m_socket.peerPublicKeyHash(hash) || std::find(authorized.begin(), authorized.end(), hash) == authorized.end()
      ) {
        log(
          "Rejected " + m_peer + ": the public key of the client (" + (hash.empty() ? "none" : "sha256 " + hash) +
          ") is not in " + authorizedPath
        );
        m_socket.sendAll("FAILED the public key of this client is not in the keys file of the server");
        return false;
      }
      log("TLS established with " + m_peer + ", the client public key sha256 " + hash);
    } else {
      log("TLS established with " + m_peer);
    }
    return true;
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
      if (r < 0) {
        throw HandlerError(m_socket.timedOut() ? "Timeout while receiving a file" : "Socket error");
      }
      if (r == 0) {
        break; // the client closed the connection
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
          if (r < 0) {
            throw HandlerError(m_socket.timedOut() ? "Timeout while receiving a file" : "Socket error");
          }
          if (r == 0) {
            break; // the client closed the connection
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
  log("BO_HOME: " + m_homeDir);
  log("Settings: " + m_settings.configPath);
  std::string requireTls = toLower(trim(envVar("BO_REQUIRE_TLS")));
  bool envRequireTls = !requireTls.empty() && requireTls != "0" && requireTls != "false" && requireTls != "no";
  security.requireTls = m_settings.requireTls || envRequireTls;
  security.homeDir = m_homeDir;
  security.clientsPath = m_settings.clientsPath;
  Identity identity = Identity::inDirectory(m_homeDir);
  security.certPath = identity.certPath;
  security.keyPath = identity.keyPath;
  std::string error;
  TlsContext context;
  TlsContext contextMtls;
  if (!Tls::load(error) || !Tls::ensureIdentity(m_homeDir, error)) {
    log("TLS is not available: " + error);
  } else {
    // the files are read once: one context without and one with a required client certificate
    context = TlsContext::createServer(security.certPath, security.keyPath, false, error);
    contextMtls = TlsContext::createServer(security.certPath, security.keyPath, true, error);
  }
  if (context.isValid()) {
    std::vector<std::string> hashes;
    if (
      !contextMtls.isValid() || !Tls::certificateFingerprint(security.certPath, security.fingerprint, error) ||
      !Tls::publicKeyHashesFromFile(identity.pubPath, hashes, error) || hashes.empty()
    ) {
      context = TlsContext();
    } else {
      security.publicKeyHash = hashes[0];
    }
  }
  if (context.isValid()) {
    security.tls = std::make_shared<TlsContext>(std::move(context));
    security.tlsMtls = std::make_shared<TlsContext>(std::move(contextMtls));
    log(
      "TLS: " + Tls::version() + ", the identity " + security.keyPath + " (certificate sha256 " + security.fingerprint +
      ", public key sha256 " + security.publicKeyHash + ")"
    );
    log(clientsSummary(security.clientsPath));
  } else {
    security.certPath.clear();
    security.keyPath.clear();
    security.fingerprint.clear();
    if (security.requireTls) {
      fatal(
        31,
        "TLS is required (require_tls in " + m_settings.configPath + " or BO_REQUIRE_TLS) but it is not available: " +
          error
      );
    }
  }
  if (security.requireTls) {
    log("Plain connections are not served (require_tls" + std::string(envRequireTls ? " or BO_REQUIRE_TLS" : "") + ")");
  }
  return security;
}

BoServer::BoServer(const std::string &host, const ServerSettings &settings, const std::string &homeDir)
    : m_host(host), m_settings(settings), m_homeDir(homeDir) {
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
    {
      std::lock_guard<std::mutex> lock(connections->mutex);
      connections->handles.insert(cliSock);
    }
    std::thread(&BoServer::serve, connections, cliSock, peer, security).detach();
  }
  log("Stopped listening " + m_host + ":" + std::to_string(m_settings.port));
  listener.close(); // new connections are refused from now on
  finishConnections();
  log("Server stopped");
}

// one connection in its own thread: the handler closes the socket at the end
void BoServer::serve(
    const std::shared_ptr<Connections> &connections, BoSocketHandle socket, const std::string &peer,
    const ServerSecurity &security
) {
  {
    BoServerSocketHandler handler(Socket::fromHandle(socket), peer, security);
    handler.run();
  }
  std::lock_guard<std::mutex> lock(connections->mutex);
  connections->handles.erase(socket);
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
