#pragma once

// The helpers of the tests written in C++ (src/tests): the checks, the files, the client
// and the server as subprocesses, a TCP proxy and a raw client of the protocol
// (docs/PROTOCOL.md).
// The applications under test are the built 'bo' or the commands from BO_TEST_CLIENT /
// BO_TEST_SERVER (for example "wine ./bo.exe"), like for the python tests that were here.

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "bo/crypto/bo_keys.h"
#include "bo_process.h"
#include "bo/bo_socket.h"

namespace bo {
namespace test {

constexpr const char *SERVER_HOST = "127.0.0.1";
constexpr int SERVER_PORT = 4319; // 'bo server' always listens here

// Has to be the first call of main(): a connection closed by the peer must not kill the test
void initTests();

// ---------------------------------------------------------------------
// checks

// prints "OK: ..." or "FAIL: ..." and remembers the failures
bool check(bool condition, const std::string &message);

// the failures so far
std::vector<std::string> failures();

// like the repr of a python bytes value: 'hi\n' — for the messages of the checks
std::string repr(const std::string &data);

// "<message> (got <repr of the reply>)"
std::string withGot(const std::string &message, const std::string &reply);

// a check for an answer of the server: the reply is shown in the message when it differs
bool checkReply(const std::string &reply, const std::string &expected, const std::string &message);

// the same for the beginning of the answer
bool checkStartsWith(const std::string &reply, const std::string &prefix, const std::string &message);

bool endsWith(const std::string &s, const std::string &suffix);

bool contains(const std::string &s, const std::string &part);

// ---------------------------------------------------------------------
// paths and files

std::string pathJoin(const std::string &dir, const std::string &name);

// the directory part of the path ("" for a name without a directory)
std::string parentDir(const std::string &path);

bool exists(const std::string &path);

bool isDirectory(const std::string &path);

// writes a text file creating the directories; the content is written as is
bool writeFile(const std::string &path, const std::string &content);

bool removeRecursively(const std::string &path);

// the names of the entries of the directory, sorted
std::vector<std::string> listDir(const std::string &dir);

// all files of the directory recursively ('.git' is skipped): relative path ('/' separated)
// -> md5 of the file
std::map<std::string, std::string> listFiles(const std::string &root);

// The directory for the temporary files of a test: <build dir>/bo-tests/<name>, recreated
// empty. The binary directory is taken from BO_TEST_BINARY_DIR (set by cmake)
std::string prepareTestDir(const std::string &name);

// The directory of a test of the units (the executables of BO_TEST_UNITS): the one of
// prepareTestDir under units/<name>
std::string unitsDir(const std::string &name);

// A small directory for the checks that only need some target directory of the server (it is
// made when it is asked for the first time). Not '/tmp' of the machine: the server reads the
// md5 of every file of a target directory into its cache of the files in the background, and
// with a big '/tmp' the checks that came right after waited for that longer than their timeout
std::string smallTargetDir();

void setEnvVar(const std::string &name, const std::string &value);

void unsetEnvVar(const std::string &name);

// the full path of the program in PATH ("" when it is not there)
std::string which(const std::string &program);

void sleepSeconds(double seconds);

// ---------------------------------------------------------------------
// the client as a subprocess

// The result of one run of the client
struct RunResult {
  int exitCode = -1;  // -1: the timeout, -2: the client could not be started
  std::string output; // stdout + stderr
};

// Runs the client (BO_TEST_CLIENT or the built bo) with the arguments in workDir.
// BO_HOME and the other variables have to be set before with setEnvVar().
// stdinText: what is typed in ("" — the client gets no standard input at all, like under a
// script: a question of the client is not answered then)
RunResult runBo(
    const std::vector<std::string> &args, const std::string &workDir, const std::string &stdinText = "",
    int timeoutSec = 60
);

// ---------------------------------------------------------------------
// the server in a subprocess

// 'bo server' (the command from BO_TEST_SERVER or the built bo) with its output collected
// line by line, so that the pipe never blocks the server
// The output of a server of the tests, as its reader thread collects it. The thread holds the
// structure (and the process) itself: it may end long after TestServer is gone — see
// TestServer::stop()
struct ServerOutput {
  std::mutex mutex;
  std::vector<std::string> lines;
};

class TestServer {
public:
  TestServer();
  ~TestServer(); // stops the server

  TestServer(const TestServer &) = delete;
  TestServer &operator=(const TestServer &) = delete;

  // The port the server has to listen on (the default: SERVER_PORT). When workDir has no
  // bo-server.yml yet, the default one is written there: this port and the directory
  // 'clients' in workDir. The directory is made when there is none — with one file per key:
  // the public key of the client of this test (BO_HOME/id.pub — the identity is made when
  // there is none) and of the raw clients of the tests (testIdentity()) — before the server
  // starts. A test that needs other keys (or none) makes the directory itself (it may be
  // empty) before start()
  void setPort(int port);

  // extra arguments of 'bo server' (for example --config-dir <dir>)
  void setExtraArgs(const std::vector<std::string> &args);

