#include "bo_test_utils.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>

#include "bo/bo_self_crypto.h"
#include "bo/crypto/bo_keys.h"
#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"

#ifndef _WIN32
#include <signal.h>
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

// The server the tests started last (TestServer::start): on what port, and whether it works
// with the own crypto — the clients of the tests speak the implementation of their server
int g_serverPort = 0;
bool g_serverOwnCrypto = false;

// Is anything answering on the port? (a connection is accepted)
bool portAnswers(int port) {
  std::string error;
  Socket probe = Socket::connect(SERVER_HOST, port, 1, error);
  if (!probe.isValid()) {
    return false;
  }
  probe.close();
  return true;
}

// A socket that listens on the port, by a file of /proc/net/tcp: "0A" is the state LISTEN, the
// port is the hexadecimal number after the last colon of the local address
bool listenerInProcNetTcp(const std::string &file, int port) {
  std::string text;
  if (!readFile(file, text)) {
    return false;
  }
  std::istringstream lines(text);
  std::string line;
  std::getline(lines, line); // the header
  while (std::getline(lines, line)) {
    std::istringstream fields(line);
    std::string number;
    std::string local;
    std::string remote;
    std::string state;
    if (!(fields >> number >> local >> remote >> state) || state != "0A") {
      continue;
    }
    size_t colon = local.rfind(':');
    if (colon != std::string::npos && std::strtol(local.c_str() + colon + 1, nullptr, 16) == port) {
      return true;
    }
  }
  return false;
}

// Does a socket listen on the port? Under linux it is read from /proc/net/tcp: a connection is
// not the way to tell it under wine. The wineserver of the prefix keeps the listening socket of
// a server that was killed, nobody accepts the connections, the backlog gets full — and then
// the connections do not get through at all, as if there were no socket
bool portListened(int port) {
#ifdef __linux__
  return listenerInProcNetTcp("/proc/net/tcp", port) || listenerInProcNetTcp("/proc/net/tcp6", port);
#else
  return portAnswers(port);
#endif
}

#ifndef _WIN32
// The number of the wineserver that works with the prefix (0 when there is none): the
// environment of the process names the prefix
long long wineserverOfPrefix(const std::string &prefix) {
  const std::string wanted = "WINEPREFIX=" + prefix;
  std::error_code ec;
  fs::directory_iterator it("/proc", ec);
  for (const fs::directory_entry &entry : it) {
    const std::string number = entry.path().filename().u8string();
    std::string name;
    if (number.empty() || number[0] < '0' || number[0] > '9' ||
        !readFile(entry.path().u8string() + "/comm", name) || trim(name) != "wineserver") {
      continue;
    }
    std::string environment;
    if (!readFile(entry.path().u8string() + "/environ", environment)) {
      continue;
    }
    size_t from = 0; // the entries are separated by zero bytes
    while (from < environment.size()) {
      size_t zero = environment.find('\0', from);
      if (zero == std::string::npos) {
        zero = environment.size();
      }
      if (environment.compare(from, zero - from, wanted) == 0) {
        return std::atoll(number.c_str());
      }
      from = zero + 1;
    }
  }
  return 0;
}
#endif

// What the thread that joins the reader of a server's output says: the reader is over
struct ReaderEnded {
  std::mutex mutex;
  std::condition_variable signal;
  bool yes = false;
};

// How long TestServer::stop() waits for the reader of the output of a server: 5 seconds, and
// 200 milliseconds after the first time it was not enough — what holds the pipe then (under
// wine: the wineserver of the prefix) does not go away any more in this run
int g_readerPatienceMs = 5000;

bool settingsSayOwnCrypto(const std::string &settingsPath) {
  std::string text;
  YamlValue root;
  std::string error;
  if (!readFile(settingsPath, text) || !yamlParse(text, root, error) || !root.isMap()) {
    return false;
  }
  const YamlValue *impl = root.find("tls-impl");
  return impl != nullptr && impl->isScalar() && impl->scalar == "self-crypto";
}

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

