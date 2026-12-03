#pragma once

#include <string>

#include "bo_config.h"
#include "bo_socket.h"

namespace bo {

// the answer of the server to a sent file
enum class FileReply { Accepted, Skipped };

// The client side of the protocol of bo (see docs/PROTOCOL.md).
// Connection problems are fatal: fatal() is called.
// The constructor connects, reads the welcome message and, when the server offers it,
// switches the connection to TLS (checking the pinned fingerprint and the key of the server)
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

  // Sends the file. Skipped: the server could not move the file into place (it is locked or
  // not writable) and goes on with the other files; the reason is in lastSkipReason()
  FileReply sendFile(const std::string &filepath);

  const std::string &lastSkipReason() const {
    return m_skipReason;
  }

private:
  std::string readReply(size_t maxSize);
  void startTls(const ServerConfig &server);
  // the server does not accept the key of this machine: show the key and where to add it
  void explainRefusedKey();
  // after startTls(): is the key of the server trusted, or does the user trust it now?
  void checkServerKey(const ServerConfig &server, const std::string &hash);

  Socket m_socket;
  std::string m_welcome;
  std::string m_homeDir;
  std::string m_skipReason;
  bool m_clientCertificateAnnounced;
  int m_lastExitStatus;
};

} // namespace bo
