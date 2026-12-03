#pragma once

namespace bo {

#ifndef WSJCPP_APP_VERSION
#define WSJCPP_APP_VERSION "v0.1.1"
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
