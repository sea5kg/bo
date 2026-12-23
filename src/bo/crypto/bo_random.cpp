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

#include "bo/crypto/bo_random.h"

#include <cerrno>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <fcntl.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/random.h>
#else
#include <cstdlib>
#endif
#endif

namespace bo {

namespace crypto {

namespace {

// The rest is read from /dev/urandom: for a system without getrandom() (or where it is not
// allowed), as the last resort
bool fromDevUrandom(uint8_t *out, size_t size, std::string &error) {
#ifdef _WIN32
  (void)out;
  (void)size;
  error = "no source of randomness";
  return false;
#else
  int fd = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = std::string("could not open /dev/urandom: ") + std::strerror(errno);
    return false;
  }
  size_t done = 0;
  while (done < size) {
    ssize_t got = ::read(fd, out + done, size - done);
    if (got > 0) {
      done += static_cast<size_t>(got);
    } else if (got < 0 && errno == EINTR) {
      continue;
    } else {
      ::close(fd);
      error = std::string("could not read /dev/urandom: ") + std::strerror(errno);
      return false;
    }
  }
  ::close(fd);
  return true;
#endif
}

} // namespace

bool randomBytes(void *out, size_t size, std::string &error) {
  error.clear();
  uint8_t *bytes = static_cast<uint8_t *>(out);
#ifdef _WIN32
  while (size > 0) {
    ULONG portion = size > 0x10000UL ? 0x10000UL : static_cast<ULONG>(size);
    NTSTATUS status = BCryptGenRandom(nullptr, bytes, portion, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (!BCRYPT_SUCCESS(status)) {
      error = "BCryptGenRandom failed: " + std::to_string(static_cast<unsigned long>(status));
      return false;
    }
    bytes += portion;
    size -= portion;
  }
  return true;
#elif defined(__linux__)
  size_t done = 0;
  while (done < size) {
    ssize_t got = ::getrandom(bytes + done, size - done, 0);
    if (got > 0) {
      done += static_cast<size_t>(got);
      continue;
    }
    if (got < 0 && errno == EINTR) {
      continue;
    }
    if (got < 0 && (errno == ENOSYS || errno == EPERM)) {
      return fromDevUrandom(bytes + done, size - done, error);
    }
    error = std::string("getrandom failed: ") + std::strerror(errno);
    return false;
  }
  return true;
#else
  // the system source of its own on the mac and the BSDs
  arc4random_buf(out, size);
  return true;
#endif
}

} // namespace crypto

} // namespace bo
