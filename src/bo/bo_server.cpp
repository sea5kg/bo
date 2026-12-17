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

#include "bo_server.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "bo_global.h"
#include "bo_process.h"
#include "bo_socket.h"
#include "bo/crypto/bo_keys.h"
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
// strings

std::string joinPaths(const std::vector<std::string> &paths) {
  std::string out;
  for (const std::string &path : paths) {
    out += out.empty() ? "" : ", ";
    out += path;
  }
  return out;
}

} // namespace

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

// what the log says about the directories the clients may work in
std::string padLeft(const std::string &text, size_t width) {
  std::string out(text);
  while (out.size() < width) {
    out.insert(out.begin(), ' ');
  }
  return out;
}

std::string padRight(const std::string &text, size_t width) {
  std::string out(text);
  while (out.size() < width) {
    out += ' ';
  }
  return out;
}

// the header of the list of the processes bo started, as 'bo remote ps' prints it
const char *BO_PROCESSES_HEADER = "  PID  STATE    STARTED              CLIENT      COMMAND";

// what KILL_PROCESS listed: a process to stop. startedToken: what processStartTime() said of
// the process bo started (0: the process is known by its number only — the whole system)
struct KillTarget {
  long long pid = 0;
  long long startedToken = 0;
  std::string name;
};

// a process bo started, as 'bo remote ps' prints it
std::string startedProcessLine(const StartedProcess &item) {
  std::string client = item.client.empty() ? "-" : item.client.substr(0, 10);
  return padLeft(std::to_string(item.pid), 5) + "  " + padRight(item.running ? "running" : "exited", 7) + "  " +
         item.startedAt + "  " + padRight(client, 10) + "  " + item.name;
}

std::string scopeText(RemoteScope scope) {
  return scope == RemoteScope::None ? "none" : scope == RemoteScope::Bo ? "bo" : "all";
}

std::string rightsText(const RemoteRights &rights) {
  return std::string("run ") + (rights.run ? "yes" : "no") + ", ps " + scopeText(rights.ps) + ", kill " +
         scopeText(rights.kill);
}

// one line of the log: what the clients may do ('rights' of the settings)
std::string rightsSummary(const BoServerConfig &config) {
  if (!config.rightsListed()) {
    return "Rights: 'rights' is not set in bo-server.yml — every client may run commands and see every process of "
           "the server";
  }
  std::string text = "Rights (rights): a client that is not named — " + rightsText(config.defaultRights());
  for (const auto &item : config.clientRights()) {
    text += "; '" + item.first + "' — " + rightsText(item.second);
  }
  return text;
}

std::string allowedDirsSummary(const BoServerConfig &config) {
  if (!config.allowedDirsListed()) {
    return "Allowed directories: any (allowed-dirs is not set in bo-server.yml): a client may name any directory "
           "of this server";
  }
  if (config.allowedDirs().empty()) {
    return "Allowed directories: none (allowed-dirs is empty): every client is refused";
  }
  return "Allowed directories (allowed-dirs): " + joinPaths(config.allowedDirs());
}