std::string unitsDir(const std::string &name) {
  return prepareTestDir(pathJoin("units", name));
}

std::string smallTargetDir() {
  std::string dir = pathJoin(pathJoin(BO_TEST_BINARY_DIR, "bo-tests"), "target_dir");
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
  m_output = std::make_shared<ServerOutput>();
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
  std::string settings = "port: " + std::to_string(m_port) + "\nclients:\n  - " + yamlQuote(clientsDir) + "\n";
  if (testsUseOwnCrypto()) {
    settings += "tls-impl: self-crypto\n";
  }
  if (!isFile(configPath)) { // the test made its own settings: it is kept
    writeFile(configPath, settings);
  }
  if (isDir(clientsDir)) {
    return; // the test manages the keys itself (an empty directory too)
  }
  makeDirs(clientsDir);
  // One file per machine with both its keys: the PEM one of openssl and the one of X25519
  // for the own crypto — whichever the server works with, it finds the key it needs
  std::string boHome = trim(envVar("BO_HOME"));
  std::string error;
  std::string publicKey;
  std::string ofOwnCrypto;
  crypto::X25519KeyPair pair;
  if (!boHome.empty() && Tls::ensureIdentity(boHome, error) && readFile(pathJoin(boHome, "id.pub"), publicKey) &&
      crypto::ensureKeyPair(crypto::clientKeyFiles(boHome), pair, error) &&
      readFile(crypto::clientKeyFiles(boHome).pubPath, ofOwnCrypto)) {
    writeFile(pathJoin(clientsDir, "client-of-the-test.pub"), publicKey + ofOwnCrypto);
  }
  if (readFile(testIdentity().pubPath, publicKey) && readFile(testIdentityX25519().pubPath, ofOwnCrypto)) {
    writeFile(pathJoin(clientsDir, "raw-clients.pub"), publicKey + ofOwnCrypto);
  }
}

