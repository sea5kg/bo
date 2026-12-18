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

#include "bo/crypto/bo_keys.h"

#include <cctype>
#include <cstring>
#include <filesystem>

#include "bo/crypto/bo_sha256.h"
#include "bo/utils/bo_utils.h"

namespace fs = std::filesystem;

namespace bo {

namespace crypto {

namespace {

constexpr const char *BEGIN = "-----BEGIN BO X25519 PUBLIC KEY-----";
constexpr const char *END = "-----END BO X25519 PUBLIC KEY-----";
constexpr const char *ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// the text without the comments ('#' up to the end of the line) and the white space
std::string squeezed(const std::string &text) {
  std::string out;
  bool comment = false;
  for (char c : text) {
    if (c == '\n') {
      comment = false;
      continue;
    }
    if (comment || c == '#') {
      comment = true;
      continue;
    }
    if (std::isspace(static_cast<unsigned char>(c)) == 0) {
      out += c;
    }
  }
  return out;
}

// the private key alone: the public one is made from it
bool loadPrivateKey(const std::string &path, X25519KeyPair &pair, std::string &error) {
  std::string text;
  if (!readFile(path, text)) {
    error = "the private key " + path + " is not found (or can not be read)";
    return false;
  }
  std::vector<uint8_t> bytes;
  if (!base64Decode(text, bytes) || bytes.size() != 32) {
    error = "the private key " + path + " is not a key of X25519 (32 bytes in base64)";
    return false;
  }
  std::memcpy(pair.privateKey.data(), bytes.data(), pair.privateKey.size());
  pair.publicKey = x25519PublicKey(pair.privateKey);
  return true;
}

} // namespace

X25519KeyFiles clientKeyFiles(const std::string &homeDir) {
  X25519KeyFiles files;
  files.keyPath = (fs::u8path(homeDir) / "id-x25519.key").u8string();
  files.pubPath = (fs::u8path(homeDir) / "id-x25519.pub").u8string();
  return files;
}

std::string base64Encode(const void *data, size_t size) {
  const uint8_t *bytes = static_cast<const uint8_t *>(data);
  std::string out;
  size_t i = 0;
  for (; i + 3 <= size; i += 3) {
    unsigned value = (static_cast<unsigned>(bytes[i]) << 16) |
                     (static_cast<unsigned>(bytes[i + 1]) << 8) | bytes[i + 2];
    out += ALPHABET[value >> 18];
    out += ALPHABET[(value >> 12) & 63];
    out += ALPHABET[(value >> 6) & 63];
    out += ALPHABET[value & 63];
  }
  if (size - i == 1) {
    unsigned value = static_cast<unsigned>(bytes[i]) << 16;
    out += ALPHABET[value >> 18];
    out += ALPHABET[(value >> 12) & 63];
    out += "==";
  } else if (size - i == 2) {
    unsigned value = (static_cast<unsigned>(bytes[i]) << 16) | (static_cast<unsigned>(bytes[i + 1]) << 8);
    out += ALPHABET[value >> 18];
    out += ALPHABET[(value >> 12) & 63];
    out += ALPHABET[(value >> 6) & 63];
    out += '=';
  }
  return out;
}

bool base64Decode(const std::string &text, std::vector<uint8_t> &out) {
  out.clear();
  std::string squeezedText = squeezed(text);
  if (squeezedText.size() % 4 != 0) {
    return false; // the length of base64 is a multiple of 4
  }
  unsigned value = 0;
  int bits = 0;
  bool padding = false;
  for (char c : squeezedText) {
    if (c == '=') {
      padding = true; // the padding: the end of the data
      continue;
    }
    const char *at = c == '\0' ? nullptr : std::strchr(ALPHABET, c);
    if (padding || at == nullptr) {
      out.clear();
      return false;
    }
    value = (value << 6) | static_cast<unsigned>(at - ALPHABET);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((value >> bits) & 0xff));
    }
  }
  return true;
}

std::string publicKeyBlock(const std::array<uint8_t, 32> &publicKey) {
  return std::string(BEGIN) + "\n" + base64Encode(publicKey.data(), publicKey.size()) + "\n" + END + "\n";
}