// what the log says about the machines that may connect
std::string clientsSummary(const BoServerConfig &config) {
  const std::vector<std::string> &clients = config.clients();
  if (clients.empty()) {
    return "Clients: nobody is accepted (no clients in bo-server.yml): list the directories under 'clients'";
  }
  std::string list = joinPaths(clients);
  std::string error;
  std::vector<std::string> keys;
  int missing = 0;
  if (!config.readClientKeys(keys, missing, error)) {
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

// The time now in UTC in the given format of strftime. The connections are threads: the
// time is not taken through the common buffer of gmtime()
std::string utcNow(const char *format) {
  std::time_t now = std::time(nullptr);
  std::tm tmValue = {};
#ifdef _WIN32
  gmtime_s(&tmValue, &now);
#else
  gmtime_r(&now, &tmValue);
#endif
  char text[64] = {0};
  std::strftime(text, sizeof(text), format, &tmValue);
  return text;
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
      // the rights of the file (optional): the permission bits, 0..0777
      const YamlValue *mode = info->find("mode");
      long long modeValue = 0;
      if (mode != nullptr && (!mode->toLongLong(modeValue) || modeValue < 0 || modeValue > 0777)) {
        error = "Cache entry with a wrong mode (it must be a number from 0 to 511): '" + item.first + "'";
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
#elif defined(__linux__) || defined(__APPLE__)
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
  std::string m_clientKey; // sha-256 of the public key of the client ("" until it is accepted)
  std::string m_clientName; // the file its key lies in, without the extension: what names it in 'rights'
  std::string m_targetDir;
  std::string m_subDir;
  std::string m_cacheMd5;
  long long m_cacheSize = 0;
  bool m_hasTargetDir = false;
  bool m_hasCacheParams = false;
  size_t m_sendBuffer = SEND_BUFFER;
  YamlValue m_cache;
  std::string m_nowaitOutput; // the file the output of RUN_COMMAND_NOWAIT goes to (NOWAIT_OUTPUT)
  // what KILL_PROCESS listed in this connection — KILL_APPLY stops them; group: together
  // with everything they started (the processes of bo)
  std::vector<KillTarget> m_killTargets;
  bool m_killGroup = false;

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
      } else if (name == "IGNORE") {
        next = onIgnore(value);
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
      } else if (name == "NOWAIT_OUTPUT") {
        next = onNowaitOutput(value);
      } else if (name == "RUN_COMMAND_NOWAIT") {
        next = onRunCommandNowait(value);
      } else if (name == "LIST_PROCESSES") {
        next = onListProcesses(value);
      } else if (name == "KILL_PROCESS" || name == "KILL_PROCESSES") {
        next = onKillProcess(name, value, name == "KILL_PROCESSES");
      } else if (name == "KILL_APPLY") {
        next = onKillApply(value);
      } else if (name == "LIST_FILES" || name == "LIST_FILES_MD5") {
        next = onListFiles(value, name == "LIST_FILES_MD5");
      } else if (name == "LIST_CACHED_FILES") {
        next = onListCachedFiles(value);
      } else if (name == "GET_FILE") {
        next = onGetFile(value);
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
    if (name != "FILE_REQUEST") { // one per file of a list: too many to be of use in the log
      log("Command from " + m_peer + ": " + line.substr(0, 200));
    }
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
      std::string list = joinPaths(m_security.config.clients());
      if (m_security.config.tlsImpl() == TlsImpl::selfCrypto) {
        log("The own crypto with " + m_peer + " failed: " + error +
            " (the client needs 'tls_impl: self-crypto' in its config, and the second key of the machine — "
            "'bo config pubkey' prints it — has to be in " + list + ")");
      } else {
        log(
          "TLS with " + m_peer + " failed: " + error + " (a client certificate is required: 'bo config pubkey' on the "
          "machine prints the key that has to be in " + list + ")"
        );
      }
      return false;
    }
    std::string hash;
    std::vector<ClientKey> authorized;
    int missing = 0;
    bool shown = m_socket.peerPublicKeyHash(hash);
    bool loaded = m_security.config.readClientKeys(authorized, missing, error);
    auto known = std::find_if(authorized.begin(), authorized.end(), [&hash](const ClientKey &key) {
      return key.hash == hash;
    });
    if (shown && loaded && known != authorized.end()) {
      m_clientKey = hash;
      m_clientName = known->name; // its rights are named by the file of its key
      log("TLS established with " + m_peer + ", the client public key sha256 " + hash);
      return true;
    }
    std::string list = joinPaths(m_security.config.clients());
    std::string why = !shown             ? "no certificate was shown"
                      : !loaded          ? error
                      : authorized.empty() ? "there are no keys in " + (list.empty() ? "bo-server.yml" : list)
                                          : "the key is not in " + list;
    if (!shown && m_security.config.tlsImpl() == TlsImpl::selfCrypto) {
      why = "the handshake did not come that far"; // the client is not of the own crypto, most likely
    }
    log(
      "Rejected " + m_peer + ": the public key of the client (" + (hash.empty() ? "none" : "sha256 " + hash) +
      ") is not accepted: " + why
    );
    m_socket.sendAll("FAILED the public key of this client is not in the keys file of the server");
    return false;
  }

  // The rights of this client ('rights' of the settings); refused: what the client is told
  // when the right for the command is not there
  RemoteRights rights() const {
    return m_security.config.rightsOf(m_clientName);
  }

  bool refuse(const std::string &what) {
    log("Refused " + m_peer + ": " + what + " (the rights of the server)");
    return reply("FAILED " + what + " by the rights of the server") && false;
  }

  bool reply(const std::string &text) {
    if (!m_socket.sendAll(text)) {
      throw HandlerError("Could not send the reply to " + m_peer);
    }
    return true;
  }

  bool onTargetDir(const std::string &value) {
    if (!m_security.config.isDirAllowed(value)) {
      // 'allowed-dirs' of the settings: the client may not work in this directory
      log(
        "Rejected " + m_peer + ": the target directory " + value + " is not allowed (allowed-dirs of bo-server.yml: " +
            joinPaths(m_security.config.allowedDirs()) + ")"
      );
      reply("FAILED the target directory is not in allowed-dirs of the server");
      return false; // the connection is closed
    }
    m_targetDir = value;
    m_hasTargetDir = true;
    if (!reply("ACCEPTED " + value)) {
      return false;
    }
    // The files that are in the directory on the disk already are read into the cache of the
    // files — once for a directory, and aside from this connection: reading the md5 of every
    // file may take a while, the client must not wait for it
    std::shared_ptr<BoServerCacheFiles> cacheFiles = m_security.cacheFiles;
    std::string targetDir = value;
    std::string peer = m_peer;
    std::thread([cacheFiles, targetDir, peer]() {
      std::string error;
      auto started = std::chrono::steady_clock::now();
      bool read = false;
      if (!cacheFiles->scan(targetDir, read, error)) {
        log("The cache of the files: " + error + " (" + peer + ")");
        return;
      }
      std::vector<CachedFile> files;
      if (read && cacheFiles->list(targetDir, files)) {
        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        log("The cache of the files: " + std::to_string(files.size()) + " file(s) of " + targetDir +
            " were read from the disk (" + std::to_string(sec) + " sec)");
      }
    }).detach();
    return true;
  }

  // The cache of the files of the server: the file that was received is remembered, the one
  // that was deleted is forgotten. A failure is not a reason to break the synchronization:
  // it is said in the log
  void rememberFile(const std::string &path, const std::string &fullPath, const std::string &md5, long long size) {
    std::string error;
    long long mtimeSec = 0;
    long long mtimeNs = 0;
    fileMtime(fullPath, mtimeSec, mtimeNs);
    if (!m_security.cacheFiles->updated(m_targetDir, path, md5, size, mtimeSec, mtimeNs, m_clientKey, error)) {
      log("The cache of the files: " + error);
    }
  }

  // The file the client wants to write or delete has to be inside the allowed directories
  // ('allowed-dirs') — by its real path: a symbolic link inside the target directory may
  // lead out of them, and then the target directory itself being allowed does not help
  bool pathAllowed(const std::string &fullPath) {
    std::string parent = parentPath(fullPath);
    return m_security.config.isDirAllowed(parent.empty() ? "." : parent);
  }

  void forgetFile(const std::string &path) {
    std::string error;
    if (!m_security.cacheFiles->deleted(m_targetDir, path, error)) {
      log("The cache of the files: " + error);
    }
  }

  bool onSubDir(const std::string &value) {
    m_subDir = value;
    return reply("ACCEPTED " + value);
  }

  // IGNORE: the patterns of 'bo ignore' of the client for TARGET_DIR. The server keeps them
  // with the directory: what matches them on its disk is neither read into the cache of the
  // files nor given out for 'bo sync back'. The last client of a directory wins
  bool onIgnore(const std::string &value) {
    if (!m_hasTargetDir) {
      throw HandlerError("IGNORE requires TARGET_DIR before");
    }
    std::vector<std::string> patterns;
    bool isStringArray = false;
    if (!jsonParseStringArray(value, patterns, isStringArray) || !isStringArray) {
      return reply("FAILED IGNORE must be a JSON array of strings") && false;
    }
    std::string error;
    if (!m_security.cacheFiles->setIgnorePatterns(m_targetDir, patterns, error)) {
      log("The cache of the files: " + error + " (" + m_peer + ")");
      return reply("FAILED " + error) && false;
    }
    return reply("ACCEPTED " + std::to_string(patterns.size()));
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
  // or SKIPPED with the reason when the file could not be written on this server.
  // relPath: the file of a client — it goes into the cache of the files before ACCEPTED
  // (so the client, having got ACCEPTED, knows that the server remembers the file);
  // "" — the cache snapshot of the client.
  // mode: the rights of the file from the entry of the client ('mode'). A system without
  // file modes, or a client that does not send them, gives modeGiven = false: then the
  // rights of the existing file are kept, a new one gets 0644. The rights are set where
  // file modes exist (linux); on windows this does nothing
  FileResult receiveFile(
      const std::string &finalPath, const std::string &expectedMd5, long long size, const std::string &relPath = "",
      unsigned int wantedMode = 0644, bool modeGiven = false
  ) {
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
    if (modeGiven) {
      mode = wantedMode; // the rights of the file as the client has them
    } else {
      fileMode(finalPath, mode); // keeps the mode of the existing file
    }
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
    if (!relPath.empty()) {
      rememberFile(relPath, finalPath, expectedMd5, size);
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
      if (!pathAllowed(full)) {
        if (requiredSync == "DELETE") {
          log("Rejected " + m_peer + ": " + path + " leads outside allowed-dirs of the settings, it is not deleted");
          return reply("FAILED the path leads outside allowed-dirs of the server") && false;
        }
        // The file is not written: its bytes are read and thrown away, the client gets the
        // reason (SKIPPED) and goes on with the other files
        long long size = 0;
        if (info.find("size") != nullptr) {
          info.find("size")->toLongLong(size);
        }
        if (!reply("ACTION_SEND_ME_FILE " + path)) {
          return false;
        }
        discardData(size);
        skipFile(path, "the path leads outside allowed-dirs of the server");
      } else if (requiredSync == "DELETE") {
        if (isFile(full)) {
          std::error_code ec;
          fs::remove(full, ec);
          if (ec) {
            throw HandlerError("Could not delete " + full);
          }
        }
        removeEmptyDirs(parentPath(full), m_targetDir);
        forgetFile(path);
        log("Deleted " + path);
        if (!reply("ACTION_DELETED " + path)) {
          return false;
        }
      } else {
        long long size = 0;
        info.find("size")->toLongLong(size);
        // the rights of the file from the entry ('mode'): where the system has file modes
        long long modeValue = 0;
        const YamlValue *mode = info.find("mode");
        bool modeGiven = mode != nullptr && mode->toLongLong(modeValue) && modeValue >= 0 && modeValue <= 0777;
        unsigned int rights = modeGiven ? static_cast<unsigned int>(modeValue) : 0644;
        if (!reply("ACTION_SEND_ME_FILE " + path)) {
          return false;
        }
        FileResult received = receiveFile(full, info.find("md5")->scalar, size, path, rights, modeGiven);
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

  // The files and the directories of TARGET_DIR (or of its subdirectory — the value), with
  // the md5 of every file for LIST_FILES_MD5: one entry per FILE_REQUEST, then
  // FILES_COMPLETED. It is what 'bo remote ls' of the client needs
  // The files of the cache of the server under the path (relative to TARGET_DIR; without a
  // value — all of them): the cache is brought in line with the disk first, so the files made
  // on the server itself (a build) are in the answer too. A path that is a file: that file
  // only; another path: that file and everything inside the directory of that path.
  // One entry per FILE_REQUEST, then FILES_COMPLETED — what 'bo sync back' is built on
  bool onListCachedFiles(const std::string &value) {
    std::string full;
    std::string error;
    if (!safeJoin(m_targetDir, value, full, error)) {
      log("LIST_CACHED_FILES '" + value + "' from " + m_peer + ": " + error);
      reply("FAILED " + error);
      return false;
    }
    bool exactFile = !value.empty() && isFile(full);
    if (!value.empty() && !exactFile && !isDir(full)) {
      log("LIST_CACHED_FILES '" + value + "' from " + m_peer + ": not found");
      reply("FAILED " + full + " - not found");
      return false;
    }
    // The disk is read now, in this connection: the answer has to be complete. Only what
    // was asked for is read — a file, or a directory, does not need the whole target directory
    bool refreshed = exactFile || !value.empty() ? m_security.cacheFiles->refreshUnder(m_targetDir, value, error)
                                                 : m_security.cacheFiles->refresh(m_targetDir, error);
    if (!refreshed) {
      log("The cache of the files: " + error + " (" + m_peer + ")");
      reply("FAILED " + error);
      return false;
    }
    std::vector<CachedFile> files;
    if (!m_security.cacheFiles->listOnDisk(m_targetDir, value, exactFile, files)) {
      reply("FAILED could not read the cache of the files");
      return false;
    }
    if (!reply("ACCEPTED " + value)) {
      return false;
    }
    for (const CachedFile &file : files) {
      std::string request;
      std::string requestValue;
      if (readCommand(request, requestValue) == 0) {
        return false;
      }
      if (request != "FILE_REQUEST") {
        log("Expected FILE_REQUEST from " + m_peer + ", got '" + request + "', close connection");
        reply("FAILED");
        return false;
      }
      if (!reply("FILE " + std::to_string(file.size) + " " + file.md5 + " " + file.path)) {
        return false;
      }
    }
    std::string request;
    std::string requestValue;
    if (readCommand(request, requestValue) == 0) {
      return false;
    }
    if (request != "FILE_REQUEST") {
      log("Expected FILE_REQUEST from " + m_peer + ", got '" + request + "', close connection");
      reply("FAILED");
      return false;
    }
    return reply("FILES_COMPLETED");
  }

  // The client takes the file from the server ('bo sync back'). The answers of this command
  // end with a newline, unlike the other answers: the client reads the line first and the
  // bytes of the file right after it. "ACCEPTED <size> <md5>" — then exactly size bytes;
  // "SKIPPED <reason>" when the file can not be sent — the session goes on
  bool onGetFile(const std::string &value) {
    if (!m_hasTargetDir) {
      reply("FAILED GET_FILE requires TARGET_DIR before\n");
      return false;
    }
    std::string full;
    std::string error;
    if (!safeJoin(m_targetDir, value, full, error) || !pathAllowed(full)) {
      std::string why = error.empty() ? "the path leads outside allowed-dirs of the server" : error;
      log("GET_FILE '" + value + "' from " + m_peer + " is refused: " + why);
      return m_socket.sendAll("SKIPPED " + why + "\n");
    }
    if (!isFile(full)) {
      log("GET_FILE '" + value + "' from " + m_peer + ": not found");
      return m_socket.sendAll("SKIPPED " + value + " - not found on the server\n");
    }
    std::string md5;
    long long size = 0;
    if (!md5_of_file(full, md5) || !fileSize(full, size)) {
      return m_socket.sendAll("SKIPPED could not read " + value + " on the server\n");
    }
    std::ifstream f(fs::u8path(full), std::ios::binary);
    if (!f) {
      return m_socket.sendAll("SKIPPED could not open " + value + " on the server\n");
    }
    if (!m_socket.sendAll("ACCEPTED " + std::to_string(size) + " " + md5 + "\n")) {
      return false;
    }
    // exactly size bytes go out: a file that changes while it is sent (a build writing to
    // it) is noticed by the client through the md5, the connection stays in step
    char buffer[64 * 1024];
    long long sent = 0;
    while (sent < size) {
      std::streamsize wanted = static_cast<std::streamsize>(std::min<long long>(sizeof(buffer), size - sent));
      f.read(buffer, wanted);
      std::streamsize n = f.gcount();
      if (n < wanted) {
        std::memset(buffer + n, 0, static_cast<size_t>(wanted - n));
      }
      if (!m_socket.sendAll(std::string(buffer, static_cast<size_t>(wanted)))) {
        return false;
      }
      sent += wanted;
    }
    log("Sent " + value + " to " + m_peer + " (" + std::to_string(size) + " bytes)");
    return true;
  }

  bool onListFiles(const std::string &value, bool withMd5) {
    struct Entry {
      bool isDir = false;
      std::string rel;
      long long size = 0;
    };
    std::string dir;
    std::string error;
    if (!safeJoin(m_targetDir, value, dir, error)) {
      log("LIST_FILES '" + value + "' from " + m_peer + ": " + error);
      reply("FAILED " + error);
      return false;
    }
    if (!isDir(dir)) {
      log("LIST_FILES '" + value + "' from " + m_peer + ": not found directory");
      reply("FAILED " + dir + " - not found directory");
      return false;
    }
    if (!reply("ACCEPTED " + value)) {
      return false;
    }
    std::vector<Entry> entries;
    std::error_code ec;
    fs::path root = fs::u8path(dir);
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    fs::recursive_directory_iterator end;
    while (!ec && it != end) {
      std::error_code ec2;
      bool isDirEntry = it->is_directory(ec2);
      std::error_code ec3;
      fs::path rel = fs::relative(it->path(), root, ec3);
      std::string relPath = ec3 ? "" : rel.generic_u8string();
      Entry entry;
      if (!ec2 && !ec3 && !relPath.empty()) {
        if (isDirEntry) {
          if (relPath == ".git") {
            it.disable_recursion_pending(); // the client never sends the project of git
          } else {
            entry.isDir = true;
            entry.rel = relPath;
          }
        } else if (it->is_regular_file(ec2) && !ec2) {
          entry.rel = relPath;
          fileSize((root / rel).u8string(), entry.size);
        }
      }
      if (!entry.rel.empty()) {
        entries.push_back(entry);
      }
      it.increment(ec);
    }
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return a.rel < b.rel; });
    for (const Entry &entry : entries) {
      std::string request;
      std::string value2;
      if (readCommand(request, value2) == 0) {
        return false;
      }
      if (request != "FILE_REQUEST") {
        log("Expected FILE_REQUEST from " + m_peer + ", got '" + request + "', close connection");
        reply("FAILED");
        return false;
      }
      if (entry.isDir) {
        if (!reply("DIR " + entry.rel)) {
          return false;
        }
        continue;
      }
      std::string md5 = "-";
      if (withMd5) {
        md5_of_file((root / fs::u8path(entry.rel)).u8string(), md5);
        if (md5.empty()) {
          md5 = "-";
        }
      }
      if (!reply("FILE " + std::to_string(entry.size) + " " + md5 + " " + entry.rel)) {
        return false;
      }
    }
    std::string request;
    std::string value2;
    if (readCommand(request, value2) == 0) {
      return false;
    }
    if (request != "FILE_REQUEST") {
      log("Expected FILE_REQUEST from " + m_peer + ", got '" + request + "', close connection");
      reply("FAILED");
      return false;
    }
    return reply("FILES_COMPLETED");
  }

  bool onNowaitOutput(const std::string &value) {
    m_nowaitOutput = value;
    return reply("ACCEPTED " + value);
  }

  // The file the output of a background command goes to — made or emptied here: the one of
  // NOWAIT_OUTPUT (a relative path is relative to the directory of the command, the place
  // has to be allowed), or one named by the server in its directory of logs with a header
  bool backgroundLog(const std::string &cwd, const std::string &name, std::string &logPath, std::string &error) {
    std::string header;
    if (m_nowaitOutput.empty()) {
      static std::atomic<long long> started(0); // the number of the command since the start of the server
      std::string dir = (fs::u8path(m_security.config.configDir()) / "logs").u8string();
      if (!isDir(dir) && !makeDirs(dir)) {
        error = "could not make the directory of the logs " + dir;
        return false;
      }
      logPath = (fs::u8path(dir) / ("bo-" + utcNow("%Y%m%d-%H%M%S") + "-" + std::to_string(++started) + ".log")).u8string();
      header = "[bo] started " + utcNow("%Y-%m-%d %H:%M:%S") + " UTC by the client " + m_clientKey + "\n[bo] command: " +
               name + "\n[bo] directory: " + cwd + "\n";
    } else {
      fs::path given = fs::u8path(m_nowaitOutput);
      logPath = (given.is_absolute() ? given : fs::u8path(cwd) / given).u8string();
      if (!pathAllowed(logPath)) {
        error = "the log " + logPath + " leads outside allowed-dirs of the server";
        return false;
      }
      std::string parent = parentPath(logPath);
      if (!parent.empty() && !isDir(parent) && !makeDirs(parent)) {
        error = "could not make the directory " + parent;
        return false;
      }
    }
    std::ofstream f(fs::u8path(logPath), std::ios::binary | std::ios::trunc);
    if (!f) {
      error = "could not write the log " + logPath;
      return false;
    }
    f << header;
    return static_cast<bool>(f);
  }

  // 'bo remote run -b': the command is started in the background and the answer comes at
  // once — the number of the process and the file its output goes to. The process is
  // remembered: what 'bo remote ps' will show
  bool onRunCommandNowait(const std::string &value) {
    if (!rights().run) {
      return refuse("remote run is not allowed for this client");
    }
    std::vector<std::string> cmds;
    bool isStringArray = false;
    if (!jsonParseStringArray(value, cmds, isStringArray) || !isStringArray || cmds.empty()) {
      return reply("FAILED RUN_COMMAND_NOWAIT must be a non-empty array of strings") && false;
    }
    if (!m_hasTargetDir) {
      throw HandlerError("RUN_COMMAND_NOWAIT requires TARGET_DIR before");
    }
    std::string cwd;
    std::string error;
    if (!safeJoin(m_targetDir, m_subDir, cwd, error) || !isDir(cwd)) {
      return reply("FAILED " + (error.empty() ? cwd + " - not found directory" : error)) && false;
    }
    std::string name;
    for (const std::string &cmd : cmds) {
      name += (name.empty() ? "" : " ") + cmd;
    }
    std::string logPath;
    if (!backgroundLog(cwd, name, logPath, error)) {
      return reply("FAILED " + error) && false;
    }
    long long pid = 0;
    if (!startDetached(buildLaunchCommand(cmds), cwd, logPath, pid, error)) {
      return reply("FAILED " + error) && false;
    }
    StartedProcess process;
    process.pid = pid;
    process.name = name;
    process.directory = cwd;
    process.logPath = logPath;
    process.client = m_clientKey;
    process.startedAt = utcNow("%Y-%m-%d %H:%M:%S");
    process.startedToken = processStartTime(pid);
    m_security.processes->add(process);
    log("Started in the background in " + cwd + ": '" + name + "' (pid " + std::to_string(pid) + ", the client " +
        m_peer + ", the output: " + logPath + ")");
    return reply("ACCEPTED " + std::to_string(pid) + " " + logPath);
  }

  // 'bo remote ps': the processes bo started — the list (bo), or with the log of every one
  // (bo-long) — or the processes of the whole system (all); what the rights of the client
  // allow. Every line is the answer to a PROCESS_REQUEST of the client, ready to print
  bool onListProcesses(const std::string &value) {
    std::string scope = value.empty() ? "bo" : value;
    RemoteRights rights = m_security.config.rightsOf(m_clientName);
    std::string refusal;
    if (scope == "all") {
      if (rights.ps != RemoteScope::All) {
        refusal = "the processes of the whole system are not for this client (remote-ps must be all)";
      }
    } else if (scope == "bo" || scope == "bo-long") {
      if (rights.ps == RemoteScope::None) {
        refusal = "remote ps is not allowed for this client";
      }
    } else {
      return reply("FAILED LIST_PROCESSES must be bo, bo-long or all") && false;
    }
    if (!refusal.empty()) {
      return refuse(refusal);
    }
    std::vector<std::string> lines;
    std::string error;
    bool listed = scope == "all" ? systemProcesses(lines, error) : boProcesses(scope == "bo-long", lines);
    if (!reply("ACCEPTED " + scope)) {
      return false;
    }
    if (!listed) {
      log("LIST_PROCESSES " + scope + " from " + m_peer + ": " + error);
      return reply("FAILED " + error) && false;
    }
    for (const std::string &line : lines) {
      if (!readProcessRequest()) {
        return false;
      }
      if (!m_socket.sendAll("PROCESS " + line)) {
        return false;
      }
    }
    if (!readProcessRequest()) {
      return false;
    }
    return reply("PROCESSES_COMPLETED");
  }

  // 'bo remote kill-process': the processes of the server whose command matches the
  // expression — what the right 'remote-kill' allows (bo: the processes bo started, with
  // everything they started; all: the whole system, the processes themselves). Nothing is
  // stopped here: the list goes to the client and KILL_APPLY stops it. KILL_PROCESSES takes
  // every match, KILL_PROCESS wants exactly one
  bool onKillProcess(const std::string &name, const std::string &value, bool several) {
    RemoteRights rights = m_security.config.rightsOf(m_clientName);
    if (rights.kill == RemoteScope::None) {
      return refuse("remote kill-process is not allowed for this client");
    }
    if (value.empty()) {
      return reply("FAILED " + name + " needs a regular expression") && false;
    }
    std::string error;
    if (!killCandidates(name, value, rights.kill == RemoteScope::All, several, error)) {
      return reply("FAILED " + error) && false;
    }
    return true;
  }

  // The processes whose command matches the expression, as 'bo remote ps' shows them — the
  // server itself is left out always. The list goes to the client, then KILL_READY — or FAILED
  // when nothing matches, or when more than one does and exactly one is wanted
  bool killCandidates(
      const std::string &name, const std::string &expression, bool wholeSystem, bool several, std::string &error
  ) {
    m_killTargets.clear();
    m_killGroup = !wholeSystem;
    std::regex pattern;
    try {
      pattern = std::regex(expression, std::regex::ECMAScript);
    } catch (const std::regex_error &err) {
      error = std::string(name) + " is not a regular expression: " + err.what();
      return false;
    }
    // the candidates: the number, the command and the line to show
    std::string header;
    std::vector<long long> pids;
    std::vector<std::string> commands;
    std::vector<std::string> shown;
    std::vector<long long> tokens; // of the processes bo started (none for the whole system)
    if (wholeSystem) {
      std::vector<std::string> lines;
      if (!systemProcesses(lines, error)) {
        return false;
      }
      header = lines.empty() ? "" : lines[0];
      for (const std::string &line : lines) {
        long long pid = 0;
        std::string command;
        if (systemProcessOf(line, pid, command)) {
          pids.push_back(pid);
          commands.push_back(command);
          shown.push_back(line);
        }
      }
    } else {
      header = BO_PROCESSES_HEADER;
      for (const StartedProcess &item : m_security.processes->list()) {
        if (item.running) {
          pids.push_back(item.pid);
          commands.push_back(item.name);
          shown.push_back(startedProcessLine(item));
          tokens.push_back(item.startedToken);
        }
      }
    }
    std::vector<std::string> answer;
    long long own = currentProcessId();
    bool leftOut = false;
    for (size_t i = 0; i < pids.size(); i++) {
      if (!std::regex_search(commands[i], pattern)) {
        continue;
      }
      if (pids[i] == own) {
        leftOut = true; // the server itself is never stopped from inside a connection
        continue;
      }
      if (m_killTargets.empty()) {
        answer.push_back(header);
      }
      m_killTargets.push_back({pids[i], i < tokens.size() ? tokens[i] : 0, commands[i]});
      answer.push_back(shown[i]);
    }
    if (leftOut) {
      answer.push_back("        (the server itself is left out)");
    }
    if (!reply("ACCEPTED KILL " + std::to_string(m_killTargets.size()))) {
      return false;
    }
    for (const std::string &line : answer) {
      if (!readProcessRequest() || !m_socket.sendAll("PROCESS " + line)) {
        return false;
      }
    }
    if (!readProcessRequest()) {
      return false;
    }
    if (m_killTargets.empty()) {
      return reply("FAILED nothing matches '" + expression + "'" +
                  (leftOut ? " (the server itself is left out)" : "")) &&
             false;
    }
    if (m_killTargets.size() > 1 && !several) {
      return reply("FAILED " + std::to_string(m_killTargets.size()) + " processes match '" + expression +
                   "': make the expression more precise, or use --all") &&
             false;
    }
    log(name + " '" + expression + "' from " + m_peer + ": " + std::to_string(m_killTargets.size()) + " match(es)");
    return reply("KILL_READY");
  }

  // KILL_APPLY stops what KILL_PROCESS listed in this connection ('hard': SIGKILL instead of
  // SIGTERM). The ones that were asked to end get two seconds; those that go on are counted
  bool onKillApply(const std::string &value) {
    if (m_killTargets.empty()) {
      return reply("FAILED KILL_APPLY without KILL_PROCESS before") && false;
    }
    bool hard = value == "hard";
    if (!value.empty() && !hard) {
      return reply("FAILED KILL_APPLY must be empty or 'hard'") && false;
    }
    std::vector<KillTarget> targets;
    targets.swap(m_killTargets); // one KILL_APPLY for one KILL_PROCESS
    std::vector<long long> asked; // the ones the stop was sent to: they may need the time
    for (const KillTarget &target : targets) {
      // a process bo started is known by its number and its start: when the number belongs to
      // another process by now, that one is not touched
      bool theSame = processIsRunning(target.pid) &&
                     (target.startedToken == 0 || processStartTime(target.pid) == target.startedToken);
      if (!theSame) {
        log("Already gone: '" + target.name + "' (pid " + std::to_string(target.pid) + ")");
        continue;
      }
      std::string error;
      if (!stopProcess(target.pid, hard, m_killGroup, error)) {
        log("Could not stop '" + target.name + "' (pid " + std::to_string(target.pid) + "): " + error);
      }
      asked.push_back(target.pid);
    }
    for (int i = 0; i < 10 && !asked.empty(); i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      asked.erase(
          std::remove_if(asked.begin(), asked.end(), [](long long pid) { return !processIsRunning(pid); }), asked.end()
      );
    }
    m_killGroup = false;
    for (const KillTarget &target : targets) {
      bool goesOn = std::find(asked.begin(), asked.end(), target.pid) != asked.end();
      log(std::string(goesOn ? "Could not stop" : "Stopped") + " '" + target.name + "' (pid " +
          std::to_string(target.pid) + ", " + (hard ? "the hard stop" : "the request to end") +
          ") on the request of " + m_peer);
    }
    int survived = static_cast<int>(asked.size());
    log("KILL_APPLY from " + m_peer + ": " + std::to_string(targets.size() - survived) + " stopped, " +
        std::to_string(survived) + " go on");
#ifdef _WIN32
    const char *way = "TerminateProcess"; // windows has no signals: the only stop is the hard one
#else
    std::string way = hard ? "SIGKILL" : "SIGTERM";
#endif
    return reply("KILLED " + std::to_string(targets.size() - survived) + " " + std::to_string(survived) + " " + way);
  }

  // the processes bo started, as 'bo remote ps' prints them
  bool boProcesses(bool withLog, std::vector<std::string> &lines) {
    std::vector<StartedProcess> processes = m_security.processes->list();
    lines.push_back(BO_PROCESSES_HEADER);
    if (processes.empty()) {
      lines.push_back("        (nothing was started by bo yet)");
    }
    for (const StartedProcess &item : processes) {
      lines.push_back(startedProcessLine(item));
      if (withLog) {
        lines.push_back("        log: " + item.logPath);
      }
    }
    return true;
  }

  // waits for the request of the client for the next line of the list of the processes
  bool readProcessRequest() {
    std::string name;
    std::string value;
    if (readCommand(name, value) == 0) {
      return false;
    }
    if (name != "PROCESS_REQUEST") {
      log("Expected PROCESS_REQUEST from " + m_peer + ", got '" + name + "', close connection");
      reply("FAILED");
      return false;
    }
    return true;
  }

  bool onRunCommand(const std::string &value) {
    if (!rights().run) {
      return refuse("remote run is not allowed for this client");
    }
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
    auto proc = process::create();
    if (!proc->start(launch, cwd, error)) {
      return reply("OUTPUT_FAILED " + error) && false;
    }
    bool connected = true;
    std::string line;
    while (proc->read_line(line)) {
      if (connected && !sendOutputLine(line)) {
        connected = false; // the client is gone: the process is killed below
      }
    }
    int status = proc->wait();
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
  log("Settings: " + m_config.configPath());
  security.config = m_config;
  std::string error;
  const bool ownCrypto = m_config.tlsImpl() == TlsImpl::selfCrypto;
  // The library of OpenSSL is loaded in any case (the keys of openssl are made for the case
  // of switching); it has to be there for 'tls-impl: openssl' only
  bool opensslHere = Tls::load(error);
  if (!opensslHere && !ownCrypto) {
    fatal(31, "TLS is required, but it is not available: " + error);
  }
  ServerKeys keys = m_config.keys();
  if (!m_config.ensureKeys(error)) {
    fatal(31, "The keys of the server: " + error);
  }
  if (ownCrypto) {
    // The own crypto of bo: the static key of X25519 of the server. The fingerprint of its
    // public key is what a client pins (tls_fingerprint, known_hosts)
    crypto::X25519KeyFiles own = m_config.keysX25519();
    crypto::X25519KeyPair pair;
    TlsContext context;
    if (crypto::loadKeyPair(own, pair, error)) {
      context = TlsContext::createSelfCrypto(pair, error);
    }
    if (!context.isValid()) {
      fatal(31, "The key of the server for the own crypto could not be loaded (" + own.keyPath + "): " + error);
    }
    security.keyPath = own.keyPath;
    security.certPath.clear(); // the own crypto has no certificates
    security.fingerprint = crypto::fingerprintOf(pair.publicKey);
    security.publicKeyHash = security.fingerprint;
    security.tls = std::make_shared<TlsContext>(std::move(context));
    log(std::string("The own crypto of bo (") + crypto::NoiseHandshake::PROTOCOL_NAME + "): the key " +
        security.keyPath + ", public key sha256 " + security.publicKeyHash);
    log("Every client has to prove a key of X25519: it has to be in the clients directories, "
        "and the client needs 'tls_impl: self-crypto'");
  } else {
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
    log("TLS (" + tlsImplName(m_config.tlsImpl()) + "): " + Tls::version() +
        ", the private key " + security.keyPath + ", the certificate " + security.certPath +
        " (certificate sha256 " + security.fingerprint + ", public key sha256 " + security.publicKeyHash + ")");
    log("TLS is required: every client has to show the certificate of its key");
  }
  log(clientsSummary(m_config));
  log(allowedDirsSummary(m_config));
  log(rightsSummary(m_config));
  return security;
}

BoServer::BoServer(const std::string &host, const BoServerConfig &config) : m_host(host), m_config(config) {
}

// Opens the cache of the files next to the settings; the server does not start without it
std::shared_ptr<BoServerCacheFiles> BoServer::openCacheFiles() {
  std::string cachePath = (fs::u8path(m_config.configDir()) / "bo-server-cache-files.sqlite").u8string();
  std::string error;
  if (!m_cacheFiles->open(cachePath, error)) {
    fatal(32, "The cache of the files of the server could not be opened (" + cachePath + "): " + error);
  }
  int files = 0;
  int targets = 0;
  if (m_cacheFiles->count(files, targets)) {
    std::string targetsText = std::to_string(targets) + (targets == 1 ? " target directory" : " target directories");
    log("The cache of the files: " + cachePath + " (" + std::to_string(files) + " file(s) of " + targetsText + ")");
  }
  return m_cacheFiles;
}

void BoServer::start() {
  ServerSecurity security = initSecurity();
  security.cacheFiles = openCacheFiles();
  security.processes = std::make_shared<BoServerProcesses>();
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
  addr.sin_port = htons(static_cast<uint16_t>(m_config.port()));

  if (::bind(srv, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
    fatal(20, "Bind failed, error " + std::to_string(SOCKET_ERRNO));
  }
  if (::listen(srv, 10) < 0) {
    fatal(21, "Listen failed");
  }
  log("Start service listening " + m_host + ":" + std::to_string(m_config.port()));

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
  log("Stopped listening " + m_host + ":" + std::to_string(m_config.port()));
  listener.close(); // new connections are refused from now on
  finishConnections();
  m_cacheFiles->close();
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
