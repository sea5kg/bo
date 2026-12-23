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

#include "bo/crypto/bo_noise.h"

#include <cstring>

#include "bo/crypto/bo_random.h"
#include "bo/crypto/bo_sha256.h"
#include "monocypher.h"

namespace bo {

namespace crypto {

namespace {

constexpr size_t CHACHA_NONCE_SIZE = 12;

// a shared secret: wiped when it goes out of scope
struct SharedSecret {
  std::array<uint8_t, 32> bytes{};

  ~SharedSecret() {
    secureWipe(bytes.data(), bytes.size());
  }
};

// the nonce of a message: 32 zero bits, then the number of the message (little-endian)
void nonceOf(uint64_t number, uint8_t nonce[CHACHA_NONCE_SIZE]) {
  std::memset(nonce, 0, CHACHA_NONCE_SIZE);
  for (int i = 0; i < 8; i++) {
    nonce[4 + i] = static_cast<uint8_t>(number >> (8 * i));
  }
}

void feed(crypto_poly1305_ctx &context, const void *data, size_t size) {
  // a message of zero bytes may come with a null pointer: the authenticator gets an address
  static const uint8_t nothing = 0;
  crypto_poly1305_update(&context, size > 0 ? static_cast<const uint8_t *>(data) : &nothing, size);
}

// The tag of the associated data and the ciphertext: ad | the zeros up to a multiple of 16 |
// the ciphertext | the zeros up to a multiple of 16 | the length of ad | the length of the
// ciphertext (8 bytes each, little-endian) — the original ChaCha20-Poly1305 construction
void tagOf(
    uint8_t tag[NOISE_TAG_SIZE], const uint8_t authenticatorKey[32], const void *ad, size_t adSize,
    const uint8_t *cipher, size_t cipherSize
) {
  static const uint8_t zeros[16] = {0};
  crypto_poly1305_ctx context;
  crypto_poly1305_init(&context, authenticatorKey);
  feed(context, ad, adSize);
  feed(context, zeros, (16 - adSize % 16) % 16);
  feed(context, cipher, cipherSize);
  feed(context, zeros, (16 - cipherSize % 16) % 16);
  uint8_t lengths[16];
  for (int i = 0; i < 8; i++) {
    lengths[i] = static_cast<uint8_t>(adSize >> (8 * i));
    lengths[8 + i] = static_cast<uint8_t>(cipherSize >> (8 * i));
  }
  crypto_poly1305_update(&context, lengths, sizeof(lengths));
  crypto_poly1305_final(&context, tag);
  secureWipe(&context, sizeof(context));
}

// the key of the authenticator of a message: the first 32 bytes of the block number 0
void authenticatorKeyOf(uint8_t authenticatorKey[32], const uint8_t key[32], const uint8_t nonce[CHACHA_NONCE_SIZE]) {
  static const uint8_t zeros[32] = {0};
  crypto_chacha20_ietf(authenticatorKey, zeros, sizeof(zeros), key, nonce, 0);
}

} // namespace

// ---------------------------------------------------------------------
// keys of X25519

void secureWipe(void *memory, size_t size) {
  crypto_wipe(memory, size);
}

X25519KeyPair::X25519KeyPair(const X25519KeyPair &other) = default;

X25519KeyPair &X25519KeyPair::operator=(const X25519KeyPair &other) = default;

X25519KeyPair::~X25519KeyPair() {
  secureWipe(privateKey.data(), privateKey.size());
}

std::array<uint8_t, 32> x25519PublicKey(const std::array<uint8_t, 32> &privateKey) {
  std::array<uint8_t, 32> publicKey{};
  crypto_x25519_public_key(publicKey.data(), privateKey.data());
  return publicKey;
}

bool makeX25519KeyPair(X25519KeyPair &pair, std::string &error) {
  if (!randomBytes(pair.privateKey.data(), pair.privateKey.size(), error)) {
    return false;
  }
  pair.publicKey = x25519PublicKey(pair.privateKey);
  return true;
}

bool x25519SharedSecret(
    std::array<uint8_t, 32> &secret, const std::array<uint8_t, 32> &privateKey,
    const std::array<uint8_t, 32> &publicKey
) {
  crypto_x25519(secret.data(), privateKey.data(), publicKey.data());
  // a public key of a small order gives nothing: such a key is refused
  static const uint8_t nothing[32] = {0};
  return crypto_verify32(secret.data(), nothing) != 0;
}

// ---------------------------------------------------------------------
// the cipher of one direction

NoiseCipherState::NoiseCipherState() = default;

NoiseCipherState::~NoiseCipherState() {
  secureWipe(m_key.data(), m_key.size());
}

bool NoiseCipherState::hasKey() const {
  return m_hasKey;
}

void NoiseCipherState::reset() {
  secureWipe(m_key.data(), m_key.size());
  m_hasKey = false;
  m_nonce = 0;
}

void NoiseCipherState::setKey(const uint8_t *key) {
  std::memcpy(m_key.data(), key, m_key.size());
  m_hasKey = true;
  m_nonce = 0;
}

bool NoiseCipherState::seal(
    std::vector<uint8_t> &cipher, const void *plain, size_t size, const void *associated, size_t associatedSize,
    std::string &error
) {
  error.clear();
  cipher.clear();
  static const uint8_t nothing = 0;
  const uint8_t *plainBytes = size > 0 ? static_cast<const uint8_t *>(plain) : &nothing;
  if (!m_hasKey) {
    cipher.assign(plainBytes, plainBytes + size); // no key yet: the text goes as it is
    return true;
  }
  if (m_nonce == UINT64_MAX) {
    error = "the numbers of the messages are used up";
    return false;
  }
  uint8_t nonce[CHACHA_NONCE_SIZE];
  nonceOf(m_nonce, nonce);
  m_nonce++;
  // the text is encrypted from the block number 1
  uint8_t authenticatorKey[32];
  authenticatorKeyOf(authenticatorKey, m_key.data(), nonce);
  cipher.resize(size + NOISE_TAG_SIZE);
  crypto_chacha20_ietf(cipher.data(), plainBytes, size, m_key.data(), nonce, 1);
  tagOf(cipher.data() + size, authenticatorKey, associated, associatedSize, cipher.data(), size);
  secureWipe(authenticatorKey, sizeof(authenticatorKey));
  return true;
}

bool NoiseCipherState::open(
    std::vector<uint8_t> &plain, const uint8_t *cipher, size_t size, const void *associated, size_t associatedSize,
    std::string &error
) {
  error.clear();
  plain.clear();
  if (!m_hasKey) {
    plain.assign(cipher, cipher + size);
    return true;
  }
  if (size < NOISE_TAG_SIZE) {
    error = "the message is shorter than the tag";
    return false;
  }
  if (m_nonce == UINT64_MAX) {
    error = "the numbers of the messages are used up";
    return false;
  }
  size_t textSize = size - NOISE_TAG_SIZE;
  uint8_t nonce[CHACHA_NONCE_SIZE];
  nonceOf(m_nonce, nonce);
  uint8_t authenticatorKey[32];
  authenticatorKeyOf(authenticatorKey, m_key.data(), nonce);
  uint8_t tag[NOISE_TAG_SIZE];
  tagOf(tag, authenticatorKey, associated, associatedSize, cipher, textSize);
  secureWipe(authenticatorKey, sizeof(authenticatorKey));
  if (crypto_verify16(tag, cipher + textSize) != 0) {
    error = "the tag of the message is not right: the data was changed, or the keys differ";
    return false;
  }
  m_nonce++;
  plain.resize(textSize);
  crypto_chacha20_ietf(plain.data(), cipher, textSize, m_key.data(), nonce, 1);
  return true;
}

// ---------------------------------------------------------------------
// the channel

NoiseChannel::NoiseChannel() = default;

NoiseChannel::~NoiseChannel() = default;

bool NoiseChannel::seal(std::vector<uint8_t> &frame, const void *payload, size_t size, std::string &error) {
  error.clear();
  frame.clear();
  if (!m_sending.hasKey()) {
    error = "the channel has no keys yet";
    return false;
  }
  if (size > NOISE_MAX_PAYLOAD) {
    error = "the payload is longer than " + std::to_string(NOISE_MAX_PAYLOAD) + " bytes";
    return false;
  }
  std::vector<uint8_t> cipher;
  if (!m_sending.seal(cipher, payload, size, nullptr, 0, error)) {
    return false;
  }
  frame.reserve(2 + cipher.size());
  frame.push_back(static_cast<uint8_t>(cipher.size() >> 8));
  frame.push_back(static_cast<uint8_t>(cipher.size()));
  frame.insert(frame.end(), cipher.begin(), cipher.end());
  return true;
}

bool NoiseChannel::open(const void *data, size_t size, std::vector<uint8_t> &plaintext, std::string &error) {
  error.clear();
  plaintext.clear();
  if (m_broken) {
    error = "the channel is broken: a frame of the peer was not right before";
    return false;
  }
  if (!m_receiving.hasKey()) {
    error = "the channel has no keys yet";
    return false;
  }
  const uint8_t *bytes = static_cast<const uint8_t *>(data);
  m_incoming.insert(m_incoming.end(), bytes, bytes + size);
  size_t used = 0;
  std::vector<uint8_t> part;
  while (m_incoming.size() - used >= 2) {
    size_t length = (static_cast<size_t>(m_incoming[used]) << 8) | m_incoming[used + 1];
    if (length < NOISE_TAG_SIZE) {
      return broken(error, "a frame of the peer is shorter than the tag");
    }
    if (m_incoming.size() - used < 2 + length) {
      break; // the rest of the frame is not here yet
    }
    if (!m_receiving.open(part, m_incoming.data() + used + 2, length, nullptr, 0, error)) {
      return broken(error, "a frame of the peer is not right: " + error);
    }
    plaintext.insert(plaintext.end(), part.begin(), part.end());
    used += 2 + length;
  }
  m_incoming.erase(m_incoming.begin(), m_incoming.begin() + static_cast<std::ptrdiff_t>(used));
  return true;
}

bool NoiseChannel::broken(std::string &error, const std::string &reason) {
  m_broken = true;
  m_incoming.clear();
  error = reason;
  return false;
}

bool NoiseChannel::hasPartialFrame() const {
  return !m_incoming.empty();
}

bool NoiseChannel::isBroken() const {
  return m_broken;
}

bool NoiseChannel::isReady() const {
  return m_sending.hasKey() && m_receiving.hasKey();
}

// ---------------------------------------------------------------------
// the handshake

NoiseHandshake::NoiseHandshake() = default;

NoiseHandshake::~NoiseHandshake() {
  secureWipe(m_peerKey.data(), m_peerKey.size());
  secureWipe(m_remoteEphemeral.data(), m_remoteEphemeral.size());
  secureWipe(m_chainingKey.data(), m_chainingKey.size());
  secureWipe(m_hash.data(), m_hash.size());
}

bool NoiseHandshake::fail(std::string &error, const std::string &reason) {
  m_failed = true;
  error = reason;
  return false;
}

bool NoiseHandshake::start(Side side, const X25519KeyPair &staticKey, const std::string &prologue, std::string &error) {
  error.clear();
  m_started = false;
  m_step = 0;
  m_failed = false;
  m_hasEphemeral = false;
  m_hasPeerKey = false;
  if (x25519PublicKey(staticKey.privateKey) != staticKey.publicKey) {
    error = "the key pair is not one: the public key is not of the private one";
    return false;
  }
  m_side = side;
  m_static = staticKey;
  // the hash starts with the name of the handshake, zero-padded to 32 bytes (a longer name
  // would be hashed)
  size_t nameLength = std::strlen(PROTOCOL_NAME);
  std::memset(m_hash.data(), 0, m_hash.size());
  if (nameLength <= m_hash.size()) {
    std::memcpy(m_hash.data(), PROTOCOL_NAME, nameLength);
  } else {
    m_hash = Sha256::hash(PROTOCOL_NAME, nameLength);
  }
  m_chainingKey = m_hash;
  m_cipher.reset();
  mixHash(prologue.data(), prologue.size());
  m_started = true;
  return true;
}

void NoiseHandshake::setEphemeralKey(const X25519KeyPair &pair) {
  m_ephemeral = pair;
  m_givenEphemeral = true;
}

bool NoiseHandshake::makeEphemeralKey(std::string &error) {
  if (m_hasEphemeral) {
    return true;
  }
  if (m_givenEphemeral) {
    m_hasEphemeral = true;
    return true;
  }
  m_hasEphemeral = makeX25519KeyPair(m_ephemeral, error);
  return m_hasEphemeral;
}

void NoiseHandshake::mixKey(const std::array<uint8_t, 32> &secret) {
  // the chaining key and the key of the cipher: 64 bytes of the output for the secret
  Sha256Digest pseudoRandom = hkdfExtract(m_chainingKey.data(), m_chainingKey.size(), secret.data(), secret.size());
  uint8_t out[64];
  hkdfExpand(pseudoRandom, nullptr, 0, out, sizeof(out));
  std::memcpy(m_chainingKey.data(), out, 32);
  m_cipher.setKey(out + 32);
  secureWipe(out, sizeof(out));
  secureWipe(pseudoRandom.data(), pseudoRandom.size());
}

void NoiseHandshake::mixHash(const void *data, size_t size) {
  Sha256 sha;
  sha.update(m_hash.data(), m_hash.size());
  sha.update(data, size);
  m_hash = sha.digest();
}

bool NoiseHandshake::encryptWithHash(
    std::vector<uint8_t> &cipher, const void *plain, size_t size, std::string &error
) {
  if (!m_cipher.seal(cipher, plain, size, m_hash.data(), m_hash.size(), error)) {
    return fail(error, "the message could not be encrypted: " + error);
  }
  mixHash(cipher.data(), cipher.size());
  return true;
}

bool NoiseHandshake::decryptWithHash(
    std::vector<uint8_t> &plain, const uint8_t *cipher, size_t size, std::string &error
) {
  if (!m_cipher.open(plain, cipher, size, m_hash.data(), m_hash.size(), error)) {
    return fail(
        error, "the message of the other side could not be read: " + error +
                   " (another key, or the data was changed on the way)"
    );
  }
  mixHash(cipher, size);
  return true;
}

bool NoiseHandshake::agrees(
    std::array<uint8_t, 32> &secret, const std::array<uint8_t, 32> &privateKey,
    const std::array<uint8_t, 32> &publicKey, const char *what, std::string &error
) {
  if (!x25519SharedSecret(secret, privateKey, publicKey)) {
    return fail(error, std::string(what) + " is not a good one");
  }
  mixKey(secret);
  return true;
}

bool NoiseHandshake::write(std::vector<uint8_t> &message, const void *payload, size_t size, std::string &error) {
  message.clear();
  if (!m_started) {
    error = "the handshake is not started";
    return false;
  }
  if (m_failed) {
    error = "the handshake failed already";
    return false;
  }
  if (m_step >= 3) {
    error = "the handshake is over";
    return false;
  }
  if (!myTurn()) {
    error = "it is the turn of the other side";
    return false;
  }
  if (size > NOISE_MAX_PAYLOAD) {
    error = "the payload is longer than " + std::to_string(NOISE_MAX_PAYLOAD) + " bytes";
    return false;
  }
  if (!makeEphemeralKey(error)) {
    return fail(error, "the ephemeral key could not be made: " + error);
  }
  const bool initiator = m_side == Side::Initiator;
  std::vector<uint8_t> part;
  SharedSecret secret;
  if (m_step == 0 && initiator) {
    // -> e
    message.assign(m_ephemeral.publicKey.begin(), m_ephemeral.publicKey.end());
    mixHash(m_ephemeral.publicKey.data(), m_ephemeral.publicKey.size());
  } else if (m_step == 1 && !initiator) {
    // <- e, ee, s, es
    message.assign(m_ephemeral.publicKey.begin(), m_ephemeral.publicKey.end());
    mixHash(m_ephemeral.publicKey.data(), m_ephemeral.publicKey.size());
    // ee: the ephemeral keys of the two sides
    if (!agrees(
        secret.bytes, m_ephemeral.privateKey, m_remoteEphemeral, "the ephemeral key of the other side", error
    )) {
      return false;
    }
    // s: the static key of this side, encrypted already
    if (!encryptWithHash(part, m_static.publicKey.data(), m_static.publicKey.size(), error)) {
      return false;
    }
    message.insert(message.end(), part.begin(), part.end());
    // es: the ephemeral key of the initiator with the static key of this side
    if (!agrees(
            secret.bytes, m_static.privateKey, m_remoteEphemeral, "the ephemeral key of the other side", error
        )) {
      return false;
    }
  } else if (m_step == 2 && initiator) {
    // -> s, se
    if (!encryptWithHash(part, m_static.publicKey.data(), m_static.publicKey.size(), error)) {
      return false;
    }
    message.insert(message.end(), part.begin(), part.end());
    // se: the static key of this side with the ephemeral key of the responder
    if (!agrees(secret.bytes, m_static.privateKey, m_remoteEphemeral, "the ephemeral key of the other side", error)) {
      return false;
    }
  } else {
    return fail(error, "the handshake is not started");
  }
  if (!encryptWithHash(part, payload, size, error)) {
    return false;
  }
  message.insert(message.end(), part.begin(), part.end());
  m_step++;
  return true;
}

bool NoiseHandshake::read(const uint8_t *message, size_t size, std::vector<uint8_t> &payload, std::string &error) {
  payload.clear();
  if (!m_started) {
    error = "the handshake is not started";
    return false;
  }
  if (m_failed) {
    error = "the handshake failed already";
    return false;
  }
  if (m_step >= 3) {
    error = "the handshake is over";
    return false;
  }
  if (myTurn()) {
    error = "it is the turn of this side to write";
    return false;
  }
  const bool initiator = m_side == Side::Initiator;
  size_t head = 0; // the bytes of the handshake itself: the payload follows them
  SharedSecret secret;
  std::vector<uint8_t> part;
  if (m_step == 0 && !initiator) {
    // -> e
    head = 32;
    if (size < head) {
      return fail(error, "the first message of the handshake is too short");
    }
    std::memcpy(m_remoteEphemeral.data(), message, head);
    mixHash(m_remoteEphemeral.data(), m_remoteEphemeral.size());
  } else if (m_step == 1 && initiator) {
    // <- e, ee, s, es
    head = 32 + 32 + NOISE_TAG_SIZE;
    if (size < head) {
      return fail(error, "the second message of the handshake is too short");
    }
    std::memcpy(m_remoteEphemeral.data(), message, 32);
    mixHash(m_remoteEphemeral.data(), m_remoteEphemeral.size());
    // ee: the ephemeral keys of the two sides
    if (!agrees(
        secret.bytes, m_ephemeral.privateKey, m_remoteEphemeral, "the ephemeral key of the other side", error
    )) {
      return false;
    }
    // s: the static key of the other side
    if (!decryptWithHash(part, message + 32, 32 + NOISE_TAG_SIZE, error)) {
      return false;
    }
    std::memcpy(m_peerKey.data(), part.data(), m_peerKey.size());
    m_hasPeerKey = true;
    // es: the ephemeral key of this side with the static key of the other side
    if (!agrees(secret.bytes, m_ephemeral.privateKey, m_peerKey, "the static key of the other side", error)) {
      return false;
    }
  } else if (m_step == 2 && !initiator) {
    // -> s, se
    head = 32 + NOISE_TAG_SIZE;
    if (size < head) {
      return fail(error, "the third message of the handshake is too short");
    }
    if (!decryptWithHash(part, message, head, error)) {
      return false;
    }
    std::memcpy(m_peerKey.data(), part.data(), m_peerKey.size());
    m_hasPeerKey = true;
    // se: the ephemeral key of this side with the static key of the other side
    if (!agrees(secret.bytes, m_ephemeral.privateKey, m_peerKey, "the static key of the other side", error)) {
      return false;
    }
  } else {
    return fail(error, "the handshake is not started");
  }
  if (!decryptWithHash(payload, message + head, size - head, error)) {
    return false;
  }
  m_step++;
  return true;
}

bool NoiseHandshake::myTurn() const {
  if (!m_started || m_failed || m_step >= 3) {
    return false;
  }
  const bool initiator = m_side == Side::Initiator;
  return (m_step % 2 == 0) == initiator;
}

bool NoiseHandshake::isComplete() const {
  return m_started && !m_failed && m_step >= 3;
}

bool NoiseHandshake::isFailed() const {
  return m_failed;
}

bool NoiseHandshake::hasPeerKey() const {
  return m_hasPeerKey;
}

const std::array<uint8_t, 32> &NoiseHandshake::peerKey() const {
  return m_peerKey;
}

bool NoiseHandshake::split(NoiseChannel &channel, std::array<uint8_t, 32> &handshakeHash, std::string &error) {
  error.clear();
  if (!isComplete()) {
    error = m_failed ? "the handshake failed: there are no keys to get" : "the handshake is not over";
    return false;
  }
  // Two keys out of the chaining key alone, the way the official test vectors of the protocol
  // do it (noise-c, Cacophony): the first is what the initiator sends with, the second is
  // what the responder sends with. The hash of the handshake is given apart
  static const uint8_t nothing = 0;
  Sha256Digest pseudoRandom = hkdfExtract(m_chainingKey.data(), m_chainingKey.size(), &nothing, 0);
  uint8_t out[64];
  hkdfExpand(pseudoRandom, nullptr, 0, out, sizeof(out));
  const bool initiator = m_side == Side::Initiator;
  channel.m_sending.setKey(initiator ? out : out + 32);
  channel.m_receiving.setKey(initiator ? out + 32 : out);
  secureWipe(out, sizeof(out));
  secureWipe(pseudoRandom.data(), pseudoRandom.size());
  channel.m_broken = false;
  channel.m_incoming.clear();
  handshakeHash = m_hash;
  return true;
}

} // namespace crypto

} // namespace bo
