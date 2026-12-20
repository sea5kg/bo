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

#include "bo_client_socket_protocol.h"

#include "bo/crypto/bo_keys.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include "bo_global.h"
#include "bo/utils/bo_utils.h"

namespace bo {

namespace {

// ---------------------------------------------------------------------
// known_hosts

// The address of a server in known_hosts: "host:port" ("[host]:port" for a host with colons)
std::string serverAddress(const std::string &host, int port) {
  bool brackets = host.find(':') != std::string::npos;
  return (brackets ? "[" + host + "]" : host) + ":" + std::to_string(port);
}

bool isSha256(const std::string &text) {
  if (text.size() != 64) {
    return false;
  }
  for (char c : text) {
    if (!std::isxdigit(static_cast<unsigned char>(c))) {
      return false;
    }
  }
  return true;
}

// The lines of known_hosts that pin a server: "<address> <sha-256 of its public key>".
// The rest of the file (PEM blocks of the keys trusted on any server, comments) is read by
// Tls::publicKeyHashesFromFile. A line of another kind is a mistake: the file is reported
bool pinnedHostsFromFile(
    const std::string &path, std::vector<std::pair<std::string, std::string>> &hosts, std::string &error
) {
  hosts.clear();
  std::string content;
  if (!readFile(path, content)) {
    error = "Could not read " + path;
    return false;
  }
  bool insideBlock = false;
  int number = 0;
  for (const std::string &line : split(content, '\n')) {
    number++;
    std::string text = trim(line);
    if (text.empty() || text[0] == '#') {
      continue;
    }
    if (startsWith(text, "-----BEGIN ")) {
      insideBlock = true;
      continue;
    }
    if (startsWith(text, "-----END ")) {
      insideBlock = false;
      continue;
    }
    if (insideBlock) {
      continue;
    }
    size_t space = text.find(' ');
    std::string address = space == std::string::npos ? text : text.substr(0, space);
    std::string hash = space == std::string::npos ? "" : toLower(trim(text.substr(space + 1)));
    if (space == std::string::npos || hash.find(' ') != std::string::npos || !isSha256(hash)) {
      error = path + ":" + std::to_string(number) + ": expected '<host>:<port> <sha-256 of the public key>'";
      return false;
    }
    hosts.emplace_back(address, hash);
  }
  return true;
}

// adds "<address> <hash>" to known_hosts with a comment (the file is made when there is none)
bool addPinnedHost(const std::string &path, const std::string &address, const std::string &hash, std::string &error) {
  std::string content;
  if (isFile(path) && !readFile(path, content)) {
    error = "Could not read " + path;
    return false;
  }
  if (!content.empty() && content.back() != '\n') {
    content += '\n';
  }
  char day[16] = {0};
  std::time_t now = std::time(nullptr);
  std::tm *local = std::localtime(&now);
  if (local != nullptr) {
    std::strftime(day, sizeof(day), "%Y-%m-%d", local);
  }
  content += "\n# bo server " + address + " trusted " + day + "\n" + address + " " + hash + "\n";
  if (!writeFile(path, content)) {
    error = "Could not write " + path;
    return false;
  }
  return true;
}

} // namespace

// ---------------------------------------------------------------------
// construction

BoClientSocketProtocol::BoClientSocketProtocol(const ServerConfig &server, const std::string &homeDir, int timeoutSec)
    : m_homeDir(homeDir), m_lastExitStatus(-1) {
  std::string error;
  m_socket = Socket::connect(server.host, server.port, timeoutSec, error);
  if (!m_socket.isValid()) {
    fatal(error == "Connection refused" ? 9 : 10, error);
  }
  establishTls(server);
  // the first message of the server comes inside TLS: the welcome, or the refusal of this machine
  m_welcome = readReply(1024);
  if (startsWith(m_welcome, "FAILED")) {
    if (m_welcome.find("public key of this client is not in") != std::string::npos) {
      explainRefusedKey();
    }
    fatal(12, "The server refused this machine: " + m_welcome);
  }
  std::cout << "WELCOME " << trim(m_welcome) << "\n";
  if (!startsWith(trim(m_welcome), "Welcome to bo server")) {
    std::cout << "WARNING: are you sure that is bo server?\n";
  }
}

// The connection is encrypted from its first byte: TLS of OpenSSL, or the own crypto of bo
// as tls_impl of the server says. The server only accepts a machine whose key is in its
// clients directories, so the key of this machine is shown in the handshake
void BoClientSocketProtocol::establishTls(const ServerConfig &server) {
  std::string error;
  const bool ownCrypto = server.tls_impl == TlsImpl::selfCrypto;
  TlsContext context;
  if (ownCrypto) {
    // The own crypto of bo: the second key of this machine, of X25519
    crypto::X25519KeyFiles own = crypto::clientKeyFiles(m_homeDir);
    crypto::X25519KeyPair pair;
    if (crypto::ensureKeyPair(own, pair, error)) {
      context = TlsContext::createSelfCrypto(pair, error);
    }
    if (!context.isValid()) {
      fatal(12, "The key of this machine for the own crypto could not be made (" + own.keyPath + "): " + error);
    }
  } else {
    Identity identity = Identity::inDirectory(m_homeDir);
    if (!Tls::ensureIdentity(m_homeDir, error)) {
      fatal(12, "TLS is required, but the identity of this machine could not be created: " + error);
    }
    context = TlsContext::createClient(identity.certPath, identity.keyPath, error);
    if (!context.isValid()) {
      fatal(12, "The identity of this machine could not be loaded (" + identity.certPath + "): " + error);
    }
  }
  if (!m_socket.startTls(context, false, error)) {
    fatal(
      12,
      error + " (the server only accepts a machine whose key is in the keys of the server: is the key of this "
              "machine, 'bo config pubkey', there? And tls_impl of this server in config.yml has to be the one the "
              "server names in its tls-impl: openssl or self-crypto)"
    );
  }
  std::string fingerprint;
  if (!m_socket.peerFingerprint(fingerprint)) {
    fatal(12, ownCrypto ? "The server did not show its key" : "The server did not show its TLS certificate");
  }
  if (ownCrypto) {
    std::cout << "TLS (self-crypto): the own crypto of bo (" << crypto::NoiseHandshake::PROTOCOL_NAME
              << "), the server public key sha256 " << fingerprint << "\n";
  } else {
    std::cout << "TLS (" << tlsImplName(server.tls_impl) << "): " << Tls::version()
              << ", the server certificate sha256 " << fingerprint << "\n";
  }
  if (!server.tls_fingerprint.empty() && server.tls_fingerprint != fingerprint) {
    fatal(
      12,
      std::string(ownCrypto ? "The fingerprint of the server key does not match the config: expected "
                            : "The fingerprint of the server certificate does not match the config: expected ") +
        server.tls_fingerprint + ", got " + fingerprint
    );
  }
  std::string hash;
  if (!m_socket.peerPublicKeyHash(hash)) {
    fatal(12, ownCrypto ? "The public key of the server could not be read"
                        : "The public key of the server certificate could not be read");
  }
  if (!server.tls_fingerprint.empty()) {
    std::cout << "TLS: the server public key sha256 " << hash << " (tls_fingerprint)\n";
    return; // the key is confirmed by the config: there is nothing to ask
  }
  checkServerKey(server, hash);
}

// The key of the server against known_hosts, like in ssh:
//   - the server is known (there is its line "<address> <hash>"): the key has to be the same,
//     another key means that the server is not the one it was (or somebody is in between)
//   - the key is in a PEM block: it is trusted on any server
//   - the server is not known: the user is asked whether to trust it, "y" adds the line
void BoClientSocketProtocol::checkServerKey(const ServerConfig &server, const std::string &hash) {
  std::string knownHosts = (std::filesystem::u8path(m_homeDir) / "known_hosts").u8string();
  std::string address = serverAddress(server.host, server.port);
  std::vector<std::pair<std::string, std::string>> pinned;
  std::vector<std::string> trusted;
  if (isFile(knownHosts)) {
    std::string error;
    if (!pinnedHostsFromFile(knownHosts, pinned, error) || !Tls::publicKeyHashesFromFile(knownHosts, trusted, error)) {
      fatal(12, error);
    }
  }
  for (const auto &host : pinned) {
    if (host.first != address) {
      continue;
    }
    if (host.second == hash) {
      std::cout << "TLS: the server public key sha256 " << hash << " (known_hosts)\n";
      return;
    }
    fatal(
      12,
      "The public key of the server " + address + " has changed!\n"
      "  known_hosts: sha256 " + host.second + "\n"
      "  the server shows: sha256 " + hash + "\n"
      "  Somebody may be in between. When the server got a new key on purpose, remove the old line of " +
          address + " from " + knownHosts + " and connect again."
    );
  }
  if (std::find(trusted.begin(), trusted.end(), hash) != trusted.end()) {
    std::cout << "TLS: the server public key sha256 " << hash << " (known_hosts)\n";
    return;
  }
  std::string line = address + " " + hash;
  std::cout << "The server " << address << " is not in known_hosts: its public key is sha256 " << hash << "\n";
  bool answered = false;
  if (!askYesNo("Trust this server and add its key to known_hosts? [y/N] ", answered)) {
    std::string how = answered ? "its key was not added to " + knownHosts
                               : "run 'bo sync' in a terminal once to trust it, or add the line\n  " + line +
                                     "\nto " + knownHosts;
    fatal(12, "The server " + address + " is not trusted: " + how);
  }
  std::string error;
  if (!addPinnedHost(knownHosts, address, hash, error)) {
    fatal(12, error);
  }
  std::cout << "TLS: the server public key sha256 " << hash << " (added to " << knownHosts << ")\n";
}

BoClientSocketProtocol::~BoClientSocketProtocol() {
}

BoClientSocketProtocol::BoClientSocketProtocol(BoClientSocketProtocol &&other) noexcept
    : m_socket(std::move(other.m_socket)), m_welcome(std::move(other.m_welcome)),
      m_lastExitStatus(other.m_lastExitStatus) {
}

BoClientSocketProtocol &BoClientSocketProtocol::operator=(BoClientSocketProtocol &&other) noexcept {
  if (this != &other) {
    m_socket = std::move(other.m_socket);
    m_welcome = std::move(other.m_welcome);
    m_lastExitStatus = other.m_lastExitStatus;
  }
  return *this;
}

// The server refused the command: the client has not the right for it ('rights' of the
// settings of the server) — the program stops with the code 15
[[noreturn]] void explainRefusedRights(const std::string &reply) {
  std::string reason = trim(reply);
  if (startsWith(reason, "FAILED ")) {
    reason = reason.substr(7);
  }
  size_t tail = reason.find(" by the rights of the server");
  if (tail != std::string::npos) {
    reason = reason.substr(0, tail);
  }
  fatal(15, "The server refused: " + reason + " ('rights' in bo-server.yml of the server)");
}

bool BoClientSocketProtocol::listProcesses(
    const std::string &scope, std::vector<std::string> &lines, std::string &error
) {
  lines.clear();
  if (!m_socket.sendAll("LIST_PROCESSES " + scope + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = trim(readReply(4096));
  if (!startsWith(reply, "ACCEPTED")) {
    if (reply.find("by the rights of the server") != std::string::npos) {
      explainRefusedRights(reply);
    }
    error = "The server did not list the processes: " + reply;
    if (reply.find("unknown command") != std::string::npos) {
      error += " (a server of bo that does not know LIST_PROCESSES yet?)";
    }
    return false;
  }
  for (;;) {
    if (!m_socket.sendAll("PROCESS_REQUEST\n")) {
      fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
    }
    reply = trim(readReply(OUTPUT_READ_SIZE));
    if (reply == "PROCESSES_COMPLETED") {
      return true;
    }
    if (startsWith(reply, "PROCESS ")) {
      lines.push_back(reply.substr(8));
      continue;
    }
    error = "The server did not list the processes: " + reply;
    return false;
  }
}

bool BoClientSocketProtocol::killProcesses(
    const std::string &expression, bool several, bool hard, const ShowProcessLines &show, const ConfirmKill &confirm,
    KillResult &result, std::string &error
) {
  result = KillResult();
  if (!m_socket.sendAll(std::string(several ? "KILL_PROCESSES " : "KILL_PROCESS ") + expression + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = trim(readReply(4096));
  if (!startsWith(reply, "ACCEPTED KILL ")) {
    if (reply.find("by the rights of the server") != std::string::npos) {
      explainRefusedRights(reply);
    }
    error = "The server did not kill: " + (startsWith(reply, "FAILED") ? trim(reply.substr(6)) : "'" + reply + "'");
    if (reply.find("unknown command") != std::string::npos) {
      error += " (a server of bo that does not know KILL_PROCESS yet?)";
    }
    return false;
  }
  // how many processes match: the lines are the list with its header
  int count = std::atoi(trim(reply.substr(13)).c_str());
  std::vector<std::string> lines;
  std::string failure;
  for (;;) {
    if (!m_socket.sendAll("PROCESS_REQUEST\n")) {
      fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
    }
    reply = trim(readReply(OUTPUT_READ_SIZE));
    if (reply == "KILL_READY") {
      break;
    }
    if (startsWith(reply, "FAILED ")) {
      failure = trim(reply.substr(7));
      break;
    }
    if (startsWith(reply, "PROCESS ")) {
      lines.push_back(reply.substr(8));
      continue;
    }
    error = "The server did not answer about the processes: " + reply;
    return false;
  }
  show(lines);
  if (!failure.empty()) {
    error = "The server did not kill: " + failure;
    return false;
  }
  result.confirmed = confirm(static_cast<size_t>(count));
  if (!result.confirmed) {
    return true; // the user said no: nothing is stopped, the connection just ends
  }
  if (!m_socket.sendAll(std::string("KILL_APPLY") + (hard ? " hard" : "") + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  reply = trim(readReply(4096));
  if (!startsWith(reply, "KILLED ")) {
    if (reply.find("by the rights of the server") != std::string::npos) {
      explainRefusedRights(reply);
    }
    error = "The server did not kill: " + reply;
    return false;
  }
  std::vector<std::string> words = split(reply, ' ');
  result.killed = words.size() > 1 ? std::atoi(words[1].c_str()) : 0;
  result.survived = words.size() > 2 ? std::atoi(words[2].c_str()) : 0;
  result.way = words.size() > 3 ? words[3] : "";
  return true;
}

bool BoClientSocketProtocol::startCommand(
    const std::vector<std::string> &cmd, long long &pid, std::string &logPath, std::string &error
) {
  pid = 0;
  logPath.clear();
  if (!m_socket.sendAll("RUN_COMMAND_NOWAIT " + jsonArray(cmd) + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = trim(readReply(4096));
  if (reply.find("by the rights of the server") != std::string::npos) {
    explainRefusedRights(reply);
  }
  if (startsWith(reply, "ACCEPTED ")) {
    std::string rest = trim(reply.substr(9));
    size_t space = rest.find(' ');
    pid = space == std::string::npos ? 0 : std::atoll(rest.substr(0, space).c_str());
    logPath = space == std::string::npos ? "" : rest.substr(space + 1);
    if (pid > 0) {
      return true;
    }
  }
  error = startsWith(reply, "FAILED")
              ? trim(reply.substr(6))
              : "the server did not start the command (" +
                    (reply.empty() ? "no answer" : "'" + reply + "'") +
                    "); a server of an earlier version does not know RUN_COMMAND_NOWAIT";
  return false;
}

// ---------------------------------------------------------------------
// low level

std::string BoClientSocketProtocol::readReply(size_t maxSize) {
  std::string reply;
  int r = m_socket.recv(reply, maxSize);
  if (r < 0) {
    if (m_socket.timedOut()) {
      fatal(558, "Socket timeout");
    }
    fatal(551, "Socket error");
  }
  return reply;
}

// ---------------------------------------------------------------------
// commands

// The server refused the key of this machine: show the key and tell where to add it,
// like 'bo config pubkey' does
void BoClientSocketProtocol::explainRefusedKey() {
  std::cout << "The server does not accept the key of this machine: it is not in the keys of the server.\n"
               "Save it as a file in a directory listed under 'clients' in bo-server.yml of the server\n"
               "(by default ./clients, next to bo-server.yml) and connect again:\n";
  std::string report;
  std::string error;
  if (Tls::publicKeyReport(m_homeDir, report, error)) {
    std::cout << "\n" << report << "\n";
  } else {
    std::cout << "The public key of this machine could not be made (" << error << ")\n";
  }
  // the second key: for a server with 'tls_impl' of its own ('tls-impl: self-crypto')
  std::string own;
  if (crypto::ownKeyReport(m_homeDir, own, error)) {
    std::cout << own << "\n";
  } else {
    std::cout << "The key of this machine for the own crypto could not be made (" << error << ")\n";
  }
}

void BoClientSocketProtocol::sendParam(const std::string &name, const std::string &value) {
  std::string command = trim(trim(name) + " " + trim(value));
  if (!m_socket.sendAll(command + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = readReply(1024);
  if (!startsWith(reply, "ACCEPTED")) {
    if (reply.find("public key of this client is not in") != std::string::npos) {
      explainRefusedKey();
    }
    if (reply.find("by the rights of the server") != std::string::npos) {
      explainRefusedRights(reply);
    }
    if (reply.find("unknown command") != std::string::npos) {
      fatal(
          1,
          "The server does not know the command " + name + ": a server of an earlier version has to be updated "
          "together with the client"
      );
    }
    if (reply.find("not in allowed-dirs") != std::string::npos) {
      fatal(
          13,
          "The server refused the target directory " + trim(value) + ": it is not in 'allowed-dirs' of bo-server.yml "
          "on the server.\n  The administrator of the server has to add the directory (or the directory it is in) "
          "to the list"
      );
    }
    fatal(557, "Expected [ACCEPTED] but got [" + reply + "]");
  }
}

void BoClientSocketProtocol::sendParam(const std::string &name, long long value) {
  sendParam(name, std::to_string(value));
}

std::string BoClientSocketProtocol::actionRequest() {
  if (!m_socket.sendAll("ACTION_REQUEST\n")) {
    fatal(m_socket.timedOut() ? 553 : 554, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply;
  int r = m_socket.recv(reply, 1024);
  if (r < 0) {
    fatal(m_socket.timedOut() ? 553 : 554, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  return trim(reply);
}

bool BoClientSocketProtocol::outputRequest() {
  if (!m_socket.sendAll("OUTPUT_REQUEST\n")) {
    return false;
  }
  std::string reply;
  int r = m_socket.recv(reply, OUTPUT_READ_SIZE);
  if (r <= 0) {
    return false;
  }
  // a long line (longer than a TLS record or a TCP segment) arrives in parts: read them
  // while the data keeps coming (the server never sends the next line without a request)
  while (reply.size() >= OUTPUT_LONG_PART) {
    std::string more;
    if (m_socket.recvFor(more, OUTPUT_READ_SIZE, 2) <= 0) {
      break;
    }
    reply += more;
  }
  if (startsWith(reply, "OUTPUT ")) {
    std::cout << reply.substr(7);
    return true;
  }
  if (startsWith(reply, "OUTPUT_FINISHED ")) {
    std::string status = trim(reply.substr(16));
    std::cout << ">>>> Exit status: " << status << "\n\n";
    char *end = nullptr;
    long value = std::strtol(status.c_str(), &end, 10);
    if (status.empty() || end == nullptr || *end != '\0') {
      m_lastExitStatus = -1;
    } else {
      m_lastExitStatus = static_cast<int>(value);
    }
    return false;
  }
  if (startsWith(reply, "OUTPUT_FAILED ")) {
    std::cout << ">>>> FAILED status: " << reply.substr(14) << "\n\n";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------
// the files of the server

bool BoClientSocketProtocol::listFiles(
    const std::string &path, bool withMd5, std::vector<RemoteFile> &files, std::string &error
) {
  files.clear();
  std::string command = std::string(withMd5 ? "LIST_FILES_MD5 " : "LIST_FILES ") + trim(path) + "\n";
  if (!m_socket.sendAll(command)) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = readReply(1024);
  if (!startsWith(reply, "ACCEPTED")) {
    error = "The server did not list the files: " + trim(reply);
    if (reply.find("unknown command") != std::string::npos) {
      error += " (a server of bo that does not know LIST_FILES yet?)";
    }
    return false;
  }
  return readFileList(files, error);
}

bool BoClientSocketProtocol::listCachedFiles(
    const std::string &path, bool exactFile, std::vector<RemoteFile> &files, std::string &error
) {
  (void)exactFile; // the server tells by its disk whether the path is a file
  files.clear();
  std::string command = "LIST_CACHED_FILES " + trim(path) + "\n";
  if (!m_socket.sendAll(command)) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = readReply(1024);
  if (!startsWith(reply, "ACCEPTED")) {
    error = "The server did not list its files: " + trim(reply);
    if (reply.find("unknown command") != std::string::npos) {
      error += " (a server of bo that does not know LIST_CACHED_FILES yet: update it together with the client)";
    }
    return false;
  }
  return readFileList(files, error);
}

bool BoClientSocketProtocol::readFileList(std::vector<RemoteFile> &files, std::string &error) {
  for (;;) {
    if (!m_socket.sendAll("FILE_REQUEST\n")) {
      fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
    }
    std::string reply = readReply(OUTPUT_READ_SIZE);
    if (reply == "FILES_COMPLETED") {
      return true;
    }
    RemoteFile file;
    if (startsWith(reply, "DIR ")) {
      file.isDir = true;
      file.path = reply.substr(4);
    } else if (startsWith(reply, "FILE ")) { // FILE <size> <md5> <path>
      std::string rest = reply.substr(5);
      size_t sizeEnd = rest.find(' ');
      size_t md5End = sizeEnd == std::string::npos ? std::string::npos : rest.find(' ', sizeEnd + 1);
      if (sizeEnd == std::string::npos || md5End == std::string::npos) {
        error = "The server sent a strange line of the list: " + reply;
        return false;
      }
      file.size = std::atoll(rest.substr(0, sizeEnd).c_str());
      file.md5 = rest.substr(sizeEnd + 1, md5End - sizeEnd - 1);
      file.path = rest.substr(md5End + 1);
    } else {
      error = "The server did not list the files: " + trim(reply);
      return false;
    }
    files.push_back(file);
  }
}

void BoClientSocketProtocol::discardBytes(long long size) {
  long long discarded = 0;
  while (discarded < size) {
    std::string chunk;
    size_t n = static_cast<size_t>(std::min<long long>(64 * 1024, size - discarded));
    if (m_socket.readSome(chunk, n) <= 0) {
      return; // the connection is gone: the next command shows it
    }
    discarded += static_cast<long long>(chunk.size());
  }
}

FileReply BoClientSocketProtocol::getFile(
    const std::string &path, const std::string &localPath, std::string &md5, long long &size
) {
  m_skipReason.clear();
  md5.clear();
  size = 0;
  if (!m_socket.sendAll("GET_FILE " + trim(path) + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  // the header ends with '\n' (unlike the other answers): the bytes of the file may come in
  // the same read, readSome() takes what readLine() left in its buffer first
  std::string header;
  if (m_socket.readLine(header, 1024) != 1) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  header = trim(header);
  if (startsWith(header, "SKIPPED ")) {
    m_skipReason = header.substr(8);
    return FileReply::Skipped;
  }
  // ACCEPTED <size> <md5>
  size_t sizeEnd = header.find(' ', 9);
  if (!startsWith(header, "ACCEPTED ") || sizeEnd == std::string::npos) {
    m_skipReason = "the server answered '" + header + "' instead of the file";
    return FileReply::Skipped;
  }
  long long expectedSize = std::atoll(header.substr(9, sizeEnd - 9).c_str());
  std::string expectedMd5 = trim(header.substr(sizeEnd + 1));
  std::string dir = std::filesystem::u8path(localPath).parent_path().u8string();
  std::string error;
  std::string tmp;
  if (!dir.empty() && !makeDirs(dir)) {
    error = "could not create the directory " + dir;
  } else {
    tmp = createTempFile(dir, ".bo-", ".download", error);
  }
  if (tmp.empty()) {
    // the bytes are on the way already: they must be read before the next command
    discardBytes(expectedSize);
    m_skipReason = error;
    return FileReply::Skipped;
  }
  std::ofstream f(std::filesystem::u8path(tmp), std::ios::binary | std::ios::trunc);
  if (!f) {
    discardBytes(expectedSize);
    removeFile(tmp);
    m_skipReason = "could not open the temporary file " + tmp;
    return FileReply::Skipped;
  }
  long long received = 0;
  while (received < expectedSize) {
    std::string chunk;
    size_t n = static_cast<size_t>(std::min<long long>(64 * 1024, expectedSize - received));
    int r = m_socket.readSome(chunk, n);
    if (r <= 0) {
      if (r < 0 && m_socket.timedOut()) {
        removeFile(tmp);
        fatal(558, "Socket timeout while taking the file " + path);
      }
      break; // the server closed the connection or it broke: the md5 will not match
    }
    f.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    received += static_cast<long long>(chunk.size());
  }
  f.close();
  std::string actualMd5;
  if (!md5_of_file(tmp, actualMd5) || actualMd5 != expectedMd5) {
    removeFile(tmp);
    m_skipReason = "what came is not the file the server named (md5 " + actualMd5 + ", expected " + expectedMd5 + ")";
    return FileReply::Skipped;
  }
  // the same move into place as the server's: again while the target is busy, not when waiting
  // can not help (moveFileIntoPlace in bo_utils)
  if (!moveFileIntoPlace(tmp, localPath, [](const std::string &) {}, error)) {
    removeFile(tmp);
    m_skipReason = "could not move the file to " + localPath + ": " + error;
    return FileReply::Skipped;
  }
  md5 = actualMd5;
  size = received;
  return FileReply::Accepted;
}

// ---------------------------------------------------------------------
// files

FileReply BoClientSocketProtocol::sendFile(const std::string &filepath) {
  if (!isFile(filepath)) {
    fatal(600, "File not found: " + filepath);
  }
  std::ifstream f(std::filesystem::u8path(filepath), std::ios::binary);
  if (!f) {
    fatal(600, "Could not open file " + filepath);
  }
  char buf[SEND_BUFFER];
  while (f) {
    f.read(buf, sizeof(buf));
    std::streamsize n = f.gcount();
    if (n > 0 && !m_socket.sendAll(std::string(buf, static_cast<size_t>(n)))) {
      fatal(600, "Could not send file '" + filepath + "'");
    }
  }
  return readFileReply();
}

FileReply BoClientSocketProtocol::sendData(const std::string &data, const char *name) {
  if (!m_socket.sendAll(data)) {
    fatal(600, std::string("Could not send ") + name);
  }
  return readFileReply();
}

// the answer of the server to a file: ACCEPTED, SKIPPED with the reason, or the end
FileReply BoClientSocketProtocol::readFileReply() {
  std::string reply = readReply(1024);
  if (startsWith(reply, "ACCEPTED")) {
    return FileReply::Accepted;
  }
  if (startsWith(reply, "SKIPPED ")) {
    m_skipReason = trim(reply.substr(8));
    return FileReply::Skipped;
  }
  fatal(8, "Expected [ACCEPTED] but got [" + reply + "]");
  return FileReply::Accepted;
}

} // namespace bo
