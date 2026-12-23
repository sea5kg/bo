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

#include <array>
#include <cstddef>
#include <cstdint>

namespace bo {

namespace crypto {

using Sha256Digest = std::array<uint8_t, 32>;

// SHA-256 (FIPS 180-4)
class Sha256 {
public:
  Sha256();

  void update(const void *data, size_t size);

  // The digest of everything so far. The object is not changed by it and can be updated further
  Sha256Digest digest() const;

  static Sha256Digest hash(const void *data, size_t size);

private:
  void compress(const uint8_t *block);

  uint32_t m_state[8];
  uint64_t m_size = 0; // the bytes so far
  uint8_t m_buffer[64];
  size_t m_buffered = 0;
};

// HMAC-SHA256 (RFC 2104)
Sha256Digest hmacSha256(const void *key, size_t keySize, const void *data, size_t dataSize);

// HKDF-SHA256 (RFC 5869): the pseudorandom key of the salt and the input key material
Sha256Digest hkdfExtract(const void *salt, size_t saltSize, const void *ikm, size_t ikmSize);

// HKDF-SHA256 (RFC 5869): outSize bytes of the output key material for the key prk and the
// information info. Returns false when more than 255 * 32 bytes are asked for
bool hkdfExpand(const Sha256Digest &prk, const void *info, size_t infoSize, uint8_t *out, size_t outSize);

} // namespace crypto

} // namespace bo
