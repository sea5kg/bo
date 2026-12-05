/**********************************************************************************
 *
 * bo v0.2.0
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

namespace bo {

#ifndef WSJCPP_APP_VERSION
#define WSJCPP_APP_VERSION "v0.2.0"
#endif

constexpr size_t SEND_BUFFER = 512;
constexpr int DEFAULT_PORT = 4319;

// server: max length of one command line (bytes) and socket inactivity timeout (seconds)
constexpr size_t MAX_COMMAND_LENGTH = 1024 * 1024;
constexpr int SERVER_SOCKET_TIMEOUT = 600;

// client: max size of one chunk of a remote command output (bytes); an answer of at least
// OUTPUT_LONG_PART bytes may continue in the next TLS record / TCP segment and is re-read
constexpr size_t OUTPUT_READ_SIZE = 1024 * 1024;
constexpr size_t OUTPUT_LONG_PART = 8192;

} // namespace bo
