#include "bo_test_utils.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>

#ifndef _WIN32
#include <unistd.h>
#endif

#ifndef BO_TEST_BINARY
#define BO_TEST_BINARY "./bo"
#endif

#ifndef BO_TEST_BINARY_DIR
#define BO_TEST_BINARY_DIR "."
#endif

namespace fs = std::filesystem;

namespace bo {
namespace test {

// ---------------------------------------------------------------------
// checks

namespace {

std::mutex g_failures_mutex;
std::vector<std::string> g_failures;

} // namespace

bool check(bool condition, const std::string &message) {
  std::cout << (condition ? "OK: " : "FAIL: ") << message << std::endl;
  if (!condition) {
    std::lock_guard<std::mutex> lock(g_failures_mutex);
    g_failures.push_back(message);
  }
  return condition;
}

std::vector<std::string> failures() {
  std::lock_guard<std::mutex> lock(g_failures_mutex);
  return g_failures;
}

std::string repr(const std::string &data) {
  std::string out = "'";
  for (char ch : data) {
    unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\'':
      out += "\\'";
      break;
    default:
      if (c < 0x20 || c >= 0x7F) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\x%02x", c);
        out += buf;
      } else {
        out += ch;
      }
    }
  }
  out += "'";
  return out;
}

std::string withGot(const std::string &message, const std::string &reply) {
  return message + " (got " + repr(reply) + ")";
}

bool checkReply(const std::string &reply, const std::string &expected, const std::string &message) {
  return check(reply == expected, reply == expected ? message : withGot(message, reply));
}

bool checkStartsWith(const std::string &reply, const std::string &prefix, const std::string &message) {
  bool ok = startsWith(reply, prefix);
  return check(ok, ok ? message : withGot(message, reply));
}

