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

#include <array>
#include <cstdint>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "bo/crypto/bo_keys.h"
#include "bo/crypto/bo_noise.h"
#include "bo/crypto/bo_random.h"
#include "bo/crypto/bo_sha256.h"
#include "bo/utils/bo_utils.h"

// The own crypto of bo ('tls-impl: self-crypto'): SHA-256, HMAC and HKDF, the randomness of
// the system, X25519, and the handshake Noise_XX_25519_ChaChaPoly_SHA256 with its channel —
// on the vectors of the RFCs and on the official vectors of the Noise protocol. A fast test
// without the server. The exit code is 0 when every check passed.

namespace fs = std::filesystem;

using bo::crypto::NoiseChannel;
using bo::crypto::NoiseHandshake;
using bo::crypto::Sha256;
using bo::crypto::Sha256Digest;
using bo::crypto::X25519KeyFiles;
using bo::crypto::X25519KeyPair;

namespace {

int g_ok = 0;
std::vector<std::string> g_failed;

bool contains(const std::string &text, const std::string &part) {
  return text.find(part) != std::string::npos;
}

bool check(bool ok, const std::string &message) {
  std::cout << (ok ? "OK: " : "FAIL: ") << message << "\n";
  if (ok) {
    g_ok++;
  } else {
    g_failed.push_back(message);
  }
  return ok;
}

std::string withGot(const std::string &message, const std::string &got) {
  return message + " (got '" + got + "')";
}

int hexDigit(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

std::vector<uint8_t> hexToBytes(const std::string &hex) {
  std::vector<uint8_t> bytes;
  for (size_t i = 0; i + 1 < hex.size(); i += 2) {
    bytes.push_back(static_cast<uint8_t>((hexDigit(hex[i]) << 4) | hexDigit(hex[i + 1])));
  }
  return bytes;
}

std::string bytesToHex(const void *data, size_t size) {
  static const char *digits = "0123456789abcdef";
  const uint8_t *bytes = static_cast<const uint8_t *>(data);
  std::string hex;
  for (size_t i = 0; i < size; i++) {
    hex += digits[bytes[i] >> 4];
    hex += digits[bytes[i] & 15];
  }
  return hex;
}

std::string textOf(const std::string &hex) {
  std::vector<uint8_t> bytes = hexToBytes(hex);
  return std::string(bytes.begin(), bytes.end());
}

std::array<uint8_t, 32> keyOf(const std::string &hex) {
  std::array<uint8_t, 32> key{};
  std::vector<uint8_t> bytes = hexToBytes(hex);
  std::memcpy(key.data(), bytes.data(), bytes.size() < 32 ? bytes.size() : 32);
  return key;
}

X25519KeyPair pairOf(const std::string &privateHex) {
  X25519KeyPair pair;
  pair.privateKey = keyOf(privateHex);
  pair.publicKey = bo::crypto::x25519PublicKey(pair.privateKey);
  return pair;
}

std::string shortName(const std::string &text) {
  return text.size() <= 24 ? text : text.substr(0, 24) + "...";
}

// the vectors of the test
struct ShaVector {
  const char *message;
  const char *digest;
};
struct Boundary {
  size_t size;
  const char *digest;
};
struct MacVector {
  const char *key;
  const char *data;
  const char *mac;
};
struct HkdfVector {
  const char *ikm;
  const char *salt;
  const char *info;
  const char *prk;
  const char *okm;
};
struct NoiseVector {
  const char *name;
  const char *prologue;
  const char *initiatorStatic;
  const char *initiatorEphemeral;
  const char *responderStatic;
  const char *responderEphemeral;
  const char *payloads[6];
  const char *ciphers[6];
  const char *handshakeHash;
};

// SHA-256: the messages and digests of FIPS 180-2, appendix B, and of NIST (the 896-bit one)
const ShaVector SHA_VECTORS[] = {
    {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
    {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
    {
 "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
 "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
    {
 "abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrs"
     "mnopqrstnopqrstu",
 "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1"},
};
const char *const SHA_MILLION = "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"; // a million of 'a'
// The lengths around the size of the block (64 bytes) and of two blocks: the digest of the first
// n bytes of 0, 1, 2, ..., 250, 0, 1, ...
const Boundary SHA_BOUNDARIES[] = {
    {1, "6e340b9cffb37a989ca544e6bb780a2c78901d3fb33738768511a30617afa01d"},
    {55, "463eb28e72f82e0a96c0a4cc53690c571281131f672aa229e0d45ae59b598b59"},
    {56, "da2ae4d6b36748f2a318f23e7ab1dfdf45acdc9d049bd80e59de82a60895f562"},
    {57, "2fe741af801cc238602ac0ec6a7b0c3a8a87c7fc7d7f02a3fe03d1c12eac4d8f"},
    {63, "29af2686fd53374a36b0846694cc342177e428d1647515f078784d69cdb9e488"},
    {64, "fdeab9acf3710362bd2658cdc9a29e8f9c757fcf9811603a8c447cd1d9151108"},
    {65, "4bfd2c8b6f1eec7a2afeb48b934ee4b2694182027e6d0fc075074f2fabb31781"},
    {119, "da18797ed7c3a777f0847f429724a2d8cd5138e6ed2895c3fa1a6d39d18f7ec6"},
    {120, "f52b23db1fbb6ded89ef42a23ce0c8922c45f25c50b568a93bf1c075420bbb7c"},
    {127, "92ca0fa6651ee2f97b884b7246a562fa71250fedefe5ebf270d31c546bfea976"},
    {128, "471fb943aa23c511f6f72f8d1652d9c880cfa392ad80503120547703e56a2be5"},
    {129, "5099c6a56203f9687f7d33f4bfdf576d31dc91f6b695ecea38b2770c87631135"},
    {1000, "4e4c294b331f7a2099a379bec34b9f9fc03dc46ab465d998f4d683da53487e6d"},
    {1024, "2bce1ba628720664be4b9fdd77aae0678e5f0f3f02fc6ff641ec879094f6a404"},
};
const char *const SHA_BOUNDARY_DATA =
"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f"
    "303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f"
    "606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f"
    "909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf"
    "c0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeef"
    "f0f1f2f3f4f5f6f7f8f9fa000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324"
    "25262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f5051525354"
    "55565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f8081828384"
    "85868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4"
    "b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4"
    "e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fa000102030405060708090a0b0c0d0e0f10111213141516171819"
    "1a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f40414243444546474849"
    "4a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f70717273747576777879"
    "7a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9"
    "aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9"
    "dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fa000102030405060708090a0b0c0d0e"
    "0f101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e"
    "3f404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e"
    "6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e"
    "9fa0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdce"
    "cfd0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fa00010203"
    "0405060708090a0b0c0d0e0f10111213";
// HMAC-SHA256: the seven cases of RFC 4231, section 4 (the key, the data, the mac)
const MacVector HMAC_VECTORS[] = {
    {
"0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b",
"4869205468657265",
"b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"},
    {
"4a656665",
"7768617420646f2079612077616e7420666f72206e6f7468696e673f",
"5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
    {
"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
"dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd",
"773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"},
    {
"0102030405060708090a0b0c0d0e0f1011121314",
"cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc",
"0a8864801c0bb6f0c4aacb8c63bf5a23682d5adb4f5882fec02eda84d4e6daca"},
    {
"0101010101010101010101010101010101010101",
"cdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcd",
"884b6750df482000343346a4718fa9e56ac72ed76f3ff71241e5d7f964062d32"},
    {
"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
"54657374205573696e67204c6172676572205468616e20426c6f636b2d53697a65204b6579202d2048617368204b6579204669727374",
"60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"},
    {
"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
"5468697320697320612074657374207573696e672061206c6172676572207468616e20626c6f636b2d73697a65206b65"
     "7920616e642061206c6172676572207468616e20626c6f636b2d73697a6520646174612e20546865206b6579206e6565"
     "647320746f20626520686173686564206265666f7265206265696e6720757365642062792074686520484d414320616c"
     "676f726974686d2e",
"9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"},
};
// HKDF-SHA256: the three cases of RFC 5869, appendix A (the input, the salt, the information, the
// pseudorandom key, the output)
const HkdfVector HKDF_VECTORS[] = {
    {
"0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b",
"000102030405060708090a0b0c",
"f0f1f2f3f4f5f6f7f8f9",
"077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5",
"3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865",
    },
    {
"000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
        "0000000000000000000000000000000000000000000000000000000000000000",
"606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f"
        "909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
"b0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d9dadbdcdddedf"
        "e0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
"8891e8069a219afd124d318ec808e4cd2805c9fd7ee4e631e3b35b7ff30426a5",
"e622f0a1b100d7ab10e9d655cdcb2b49f32e4393fcd52f921cbd7b78b5d89bca91412acea55cbd8bd99d5e990e4e9969"
        "c2dd277eb825612b03707516d14f809ecc52a9516bcd4234a17dd813d4c2939fa293",
    },
    {
"0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b",
"",
"",
"19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04",
"8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8",
    },
};
// The official test vectors of Noise_XX_25519_ChaChaPoly_SHA256 (tests/vector of noise-c):
// the same keys with two prologues, written by noise-c and by Cacophony. messages: three of
// the handshake, then three of the channel (the responder, the initiator, the responder)
const NoiseVector NOISE_VECTORS[] = {
    {
        "noise-c",
"50726f6c6f677565313233",
"e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1",
"893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a",
"4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893",
"bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b",
        {
"4c756477696720766f6e204d69736573",
"4d757272617920526f746862617264",
"462e20412e20486179656b",
"4361726c204d656e676572",
"4a65616e2d426170746973746520536179",
"457567656e2042f6686d20766f6e2042617765726b",
        },
        {
"ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c79444c756477696720766f6e204d69736573",
"95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f14480884381cbad1f276e038c48378ffce2b65285"
            "e08d6b68aaa3629a5a8639392490e5b94a6d8798832d5372f220f161d9c2df035528f8982ffe09be9b5c412f8a0db5d2"
            "1351f20af1370d0bf8ef1a8c59a30e",
"c7195ffacac1307ff99046f219750fc47693e23c3cb08b89c2af808b444850a8589981dfbd651e6ff4724a781cc2aa61"
            "58c9fea0d4ec82a286427484c5b8c8123a7a6002b1de9f9775fc97",
"96763ed773f8e47bb3712f0e29b3060ffc956ffc146cee53d5e1df",
"3e40f15f6f3a46ae446b253bf8b1d9ffb6ed9b174d272328ff91a7e2e5c79c07f5",
"eb3f3515110702e047a6c9da4478b6ead94873c11c0f2d710ddb3f09fce024b3a58502ae3f",
        },
"852a28d2146785c54bd8334f4e460c80d7fe4fd0cc5bc0abef2a24a3c4d44d5f"
    },
    {
        "cacophony",
"4a6f686e2047616c74",
"e61ef9919cde45dd5f82166404bd08e38bceb5dfdfded0a34c8df7ed542214d1",
"893e28b9dc6ca8d611ab664754b8ceb7bac5117349a4439a6b0569da977c464a",
"4a3acbfdb163dec651dfa3194dece676d437029c62a408b4c5ea9114246e4893",
"bbdb4cdbd309f1a1f2e1456967fe288cadd6f712d65dc7b7793d5e63da6b375b",
        {
"4c756477696720766f6e204d69736573",
"4d757272617920526f746862617264",
"462e20412e20486179656b",
"4361726c204d656e676572",
"4a65616e2d426170746973746520536179",
"457567656e2042f6686d20766f6e2042617765726b",
        },
        {
"ca35def5ae56cec33dc2036731ab14896bc4c75dbb07a61f879f8e3afa4c79444c756477696720766f6e204d69736573",
"95ebc60d2b1fa672c1f46a8aa265ef51bfe38e7ccb39ec5be34069f14480884381cbad1f276e038c48378ffce2b65285"
            "e08d6b68aaa3629a5a8639392490e5b9bd5269c2f1e4f488ed8831161f19b7815528f8982ffe09be9b5c412f8a0db50f"
            "8814c7194e83f23dbd8d162c9326ad",
"c7195ffacac1307ff99046f219750fc47693e23c3cb08b89c2af808b444850a80ae475b9df0f169ae80a89be0865b57f"
            "58c9fea0d4ec82a286427402f113e4b6ae769a1d95941d49b25030",
"96763ed773f8e47bb3712f0e29b3060ffc956ffc146cee53d5e1df",
"3e40f15f6f3a46ae446b253bf8b1d9ffb6ed9b174d272328ff91a7e2e5c79c07f5",
"eb3f3515110702e047a6c9da4478b6ead94873c11c0f2d710ddb3f09fce024b3a58502ae3f",
        },
""
    },
};

// ---------------------------------------------------------------------
// SHA-256

void testSha256() {
  for (const ShaVector &vector : SHA_VECTORS) {
    Sha256Digest digest = Sha256::hash(vector.message, std::strlen(vector.message));
    std::string hex = bytesToHex(digest.data(), digest.size());
    check(hex == vector.digest, withGot("SHA-256 of '" + shortName(vector.message) + "'", hex));
  }
  {
    Sha256 sha;
    std::string thousand(1000, 'a');
    for (int i = 0; i < 1000; i++) {
      sha.update(thousand.data(), thousand.size());
    }
    Sha256Digest digest = sha.digest();
    check(bytesToHex(digest.data(), digest.size()) == SHA_MILLION, "SHA-256 of a million of 'a'");
  }
  {
    // at once, and one byte at a time: the same digest
    std::vector<uint8_t> data = hexToBytes(SHA_BOUNDARY_DATA);
    int wrong = 0;
    std::string firstDifference;
    for (const Boundary &boundary : SHA_BOUNDARIES) {
      std::string atOnce = bytesToHex(Sha256::hash(data.data(), boundary.size).data(), 32);
      Sha256 piecewise;
      for (size_t i = 0; i < boundary.size; i++) {
        piecewise.update(data.data() + i, 1);
      }
      // the digest does not change the state: going on gives the digest of the longer message
      Sha256Digest oneByOne = piecewise.digest();
      piecewise.update(data.data() + boundary.size, data.size() - boundary.size);
      Sha256Digest theRest = piecewise.digest();
      bool same = atOnce == boundary.digest && bytesToHex(oneByOne.data(), 32) == boundary.digest &&
                  theRest == Sha256::hash(data.data(), data.size());
      if (!same) {
        wrong++;
        firstDifference = "the first wrong length is " + std::to_string(boundary.size);
      }
    }
    check(wrong == 0, withGot("SHA-256 around the sizes of the block and of two blocks: at once, one byte at a "
                              "time, and going on after a digest",
                              firstDifference));
  }
}

// ---------------------------------------------------------------------
// HMAC and HKDF

void testHmacAndHkdf() {
  for (const MacVector &vector : HMAC_VECTORS) {
    std::vector<uint8_t> key = hexToBytes(vector.key);
    std::vector<uint8_t> data = hexToBytes(vector.data);
    Sha256Digest mac = bo::crypto::hmacSha256(key.data(), key.size(), data.data(), data.size());
    std::string hex = bytesToHex(mac.data(), mac.size());
    check(hex == vector.mac,
          withGot("HMAC-SHA256 of " + std::to_string(data.size()) + " bytes with a key of " +
                      std::to_string(key.size()) + " bytes (RFC 4231)",
                  hex));
  }
  for (const HkdfVector &vector : HKDF_VECTORS) {
    std::vector<uint8_t> ikm = hexToBytes(vector.ikm);
    std::vector<uint8_t> salt = hexToBytes(vector.salt);
    std::vector<uint8_t> info = hexToBytes(vector.info);
    std::vector<uint8_t> expected = hexToBytes(vector.okm);
    Sha256Digest prk = bo::crypto::hkdfExtract(salt.data(), salt.size(), ikm.data(), ikm.size());
    check(bytesToHex(prk.data(), prk.size()) == vector.prk,
          withGot("HKDF-SHA256: the pseudorandom key of " + std::to_string(ikm.size()) +
                      " bytes of input and a salt of " + std::to_string(salt.size()) + " bytes (RFC 5869)",
                  bytesToHex(prk.data(), prk.size())));
    std::vector<uint8_t> okm(expected.size());
    bo::crypto::hkdfExpand(prk, info.data(), info.size(), okm.data(), okm.size());
    std::string output = bytesToHex(okm.data(), okm.size());
    check(output == vector.okm,
          withGot("... and its " + std::to_string(okm.size()) + " bytes of output", output));
  }
  uint8_t tooMuch[255 * 32 + 1];
  check(!bo::crypto::hkdfExpand(Sha256Digest{}, nullptr, 0, tooMuch, sizeof(tooMuch)),
        "HKDF-SHA256: more than 255 * 32 bytes of output is refused");
}

// ---------------------------------------------------------------------
// the randomness of the system

void testRandom() {
  std::string error;
  uint8_t first[32] = {0};
  uint8_t second[32] = {0};
  bool got = bo::crypto::randomBytes(first, sizeof(first), error) &&
             bo::crypto::randomBytes(second, sizeof(second), error);
  std::array<uint8_t, 32> zeros{};
  check(got && std::memcmp(first, zeros.data(), 32) != 0 && std::memcmp(first, second, 32) != 0,
        withGot("the randomness of the system: two portions differ and are not all zeros", error));
  std::vector<uint8_t> many(100000);
  size_t bits = 0;
  bool allZeros = true;
  bool read = bo::crypto::randomBytes(many.data(), many.size(), error);
  for (uint8_t byte : many) {
    allZeros = allZeros && byte == 0;
    for (int bit = 0; bit < 8; bit++) {
      bits += (byte >> bit) & 1;
    }
  }
  double part = static_cast<double>(bits) / (many.size() * 8);
  check(read && !allZeros && part > 0.45 && part < 0.55,
        withGot("... 100000 bytes of it: about a half of the bits are set (" + std::to_string(part) + ")", error));
  check(bo::crypto::randomBytes(nullptr, 0, error), "the randomness of the system: zero bytes asked, zero had");
}

// ---------------------------------------------------------------------
// X25519

void testX25519() {
  // RFC 7748, sections 5.2 and 6.1
  const std::string a = "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a";
  const std::string bigA = "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a";
  const std::string b = "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb";
  const std::string bigB = "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f";
  const std::string k = "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742";
  std::array<uint8_t, 32> secret{};
  std::string publicA = bytesToHex(bo::crypto::x25519PublicKey(keyOf(a)).data(), 32);
  std::string publicB = bytesToHex(bo::crypto::x25519PublicKey(keyOf(b)).data(), 32);
  check(publicA == bigA && publicB == bigB,
        withGot("X25519: the public keys of the private ones (RFC 7748)", publicA + " " + publicB));
  bool both = bo::crypto::x25519SharedSecret(secret, keyOf(a), keyOf(bigB));
  std::string fromA = bytesToHex(secret.data(), 32);
  both = both && bo::crypto::x25519SharedSecret(secret, keyOf(b), keyOf(bigA));
  check(both && fromA == k && bytesToHex(secret.data(), 32) == k,
        withGot("... and the shared secret is the same from both sides", fromA));
  bool multiplied = bo::crypto::x25519SharedSecret(
      secret, keyOf("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4"),
      keyOf("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")
  );
  const std::string product = "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552";
  check(multiplied && bytesToHex(secret.data(), 32) == product, "X25519: the multiplication of RFC 7748, section 5.2");
  // a public key that gives nothing: all zeros, and a point of a small order
  std::array<uint8_t, 32> nothing{};
  std::array<uint8_t, 32> smallOrder = keyOf("e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800");
  bool refused = !bo::crypto::x25519SharedSecret(secret, keyOf(a), nothing) &&
                 !bo::crypto::x25519SharedSecret(secret, keyOf(a), smallOrder);
  check(refused, "X25519: a public key of all zeros and a point of a small order are refused");
  std::string error;
  X25519KeyPair pair;
  X25519KeyPair other;
  bool made = bo::crypto::makeX25519KeyPair(pair, error) && bo::crypto::makeX25519KeyPair(other, error) &&
              pair.publicKey == bo::crypto::x25519PublicKey(pair.privateKey) &&
              pair.publicKey != other.publicKey;
  check(made, withGot("a key pair is made from the randomness of the system", error));
}

// ---------------------------------------------------------------------
// the handshake on the official vectors

void testNoiseVectors() {
  for (const NoiseVector &vector : NOISE_VECTORS) {
    std::string prologue = textOf(vector.prologue);
    std::string from = std::string(" (") + vector.name + ", the prologue '" + prologue + "')";
    X25519KeyPair initiatorStatic = pairOf(vector.initiatorStatic);
    X25519KeyPair responderStatic = pairOf(vector.responderStatic);
    NoiseHandshake initiator;
    NoiseHandshake responder;
    std::string error;
    bool started = initiator.start(NoiseHandshake::Side::Initiator, initiatorStatic, prologue, error) &&
                   responder.start(NoiseHandshake::Side::Responder, responderStatic, prologue, error);
    initiator.setEphemeralKey(pairOf(vector.initiatorEphemeral));
    responder.setEphemeralKey(pairOf(vector.responderEphemeral));
    std::vector<uint8_t> message;
    std::vector<uint8_t> payload;
    int wrong = 0;
    std::string firstDifference;
    for (int i = 0; i < 3 && started; i++) {
      NoiseHandshake &writer = i % 2 == 0 ? initiator : responder;
      NoiseHandshake &reader = i % 2 == 0 ? responder : initiator;
      std::vector<uint8_t> text = hexToBytes(vector.payloads[i]);
      bool done = writer.write(message, text.data(), text.size(), error);
      std::string written = bytesToHex(message.data(), message.size());
      if (!done || written != vector.ciphers[i]) {
        wrong++;
        firstDifference =
            "the message " + std::to_string(i + 1) + ": " + (done ? std::string("another message") : error);
        break;
      }
      done = reader.read(message.data(), message.size(), payload, error);
      if (!done || payload != text) {
        wrong++;
        firstDifference = "the message " + std::to_string(i + 1) + " was not read: " + error;
        break;
      }
    }
    check(started && wrong == 0,
          withGot("the handshake Noise_XX_25519_ChaChaPoly_SHA256 on the official vector" + from, firstDifference));
    check(initiator.isComplete() && responder.isComplete() && initiator.hasPeerKey() && responder.hasPeerKey() &&
              initiator.peerKey() == responderStatic.publicKey && responder.peerKey() == initiatorStatic.publicKey,
          "... both sides are over and each knows the static key of the other" + from);
    NoiseChannel toResponder;
    NoiseChannel toInitiator;
    std::array<uint8_t, 32> hashInitiator{};
    std::array<uint8_t, 32> hashResponder{};
    bool split = initiator.split(toResponder, hashInitiator, error) &&
                 responder.split(toInitiator, hashResponder, error);
    std::string hash = bytesToHex(hashInitiator.data(), 32);
    check(split && hashInitiator == hashResponder &&
              (vector.handshakeHash[0] == '\0' || hash == vector.handshakeHash),
          withGot(std::string("... the hash of the handshake is the same on both sides") +
                      (vector.handshakeHash[0] == '\0' ? "" : " and as in the vector") + from,
                  hash));
    // The messages of the channel: the responder writes first in the vectors, then the
    // initiator, then the responder again
    int brokenFrames = 0;
    std::string frameDifference;
    for (int i = 3; i < 6 && split; i++) {
      const bool fromResponder = i % 2 == 1;
      NoiseChannel &sender = fromResponder ? toInitiator : toResponder;
      NoiseChannel &receiver = fromResponder ? toResponder : toInitiator;
      std::vector<uint8_t> frame;
      std::vector<uint8_t> got;
      std::vector<uint8_t> text = hexToBytes(vector.payloads[i]);
      bool done = sender.seal(frame, text.data(), text.size(), error) &&
                  bytesToHex(frame.data() + 2, frame.size() - 2) == vector.ciphers[i];
      if (!done) {
        brokenFrames++;
        frameDifference = "the frame " + std::to_string(i - 2) + " is another one: " + error;
        break;
      }
      done = receiver.open(frame.data(), frame.size(), got, error);
      if (!done || got != text) {
        brokenFrames++;
        frameDifference = "the frame " + std::to_string(i - 2) + " was not read: " + error;
        break;
      }
    }
    check(split && brokenFrames == 0,
          withGot("... the three messages of the channel on the official vector" + from, frameDifference));
  }
}

// ---------------------------------------------------------------------
// the handshake on fresh keys

// The channels of two sides after a handshake and the hash of it
struct Handshake {
  NoiseChannel initiatorChannel;
  NoiseChannel responderChannel;
  std::array<uint8_t, 32> hash{};
};

// Both sides with fresh keys and the given prologues. payloadSizes: what goes in the three
// messages. When the two sides do not agree, the three messages are still exchanged as far as
// they go, and error says where it stopped
bool shakeHands(
    Handshake &channels, const std::string &initiatorPrologue, const std::string &responderPrologue,
    const std::vector<size_t> &payloadSizes, bool hasToAgree, std::string &error
) {
  X25519KeyPair initiatorKey;
  X25519KeyPair responderKey;
  std::string made;
  if (!bo::crypto::makeX25519KeyPair(initiatorKey, made) || !bo::crypto::makeX25519KeyPair(responderKey, made)) {
    error = made;
    return false;
  }
  NoiseHandshake initiator;
  NoiseHandshake responder;
  if (!initiator.start(NoiseHandshake::Side::Initiator, initiatorKey, initiatorPrologue, made) ||
      !responder.start(NoiseHandshake::Side::Responder, responderKey, responderPrologue, made)) {
    error = made;
    return false;
  }
  std::vector<uint8_t> message;
  std::vector<uint8_t> payload;
  for (int i = 0; i < 3; i++) {
    NoiseHandshake &writer = i % 2 == 0 ? initiator : responder;
    NoiseHandshake &reader = i % 2 == 0 ? responder : initiator;
    std::vector<uint8_t> text(i < static_cast<int>(payloadSizes.size()) ? payloadSizes[i] : 0);
    for (size_t k = 0; k < text.size(); k++) {
      text[k] = static_cast<uint8_t>(k + i);
    }
    if (!writer.write(message, text.data(), text.size(), made)) {
      error = "the message " + std::to_string(i + 1) + " was not written: " + made;
      return false;
    }
    if (!reader.read(message.data(), message.size(), payload, made)) {
      error = made;
      return false;
    }
    if (payload != text) {
      error = "the payload of the message " + std::to_string(i + 1) + " came another";
      return false;
    }
  }
  std::array<uint8_t, 32> hashResponder{};
  if (!initiator.split(channels.initiatorChannel, channels.hash, made) ||
      !responder.split(channels.responderChannel, hashResponder, made)) {
    error = made;
    return false;
  }
  if (hasToAgree && hashResponder != channels.hash) {
    error = "the hash of the handshake differs on the two sides";
    return false;
  }
  return true;
}

bool freshHandshake(Handshake &channels, std::string &error) {
  return shakeHands(channels, "", "", {0, 1, 700}, true, error);
}

void testHandshake() {
  std::string error;
  Handshake channels;
  check(freshHandshake(channels, error),
        withGot("a handshake on fresh keys: three messages, the payloads of 0, 1 and 700 bytes", error));
  Handshake loaded;
  std::vector<size_t> largest = {bo::crypto::NOISE_MAX_PAYLOAD, 0, bo::crypto::NOISE_MAX_PAYLOAD};
  check(shakeHands(loaded, "", "", largest, true, error), withGot("... the payloads of the largest size", error));
  Handshake said;
  check(shakeHands(said, "bo 1.0", "bo 1.0", {10, 10, 10}, true, error), withGot("... with a prologue", error));
  {
    // the sides write one after the other: a message at a wrong moment is refused
    NoiseHandshake initiator;
    NoiseHandshake responder;
    std::string made;
    X25519KeyPair key;
    bo::crypto::makeX25519KeyPair(key, made);
    initiator.start(NoiseHandshake::Side::Initiator, key, "", made);
    responder.start(NoiseHandshake::Side::Responder, key, "", made);
    std::vector<uint8_t> message;
    std::vector<uint8_t> payload;
    bool early = !initiator.read(nullptr, 0, payload, made) && !responder.write(message, nullptr, 0, made) &&
                 contains(made, "the turn of the other side");
    bool flow = initiator.write(message, nullptr, 0, made) &&
                responder.read(message.data(), message.size(), payload, made) &&
                responder.write(message, nullptr, 0, made) &&
                initiator.read(message.data(), message.size(), payload, made);
    bool again = !initiator.read(message.data(), message.size(), payload, made) &&
                 contains(made, "the turn of this side to write") && initiator.myTurn() && !initiator.isComplete();
    bool third = initiator.write(message, nullptr, 0, made) && initiator.isComplete() &&
                 !initiator.write(message, nullptr, 0, made) && contains(made, "is over");
    check(early && flow && again && third,
          "the sides write one after the other: a message at a wrong moment is refused");
  }
  {
    // the prologue differs: the second message is not read, and the handshake is failed for good
    NoiseHandshake initiator;
    NoiseHandshake responder;
    std::string made;
    X25519KeyPair key;
    bo::crypto::makeX25519KeyPair(key, made);
    initiator.start(NoiseHandshake::Side::Initiator, key, "one", made);
    responder.start(NoiseHandshake::Side::Responder, key, "two", made);
    std::vector<uint8_t> message;
    std::vector<uint8_t> payload;
    initiator.write(message, nullptr, 0, made);
    responder.read(message.data(), message.size(), payload, made);
    responder.write(message, nullptr, 0, made);
    bool otherPrologue = !initiator.read(message.data(), message.size(), payload, made) && initiator.isFailed() &&
                         !initiator.myTurn() && contains(made, "could not be read") &&
                         !initiator.write(message, nullptr, 0, made) && contains(made, "failed already");
    check(otherPrologue, withGot("a prologue that differs on the sides: the handshake fails", made));
  }
  {
    // a byte changed on the way: the first message is not authenticated by itself, so it
    // shows on the second; the second and the third are noticed at once
    for (int changedMessage = 0; changedMessage < 3; changedMessage++) {
      NoiseHandshake initiator;
      NoiseHandshake responder;
      std::string made;
      X25519KeyPair key;
      bo::crypto::makeX25519KeyPair(key, made);
      initiator.start(NoiseHandshake::Side::Initiator, key, "", made);
      responder.start(NoiseHandshake::Side::Responder, key, "", made);
      std::vector<uint8_t> message;
      std::vector<uint8_t> payload;
      initiator.write(message, nullptr, 0, made);
      if (changedMessage == 0) {
        message[10] ^= 0x01;
      }
      responder.read(message.data(), message.size(), payload, made);
      responder.write(message, nullptr, 0, made);
      if (changedMessage == 1) {
        message[message.size() - 1] ^= 0x80;
      }
      bool secondOk = initiator.read(message.data(), message.size(), payload, made);
      bool failed = false;
      if (changedMessage < 2) {
        failed = !secondOk;
      } else if (secondOk) {
        initiator.write(message, nullptr, 0, made);
        message[40] ^= 0x01;
        failed = !responder.read(message.data(), message.size(), payload, made);
      }
      // the side that got the changed message is failed for good; for the initiator the
      // handshake is over once it wrote the third message, so only the responder is not over
      failed = failed && (changedMessage == 2 ? responder.isFailed() && !initiator.isFailed()
                                              : initiator.isFailed() && !responder.isFailed()) &&
               !responder.isComplete();
      check(failed, withGot("a byte of the message " + std::to_string(changedMessage + 1) +
                                " changed on the way: the handshake fails",
                            made));
    }
  }
  {
    NoiseHandshake initiator;
    NoiseHandshake responder;
    std::string made;
    X25519KeyPair key;
    bo::crypto::makeX25519KeyPair(key, made);
    initiator.start(NoiseHandshake::Side::Initiator, key, "", made);
    responder.start(NoiseHandshake::Side::Responder, key, "", made);
    std::vector<uint8_t> message;
    std::vector<uint8_t> payload;
    std::vector<uint8_t> tooShort(31, 1);
    bool shortOne = !responder.read(tooShort.data(), tooShort.size(), payload, made) && contains(made, "too short");
    NoiseHandshake silent;
    bool notStarted = !silent.read(nullptr, 0, payload, made) && !silent.write(message, nullptr, 0, made) &&
                      contains(made, "not started") && !silent.myTurn() && !silent.isComplete();
    std::vector<uint8_t> tooLong(bo::crypto::NOISE_MAX_PAYLOAD + 1);
    initiator.write(message, tooLong.data(), tooLong.size(), made);
    check(shortOne && notStarted && contains(made, "longer than") && message.empty(),
          "a message that is too short, a handshake that is not started, a payload that is too long: refused");
  }
  {
    // a split before the handshake is over is refused; after it nothing more is written or read
    NoiseHandshake initiator;
    NoiseHandshake responder;
    std::string made;
    X25519KeyPair key;
    bo::crypto::makeX25519KeyPair(key, made);
    initiator.start(NoiseHandshake::Side::Initiator, key, "", made);
    responder.start(NoiseHandshake::Side::Responder, key, "", made);
    NoiseChannel channel;
    std::array<uint8_t, 32> hash{};
    std::vector<uint8_t> message;
    std::vector<uint8_t> payload;
    bool earlySplit = !initiator.split(channel, hash, made) && contains(made, "not over");
    initiator.write(message, nullptr, 0, made);
    responder.read(message.data(), message.size(), payload, made);
    responder.write(message, nullptr, 0, made);
    initiator.read(message.data(), message.size(), payload, made);
    initiator.write(message, nullptr, 0, made);
    bool late = !initiator.write(message, nullptr, 0, made) && contains(made, "is over") &&
                !initiator.read(message.data(), message.size(), payload, made) && !responder.isComplete() &&
                !responder.write(message, nullptr, 0, made);
    check(earlySplit && late,
          "a split before the handshake is over is refused; after it nothing more is written or read");
  }
  {
    // the pair is not one
    NoiseHandshake handshake;
    std::string made;
    X25519KeyPair key;
    bo::crypto::makeX25519KeyPair(key, made);
    key.publicKey[31] ^= 0x01;
    bool notOne = !handshake.start(NoiseHandshake::Side::Initiator, key, "", made) && contains(made, "not one");
    check(notOne, "a key pair whose public key is not of the private one is refused");
  }
  {
    // a channel made of a failed handshake is of no use
    NoiseHandshake failed;
    std::string made;
    X25519KeyPair key;
    bo::crypto::makeX25519KeyPair(key, made);
    failed.start(NoiseHandshake::Side::Initiator, key, "", made);
    std::vector<uint8_t> garbage(200, 7);
    std::vector<uint8_t> payload;
    failed.write(payload, nullptr, 0, made);
    failed.read(garbage.data(), garbage.size(), payload, made);
    NoiseChannel channel;
    std::array<uint8_t, 32> hash{};
    bool noKeys = failed.isFailed() && !failed.split(channel, hash, made) && contains(made, "failed") &&
                  !channel.isReady();
    check(noKeys, "a handshake that failed gives no channel");
  }
}

// ---------------------------------------------------------------------
// the channel

void testChannel() {
  std::string error;
  Handshake channels;
  if (!freshHandshake(channels, error)) {
    check(false, withGot("the channel: a handshake to start from", error));
    return;
  }
  {
    // both ways, with the payloads of 0, 1, 100 and the largest size
    int wrong = 0;
    std::string difference;
    std::vector<size_t> sizes = {0, 1, 100, bo::crypto::NOISE_MAX_PAYLOAD};
    for (size_t index = 0; index < sizes.size(); index++) {
      size_t size = sizes[index];
      NoiseChannel &sender = index == 2 ? channels.responderChannel : channels.initiatorChannel;
      NoiseChannel &receiver = index == 2 ? channels.initiatorChannel : channels.responderChannel;
      std::vector<uint8_t> text(size);
      for (size_t i = 0; i < size; i++) {
        text[i] = static_cast<uint8_t>(i * 7);
      }
      std::vector<uint8_t> frame;
      std::vector<uint8_t> got;
      if (!sender.seal(frame, text.data(), text.size(), error) || frame.size() != size + 18 ||
          frame[0] != static_cast<uint8_t>((size + 16) >> 8) || frame[1] != static_cast<uint8_t>(size + 16)) {
        wrong++;
        difference = "the frame of " + std::to_string(size) + " bytes: " + error;
        break;
      }
      if (!receiver.open(frame.data(), frame.size(), got, error) || got != text) {
        wrong++;
        difference = "the frame of " + std::to_string(size) + " bytes was not read: " + error;
        break;
      }
    }
    check(wrong == 0, withGot("the channel: frames both ways, with 0, 1, 100 and 65519 bytes", difference));
    std::vector<uint8_t> tooBig(bo::crypto::NOISE_MAX_PAYLOAD + 1);
    std::vector<uint8_t> frame;
    check(!channels.initiatorChannel.seal(frame, tooBig.data(), tooBig.size(), error) && frame.empty(),
          "... a payload of 65520 bytes is refused");
  }
  {
    // in parts: nothing comes until a whole frame is there; two frames in one portion
    std::vector<uint8_t> text(300);
    for (size_t i = 0; i < text.size(); i++) {
      text[i] = static_cast<uint8_t>(i);
    }
    std::vector<uint8_t> frame;
    std::vector<uint8_t> second;
    std::vector<uint8_t> got;
    std::vector<uint8_t> whole;
    std::vector<uint8_t> more(5, 9);
    channels.initiatorChannel.seal(frame, text.data(), text.size(), error);
    channels.initiatorChannel.seal(second, more.data(), more.size(), error);
    size_t cut = 1;
    bool inParts = !channels.responderChannel.hasPartialFrame(); // nothing was started yet
    for (size_t position = 0; position < frame.size();) {
      size_t take = cut < frame.size() - position ? cut : frame.size() - position;
      cut = cut % 7 + 1;
      inParts = channels.responderChannel.open(frame.data() + position, take, got, error) &&
                (got.empty() || position + take == frame.size()) &&
                channels.responderChannel.hasPartialFrame() == (position + take < frame.size());
      position += take;
      if (!inParts) {
        break;
      }
      whole.insert(whole.end(), got.begin(), got.end());
    }
    check(inParts && whole == text, withGot("... a frame in parts: nothing comes until it is whole", error));
    check(!channels.responderChannel.hasPartialFrame(),
          "... a frame that is whole is not a partial one any more (the peer may close the connection)");
    std::vector<uint8_t> third;
    std::vector<uint8_t> less(2, 3);
    channels.initiatorChannel.seal(third, less.data(), less.size(), error);
    std::vector<uint8_t> both(second); // two new frames in one portion
    both.insert(both.end(), third.begin(), third.end());
    std::vector<uint8_t> bothGot;
    bool together = channels.responderChannel.open(both.data(), both.size(), bothGot, error) &&
                    bothGot.size() == more.size() + less.size();
    check(together, withGot("... two frames in one portion: both come", error));
  }
  {
    // what is not right breaks the channel for good
    NoiseChannel &sender = channels.initiatorChannel;
    NoiseChannel &receiver = channels.responderChannel;
    std::vector<uint8_t> frame;
    std::vector<uint8_t> got;
    std::vector<uint8_t> text(10, 1);
    sender.seal(frame, text.data(), text.size(), error);
    std::vector<uint8_t> changed(frame);
    changed[changed.size() - 1] ^= 0x01;
    bool tampered = !receiver.open(changed.data(), changed.size(), got, error) && receiver.isBroken() && got.empty();
    bool stays = !receiver.open(frame.data(), frame.size(), got, error) && contains(error, "broken") && got.empty();
    check(tampered && stays, "a byte of a frame changed: the channel is broken, and stays so");
  }
  {
    // a frame of the other direction, and a frame for the second time
    std::vector<uint8_t> frame;
    std::vector<uint8_t> got;
    std::vector<uint8_t> text(10, 2);
    Handshake otherWay;
    freshHandshake(otherWay, error);
    otherWay.responderChannel.seal(frame, text.data(), text.size(), error);
    bool wrongDirection = !otherWay.responderChannel.open(frame.data(), frame.size(), got, error) &&
                          otherWay.responderChannel.isBroken();
    Handshake twice;
    freshHandshake(twice, error);
    twice.initiatorChannel.seal(frame, text.data(), text.size(), error);
    twice.responderChannel.open(frame.data(), frame.size(), got, error);
    bool again = !twice.responderChannel.open(frame.data(), frame.size(), got, error) &&
                 twice.responderChannel.isBroken();
    check(wrongDirection && again,
          "a frame of the other direction, and the same frame for the second time: the channel is broken");
    Handshake fourth;
    freshHandshake(fourth, error);
    std::vector<uint8_t> tooShort = {0x00, 0x05, 1, 2, 3, 4, 5};
    NoiseChannel noKeys;
    bool shortFrame = !fourth.responderChannel.open(tooShort.data(), tooShort.size(), got, error) &&
                      fourth.responderChannel.isBroken() && contains(error, "shorter than the tag");
    bool withoutKeys = !noKeys.seal(frame, text.data(), text.size(), error) &&
                       !noKeys.open(text.data(), text.size(), got, error) && !noKeys.isReady();
    check(shortFrame && withoutKeys,
          withGot("a frame shorter than the tag, and a channel without keys: refused", error));
  }
}


// ---------------------------------------------------------------------
// the keys in the files

// a directory of its own under the temporary directory of the system
std::string freshDir(const char *name) {
  static int counter = 0;
  std::string unique = std::to_string(std::time(nullptr)) + "-" + std::to_string(counter++);
  fs::path dir = fs::temp_directory_path() / ("bo-self-crypto-" + unique);
  fs::remove_all(dir);
  bo::makeDirs((dir / name).u8string());
  return (dir / name).u8string();
}

std::array<uint8_t, 32> bytesOf(const std::string &hex) {
  std::array<uint8_t, 32> key{};
  std::vector<uint8_t> bytes = hexToBytes(hex);
  std::memcpy(key.data(), bytes.data(), 32);
  return key;
}

void testBase64() {
  // the vectors of RFC 4648, section 10
  const char *vectors[][2] = {
      {"", ""}, {"f", "Zg=="}, {"fo", "Zm8="}, {"foo", "Zm9v"},
      {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="}, {"foobar", "Zm9vYmFy"},
  };
  int wrong = 0;
  std::string firstDifference;
  for (auto &vector : vectors) {
    std::string encoded = bo::crypto::base64Encode(vector[0], std::strlen(vector[0]));
    std::vector<uint8_t> decoded;
    bool ok = bo::crypto::base64Decode(vector[1], decoded) && encoded == vector[1] &&
              std::string(decoded.begin(), decoded.end()) == vector[0];
    if (!ok) {
      wrong++;
      firstDifference = std::string("'") + vector[0] + "' gives '" + encoded + "'";
    }
  }
  check(wrong == 0, withGot("base64: the vectors of RFC 4648, both ways", firstDifference));
  std::vector<uint8_t> decoded;
  bool free = bo::crypto::base64Decode(" # a comment\nZm9v\n  YmFy\t # another one\n", decoded) &&
              std::string(decoded.begin(), decoded.end()) == "foobar";
  bool refused = !bo::crypto::base64Decode("Zm9vZ", decoded) && !bo::crypto::base64Decode("Zm9?", decoded) &&
                 !bo::crypto::base64Decode("Zm9vZ=9v", decoded) && decoded.empty();
  check(free && refused,
        "base64: the white space and the comments are ignored; a wrong length or character is refused");
}

void testKeyFiles() {
  std::string error;
  X25519KeyPair pair;
  check(bo::crypto::makeX25519KeyPair(pair, error), withGot("the keys in the files: a pair to write", error));
  std::string block = bo::crypto::publicKeyBlock(pair.publicKey);
  std::string other = "-----BEGIN PUBLIC KEY-----\nMIIB\n-----END PUBLIC KEY-----\n";
  X25519KeyPair second;
  bo::crypto::makeX25519KeyPair(second, error);
  std::string text = "# the keys of two machines\n" + other + block + "some comment\n" +
                     bo::crypto::publicKeyBlock(second.publicKey) +
                     "-----BEGIN BO X25519 PUBLIC KEY-----\nAAAA\n-----END BO X25519 PUBLIC KEY-----\n";
  std::vector<std::array<uint8_t, 32>> found = bo::crypto::publicKeysInText(text);
  bool parsed = found.size() == 2 && found[0] == pair.publicKey && found[1] == second.publicKey &&
                bo::crypto::publicKeysInText(other).empty() &&
                text.find(bo::crypto::base64Encode(pair.privateKey.data(), 32)) == std::string::npos;
  check(parsed, "the block of a public key: read back, among PEM blocks, comments and a broken block; "
                "the private key is not in it");
  std::string fingerprint = bo::crypto::fingerprintOf(pair.publicKey);
  std::string expected = bytesToHex(Sha256::hash(pair.publicKey.data(), 32).data(), 32);
  check(fingerprint == expected && fingerprint.size() == 64,
        withGot("the fingerprint of a public key is the SHA-256 of its 32 bytes", fingerprint));
  std::string home = "/nowhere/at/all/";
  X25519KeyFiles client = bo::crypto::clientKeyFiles(home);
  check(client.keyPath == home + "id-x25519.key" && client.pubPath == home + "id-x25519.pub",
        "the keys of the client: id-x25519.key and id-x25519.pub in BO_HOME");

  // in the files
  std::string dir = freshDir("keys");
  X25519KeyFiles files = {dir + "/id-x25519.key", dir + "/id-x25519.pub"};
  X25519KeyPair loaded;
  bool missing = !bo::crypto::loadKeyPair(files, loaded, error) && contains(error, "is not found");
  bool written = bo::crypto::saveKeyPair(files, pair, error) && bo::isFile(files.keyPath) && bo::isFile(files.pubPath);
  std::string keyText;
  unsigned int mode = 0;
  bool read = written && bo::crypto::loadKeyPair(files, loaded, error) &&
              loaded.publicKey == pair.publicKey && loaded.privateKey == pair.privateKey &&
              bo::readFile(files.keyPath, keyText) && contains(keyText, "Keep it secret") &&
              keyText.find(bo::crypto::base64Encode(pair.privateKey.data(), 32)) !=
                  std::string::npos &&
              bo::fileMode(files.keyPath, mode) && (mode & 0777) == 0600;
  check(missing && read,
        withGot("a pair is written and read back; the private key is for the owner only (0600)", error));
  check(bo::readFile(files.pubPath, keyText) && keyText == block,
        "... the file of the public key is its block as it is");

  // ensure
  bo::removeFile(files.keyPath);
  bo::removeFile(files.pubPath);
  X25519KeyPair made;
  bool ensured = bo::crypto::ensureKeyPair(files, made, error) && bo::isFile(files.keyPath) &&
                 bo::isFile(files.pubPath) && made.publicKey == bo::crypto::x25519PublicKey(made.privateKey);
  std::string publicKeyHex = bytesToHex(made.publicKey.data(), 32);
  X25519KeyPair again;
  ensured = ensured && bo::crypto::ensureKeyPair(files, again, error) &&
            bytesToHex(again.publicKey.data(), 32) == publicKeyHex;
  bo::removeFile(files.pubPath); // lost: it is the one of the private key
  ensured = ensured && bo::crypto::ensureKeyPair(files, again, error) && bo::isFile(files.pubPath) &&
            bytesToHex(again.publicKey.data(), 32) == publicKeyHex;
  bo::removeFile(files.keyPath); // no private key: a new pair, the old public key does not count
  ensured = ensured && bo::crypto::ensureKeyPair(files, again, error) && bo::isFile(files.keyPath) &&
            again.publicKey == bo::crypto::x25519PublicKey(again.privateKey);
  check(ensured, withGot("ensure: made when there is nothing, kept when there is, the lost public key is "
                         "written from the private one, without the private key the pair is made anew",
                         error));

  // mistakes
  bo::crypto::saveKeyPair(files, pair, error);
  bo::writeFile(files.keyPath, "this is not a key\n");
  bool broken = !bo::crypto::loadKeyPair(files, loaded, error) && contains(error, "not a key of X25519") &&
                !bo::crypto::ensureKeyPair(files, loaded, error);
  bo::crypto::saveKeyPair(files, pair, error);
  bo::writeFile(files.pubPath, "no block here\n");
  bool noBlock = !bo::crypto::loadKeyPair(files, loaded, error) && contains(error, "no public key of X25519");
  bo::writeFile(files.pubPath, bo::crypto::publicKeyBlock(second.publicKey));
  bool foreign = !bo::crypto::loadKeyPair(files, loaded, error) && contains(error, "is not of the private key") &&
                 !bo::crypto::ensureKeyPair(files, loaded, error) && bo::isFile(files.pubPath);
  check(broken && noBlock && foreign,
        withGot("a private key that is not a key, a public key file without a block, a public key of another pair: "
                "refused, the reason is named",
                error));
  X25519KeyFiles outOfReach = {"/no-such-dir-here/x.key", "/no-such-dir-here/x.pub"};
  check(!bo::crypto::saveKeyPair(outOfReach, pair, error) && !bo::isFile(outOfReach.keyPath),
        withGot("a pair can not be written where there is no directory", error));
  fs::remove_all(fs::path(dir).parent_path());
}

} // namespace

int main() {
  std::cout << "=== bo self crypto: SHA-256, HMAC, HKDF, the randomness, X25519, the Noise handshake ===\n";
  testSha256();
  testHmacAndHkdf();
  testRandom();
  testX25519();
  testNoiseVectors();
  testHandshake();
  testChannel();
  testBase64();
  testKeyFiles();
  std::cout << "\n";
  if (g_failed.empty()) {
    std::cout << "=== ALL TESTS PASSED (" << g_ok << " checks) ===\n";
    return 0;
  }
  std::cout << "=== FAILED: " << g_failed.size() << " check(s) of " << (g_ok + g_failed.size()) << " ===\n";
  for (const std::string &message : g_failed) {
    std::cout << "  - " << message << "\n";
  }
  return 1;
}
