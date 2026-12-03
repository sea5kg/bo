#include "bo_test_utils.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>

#include "bo/bo_yaml.h"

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

void initTests() {
#ifndef _WIN32
  std::signal(SIGPIPE, SIG_IGN); // a connection closed by the peer must not kill the test
#endif
  static init_win_sockets sockets; // windows: wsa is started once
  (void)sockets;
}

// ---------------------------------------------------------------------
// checks

namespace {

std::mutex g_failures_mutex;
std::vector<std::string> g_failures;

std::vector<std::string> commandFromEnv(const char *envName) {
  std::vector<std::string> command;
  std::string env = trim(envVar(envName));
  if (env.empty()) {
    command.push_back(BO_TEST_BINARY);
  } else {
    for (const std::string &part : split(env, ' ')) {
      if (!part.empty()) {
        command.push_back(part);
      }
    }
  }
  return command;
}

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

bool contains(const std::string &s, const std::string &part) {
  return s.find(part) != std::string::npos;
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

bool isDirectory(const std::string &path) {
  std::error_code ec;
  return fs::is_directory(fs::u8path(path), ec);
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

std::map<std::string, std::string> listFiles(const std::string &root) {
  std::map<std::string, std::string> files;
  for (const std::string &relative : listFilesRecursive(root)) {
    files[relative] = md5_by_file(pathJoin(root, relative));
  }
  return files;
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

void unsetEnvVar(const std::string &name) {
#ifdef _WIN32
  _putenv_s(name.c_str(), "");
#else
  ::unsetenv(name.c_str());
#endif
}

std::string which(const std::string &program) {
  if (program.find('/') != std::string::npos) {
    return isFile(program) ? program : "";
  }
  for (const std::string &dir : split(envVar("PATH"), ':')) {
    if (dir.empty()) {
      continue;
    }
    std::string candidate = pathJoin(dir, program);
    if (isFile(candidate)) {
      return candidate;
    }
  }
  return "";
}

void sleepSeconds(double seconds) {
  std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}

// ---------------------------------------------------------------------
// the client as a subprocess

RunResult runBo(const std::vector<std::string> &args, const std::string &workDir, const std::string &stdinText,
                int timeoutSec) {
  RunResult result;
  std::vector<std::string> command = commandFromEnv("BO_TEST_CLIENT");
  for (const std::string &arg : args) {
    command.push_back(arg);
  }
  Process process;
  std::string error;
  // the standard input is never inherited: a question of the client ("trust this server?")
  // must not wait for the terminal of the test
  if (!process.startWithStdin(command, workDir, stdinText, error)) {
    result.exitCode = -2;
    result.output = error;
    return result;
  }
  // the watchdog kills the client when it does not finish in time
  std::mutex mutex;
  std::condition_variable signal;
  bool done = false;
  bool timedOut = false;
  std::thread watchdog([&]() {
    std::unique_lock<std::mutex> lock(mutex);
    if (!signal.wait_for(lock, std::chrono::seconds(timeoutSec), [&]() { return done; })) {
      timedOut = true;
      process.kill();
    }
  });
  std::string line;
  while (process.readLine(line)) {
    result.output += line;
  }
  {
    std::lock_guard<std::mutex> lock(mutex); // not at the same time as the kill of the watchdog
    done = true;
  }
  signal.notify_all();
  watchdog.join();
  result.exitCode = process.wait();
  if (timedOut) {
    result.exitCode = -1;
    result.output = "<timeout: bo did not finish in " + std::to_string(timeoutSec) + " seconds>";
  }
  return result;
}

// ---------------------------------------------------------------------
// the server in a subprocess

TestServer::TestServer() : m_port(SERVER_PORT), m_started(false) {
}

TestServer::~TestServer() {
  stop();
}

void TestServer::setPort(int port) {
  m_port = port;
}

void TestServer::setExtraArgs(const std::vector<std::string> &args) {
  m_extraArgs = args;
}

// the settings of the server for a test that does not care: the port, and the keys file
// 'authorized_keys' of BO_HOME like the server used to read it from there
void TestServer::writeDefaultSettings(const std::string &workDir) {
  std::string configPath = pathJoin(workDir, "bo-server.yml");
  if (isFile(configPath)) {
    return;
  }
  std::string settings = "port: " + std::to_string(m_port) + "\n";
  std::string boHome = trim(envVar("BO_HOME"));
  if (!boHome.empty()) {
    settings += "clients: " + yamlQuote(pathJoin(boHome, "authorized_keys")) + "\n";
  }
  writeFile(configPath, settings);
}

bool TestServer::start(const std::string &workDir, std::string &error) {
  writeDefaultSettings(workDir);
  std::vector<std::string> args = commandFromEnv("BO_TEST_SERVER");
  args.push_back("server");
  for (const std::string &arg : m_extraArgs) {
    args.push_back(arg);
  }
  if (!m_process.start(args, workDir, error)) {
    return false;
  }
  m_started = true;
  m_reader = std::thread(&TestServer::drain, this);

  // wait until the port accepts connections
  for (int attempt = 0; attempt < 50; attempt++) {
    std::string connectError;
    Socket probe = Socket::connect(SERVER_HOST, m_port, 1, connectError);
    if (probe.isValid()) {
      probe.close();
      if (!m_process.isRunning()) {
        // the port was answered, but by somebody else: our server exited (bind failed?)
        error = "the server exited at once - is another server listening on the port?";
        return false;
      }
      return true;
    }
    if (!m_process.isRunning()) {
      sleepSeconds(0.2); // the last lines of the output are still being read
      error = "the server exited at once:";
      for (const std::string &line : outputTail(3)) {
        error += " " + trim(line);
      }
      return false;
    }
    sleepSeconds(0.1);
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

int TestServer::stopGracefully(int timeoutSec) {
  if (!m_started) {
    return -1;
  }
#ifdef _WIN32
  (void)timeoutSec;
  stop();
  return 137;
#else
  m_process.terminate();
  // the watchdog kills the server when it does not stop in time
  std::mutex mutex;
  std::condition_variable signal;
  bool done = false;
  std::thread watchdog([&]() {
    std::unique_lock<std::mutex> lock(mutex);
    if (!signal.wait_for(lock, std::chrono::seconds(timeoutSec), [&]() { return done; })) {
      m_process.kill();
    }
  });
  int exitCode = m_process.wait();
  {
    std::lock_guard<std::mutex> lock(mutex); // not at the same time as the kill of the watchdog
    done = true;
  }
  signal.notify_all();
  watchdog.join();
  if (m_reader.joinable()) {
    m_reader.join();
  }
  m_started = false;
  return exitCode;
#endif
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
// a TCP proxy between the client and the server

TcpTap::TcpTap(int listenPort, int targetPort)
    : m_listen(BO_INVALID_SOCKET), m_targetPort(targetPort), m_armed(false) {
  m_listen = ::socket(AF_INET, SOCK_STREAM, 0);
  if (m_listen == BO_INVALID_SOCKET) {
    check(false, "the tap: socket() failed");
    return;
  }
  int reuse = 1;
  ::setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
  sockaddr_in address;
  std::memset(&address, 0, sizeof(address));
  address.sin_family = AF_INET;
  address.sin_port = htons(static_cast<unsigned short>(listenPort));
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  bool listening =
      ::bind(m_listen, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0 && ::listen(m_listen, 8) == 0;
  if (!listening) {
    check(false, "the tap can not listen on the port " + std::to_string(listenPort) + ": errno " +
                     std::to_string(errno));
    CLOSE_SOCKET(m_listen);
    m_listen = BO_INVALID_SOCKET;
    return;
  }
  m_acceptor = std::thread(&TcpTap::acceptLoop, this);
}

TcpTap::~TcpTap() {
  stop();
}

void TcpTap::setCorruptFile(const std::string &name) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_corruptFile = name;
  m_armed = false;
}

void TcpTap::acceptLoop() {
  for (;;) {
    BoSocketHandle handle = ::accept(m_listen, nullptr, nullptr);
    if (handle == BO_INVALID_SOCKET) {
      break; // the proxy is stopped
    }
    auto client = std::make_shared<Socket>(Socket::fromHandle(handle));
    client->setTimeouts(0); // the connection lives as long as the client wants
    std::string error;
    auto server = std::make_shared<Socket>(Socket::connect(SERVER_HOST, m_targetPort, 0, error));
    if (!server->isValid()) {
      continue; // the client socket is closed with the shared pointer
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_connections.push_back(Connection{client, server});
    m_threads.emplace_back(&TcpTap::forward, this, client, server, true);
    m_threads.emplace_back(&TcpTap::forward, this, server, client, false);
  }
}

void TcpTap::forward(std::shared_ptr<Socket> from, std::shared_ptr<Socket> to, bool fromClient) {
  for (;;) {
    std::string data;
    if (from->recv(data, 65536) <= 0) {
      break;
    }
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      if (!fromClient && !m_corruptFile.empty() && contains(data, "ACTION_SEND_ME_FILE " + m_corruptFile)) {
        m_armed = true;
      }
      if (fromClient && m_armed) {
        m_armed = false;
        data[0] = static_cast<char>(data[0] ^ 0xFF);
      }
    }
    if (!to->sendAll(data)) {
      break;
    }
  }
  to->shutdownWrite(); // the end of the data in this direction
}

void TcpTap::stop() {
  if (m_listen == BO_INVALID_SOCKET && !m_acceptor.joinable()) {
    return;
  }
  if (m_listen != BO_INVALID_SOCKET) {
    // the shutdown wakes up the blocked accept() of the acceptor thread (a close alone
    // does not do it on linux)
#ifdef _WIN32
    ::shutdown(m_listen, SD_BOTH);
#else
    ::shutdown(m_listen, SHUT_RDWR);
#endif
    CLOSE_SOCKET(m_listen);
    m_listen = BO_INVALID_SOCKET;
  }
  if (m_acceptor.joinable()) {
    m_acceptor.join();
  }
  std::vector<std::thread> threads;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (Connection &connection : m_connections) {
      connection.client->shutdownBoth(); // the blocked recv() of the forwarding threads returns
      connection.server->shutdownBoth();
    }
    m_connections.clear();
    threads.swap(m_threads);
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
}

// ---------------------------------------------------------------------
// a raw client of the protocol

RawClient::RawClient(int port) {
  std::string error;
  m_socket = Socket::connect(SERVER_HOST, port, 10, error);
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

// ---------------------------------------------------------------------
// the configuration of the client

std::string writeTestConfig(
    const std::string &workdir, const std::string &targetDir, const std::string &boHome, int port,
    const std::vector<std::pair<std::string, std::string>> &settings
) {
  std::string cacheName = workdir + "|" + targetDir + "|" + SERVER_HOST;
  std::string config = "bo_version: test\n"
                       "workdirs:\n"
                       "  " +
                       yamlQuote(workdir) +
                       ":\n"
                       "    servers:\n"
                       "      base:\n"
                       "        host: " +
                       yamlQuote(SERVER_HOST) +
                       "\n"
                       "        port: " +
                       std::to_string(port) +
                       "\n"
                       "        target_dir: " +
                       yamlQuote(targetDir) +
                       "\n"
                       "        cache_path: " +
                       yamlQuote(pathJoin(boHome, md5_by_string(cacheName) + ".sqlite")) + "\n";
  for (const auto &setting : settings) {
    config += "        " + setting.first + ": " + yamlQuote(setting.second) + "\n";
  }
  std::string configPath = pathJoin(boHome, "config.yml");
  writeFile(configPath, config);
  std::cout << "Wrote test config: " << configPath << std::endl;
  return configPath;
}

} // namespace test
} // namespace bo
