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

#include "bo/utils/bo_yaml.h"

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
  auto proc = process::create();
  std::string error;
  // the standard input is never inherited: a question of the client ("trust this server?")
  // must not wait for the terminal of the test
  if (!proc->start_with_stdin(command, workDir, stdinText, error)) {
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
      proc->kill();
    }
  });
  std::string line;
  while (proc->read_line(line)) {
    result.output += line;
  }
  {
    std::lock_guard<std::mutex> lock(mutex); // not at the same time as the kill of the watchdog
    done = true;
  }
  signal.notify_all();
  watchdog.join();
  result.exitCode = proc->wait();
  if (timedOut) {
    result.exitCode = -1;
    result.output = "<timeout: bo did not finish in " + std::to_string(timeoutSec) + " seconds>";
  }
  return result;
}

// ---------------------------------------------------------------------
// the server in a subprocess

TestServer::TestServer() : m_port(SERVER_PORT), m_started(false) {
  m_process = process::create();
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

// The settings of the server for a test that does not care: the port and the directory
// 'clients' in workDir with one file per key: the client of this test (BO_HOME) and the raw
// clients of the tests — unless the test made the directory itself
void TestServer::writeDefaultSettings(const std::string &workDir) {
  std::string configPath = pathJoin(workDir, "bo-server.yml");
  std::string clientsDir = pathJoin(workDir, "clients");
  if (!isFile(configPath)) { // the test made its own settings: it is kept
    writeFile(configPath, "port: " + std::to_string(m_port) + "\nclients:\n  - " + yamlQuote(clientsDir) + "\n");
  }
  if (isDir(clientsDir)) {
    return; // the test manages the keys itself (an empty directory too)
  }
  makeDirs(clientsDir);
  std::string boHome = trim(envVar("BO_HOME"));
  std::string error;
  std::string publicKey;
  if (!boHome.empty() && Tls::ensureIdentity(boHome, error) && readFile(pathJoin(boHome, "id.pub"), publicKey)) {
    writeFile(pathJoin(clientsDir, "client-of-the-test.pub"), publicKey);
  }
  if (readFile(testIdentity().pubPath, publicKey)) {
    writeFile(pathJoin(clientsDir, "raw-clients.pub"), publicKey);
  }
}

bool TestServer::start(const std::string &workDir, std::string &error) {
  writeDefaultSettings(workDir);
  std::vector<std::string> args = commandFromEnv("BO_TEST_SERVER");
  args.push_back("server");
  for (const std::string &arg : m_extraArgs) {
    args.push_back(arg);
  }
  if (!m_process->start(args, workDir, error)) {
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
      if (!m_process->is_running()) {
        // the port was answered, but by somebody else: our server exited (bind failed?)
        error = "the server exited at once - is another server listening on the port?";
        return false;
      }
      return true;
    }
    if (!m_process->is_running()) {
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
  while (m_process->read_line(line)) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lines.push_back(line);
  }
}

void TestServer::stop() {
  if (!m_started) {
    return;
  }
  m_process->kill(); // the pipe is closed by the dying server: the reader thread ends
  if (m_reader.joinable()) {
    m_reader.join();
  }
  m_process->wait();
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
  m_process->terminate();
  // the watchdog kills the server when it does not stop in time
  std::mutex mutex;
  std::condition_variable signal;
  bool done = false;
  std::thread watchdog([&]() {
    std::unique_lock<std::mutex> lock(mutex);
    if (!signal.wait_for(lock, std::chrono::seconds(timeoutSec), [&]() { return done; })) {
      m_process->kill();
    }
  });
  int exitCode = m_process->wait();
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

bool TestServer::is_running() {
  return m_started && m_process->is_running();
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
// the identity of the raw clients of the tests

const Identity &testIdentity() {
  static Identity identity;
  static bool ready = false;
  if (!ready) {
    std::string dir = pathJoin(pathJoin(BO_TEST_BINARY_DIR, "bo-tests"), "test_identity");
    std::string error;
    if (!makeDirs(dir) || !Tls::ensureIdentity(dir, error)) {
      check(false, "the identity of the raw clients of the tests: " + error);
    }
    identity = Identity::inDirectory(dir);
    ready = true;
  }
  return identity;
}

// ---------------------------------------------------------------------
// a raw client of the protocol

RawClient::RawClient(int port, const std::string &identityDir) {
  std::string error;
  m_socket = Socket::connect(SERVER_HOST, port, 30, error); // the handshake may be slow under wine
  if (!m_socket.isValid()) {
    return; // the server does not listen: the checks of the test fail with empty answers
  }
  std::string certPath;
  std::string keyPath;
  if (identityDir != NO_CERTIFICATE) {
    Identity identity = identityDir.empty() ? testIdentity() : Identity::inDirectory(identityDir);
    certPath = identity.certPath;
    keyPath = identity.keyPath;
  }
  TlsContext context = TlsContext::createClient(certPath, keyPath, error);
  if (!context.isValid() || !m_socket.startTls(context, false, error)) {
    m_socket.close(); // a refused handshake is what some tests look for: tlsEstablished stays false
    return;
  }
  tlsEstablished = true;
  m_socket.setTimeouts(10); // the session itself: the usual timeout of the raw client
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