  // Starts 'server' in workDir (BO_HOME has to be set before) and waits until the port
  // accepts connections. Returns false and fills the error when the server did not start
  bool start(const std::string &workDir, std::string &error);

  // Kills the server and stops reading its output — unless the pipe stays open: under wine
  // the wineserver of the prefix with its services can keep it after the death of the
  // server. The reader is left to itself then, after a wait; the lines that still come go
  // on being collected while this object lives
  void stop();

  // Asks the server to stop (SIGTERM) and waits for it: the exit code of the server, -1
  // when it had to be killed after timeoutSec (a windows process is killed at once)
  int stopGracefully(int timeoutSec);

  bool is_running();

  // the last lines of the output of the server
  std::vector<std::string> outputTail(size_t count);

private:
  // Reads the output of the process into the lines until the pipe is closed
  static void drain(std::shared_ptr<process> process, std::shared_ptr<ServerOutput> output);
  // Waits for the reader to end, patienceMs at the most. Returns false when it went on: it
  // is left to itself then
  bool joinReader(int patienceMs);
  // Makes sure nothing listens on the port any more (see stop())
  void freePort();
  void writeDefaultSettings(const std::string &workDir);

  std::shared_ptr<process> m_process;
  std::shared_ptr<ServerOutput> m_output; // the lines of the output, with their mutex
  std::thread m_reader;
  std::vector<std::string> m_extraArgs;
  int m_port;
  bool m_started;
};

// The end of a test: the summary with the failures and the last lines of the output of the
// server. Returns the exit code of the test: 0 when every check passed
int finish(TestServer &server);

// The identity of the raw clients of the tests (made once, in bo-tests/test_identity)
const Identity &testIdentity();

// The implementation of the secure connection the tests run with: TLS of openssl, or — when
// the environment BO_TEST_TLS_IMPL is 'self-crypto' — the own crypto of bo. Then every server
// the tests starts with its default settings gets 'tls-impl: self-crypto', the raw clients
// and bo itself speak the own crypto, and the keys of X25519 of the machines lie in the
// clients directories: the same tests, another implementation under them
bool testsUseOwnCrypto();

// The key of X25519 of the raw clients of the tests, in the directory of their identity
// (id-x25519.key, id-x25519.pub); it is made there when there is none
const crypto::X25519KeyFiles &testIdentityX25519();

// ---------------------------------------------------------------------
// a raw client of the protocol

// with no certificate at all: RawClient(port, NO_CERTIFICATE)
constexpr const char *NO_CERTIFICATE = "-";

// A minimal client over a TLS connection: the handshake at once with an identity (the
// identity of the raw clients of the tests, or the one of a directory), then one recv()
// is one answer of the server
class RawClient {
public:
  // identityDir: "" — the identity of the raw clients of the tests; NO_CERTIFICATE — no
  // certificate is shown (the server has to refuse the handshake); otherwise a directory
  // with an identity (id.crt, id.key)
  explicit RawClient(int port = SERVER_PORT, const std::string &identityDir = "");

  bool tlsEstablished = false; // the handshake was made (the first message is in welcome)
  std::string welcome;         // the first message of the server inside TLS: the welcome or FAILED ...

  // sends one command line, returns the reply (one recv, up to 1024 bytes)
  std::string cmd(const std::string &name, const std::string &value = "");

  // sends raw bytes
  void send(const std::string &data);

  // one recv: up to 1024 bytes, "" when the connection is closed or lost
  std::string recv();

  // reads until the data ends with the suffix (or the server closes the connection)
  std::string recvUntil(const std::string &suffix);

  // reads until the server closes the connection; data is everything received.
  // Returns false when the server did not close it (a timeout)
  bool readAll(std::string &data);

  // sends OUTPUT_REQUEST until OUTPUT_FINISHED / OUTPUT_FAILED; returns the replies
  std::vector<std::string> readOutput(size_t maxLines = 50);

  // send/receive inactivity timeout in seconds
  void setTimeout(int timeoutSec);

  // stops sending: the server sees the end of the data
  bool shutdownWrite();

  // closes the connection (the client does not talk any more: the answers are "")
  void close();

  Socket &socket() {
    return m_socket;
  }

private:
  Socket m_socket;
};

// the server has to close the connection without sending anything more
bool checkClosed(RawClient &client, const std::string &message);

// ---------------------------------------------------------------------
// the configuration of the client

// The line 'tls_impl' for the server of a config written by a test by hand (the indentation
// of writeTestConfig): with the own crypto of bo when the server of the tests on this port
// works with it, "" with TLS (the default of the client)
std::string tlsImplLine(int port);

// Writes config.yml into boHome: one workdir with the server 'base' (the server port, the
// cache file next to the config, 'tls_impl' as the server of this port works — see
// tlsImplLine). settings: the lines added to the server, for example
// {"tls_fingerprint", "pin"}.
// Returns the path of the file
std::string writeTestConfig(
    const std::string &workdir, const std::string &targetDir, const std::string &boHome, int port = SERVER_PORT,
    const std::vector<std::pair<std::string, std::string>> &settings = {}
);

} // namespace test
} // namespace bo