bool TestServer::start(const std::string &workDir, std::string &error) {
  writeDefaultSettings(workDir);
  g_serverPort = m_port;
  g_serverOwnCrypto = settingsSayOwnCrypto(pathJoin(workDir, "bo-server.yml"));
  std::vector<std::string> args = commandFromEnv("BO_TEST_SERVER");
  args.push_back("server");
  for (const std::string &arg : m_extraArgs) {
    args.push_back(arg);
  }
  // Something listens on the port already: the socket of a server that is gone, kept by the
  // wineserver of the prefix (see freePort). It is dealt with first — the waits below would
  // take minutes otherwise
  if (portListened(m_port)) {
    freePort();
    if (portListened(m_port)) {
      error = "another server listens on the port " + std::to_string(m_port) + " already";
      return false;
    }
  }
  if (!m_process->start(args, workDir, error)) {
    return false;
  }
  m_started = true;
  m_output = std::make_shared<ServerOutput>(); // a reader left behind goes on with the old one
  m_reader = std::thread(&TestServer::drain, m_process, m_output);

  // wait until the port accepts connections: 5 seconds; under wine a windows server starts
  // slowly now and then (a fresh wineserver), there it is 30
  const int attempts = contains(toLower(envVar("BO_TEST_SERVER")), "wine") ? 300 : 50;
  for (int attempt = 0; attempt < attempts; attempt++) {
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
  error = "the server did not start in " + std::to_string(attempts / 10) + " seconds";
  return false;
}

void TestServer::drain(std::shared_ptr<process> process, std::shared_ptr<ServerOutput> output) {
  std::string line;
  while (process->read_line(line)) {
    std::lock_guard<std::mutex> lock(output->mutex);
    output->lines.push_back(line);
  }
}

bool TestServer::joinReader(int patienceMs) {
  if (!m_reader.joinable()) {
    return true;
  }
  // The joining thread owns the reader (the object of the thread goes with it): left behind,
  // it has its own copy of everything and touches nothing of this object
  auto ended = std::make_shared<ReaderEnded>();
  std::thread joiner([reader = std::move(m_reader), ended]() mutable {
    reader.join();
    {
      std::lock_guard<std::mutex> lock(ended->mutex);
      ended->yes = true;
    }
    ended->signal.notify_all();
  });
  bool over;
  {
    std::unique_lock<std::mutex> lock(ended->mutex);
    over = ended->signal.wait_for(lock, std::chrono::milliseconds(patienceMs), [&]() { return ended->yes; });
  }
  if (over) {
    joiner.join();
  } else {
    joiner.detach(); // the pipe is still open: the reader ends when it closes, whenever that is
  }
  return over;
}

void TestServer::stop() {
  if (!m_started) {
    return;
  }
  m_process->kill(); // the pipe is closed by the dying server: the reader thread ends
  if (!joinReader(g_readerPatienceMs)) {
    g_readerPatienceMs = 200;
  }
  m_process->wait();
  m_started = false;
  freePort();
}

// After the death of the server nothing may listen on its port: the next server can not
// start otherwise, and a client is answered by nobody. The port is closed at once — except
// under wine: there the socket belongs to the wineserver of the prefix, which goes away by
// itself a moment after the death of the server, and once in a while does not (it does not
// react to 'wineserver -k' either). Such a wineserver is killed
void TestServer::freePort() {
  for (int attempt = 0; attempt < 50 && portListened(m_port); attempt++) {
    sleepSeconds(0.1); // 5 seconds at the most
  }
  if (!portListened(m_port)) {
    return;
  }
#ifndef _WIN32
  const std::string prefix = trim(envVar("WINEPREFIX"));
  long long wineserver = prefix.empty() ? 0 : wineserverOfPrefix(prefix);
  if (wineserver > 0 && ::kill(static_cast<pid_t>(wineserver), SIGKILL) == 0) {
    std::cout << "NOTE: the port " << m_port << " is still listened on 5 seconds after the server was killed: "
                 "the wineserver of the prefix (pid " << wineserver << ") is killed" << std::endl;
    for (int attempt = 0; attempt < 100 && portListened(m_port); attempt++) {
      sleepSeconds(0.1);
    }
  }
#endif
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
  joinReader(g_readerPatienceMs);
  m_started = false;
  return exitCode;
#endif
}

bool TestServer::is_running() {
  return m_started && m_process->is_running();
}

std::vector<std::string> TestServer::outputTail(size_t count) {
  std::lock_guard<std::mutex> lock(m_output->mutex);
  const std::vector<std::string> &lines = m_output->lines;
  size_t from = lines.size() > count ? lines.size() - count : 0;
  return std::vector<std::string>(lines.begin() + static_cast<long>(from), lines.end());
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

bool testsUseOwnCrypto() {
  std::string name = trim(envVar("BO_TEST_TLS_IMPL"));
  if (name.empty() || name == "openssl") {
    return false;
  }
  if (name == "self-crypto") {
    return true;
  }
  check(false, "BO_TEST_TLS_IMPL must be openssl or self-crypto (got '" + name + "'): openssl is used");
  return false;
}

// Does a client of the tests on this port speak the own crypto? When the server of the tests
// was started on it: as that server does (a test may have written its own settings, with the
// implementation of its choice). Another port (a scripted server of a test), or no server yet:
// as the environment says
bool clientUsesOwnCrypto(int port) {
  if (!testsUseOwnCrypto()) {
    return false;
  }
  if (g_serverPort == port) {
    return g_serverOwnCrypto;
  }
  return g_serverPort == 0;
}

const Identity &testIdentity() {
  static Identity identity;
  static bool ready = false;
  if (!ready) {
    std::string dir = pathJoin(pathJoin(BO_TEST_BINARY_DIR, "bo-tests"), "test_identity");
    std::string error;
    crypto::X25519KeyPair pair;
    if (!makeDirs(dir) || !Tls::ensureIdentity(dir, error) ||
        !crypto::ensureKeyPair(crypto::clientKeyFiles(dir), pair, error)) {
      check(false, "the identity of the raw clients of the tests: " + error);
    }
    identity = Identity::inDirectory(dir);
    ready = true;
  }
  return identity;
}

const crypto::X25519KeyFiles &testIdentityX25519() {
  testIdentity(); // makes both keys of the identity
  static crypto::X25519KeyFiles files;
  static bool ready = false;
  if (!ready) {
    files = crypto::clientKeyFiles(pathJoin(pathJoin(BO_TEST_BINARY_DIR, "bo-tests"), "test_identity"));
    ready = true;
  }
  return files;
}

// ---------------------------------------------------------------------
// a raw client of the protocol

RawClient::RawClient(int port, const std::string &identityDir) {
  std::string error;
  m_socket = Socket::connect(SERVER_HOST, port, 30, error); // the handshake may be slow under wine
  if (!m_socket.isValid()) {
    return; // the server does not listen: the checks of the test fail with empty answers
  }
  TlsContext context;
  if (clientUsesOwnCrypto(port)) {
    // The own crypto of bo: the key of X25519 of the machine. A client "without a certificate"
    // (NO_CERTIFICATE) gets a throwaway key instead: it is in no clients directory, so the
    // server refuses it the same way
    crypto::X25519KeyPair pair;
    crypto::X25519KeyFiles files;
    if (identityDir == NO_CERTIFICATE) {
      files = crypto::clientKeyFiles(pathJoin(prepareTestDir("bo-tests/raw_without_key"), "machine"));
    } else {
      files = identityDir.empty() ? testIdentityX25519() : crypto::clientKeyFiles(identityDir);
    }
    if (crypto::ensureKeyPair(files, pair, error)) {
      context = TlsContext::createSelfCrypto(pair, error);
    }
  } else {
    std::string certPath;
    std::string keyPath;
    if (identityDir != NO_CERTIFICATE) {
      Identity identity = identityDir.empty() ? testIdentity() : Identity::inDirectory(identityDir);
      certPath = identity.certPath;
      keyPath = identity.keyPath;
    }
    context = TlsContext::createClient(certPath, keyPath, error);
  }
  if (!context.isValid() || !m_socket.startTls(context, false, error)) {
    m_socket.close(); // a refused handshake is what some tests look for: tlsEstablished stays false
    return;
  }
  tlsEstablished = true;
  // The session itself: the usual timeout of the raw client. A reply may take a while on a disk
  // that is busy (right after a build the first commits of the base of the server were seen to
  // take more than ten seconds), and a reply that comes too late puts the whole conversation
  // one answer off — so it is waited for as long as for the handshake
  m_socket.setTimeouts(30);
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
  auto start = std::chrono::steady_clock::now();
  if (m_socket.recv(data, 1024) <= 0) {
    data.clear(); // the connection is closed, lost or timed out
    if (m_socket.timedOut()) {
      // A failed check would only show the empty answer: how long the client waited is said here
      double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      std::cout << std::fixed << std::setprecision(1) << "note: the raw client got nothing in " << waited
                << " s (timeout)" << std::endl;
    }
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

std::string tlsImplLine(int port) {
  return clientUsesOwnCrypto(port) ? "        tls_impl: \"self-crypto\"\n" : "";
}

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
  bool implNamed = false;
  for (const auto &setting : settings) {
    config += "        " + setting.first + ": " + yamlQuote(setting.second) + "\n";
    implNamed = implNamed || setting.first == "tls_impl";
  }
  if (!implNamed) {
    config += tlsImplLine(port);
  }
  std::string configPath = pathJoin(boHome, "config.yml");
  writeFile(configPath, config);
  std::cout << "Wrote test config: " << configPath << std::endl;
  return configPath;
}

} // namespace test
} // namespace bo
