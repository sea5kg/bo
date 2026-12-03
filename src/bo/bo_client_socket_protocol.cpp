#include "bo_client_socket_protocol.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include "bo_global.h"
#include "bo_utils.h"

namespace bo {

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
  bool authRequired = false;
  for (const std::string &line : split(m_welcome, '\n')) {
    tlsOffered = tlsOffered || startsWith(line, "TLS ");
    authRequired = authRequired || line == "AUTH";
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
  if (authRequired) {
    authenticate(server);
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
  std::string knownHosts = (std::filesystem::u8path(m_homeDir) / "known_hosts").u8string();
  if (!isFile(knownHosts)) {
    std::cout << "TLS: the server public key sha256 " << hash << " (not pinned: add it to " << knownHosts
              << " to trust only this key)\n";
    return;
  }
  std::vector<std::string> known;
  if (!Tls::publicKeyHashesFromFile(knownHosts, known, error)) {
    fatal(12, error);
  }
  if (std::find(known.begin(), known.end(), hash) == known.end()) {
    fatal(12, "The public key of the server (sha256 " + hash + ") is not in " + knownHosts);
  }
  std::cout << "TLS: the server public key sha256 " << hash << " (known_hosts)\n";
}

void BoClientSocketProtocol::authenticate(const ServerConfig &server) {
  if (server.auth_token.empty()) {
    fatal(13, "The server requires authentication: set 'auth_token' for it in the config");
  }
  if (server.auth_token.find_first_of(" \t\r\n") != std::string::npos) {
    fatal(13, "auth_token must not contain spaces or line breaks");
  }
  if (!m_socket.sendAll("AUTH " + server.auth_token + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = readReply(1024);
  if (!startsWith(reply, "ACCEPTED")) {
    fatal(13, "Authentication failed: wrong auth_token?");
  }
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

void BoClientSocketProtocol::sendParam(const std::string &name, const std::string &value) {
  std::string command = trim(trim(name) + " " + trim(value));
  if (!m_socket.sendAll(command + "\n")) {
    fatal(m_socket.timedOut() ? 558 : 551, m_socket.timedOut() ? "Socket timeout" : "Socket error");
  }
  std::string reply = readReply(1024);
  if (!startsWith(reply, "ACCEPTED")) {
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
