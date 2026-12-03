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

#include "bo/bo_process.h"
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
class TestServer {
public:
  TestServer();
  ~TestServer(); // stops the server

  TestServer(const TestServer &) = delete;
  TestServer &operator=(const TestServer &) = delete;

  // The port the server has to listen on (the default: SERVER_PORT). When workDir has no
  // bo-server.yml yet, the default one is written there: this port and the keys file
  // 'authorized_keys' of BO_HOME (when BO_HOME is set)
  void setPort(int port);

  // extra arguments of 'bo server' (for example --config-dir <dir>)
  void setExtraArgs(const std::vector<std::string> &args);

  // Starts 'server' in workDir (BO_HOME has to be set before) and waits until the port
  // accepts connections. Returns false and fills the error when the server did not start
  bool start(const std::string &workDir, std::string &error);

  // kills the server
  void stop();

  // Asks the server to stop (SIGTERM) and waits for it: the exit code of the server, -1
  // when it had to be killed after timeoutSec (a windows process is killed at once)
  int stopGracefully(int timeoutSec);

  bool isRunning();

  // the last lines of the output of the server
  std::vector<std::string> outputTail(size_t count);

private:
  void drain();
  void writeDefaultSettings(const std::string &workDir);

  Process m_process;
  std::thread m_reader;
  std::mutex m_mutex;
  std::vector<std::string> m_lines;
  std::vector<std::string> m_extraArgs;
  int m_port;
  bool m_started;
};

// The end of a test: the summary with the failures and the last lines of the output of the
// server. Returns the exit code of the test: 0 when every check passed
int finish(TestServer &server);

// ---------------------------------------------------------------------
// a TCP proxy between the client and the server

// The clients connect to listenPort, everything is forwarded to the port of the server.
// The proxy can corrupt the first byte of the data the client sends right after the server
// asked for the given file: an upload with a wrong md5
class TcpTap {
public:
  TcpTap(int listenPort, int targetPort);
  ~TcpTap(); // stops the proxy

  TcpTap(const TcpTap &) = delete;
  TcpTap &operator=(const TcpTap &) = delete;

  // the name of the file whose upload must be corrupted ("" disables it)
  void setCorruptFile(const std::string &name);

  void stop();

private:
  struct Connection {
    std::shared_ptr<Socket> client;
    std::shared_ptr<Socket> server;
  };

  void acceptLoop();
  void forward(std::shared_ptr<Socket> from, std::shared_ptr<Socket> to, bool fromClient);

  BoSocketHandle m_listen;
  int m_targetPort;
  std::mutex m_mutex;
  std::string m_corruptFile;
  bool m_armed;
  std::vector<Connection> m_connections;
  std::vector<std::thread> m_threads;
  std::thread m_acceptor;
};

// ---------------------------------------------------------------------
// a raw client of the protocol

// A minimal client over a socket, like the raw client of the python conformance test:
// one recv() is one answer of the server
class RawClient {
public:
  explicit RawClient(int port = SERVER_PORT); // connects and reads the welcome message

  std::string welcome;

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

// Writes config.yml into boHome: one workdir with the server 'base' (the server port, the
// cache file next to the config). settings: the lines added to the server, for example
// {"tls", "off"} or {"tls_fingerprint", "pin"}.
// Returns the path of the file
std::string writeTestConfig(
    const std::string &workdir, const std::string &targetDir, const std::string &boHome, int port = SERVER_PORT,
    const std::vector<std::pair<std::string, std::string>> &settings = {}
);

} // namespace test
} // namespace bo
