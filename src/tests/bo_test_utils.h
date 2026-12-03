#pragma once

// The helpers of the tests written in C++ (src/tests): the checks, the files, the server in a
// subprocess and a raw client of the protocol (docs/PROTOCOL.md).
// The application under test is the built 'bo' or the command from BO_TEST_CLIENT /
// BO_TEST_SERVER (for example "wine ./bo.exe"), like for the python tests in tests/.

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

// ---------------------------------------------------------------------
// paths and files

std::string pathJoin(const std::string &dir, const std::string &name);

// the directory part of the path ("" for a name without a directory)
std::string parentDir(const std::string &path);

bool exists(const std::string &path);

// writes a text file creating the directories; the content is written as is
bool writeFile(const std::string &path, const std::string &content);

bool removeRecursively(const std::string &path);

// the names of the entries of the directory, sorted
std::vector<std::string> listDir(const std::string &dir);

// The directory for the temporary files of a test: <build dir>/bo-tests/<name>, recreated
// empty. The binary directory is taken from BO_TEST_BINARY_DIR (set by cmake)
std::string prepareTestDir(const std::string &name);

void setEnvVar(const std::string &name, const std::string &value);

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

  // Starts 'server' in workDir (BO_HOME has to be set before) and waits until the port
  // accepts connections. Returns false and fills the error when the server did not start
  bool start(const std::string &workDir, std::string &error);

  // kills the server
  void stop();

  bool isRunning();

  // the last lines of the output of the server
  std::vector<std::string> outputTail(size_t count);

private:
  void drain();

  Process m_process;
  std::thread m_reader;
  std::mutex m_mutex;
  std::vector<std::string> m_lines;
  bool m_started;
};

// The end of a test: the summary with the failures and the last lines of the output of the
// server. Returns the exit code of the test: 0 when every check passed
int finish(TestServer &server);

// ---------------------------------------------------------------------
// a raw client of the protocol

// A minimal client over a socket, like the raw client of the python conformance test:
// one recv() is one answer of the server
class RawClient {
public:
  RawClient(); // connects and reads the welcome message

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

} // namespace test
} // namespace bo
