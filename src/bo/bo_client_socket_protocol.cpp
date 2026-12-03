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

#include "bo_client_socket_protocol.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include "bo_global.h"
#include "bo_utils.h"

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

// A question to the user: only "y"/"yes" is yes. When there is no answer (the standard
// input is not a terminal: a script, cron), the answer is no
bool askYesNo(const std::string &question, bool &answered) {
  std::cout << question << std::flush;
  std::string answer;
  answered = static_cast<bool>(std::getline(std::cin, answer));
  if (!answered) {
    std::cout << "\n";
    return false;
  }
  answer = toLower(trim(answer));
  return answer == "y" || answer == "yes";
}

} // namespace

// ---------------------------------------------------------------------
// construction

BoClientSocketProtocol::BoClientSocketProtocol(const ServerConfig &server, const std::string &homeDir, int timeoutSec)
    : m_homeDir(homeDir), m_clientCertificateAnnounced(false), m_lastExitStatus(-1) {
  std::string error;
  m_socket = Socket::connect(server.host, server.port, timeoutSec, error);
  if (!m_socket.isValid()) {
    fatal(error == "Connection refused" ? 9 : 10, error);
  }
  m_welcome = readReply(1024);
  std::cout << "WELCOME " << trim(m_welcome) << "\n";
  if (!startsWith(trim(m_welcome), "Welcome to bo server")) {
    std::cout << "WARNING: are you sure that is bo server?\n";
  }
  bool tlsOffered = false;
  for (const std::string &line : split(m_welcome, '\n')) {
    tlsOffered = tlsOffered || startsWith(line, "TLS ");
    m_clientCertificateAnnounced = m_clientCertificateAnnounced || line == "MTLS";
  }
  bool tlsDisabled = toLower(trim(server.tls)) == "off";
  bool tlsPinned = !server.tls_fingerprint.empty();
  if (tlsDisabled) {
    if (tlsPinned) {
      fatal(12, "tls is 'off' in the config, but tls_fingerprint is set");
    }
  } else if (tlsOffered) {
    startTls(server);
  } else if (tlsPinned) {
    fatal(12, "The server does not support TLS, but tls_fingerprint is set in the config");
  }
}

void BoClientSocketProtocol::startTls(const ServerConfig &server) {
  if (!m_socket.sendAll("STARTTLS\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = readReply(1024);
  if (!startsWith(reply, "OK")) {
    fatal(12, "The server refused STARTTLS: [" + reply + "]");
  }
  std::string error;
  Identity identity = Identity::inDirectory(m_homeDir);
  std::string certPath;
  std::string keyPath;
  if (Tls::ensureIdentity(m_homeDir, error)) {
    certPath = identity.certPath; // shown to a server that asks for a client certificate
    keyPath = identity.keyPath;
  } else {
    std::cout << "WARNING: the identity of this machine could not be created (" << error
              << "): a server with authorized_keys will not accept this client\n";
  }
  TlsContext context = TlsContext::createClient(certPath, keyPath, error);
  if (!context.isValid() && !certPath.empty()) {
    std::cout << "WARNING: the identity could not be loaded (" << error
              << "): connecting without a client certificate\n";
    context = TlsContext::createClient("", "", error);
  }
  if (!m_socket.startTls(context, false, error)) {
    if (m_clientCertificateAnnounced) {
      error += " (the server requires a client certificate: the public key of this machine, 'bo config pubkey',"
               " must be in its authorized_keys)";
    }
    fatal(12, error);
  }
  std::string fingerprint;
  if (!m_socket.peerFingerprint(fingerprint)) {
    fatal(12, "The server did not show its TLS certificate");
  }
  std::cout << "TLS: " << Tls::version() << ", the server certificate sha256 " << fingerprint << "\n";
  if (!server.tls_fingerprint.empty() && server.tls_fingerprint != fingerprint) {
    fatal(
      12,
      "The fingerprint of the server certificate does not match the config: expected " + server.tls_fingerprint +
        ", got " + fingerprint
    );
  }
  std::string hash;
  if (!m_socket.peerPublicKeyHash(hash)) {
    fatal(12, "The public key of the server certificate could not be read");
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
  std::cout << "The server does not accept the key of this machine: it is not in the keys file of the server.\n"
               "Add this public key to the keys file of the server ('clients' in its bo-server.yml,\n"
               "auth_keys by default, next to bo-server.yml) and connect again:\n";
  std::string report;
  std::string error;
  if (Tls::publicKeyReport(m_homeDir, report, error)) {
    std::cout << "\n" << report << "\n";
  } else {
    std::cout << "The public key of this machine could not be made (" << error << ")\n";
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