std::vector<std::array<uint8_t, 32>> publicKeysInText(const std::string &text) {
  std::vector<std::array<uint8_t, 32>> keys;
  size_t at = 0;
  for (;;) {
    size_t begin = text.find(BEGIN, at);
    if (begin == std::string::npos) {
      return keys;
    }
    size_t end = text.find(END, begin);
    if (end == std::string::npos) {
      return keys;
    }
    std::vector<uint8_t> bytes;
    std::string body = text.substr(begin + std::strlen(BEGIN), end - begin - std::strlen(BEGIN));
    if (base64Decode(body, bytes) && bytes.size() == 32) {
      std::array<uint8_t, 32> publicKey{};
      std::memcpy(publicKey.data(), bytes.data(), publicKey.size());
      keys.push_back(publicKey);
    }
    at = end + std::strlen(END);
  }
}

std::string fingerprintOf(const std::array<uint8_t, 32> &publicKey) {
  Sha256Digest digest = Sha256::hash(publicKey.data(), publicKey.size());
  static const char *digits = "0123456789abcdef";
  std::string hex;
  for (uint8_t byte : digest) {
    hex += digits[byte >> 4];
    hex += digits[byte & 15];
  }
  return hex;
}

bool loadKeyPair(const X25519KeyFiles &files, X25519KeyPair &pair, std::string &error) {
  error.clear();
  if (!loadPrivateKey(files.keyPath, pair, error)) {
    return false;
  }
  std::string text;
  if (!readFile(files.pubPath, text)) {
    error = "the public key " + files.pubPath + " is not found (or can not be read)";
    return false;
  }
  std::vector<std::array<uint8_t, 32>> keys = publicKeysInText(text);
  if (keys.empty()) {
    error = "there is no public key of X25519 in " + files.pubPath;
    return false;
  }
  if (keys[0] != pair.publicKey) {
    error = "the public key " + files.pubPath + " is not of the private key " + files.keyPath;
    return false;
  }
  return true;
}

bool saveKeyPair(const X25519KeyFiles &files, const X25519KeyPair &pair, std::string &error) {
  error.clear();
  std::string text = "# bo: the private key of this machine for the own crypto (tls-impl: self-crypto).\n"
                     "# Keep it secret: whoever has it is this machine for the others.\n"
                     "# X25519, 32 bytes in base64\n";
  text += base64Encode(pair.privateKey.data(), pair.privateKey.size()) + "\n";
  if (!writeFile(files.keyPath, text)) {
    error = "could not write the private key " + files.keyPath;
    return false;
  }
  setFileMode(files.keyPath, 0600);
  if (!writeFile(files.pubPath, publicKeyBlock(pair.publicKey))) {
    error = "could not write the public key " + files.pubPath;
    removeFile(files.keyPath);
    return false;
  }
  return true;
}

bool ownKeyReport(const std::string &homeDir, std::string &report, std::string &error) {
  X25519KeyFiles files = clientKeyFiles(homeDir);
  X25519KeyPair pair;
  if (!ensureKeyPair(files, pair, error)) {
    return false;
  }
  report = "The key of this machine for the own crypto of bo (a server with 'tls-impl: self-crypto'):\n"
           "Public key: " +
           files.pubPath + "\n"
                           "Public key sha256: " +
           fingerprintOf(pair.publicKey) + "\n\n" + publicKeyBlock(pair.publicKey);
  return true;
}

bool ensureKeyPair(const X25519KeyFiles &files, X25519KeyPair &pair, std::string &error) {
  error.clear();
  if (isFile(files.keyPath) && isFile(files.pubPath)) {
    return loadKeyPair(files, pair, error);
  }
  if (isFile(files.keyPath)) {
    // the public key was lost (or is of another pair): it is the one of the private key
    if (!loadPrivateKey(files.keyPath, pair, error)) {
      return false;
    }
    if (!writeFile(files.pubPath, publicKeyBlock(pair.publicKey))) {
      error = "could not write the public key " + files.pubPath;
      return false;
    }
    return true;
  }
  // no private key: a new pair (a public key of another pair that lies there is replaced)
  if (!makeX25519KeyPair(pair, error)) {
    error = "the key pair could not be made: " + error;
    return false;
  }
  return saveKeyPair(files, pair, error);
}

} // namespace crypto

} // namespace bo
