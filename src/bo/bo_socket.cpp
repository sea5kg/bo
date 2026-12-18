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

#include "bo_socket.h"

#include <algorithm>

#include "bo_self_crypto.h"
#include <cstdint>
#include <cstring>

namespace bo {

namespace {
constexpr size_t RECV_CHUNK = 65536;
} // namespace

Socket::Socket()
    : m_handle(BO_INVALID_SOCKET), m_buffer(), m_tls(nullptr), m_timeoutSec(0), m_timedOut(false), m_tooLong(false) {
}

Socket::Socket(BoSocketHandle handle)
    : m_handle(handle), m_buffer(), m_tls(nullptr), m_timeoutSec(0), m_timedOut(false), m_tooLong(false) {
  if (m_handle != BO_INVALID_SOCKET) {
    // request/response protocol: a message must not wait for the ack of the previous one (Nagle)
    int nodelay = 1;
    setsockopt(m_handle, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
  }
}

Socket::~Socket() {
  close();
}

Socket::Socket(Socket &&other) noexcept
    : m_handle(other.m_handle), m_buffer(std::move(other.m_buffer)), m_tls(other.m_tls),
      m_timeoutSec(other.m_timeoutSec), m_timedOut(other.m_timedOut), m_tooLong(other.m_tooLong) {
  other.m_handle = BO_INVALID_SOCKET;
  other.m_buffer.clear();
  other.m_tls = nullptr;
}

Socket &Socket::operator=(Socket &&other) noexcept {
  if (this != &other) {
    close();
    m_handle = other.m_handle;
    m_buffer = std::move(other.m_buffer);
    m_tls = other.m_tls;
    m_timeoutSec = other.m_timeoutSec;
    m_timedOut = other.m_timedOut;
    m_tooLong = other.m_tooLong;
    other.m_handle = BO_INVALID_SOCKET;
    other.m_buffer.clear();
    other.m_tls = nullptr;
  }
  return *this;
}

Socket Socket::fromHandle(BoSocketHandle handle) {
  return Socket(handle);
}

bool Socket::isValid() const {
  return m_handle != BO_INVALID_SOCKET;
}

void Socket::reset() {
  m_timedOut = false;
  m_tooLong = false;
}

void Socket::close() {
  if (m_tls != nullptr) {
    m_tls->shutdown();
    delete m_tls;
    m_tls = nullptr;
  }
  if (m_handle != BO_INVALID_SOCKET) {
    CLOSE_SOCKET(m_handle);
    m_handle = BO_INVALID_SOCKET;
  }
  m_buffer.clear();
}

bool Socket::shutdownWrite() {
  if (!isValid()) {
    return false;
  }
  if (m_tls != nullptr) {
    m_tls->closeNotify(); // in TLS the end of the data is said with "close_notify"
  }
  return ::shutdown(m_handle, SHUTDOWN_WRITE) == 0;
}

bool Socket::shutdownBoth() {
  if (!isValid()) {
    return false;
  }
#ifdef _WIN32
  return ::shutdown(m_handle, SD_BOTH) == 0;
#else
  return ::shutdown(m_handle, SHUT_RDWR) == 0;
#endif
}

void Socket::closeGraceful(int drainTimeoutSec) {
  if (!isValid()) {
    close();
    return;
  }
  if (m_tls != nullptr) {
    m_tls->shutdown(); // "close_notify" of TLS
  }
  shutdown(m_handle, SHUTDOWN_WRITE);
  m_buffer.clear();
  setReceiveTimeoutMs(drainTimeoutSec > 0 ? drainTimeoutSec * 1000 : 1000);
  char buf[4096];
  while (::recv(m_handle, buf, sizeof(buf), 0) > 0) {
    // everything is discarded: the peer is just allowed to finish sending
  }
  close();
}

bool Socket::startTls(TlsContext &context, bool serverSide, std::string &error) {
  if (!isValid()) {
    error = "The connection is closed";
    return false;
  }
  if (!m_buffer.empty()) {
    error = "Unexpected data received before the TLS handshake";
    return false;
  }
  if (m_tls != nullptr) {
    error = "The connection already uses TLS";
    return false;
  }
  TlsSession *session = nullptr;
  if (context.impl() == TlsImpl::selfCrypto) {
    SelfCryptoSession *own = new SelfCryptoSession();
    if (own->setup(m_handle, context, serverSide, error) && own->handshake(error)) {
      session = own;
    } else {
      delete own;
    }
  } else {
    Tls *tls = new Tls();
    if (tls->setup(m_handle, context, serverSide, error) && tls->handshake(error)) {
      session = tls;
    } else {
      delete tls;
    }
  }
  if (session == nullptr) {
    return false;
  }
  m_tls = session;
  return true;
}

bool Socket::peerFingerprint(std::string &fingerprint) const {
  return m_tls != nullptr && m_tls->peerFingerprint(fingerprint);
}

bool Socket::peerPublicKeyHash(std::string &hash) const {
  return m_tls != nullptr && m_tls->peerPublicKeyHash(hash);
}

void Socket::setTimeouts(int timeoutSec) {
  m_timeoutSec = timeoutSec;
  if (timeoutSec <= 0 || !isValid()) {
    return;
  }
#ifdef _WIN32
  DWORD tv = static_cast<DWORD>(timeoutSec) * 1000; // milliseconds
  setsockopt(m_handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
  setsockopt(m_handle, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
#else
  struct timeval tv;
  tv.tv_sec = timeoutSec;
  tv.tv_usec = 0;
  setsockopt(m_handle, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  setsockopt(m_handle, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

void Socket::setReceiveTimeoutMs(int waitMs) {
  if (!isValid()) {
    return;
  }
#ifdef _WIN32
  DWORD tv = static_cast<DWORD>(waitMs);
  setsockopt(m_handle, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
#else
  struct timeval tv;
  tv.tv_sec = waitMs / 1000;
  tv.tv_usec = (waitMs % 1000) * 1000;
  setsockopt(m_handle, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
}

// ---------------------------------------------------------------------
// connect

Socket Socket::connect(const std::string &host, int port, int timeoutSec, std::string &error) {
  struct addrinfo hints;
  std::memset(&hints, 0, sizeof(hints));
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  struct addrinfo *res = nullptr;
  if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || res == nullptr) {
    error = "Cannot resolve host: " + host;
    return Socket();
  }
  sockaddr_in addr;
  std::memset(&addr, 0, sizeof(addr));
  std::memcpy(&addr, res->ai_addr, sizeof(addr) < res->ai_addrlen ? sizeof(addr) : res->ai_addrlen);
  freeaddrinfo(res);
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(port));

  BoSocketHandle handle = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (handle == BO_INVALID_SOCKET) {
    error = "Socket creation failed";
    return Socket();
  }
  if (::connect(handle, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
    int err = SOCKET_ERRNO;
    CLOSE_SOCKET(handle);
    if (err == ECONNREFUSED_WIN) {
      error = "Connection refused";
    } else {
      error = "Socket error " + std::to_string(err);
    }
    return Socket();
  }
  Socket sock(handle);
  sock.setTimeouts(timeoutSec);
  return sock;
}

// ---------------------------------------------------------------------
// recv

int Socket::recv(std::string &data, size_t maxSize) {
  reset();
  data.clear();
  if (!isValid()) {
    return -1;
  }
  if (maxSize == 0) {
    return -1;
  }
  char buf[RECV_CHUNK];
  size_t n = std::min(maxSize, sizeof(buf));
  int r;
  if (m_tls != nullptr) {
    r = m_tls->read(buf, static_cast<int>(n));
    if (r > 0) {
      data.assign(buf, static_cast<size_t>(r));
    } else {
      data.clear();
      if (r < 0) {
        m_timedOut = m_tls->timedOut();
      }
    }
    return r;
  }
  r = ::recv(m_handle, buf, static_cast<int>(n), 0);
  if (r > 0) {
    data.assign(buf, static_cast<size_t>(r));
    return r;
  }
  if (r < 0) {
    int err = SOCKET_ERRNO;
    m_timedOut = (err == EAGAIN_WIN || err == ETIMEDOUT_WIN);
    if (err == ECONNRESET_WIN || err == ECONNABORTED_WIN || err == EPIPE_WIN) {
      return 0; // the peer closed the connection without reading everything
    }
  }
  return r;
}

int Socket::recvFor(std::string &data, size_t maxSize, int waitMs) {
  setReceiveTimeoutMs(waitMs);
  int r = recv(data, maxSize);
  setTimeouts(m_timeoutSec);
  return r;
}

int Socket::readSome(std::string &data, size_t maxSize) {
  if (!m_buffer.empty()) {
    reset();
    size_t n = std::min(maxSize, m_buffer.size());
    data = m_buffer.substr(0, n);
    m_buffer.erase(0, n);
    return static_cast<int>(n);
  }
  return recv(data, maxSize);
}

// ---------------------------------------------------------------------
// readLine

int Socket::readLine(std::string &line, size_t maxLength) {
  reset();
  for (;;) {
    size_t pos = m_buffer.find('\n');
    if (pos != std::string::npos) {
      line = m_buffer.substr(0, pos);
      m_buffer.erase(0, pos + 1);
      return 1;
    }
    if (m_buffer.size() > maxLength) {
      m_tooLong = true;
      return -1;
    }
    std::string chunk;
    int r = recv(chunk, RECV_CHUNK);
    if (r < 0) {
      return -1;
    }
    if (r == 0) {
      if (m_buffer.empty()) {
        line.clear();
        return 0;
      }
      line = m_buffer;
      m_buffer.clear();
      return 1;
    }
    m_buffer += chunk;
  }
}

// ---------------------------------------------------------------------
// sendAll

bool Socket::sendAll(const std::string &data) {
  reset();
  if (!isValid()) {
    return false;
  }
  size_t sent = 0;
  while (sent < data.size()) {
    size_t n = std::min(data.size() - sent, static_cast<size_t>(1024 * 1024));
    if (m_tls != nullptr) {
      n = std::min(n, static_cast<size_t>(16 * 1024)); // one TLS record
      if (!m_tls->write(data.data() + sent, static_cast<int>(n))) {
        m_timedOut = m_tls->timedOut();
        return false;
      }
      sent += n;
      continue;
    }
    int r = ::send(m_handle, data.data() + sent, static_cast<int>(n), 0);
    if (r < 0) {
      int err = SOCKET_ERRNO;
      m_timedOut = (err == EAGAIN_WIN || err == ETIMEDOUT_WIN);
      return false;
    }
    if (r == 0) {
      return false;
    }
    sent += static_cast<size_t>(r);
  }
  return true;
}

} // namespace bo