bool endsWith(const std::string &s, const std::string &suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// ---------------------------------------------------------------------
// paths and files

std::string pathJoin(const std::string &dir, const std::string &name) {
  return dir + "/" + name;
}

std::string parentDir(const std::string &path) {
  return fs::u8path(path).parent_path().u8string();
}

bool exists(const std::string &path) {
  std::error_code ec;
  return fs::exists(fs::u8path(path), ec);
}

bool writeFile(const std::string &path, const std::string &content) {
  std::error_code ec;
  fs::path parent = fs::u8path(path).parent_path();
  if (!parent.empty()) {
    fs::create_directories(parent, ec);
  }
  return bo::writeFile(path, content);
}

bool removeRecursively(const std::string &path) {
  std::error_code ec;
  fs::remove_all(fs::u8path(path), ec);
  return !ec;
}

std::vector<std::string> listDir(const std::string &dir) {
  std::vector<std::string> names;
  std::error_code ec;
  fs::directory_iterator it(fs::u8path(dir), ec);
  if (ec) {
    return names;
  }
  for (const fs::directory_entry &entry : it) {
    names.push_back(entry.path().filename().u8string());
  }
  std::sort(names.begin(), names.end());
  return names;
}

std::string prepareTestDir(const std::string &name) {
  std::string dir = pathJoin(pathJoin(BO_TEST_BINARY_DIR, "bo-tests"), name);
  removeRecursively(dir);
  makeDirs(dir);
  return dir;
}

void setEnvVar(const std::string &name, const std::string &value) {
#ifdef _WIN32
  _putenv_s(name.c_str(), value.c_str());
#else
  ::setenv(name.c_str(), value.c_str(), 1);
#endif
}

// ---------------------------------------------------------------------
// the server in a subprocess

TestServer::TestServer() : m_started(false) {
}

TestServer::~TestServer() {
  stop();
}

bool TestServer::start(const std::string &workDir, std::string &error) {
  std::vector<std::string> args;
  std::string command = trim(envVar("BO_TEST_SERVER"));
  if (command.empty()) {
    args.push_back(BO_TEST_BINARY);
  } else {
    for (const std::string &part : split(command, ' ')) {
      if (!part.empty()) {
        args.push_back(part);
      }
    }
  }
  args.push_back("server");
  if (!m_process.start(args, workDir, error)) {
    return false;
  }
  m_started = true;
  m_reader = std::thread(&TestServer::drain, this);

  // wait until the port accepts connections
  for (int attempt = 0; attempt < 50; attempt++) {
    std::string connectError;
    Socket probe = Socket::connect(SERVER_HOST, SERVER_PORT, 1, connectError);
    if (probe.isValid()) {
      probe.close();
      if (!m_process.isRunning()) {
        // the port was answered, but by somebody else: our server exited (bind failed?)
        error = "the server exited at once - is another server listening on the port?";
        return false;
      }
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  error = "the server did not start in 5 seconds";
  return false;
}

void TestServer::drain() {
  std::string line;
  while (m_process.readLine(line)) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lines.push_back(line);
  }
}

void TestServer::stop() {
  if (!m_started) {
    return;
  }
  m_process.kill(); // the pipe is closed by the dying server: the reader thread ends
  if (m_reader.joinable()) {
    m_reader.join();
  }
  m_process.wait();
  m_started = false;
}

bool TestServer::isRunning() {
  return m_started && m_process.isRunning();
}

std::vector<std::string> TestServer::outputTail(size_t count) {
  std::lock_guard<std::mutex> lock(m_mutex);
  size_t from = m_lines.size() > count ? m_lines.size() - count : 0;
  return std::vector<std::string>(m_lines.begin() + static_cast<long>(from), m_lines.end());
}

int finish(TestServer &server) {
  std::vector<std::string> failed = failures();
  std::vector<std::string> tail = server.outputTail(30);
  std::cout << "\n";
  if (failed.empty()) {
    std::cout << "=== ALL TESTS PASSED ===" << std::endl;
    return 0;
  }
  if (!tail.empty()) {
    std::cout << "--- server output (last lines) ---\n";
    for (const std::string &line : tail) {
      std::cout << line;
    }
  }
  std::cout << "=== FAILED: " << failed.size() << " check(s) ===\n";
  for (const std::string &message : failed) {
    std::cout << "  - " << message << "\n";
  }
  std::cout << std::endl;
  return 1;
}

// ---------------------------------------------------------------------
// a raw client of the protocol

RawClient::RawClient() {
  std::string error;
  m_socket = Socket::connect(SERVER_HOST, SERVER_PORT, 10, error);
  if (!m_socket.isValid()) {
    check(false, "the connection to the server: " + error);
    return;
  }
  welcome = recv();
}

std::string RawClient::cmd(const std::string &name, const std::string &value) {
  std::string line = value.empty() ? name : name + " " + value;
  m_socket.sendAll(line + "\n");
  return recv();
}

void RawClient::send(const std::string &data) {
  m_socket.sendAll(data);
}

std::string RawClient::recv() {
  std::string data;
  if (m_socket.recv(data, 1024) <= 0) {
    data.clear(); // the connection is closed, lost or timed out
  }
  return data;
}

std::string RawClient::recvUntil(const std::string &suffix) {
  std::string data;
  while (!endsWith(data, suffix)) {
    std::string chunk;
    if (m_socket.recv(chunk, 4096) <= 0) {
      break; // the server closed the connection
    }
    data += chunk;
  }
  return data;
}

bool RawClient::readAll(std::string &data) {
  data.clear();
  for (;;) {
    std::string chunk;
    int r = m_socket.recv(chunk, 4096);
    if (r > 0) {
      data += chunk;
      continue;
    }
    if (r == 0) {
      return true; // the server closed the connection
    }
    // an error (the connection was reset: the server did not close it gently) or a timeout
    return !m_socket.timedOut();
  }
}

std::vector<std::string> RawClient::readOutput(size_t maxLines) {
  std::vector<std::string> replies;
  for (size_t i = 0; i < maxLines; i++) {
    std::string reply = cmd("OUTPUT_REQUEST");
    replies.push_back(reply);
    if (!startsWith(reply, "OUTPUT ")) {
      break;
    }
  }
  return replies;
}

void RawClient::setTimeout(int timeoutSec) {
  m_socket.setTimeouts(timeoutSec);
}

bool RawClient::shutdownWrite() {
  return m_socket.shutdownWrite();
}

void RawClient::close() {
  m_socket.close();
}

bool checkClosed(RawClient &client, const std::string &message) {
  std::string data;
  bool closed = client.readAll(data);
  if (!closed) {
    return check(false, message + " (the server did not close the connection)");
  }
  return check(data.empty(), withGot(message, data));
}

} // namespace test
} // namespace bo
