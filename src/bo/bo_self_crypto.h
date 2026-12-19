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

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "bo/bo_tls.h"
#include "bo/crypto/bo_noise.h"

namespace bo {

// The own crypto of bo on one connection ('tls-impl: self-crypto' of the server,
// 'tls_impl' of the client): the handshake Noise_XX_25519_ChaChaPoly_SHA256 of the Noise
// protocol, then the encrypted channel — behind the interface TlsSession, like TLS of
// OpenSSL (Tls). Nothing is said in the open: the first byte on the wire is the handshake
// already. Every message is a frame: 2 bytes of the length of the body (big-endian) and the
// body. The static key of the peer is learned in the handshake; whether it is trusted is for
// the caller to decide — the client: tls_fingerprint and known_hosts, the server: the
// clients directories (Socket::peerPublicKeyHash() is the fingerprint of that key)
class SelfCryptoSession : public TlsSession {
public:
  SelfCryptoSession();
  ~SelfCryptoSession() override;

  // Takes the static key of this side from the context. serverSide: the peer starts the
  // handshake. Returns false with the error when the context is not for the own crypto
  bool setup(BoSocketHandle socket, TlsContext &context, bool serverSide, std::string &error);

  // The three messages of the handshake. Returns false with the error (a timeout included)
  bool handshake(std::string &error);

  int read(char *buf, int maxSize) override;
  bool write(const char *buf, int size) override;
  bool peerFingerprint(std::string &fingerprint) const override;
  bool peerPublicKeyHash(std::string &hash) const override;

  // There is no notice of the end in this protocol: the channel is just dropped, and the
  // end of the data is the socket shut down for writing or closed by the caller (between
  // two frames: read() gives 0 from then on; in the middle of a frame it is a failure)
  void shutdown() override;
  bool closeNotify() override;
  bool timedOut() const override;

private:
  bool sendFrame(const std::vector<uint8_t> &frame, std::string &error);
  // A message of the handshake: the body without the length. It has to be of the expected
  // size (the messages carry no payload): another size is the peer of another protocol — said
  // at once by the length alone, not after the timeout
  bool receiveFrame(std::vector<uint8_t> &body, size_t expectedSize, std::string &error);
  // of the channel: what came goes to m_pending. The peer that closed the connection
  // between two frames is m_peerClosed (read() gives 0 from then on, like the end of TLS)
  bool receiveIntoChannel(std::string &error);
  bool fail(std::string &error, const std::string &reason);

  BoSocketHandle m_socket = BO_INVALID_SOCKET;
  bool m_serverSide = false;
  bool m_established = false; // the handshake is over
  bool m_dropped = false;     // a failure: nothing more goes through
  bool m_peerClosed = false;  // the peer closed the connection between two frames
  bool m_timedOut = false;
  crypto::NoiseHandshake m_handshake;
  crypto::NoiseChannel m_channel;
  std::vector<uint8_t> m_incoming; // the bytes of the peer that are not a whole frame of the handshake yet
  std::vector<uint8_t> m_pending;  // the decrypted bytes of the channel that were not read out yet
  size_t m_taken = 0;              // how much of m_pending was read out already
};

} // namespace bo
