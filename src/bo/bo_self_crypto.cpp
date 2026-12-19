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

#include "bo_self_crypto.h"

#include <algorithm>
#include <cstring>

#include "bo/crypto/bo_keys.h"

namespace bo {

namespace {

// What both sides give to the handshake as the prologue: the same on the two sides, or the
// handshake fails. Binds it to bo and to this version of the exchange
constexpr const char *PROLOGUE = "bo self-crypto 1";

// The sizes of the three messages of the handshake (they carry no payload): the ephemeral
// key; it, the static key and the two tags; the static key and a tag
constexpr size_t HANDSHAKE_MESSAGE_SIZE[] = {32, 96, 64};

} // namespace

SelfCryptoSession::SelfCryptoSession() = default;

SelfCryptoSession::~SelfCryptoSession() = default;

bool SelfCryptoSession::fail(std::string &error, const std::string &reason) {
  m_dropped = true;
  error = reason;
  return false;
}

bool SelfCryptoSession::setup(BoSocketHandle socket, TlsContext &context, bool serverSide, std::string &error) {
  error.clear();
  m_socket = socket;
  m_serverSide = serverSide;
  if (context.impl() != TlsImpl::selfCrypto || !context.isValid()) {
    return fail(error, "The context is not for the own crypto of bo");
  }
  return m_handshake.start(
      serverSide ? crypto::NoiseHandshake::Side::Responder : crypto::NoiseHandshake::Side::Initiator, context.m_ownKey,
      PROLOGUE, error
  );
}

bool SelfCryptoSession::sendFrame(const std::vector<uint8_t> &frame, std::string &error) {
  size_t sent = 0;
  while (sent < frame.size()) {
    int r = static_cast<int>(::send(m_socket, reinterpret_cast<const char *>(frame.data() + sent),
                                    static_cast<int>(frame.size() - sent), 0));
    if (r > 0) {
      sent += static_cast<size_t>(r);
      continue;
    }
    if (r < 0) {
      int err = SOCKET_ERRNO;
      m_timedOut = (err == EAGAIN_WIN || err == ETIMEDOUT_WIN);
    }
    return fail(error, m_timedOut ? "the socket timed out" : "the peer closed the connection");
  }
  return true;
}

bool SelfCryptoSession::receiveFrame(std::vector<uint8_t> &body, size_t expectedSize, std::string &error) {
  body.clear();
  for (;;) {
    if (m_incoming.size() >= 2) {
      size_t length = (static_cast<size_t>(m_incoming[0]) << 8) | m_incoming[1];
      if (length != expectedSize) {
        // TLS of openssl starts with 0x16 0x03 (a record of the handshake): 5635 as the length
        return fail(
            error,
            m_serverSide ? "the client does not speak the own crypto of bo (tls_impl: self-crypto in the config "
                            "of the client?)"
                         : "the server does not speak the own crypto of bo (tls-impl: self-crypto in bo-server.yml "
                            "of the server?)"
        );
      }
      if (m_incoming.size() >= 2 + length) {
        body.assign(m_incoming.begin() + 2, m_incoming.begin() + 2 + static_cast<std::ptrdiff_t>(length));
        m_incoming.erase(m_incoming.begin(), m_incoming.begin() + 2 + static_cast<std::ptrdiff_t>(length));
        return true;
      }
    }
    uint8_t buf[16384];
    int r = static_cast<int>(::recv(m_socket, reinterpret_cast<char *>(buf), sizeof(buf), 0));
    if (r > 0) {
      m_incoming.insert(m_incoming.end(), buf, buf + r);
      continue;
    }
    if (r < 0) {
      int err = SOCKET_ERRNO;
      m_timedOut = (err == EAGAIN_WIN || err == ETIMEDOUT_WIN);
    }
    return fail(error, m_timedOut ? "the handshake timed out" : "the peer closed the connection in the handshake");
  }
}

bool SelfCryptoSession::handshake(std::string &error) {
  error.clear();
  m_timedOut = false;
  size_t exchanged = 0; // the messages of the handshake exchanged so far: 0, 1, 2
  while (!m_handshake.isComplete()) {
    if (m_handshake.myTurn()) {
      std::vector<uint8_t> message;
      if (!m_handshake.write(message, nullptr, 0, error)) {
        return fail(error, "the handshake failed: " + error);
      }
      std::vector<uint8_t> frame;
      frame.push_back(static_cast<uint8_t>(message.size() >> 8));
      frame.push_back(static_cast<uint8_t>(message.size()));
      frame.insert(frame.end(), message.begin(), message.end());
      if (!sendFrame(frame, error)) {
        return false;
      }
      exchanged++;
      continue;
    }
    std::vector<uint8_t> message;
    std::vector<uint8_t> payload;
    if (!receiveFrame(message, HANDSHAKE_MESSAGE_SIZE[exchanged], error)) {
      return false;
    }
    if (!m_handshake.read(message.data(), message.size(), payload, error)) {
      return fail(error, "the handshake failed: " + error);
    }
    exchanged++;
  }
  std::array<uint8_t, 32> handshakeHash{};
  if (!m_handshake.split(m_channel, handshakeHash, error)) {
    return fail(error, "the handshake failed: " + error);
  }
  m_incoming.clear();
  m_established = true;
  return true;
}

bool SelfCryptoSession::receiveIntoChannel(std::string &error) {
  uint8_t buf[65536];
  int r = static_cast<int>(::recv(m_socket, reinterpret_cast<char *>(buf), sizeof(buf), 0));
  if (r > 0) {
    if (m_channel.open(buf, static_cast<size_t>(r), m_pending, error)) {
      return true;
    }
    return fail(error, "a frame of the peer is not right: " + error);
  }
  if (r == 0) {
    // The peer closed the connection. Between two frames it is the normal end of the data
    // (there is no notice of the end in this protocol); in the middle of a frame the frame
    // is lost, and that is a failure
    if (m_channel.hasPartialFrame()) {
      return fail(error, "the peer closed the connection in the middle of a frame");
    }
    m_peerClosed = true;
    return false;
  }
  if (r < 0) {
    int err = SOCKET_ERRNO;
    m_timedOut = (err == EAGAIN_WIN || err == ETIMEDOUT_WIN);
  }
  return false; // timed out (the timeout is told by timedOut())
}

int SelfCryptoSession::read(char *buf, int maxSize) {
  m_timedOut = false;
  if (m_peerClosed) {
    return 0;
  }
  if (!m_established || m_dropped || maxSize <= 0) {
    return -1;
  }
  while (m_taken >= m_pending.size()) { // the next frame(s)
    m_pending.clear();
    m_taken = 0;
    std::string error;
    if (!receiveIntoChannel(error)) {
      return m_peerClosed ? 0 : -1;
    }
  }
  size_t n = std::min(static_cast<size_t>(maxSize), m_pending.size() - m_taken);
  std::memcpy(buf, m_pending.data() + m_taken, n);
  m_taken += n;
  return static_cast<int>(n);
}

bool SelfCryptoSession::write(const char *buf, int size) {
  m_timedOut = false;
  if (size <= 0) {
    return size == 0;
  }
  if (!m_established || m_dropped) {
    return false;
  }
  std::vector<uint8_t> frame;
  std::string error;
  return m_channel.seal(frame, buf, static_cast<size_t>(size), error) && sendFrame(frame, error);
}

bool SelfCryptoSession::peerFingerprint(std::string &fingerprint) const {
  return peerPublicKeyHash(fingerprint);
}

bool SelfCryptoSession::peerPublicKeyHash(std::string &hash) const {
  hash.clear();
  if (!m_established || !m_handshake.hasPeerKey()) {
    return false;
  }
  hash = crypto::fingerprintOf(m_handshake.peerKey());
  return true;
}

void SelfCryptoSession::shutdown() {
  m_established = false;
}

bool SelfCryptoSession::closeNotify() {
  return m_established && !m_dropped;
}

bool SelfCryptoSession::timedOut() const {
  return m_timedOut;
}

} // namespace bo
