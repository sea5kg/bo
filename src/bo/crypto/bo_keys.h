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

#include "bo/crypto/bo_noise.h"

namespace bo {

namespace crypto {

// The keys of X25519 as the files of bo keep them — the own crypto ('tls-impl: self-crypto'
// of the server, 'tls_impl' of the client). The private key is 32 bytes in base64 with
// comments above it; the public key is the block "-----BEGIN BO X25519 PUBLIC KEY-----" —
// what 'bo config pubkey' shows and what goes to the server as a file of its directory
// 'clients' (next to the PEM keys of openssl, when there are any)

// Where the keys of one side are
struct X25519KeyFiles {
  std::string keyPath; // the private key
  std::string pubPath; // the public key
};

// The keys of the client: id-x25519.key and id-x25519.pub in its BO_HOME
X25519KeyFiles clientKeyFiles(const std::string &homeDir);

std::string base64Encode(const void *data, size_t size);

// Decodes base64; the white space and the comments ('#' up to the end of the line) are
// ignored. Returns false when there is a wrong character
bool base64Decode(const std::string &text, std::vector<uint8_t> &out);

// The public key as its block, with the line ends
std::string publicKeyBlock(const std::array<uint8_t, 32> &publicKey);

// All the public keys in the blocks of a text: a file of 'clients' may have several of them,
// and the PEM blocks of openssl and comments besides
std::vector<std::array<uint8_t, 32>> publicKeysInText(const std::string &text);

// The fingerprint of a public key: SHA-256, 64 hex characters — what known_hosts and
// tls_fingerprint keep, the way it is with the certificate of openssl
std::string fingerprintOf(const std::array<uint8_t, 32> &publicKey);

// Reads the pair from the files. Returns false with the reason when a file is missing, is
// broken, or the public key is not of the private one
bool loadKeyPair(const X25519KeyFiles &files, X25519KeyPair &pair, std::string &error);

// Writes the pair: the private key is for the owner only
bool saveKeyPair(const X25519KeyFiles &files, const X25519KeyPair &pair, std::string &error);

// What 'bo config pubkey' says of the second key of a machine: the key of X25519 in BO_HOME
// is made when there is none. Returns false with the error
bool ownKeyReport(const std::string &homeDir, std::string &report, std::string &error);

// The pair in these files; the missing one is made. When only the private key is there, the
// public one is written from it; when there is no private key, the pair is made anew — a
// public key that lies there from another pair does not count any more
bool ensureKeyPair(const X25519KeyFiles &files, X25519KeyPair &pair, std::string &error);

} // namespace crypto

} // namespace bo
