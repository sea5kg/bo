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

#include "bo/crypto/bo_sha256.h"

#include <cstring>
#include <vector>

namespace bo {

namespace crypto {

namespace {

// the first 32 bits of the fractional parts of the cube roots of the first 64 primes
constexpr uint32_t ROUND_CONSTANTS[64] = {
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

// the first 32 bits of the fractional parts of the square roots of the first 8 primes
constexpr uint32_t INITIAL_STATE[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

inline uint32_t rotateRight(uint32_t value, int bits) {
  return (value >> bits) | (value << (32 - bits));
}

inline uint32_t readBigEndian32(const uint8_t *bytes) {
  return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
         (static_cast<uint32_t>(bytes[2]) << 8) | static_cast<uint32_t>(bytes[3]);
}

} // namespace

Sha256::Sha256() {
  std::memcpy(m_state, INITIAL_STATE, sizeof(m_state));
}

void Sha256::compress(const uint8_t *block) {
  uint32_t w[64];
  for (int i = 0; i < 16; i++) {
    w[i] = readBigEndian32(block + 4 * i);
  }
  for (int i = 16; i < 64; i++) {
    uint32_t s0 = rotateRight(w[i - 15], 7) ^ rotateRight(w[i - 15], 18) ^ (w[i - 15] >> 3);
    uint32_t s1 = rotateRight(w[i - 2], 17) ^ rotateRight(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = m_state[0];
  uint32_t b = m_state[1];
  uint32_t c = m_state[2];
  uint32_t d = m_state[3];
  uint32_t e = m_state[4];
  uint32_t f = m_state[5];
  uint32_t g = m_state[6];
  uint32_t h = m_state[7];
  for (int i = 0; i < 64; i++) {
    uint32_t s1 = rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25);
    uint32_t choice = (e & f) ^ (~e & g);
    uint32_t t1 = h + s1 + choice + ROUND_CONSTANTS[i] + w[i];
    uint32_t s0 = rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22);
    uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
    uint32_t t2 = s0 + majority;
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  m_state[0] += a;
  m_state[1] += b;
  m_state[2] += c;
  m_state[3] += d;
  m_state[4] += e;
  m_state[5] += f;
  m_state[6] += g;
  m_state[7] += h;
}

void Sha256::update(const void *data, size_t size) {
  const uint8_t *bytes = static_cast<const uint8_t *>(data);
  m_size += size;
  while (size > 0) {
    size_t taken = 64 - m_buffered;
    if (taken > size) {
      taken = size;
    }
    std::memcpy(m_buffer + m_buffered, bytes, taken);
    m_buffered += taken;
    bytes += taken;
    size -= taken;
    if (m_buffered == 64) {
      compress(m_buffer);
      m_buffered = 0;
    }
  }
}

Sha256Digest Sha256::digest() const {
  Sha256 finishing = *this;
  uint8_t last[128]; // at the most: the 0x80, 63 zeros and the length — or all that in a block of its own
  size_t used = 0;
  last[used++] = 0x80;
  // The length of the message in bits goes into the last 8 bytes of the block. A block of its
  // own is needed when the 0x80 does not leave room for the 8 bytes
  size_t padding = m_buffered < 56 ? 55 - m_buffered : 119 - m_buffered;
  std::memset(last + used, 0, padding);
  used += padding;
  uint64_t bits = m_size * 8;
  for (int i = 0; i < 8; i++) {
    last[used++] = static_cast<uint8_t>(bits >> (56 - 8 * i));
  }
  finishing.update(last, used);
  Sha256Digest out;
  for (int i = 0; i < 8; i++) {
    out[4 * i] = static_cast<uint8_t>(finishing.m_state[i] >> 24);
    out[4 * i + 1] = static_cast<uint8_t>(finishing.m_state[i] >> 16);
    out[4 * i + 2] = static_cast<uint8_t>(finishing.m_state[i] >> 8);
    out[4 * i + 3] = static_cast<uint8_t>(finishing.m_state[i]);
  }
  return out;
}

Sha256Digest Sha256::hash(const void *data, size_t size) {
  Sha256 sha;
  sha.update(data, size);
  return sha.digest();
}

Sha256Digest hmacSha256(const void *key, size_t keySize, const void *data, size_t dataSize) {
  uint8_t block[64];
  std::memset(block, 0, sizeof(block));
  static const uint8_t nothing = 0; // an empty key may come with a null pointer
  const uint8_t *keyBytes = keySize > 0 ? static_cast<const uint8_t *>(key) : &nothing;
  if (keySize > sizeof(block)) {
    Sha256Digest hashed = Sha256::hash(keyBytes, keySize);
    std::memcpy(block, hashed.data(), hashed.size());
  } else {
    std::memcpy(block, keyBytes, keySize);
  }
  uint8_t inner[64];
  uint8_t outer[64];
  for (size_t i = 0; i < sizeof(block); i++) {
    inner[i] = static_cast<uint8_t>(block[i] ^ 0x36);
    outer[i] = static_cast<uint8_t>(block[i] ^ 0x5c);
  }
  // H(innerPad | data), then H(outerPad | that)
  Sha256 sha;
  sha.update(inner, sizeof(inner));
  sha.update(data, dataSize);
  Sha256Digest innerDigest = sha.digest();
  sha = Sha256();
  sha.update(outer, sizeof(outer));
  sha.update(innerDigest.data(), innerDigest.size());
  return sha.digest();
}

Sha256Digest hkdfExtract(const void *salt, size_t saltSize, const void *ikm, size_t ikmSize) {
  return hmacSha256(salt, saltSize, ikm, ikmSize);
}

bool hkdfExpand(const Sha256Digest &prk, const void *info, size_t infoSize, uint8_t *out, size_t outSize) {
  if (outSize > 255 * 32) {
    return false;
  }
  // T(i) = HMAC(prk, T(i-1) | info | i), the first T(0) being empty
  static const uint8_t nothing = 0; // no information may come with a null pointer
  const uint8_t *infoBytes = infoSize > 0 ? static_cast<const uint8_t *>(info) : &nothing;
  std::vector<uint8_t> input;
  input.reserve(32 + infoSize + 1);
  uint8_t previous[32];
  size_t done = 0;
  for (uint8_t counter = 1; done < outSize; counter++) {
    input.clear();
    if (done > 0) {
      input.insert(input.end(), previous, previous + 32);
    }
    input.insert(input.end(), infoBytes, infoBytes + infoSize);
    input.push_back(counter);
    Sha256Digest part = hmacSha256(prk.data(), prk.size(), input.data(), input.size());
    std::memcpy(previous, part.data(), 32);
    size_t taken = outSize - done < 32 ? outSize - done : 32;
    std::memcpy(out + done, part.data(), taken);
    done += taken;
  }
  return true;
}

} // namespace crypto

} // namespace bo
