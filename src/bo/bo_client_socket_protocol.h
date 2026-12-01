#pragma once

#include <string>

#include "bo_config.h"
#include "bo_socket.h"

namespace bo {

// The client side of the protocol of bo (see docs/PROTOCOL.md).
// Connection problems are fatal: fatal() is called.
// The constructor connects, reads the welcome message and, when the server offers it,
// switches the connection to TLS (checking the pinned fingerprint) and authenticates
class BoClientSocketProtocol {
public:
  // homeDir: BO_HOME, for the identity of this machine (id.crt / id.key, shown to a server
  // that asks for a client certificate) and for known_hosts. timeoutSec: the send/receive
  // inactivity timeout (<= 0: no timeout)
  BoClientSocketProtocol(const ServerConfig &server, const std::string &homeDir, int timeoutSec);
  ~BoClientSocketProtocol();
  BoClientSocketProtocol(const BoClientSocketProtocol &) = delete;
  BoClientSocketProtocol &operator=(const BoClientSocketProtocol &) = delete;
  BoClientSocketProtocol(BoClientSocketProtocol &&other) noexcept;
  BoClientSocketProtocol &operator=(BoClientSocketProtocol &&other) noexcept;

  const std::string &welcome() const {
    return m_welcome;
  }

  void sendParam(const std::string &name, const std::string &value);
  void sendParam(const std::string &name, long long value);

  // The next action of the server ("ACTIONS_COMPLETED", "ACTION_..." or "" if the connection is lost)
  std::string actionRequest();

  // Reads the next part of the output of a remote command. Returns true while the output continues
  bool outputRequest();

  // The exit status of the last remote command or -1 if it is unknown
  int lastExitStatus() const {
    return m_lastExitStatus;
  }

  void sendFile(const std::string &filepath);

private:
  std::string readReply(size_t maxSize);
  void startTls(const ServerConfig &server);
  void authenticate(const ServerConfig &server);

  Socket m_socket;
  std::string m_welcome;
  std::string m_homeDir;
  bool m_clientCertificateAnnounced;
  int m_lastExitStatus;
};

} // namespace bo
