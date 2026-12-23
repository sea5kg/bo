/**********************************************************************************
 *
 * bo v0.2.3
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

#pragma once

#include <string>

#include "bo_tls.h"
#include "bo/utils/bo_utils.h"

namespace bo {

// A TCP socket (client or accepted by a server) with buffered reading of lines
class Socket {
public:
  Socket();
  ~Socket();
  Socket(Socket &&other) noexcept;
  Socket &operator=(Socket &&other) noexcept;
  Socket(const Socket &) = delete;
  Socket &operator=(const Socket &) = delete;

  static Socket fromHandle(BoSocketHandle handle);

  bool isValid() const;

  // Connect to host:port (the host may be a name). timeoutSec is the send/receive
  // inactivity timeout (<= 0: no timeout). Returns false and fills the error:
  // "Cannot resolve host: x", "Connection refused" or "Socket error N"
  static Socket connect(const std::string &host, int port, int timeoutSec, std::string &error);

  void close();

  // Closes the connection without losing the last messages sent to the peer: sends
  // everything ("close_notify" in TLS), stops sending, reads and discards what the peer
  // is still sending until it closes by itself or the timeout expires, then closes.
  // Closing at once would reset the connection when the peer has sent something unread,
  // and the reset can discard the peer's not yet read data
  void closeGraceful(int drainTimeoutSec);

  // Makes the connection secure (the handshake at once: the protocol of bo has no
  // plaintext): TLS of OpenSSL or the own crypto of bo, as the context says. serverSide: the
  // peer starts the handshake. The context may be shared by connections. Returns false and
  // fills the error (a timeout included) if the upgrade failed
  bool startTls(TlsContext &context, bool serverSide, std::string &error);

  // SHA-256 of the certificate of the peer (hex), after a successful startTls(); with the
  // own crypto: the fingerprint of the static key of the peer
  bool peerFingerprint(std::string &fingerprint) const;

  // SHA-256 of the public key of the peer (hex); with TLS: of the peer's certificate, false
  // without a peer certificate; with the own crypto: the fingerprint of the static key of the
  // peer
  bool peerPublicKeyHash(std::string &hash) const;

  bool isTls() const {
    return m_tls != nullptr;
  }

  // Send/receive inactivity timeout in seconds (<= 0: no timeout)
  void setTimeouts(int timeoutSec);

  // Stops sending (the peer sees the end of the data), the receiving goes on
  bool shutdownWrite();

  // Stops the communication in both directions: a blocked recv() of another thread returns
  bool shutdownBoth();

  // > 0: number of the received bytes, 0: the peer closed the connection, -1: error or timeout
  int recv(std::string &data, size_t maxSize);

  // Like recv, but the data buffered by readLine() is consumed first
  int readSome(std::string &data, size_t maxSize);

  // Like recv, with the socket timeout set to waitMs for this call only (the previous one
  // is restored afterwards); -1 also on a timeout
  int recvFor(std::string &data, size_t maxSize, int waitMs);

  // 1: a line without '\n' is read, 0: the peer closed the connection,
  // -1: error, timeout or the line is longer than maxLength
  int readLine(std::string &line, size_t maxLength);

  // Returns false if the data could not be sent completely (error or timeout)
  bool sendAll(const std::string &data);

  bool timedOut() const {
    return m_timedOut;
  }
  bool tooLongLine() const {
    return m_tooLong;
  }

private:
  Socket(BoSocketHandle handle);

  void reset();
  void setReceiveTimeoutMs(int waitMs);

  BoSocketHandle m_handle;
  std::string m_buffer;
  TlsSession *m_tls; // TLS of OpenSSL, or the own crypto of bo
  int m_timeoutSec;
  bool m_timedOut;
  bool m_tooLong;
};

} // namespace bo
