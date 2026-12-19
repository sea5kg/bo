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

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bo {

namespace crypto {

constexpr size_t NOISE_KEY_SIZE = 32;     // a key, a hash and a public key of X25519
constexpr size_t NOISE_TAG_SIZE = 16;     // the tag at the end of an encrypted message
constexpr size_t NOISE_MAX_FRAME = 65535; // the encrypted message in a frame, the tag included
constexpr size_t NOISE_MAX_PAYLOAD = NOISE_MAX_FRAME - NOISE_TAG_SIZE;

// Overwrites the memory with zeros in a way the compiler can not throw away: for the keys
void secureWipe(void *memory, size_t size);

// A key pair of X25519: the private key and the public one. The private key is wiped when
// the pair goes away
struct X25519KeyPair {
  std::array<uint8_t, 32> privateKey{};
  std::array<uint8_t, 32> publicKey{};

  X25519KeyPair() = default;
  X25519KeyPair(const X25519KeyPair &other);
  X25519KeyPair &operator=(const X25519KeyPair &other);
  ~X25519KeyPair();
};

// The public key of the private one
std::array<uint8_t, 32> x25519PublicKey(const std::array<uint8_t, 32> &privateKey);

// A key pair made from the randomness of the system
bool makeX25519KeyPair(X25519KeyPair &pair, std::string &error);

// The shared secret of the private key of one side and the public key of the other. Returns
// false when the public key is not a good one: the secret would be nothing
bool x25519SharedSecret(
    std::array<uint8_t, 32> &secret, const std::array<uint8_t, 32> &privateKey,
    const std::array<uint8_t, 32> &publicKey
);

// ChaCha20-Poly1305 the way the Noise protocol uses it: a key of 32 bytes and the number of
// the message that goes next
class NoiseCipherState {
public:
  NoiseCipherState();
  ~NoiseCipherState();
  NoiseCipherState(const NoiseCipherState &) = delete;
  NoiseCipherState &operator=(const NoiseCipherState &) = delete;

  // false until a key is set: the messages of the handshake before the first key go in the open
  bool hasKey() const;

  // Encrypts the text as the next message with the associated data: the ciphertext with its
  // tag goes to cipher. Without a key the text goes as it is
  bool seal(
      std::vector<uint8_t> &cipher, const void *plain, size_t size, const void *associated, size_t associatedSize,
      std::string &error
  );

  // The other way round. Returns false when the tag is not right
  bool open(
      std::vector<uint8_t> &plain, const uint8_t *cipher, size_t size, const void *associated, size_t associatedSize,
      std::string &error
  );

private:
  friend class NoiseHandshake;

  void reset();
  void setKey(const uint8_t *key);

  std::array<uint8_t, 32> m_key{};
  bool m_hasKey = false;
  uint64_t m_nonce = 0;
};

// The encrypted channel after the handshake (made by NoiseHandshake::split). Every message is
// a frame: 2 bytes of the length of the encrypted payload (the tag included), big-endian, and
// then the payload itself. Sending and receiving may go on from different threads at the same
// time; two sends at once are not
class NoiseChannel {
public:
  NoiseChannel();
  ~NoiseChannel();
  NoiseChannel(const NoiseChannel &) = delete;
  NoiseChannel &operator=(const NoiseChannel &) = delete;

  // Encrypts the payload as one message of this side. size is not more than NOISE_MAX_PAYLOAD
  bool seal(std::vector<uint8_t> &frame, const void *payload, size_t size, std::string &error);

  // Gives the bytes that came from the peer — any number of them, a part of a frame included.
  // The payloads of the whole frames go to plaintext; nothing goes there until a whole frame
  // came. Returns false when a frame was not right: the channel is broken from then on
  bool open(const void *data, size_t size, std::vector<uint8_t> &plaintext, std::string &error);

  // A frame of the peer was not right: nothing that comes from the peer can be trusted any more
  bool isBroken() const;

  // Has the channel got its keys (after a handshake that is over)?
  bool isReady() const;

  // The peer started a frame that is not whole yet: the connection closed in the middle of
  // a frame is not the normal end of the data
  bool hasPartialFrame() const;

private:
  friend class NoiseHandshake;

  // a frame of the peer was not right: nothing is trusted from then on
  bool broken(std::string &error, const std::string &reason);

  NoiseCipherState m_sending;
  NoiseCipherState m_receiving;
  std::vector<uint8_t> m_incoming; // the bytes of the peer that are not a whole frame yet
  bool m_broken = false;
};

// The handshake Noise_XX_25519_ChaChaPoly_SHA256 of the Noise protocol framework
// (noiseprotocol.org): three messages, each side shows a static key, and both come to the
// same two channels — what one side encrypts with the other one decrypts with. The static
// key of the other side is learned during the handshake: whether it is trusted is for the
// caller to decide
class NoiseHandshake {
public:
  enum class Side { Initiator, Responder };

  // 32 characters: the handshake hash starts with the name itself
  static constexpr const char *PROTOCOL_NAME = "Noise_XX_25519_ChaChaPoly_SHA256";

  NoiseHandshake();
  ~NoiseHandshake();
  NoiseHandshake(const NoiseHandshake &) = delete;
  NoiseHandshake &operator=(const NoiseHandshake &) = delete;

  // Starts the handshake for this side with its static key. prologue: what both sides have
  // to give in the same way ("" — nothing). Returns false when the pair is not one: the
  // public key is not of the private one
  bool start(Side side, const X25519KeyPair &staticKey, const std::string &prologue, std::string &error);

  // The ephemeral key of this side is made from the randomness of the system; this gives it
  // instead — for the tests with the vectors of the protocol
  void setEphemeralKey(const X25519KeyPair &pair);

  // Writes the next message of this side (myTurn() has to be true) with the payload of at
  // most NOISE_MAX_PAYLOAD bytes. Returns false with the reason when it is not the turn of
  // this side, or the handshake failed before
  bool write(std::vector<uint8_t> &message, const void *payload, size_t size, std::string &error);

  // Takes the message of the other side; its payload goes to payload. Returns false when the
  // message is not right (too short, the tag is not the one of the data, the key of the other
  // side is not good): the handshake is failed from then on
  bool read(const uint8_t *message, size_t size, std::vector<uint8_t> &payload, std::string &error);

  // Is it the turn of this side to write? False before start() and once the handshake is over or failed
  bool myTurn() const;

  // Is the handshake over: split() can be called
  bool isComplete() const;

  // Did something go wrong? After that the handshake is of no use
  bool isFailed() const;

  // The static public key of the other side: hasPeerKey() says whether it is known already
  bool hasPeerKey() const;
  const std::array<uint8_t, 32> &peerKey() const;

  // Ends the handshake: channel gets the two keys — what this side encrypts with and what it
  // decrypts with; handshakeHash is the same on both sides (the fingerprint of this very
  // connection). The keys come from the chaining key alone, as in the official test vectors
  // of the protocol. Returns false when the handshake is not over
  bool split(NoiseChannel &channel, std::array<uint8_t, 32> &handshakeHash, std::string &error);

private:
  bool makeEphemeralKey(std::string &error);
  // the shared secret of the two keys feeds the cipher; a key that gives nothing fails the
  // handshake (what names the bad key)
  bool agrees(
      std::array<uint8_t, 32> &secret, const std::array<uint8_t, 32> &privateKey,
      const std::array<uint8_t, 32> &publicKey, const char *what, std::string &error
  );
  void mixKey(const std::array<uint8_t, 32> &secret);
  void mixHash(const void *data, size_t size);
  bool encryptWithHash(std::vector<uint8_t> &cipher, const void *plain, size_t size, std::string &error);
  bool decryptWithHash(std::vector<uint8_t> &plain, const uint8_t *cipher, size_t size, std::string &error);
  bool fail(std::string &error, const std::string &reason);

  bool m_started = false;
  Side m_side = Side::Initiator;
  int m_step = 0; // how many messages of the three were exchanged
  bool m_failed = false;
  X25519KeyPair m_static;    // the static key of this side
  X25519KeyPair m_ephemeral; // the ephemeral key of this side
  bool m_hasEphemeral = false;
  bool m_givenEphemeral = false; // setEphemeralKey() was called
  bool m_hasPeerKey = false;
  std::array<uint8_t, 32> m_peerKey{};  // the static public key of the other side
  std::array<uint8_t, 32> m_remoteEphemeral{}; // the ephemeral public key of the other side
  std::array<uint8_t, 32> m_chainingKey{};
  std::array<uint8_t, 32> m_hash{};
  NoiseCipherState m_cipher;
};

} // namespace crypto

} // namespace bo
