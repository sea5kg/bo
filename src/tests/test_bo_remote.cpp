// End-to-end tests for bo: remote commands, error handling and CLI.
//
// The connection is TLS from its first byte, so an upload can not be corrupted on the way
// any more: the reaction of the client to WRONG_MD5 is checked with a scripted server of the
// test. Covered:
//   - remote run: arguments, quoted arguments, long command, long output line, exit code
//   - sync: WRONG_MD5 from the server is reported, the next sync retries the file
//   - sync: empty directories are removed on the server, 'Changes' counter
//   - files the server can not write are skipped and listed at the end; non-ascii paths
//   - server answers FAILED and closes the connection on: invalid cache entry,
//     path with '..', non-YAML cache
//   - a command stack runs all its commands (remote-run + local)
//   - 'bo remote run -b': the command goes on in the background when bo is over, its output
//     goes to a log (named by the server, or by -o); the list of the started processes;
//     'bo remote ps': the processes of bo with their logs (-l), every process (-a)
//   - CLI from a subdirectory and without an initialized directory
//   - 'bo diff': what 'bo sync' would do now, without the server
//   - the patterns of 'bo ignore' (the syntax of .gitignore, the matcher), 'bo ignore' add / show /
//     remove ('ignore' of config.yml); 'bo sync', 'bo sync back' and 'bo diff' do not touch what
//     is ignored
//   - 'bo sync <file|dir>' and 'bo sync -f <file|dir>': only the files of the path go to
//     the server (again), the other changes wait; the mistakes
//   - 'bo sync back': the files made on the server are taken, an unsent change of this machine
//     is left alone (-f: the server wins), the paths, the mistakes
//   - the rights of a file (chmod, an executable script) go to the server with 'bo sync'; a YAML
//     cache of an earlier version is not read (everything is sent once)
//   - the base of the client on the wrapper of sea5kg (bo_client_database): the files are
//     written, read back, replaced and removed; the updates of the base; a foreign base
//   - the cache of the client is an SQLite base: made by load(), kept in the file, the single
//     rows are written at once; without cache_path in the config it gets its usual place; a
//     base that is not one, or is broken: the question about a new one ('y' — everything is
//     sent once). The snapshot goes to the server from the memory: no file is made
//   - 'bo remote ls' against the server
//   - the cache of the files of the server: the files received, changed, deleted and the ones
//     read from the disk
//   - the server does not leave a 'test' file in its working directory
//
// The exit code is 0 when every check passed.

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>

#include "bo/utils/bo_yaml.h"
#include "bo_global.h"
#include "bo_test_protocol.h"
#include "bo_test_utils.h"
#include "bo/client/bo_client_files_cache.h"
#include "bo_client_database.h"
#include "bo/bo_ignore.h"
#include "bo/server/bo_server_cache_files.h"
#include "bo/server/bo_server_processes.h"
#include "sqlite3.h"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace bo {
namespace test {

namespace {

constexpr int SCRIPTED_PORT = 4320; // the scripted server of the test listens here

// reads exactly size bytes from the socket
bool receiveBytes(Socket &socket, long long size, std::string &data) {
  data.clear();
  while (static_cast<long long>(data.size()) < size) {
    std::string chunk;
    long long left = size - static_cast<long long>(data.size());
    if (socket.readSome(chunk, static_cast<size_t>(left)) <= 0) {
      return false;
    }
    data += chunk;
  }
  return true;
}

// A server of the test for one session. It speaks the protocol like the real one up to the
// upload of one file ("hello.txt") and answers WRONG_MD5 to it: so the reaction of the real
// client to a refused upload is checked. Its certificate is the identity of the raw clients
// of the tests; the certificate of the client is not checked here
class ScriptedServer {
public:
  ScriptedServer() : m_listen(BO_INVALID_SOCKET) {
  }

  ~ScriptedServer() {
    stop();
  }

  ScriptedServer(const ScriptedServer &) = delete;
  ScriptedServer &operator=(const ScriptedServer &) = delete;

  // listens on SCRIPTED_PORT
  bool start(std::string &error) {
    m_listen = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_listen == BO_INVALID_SOCKET) {
      error = "socket() failed";
      return false;
    }
    int reuse = 1;
    ::setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(SCRIPTED_PORT));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(m_listen, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 || ::listen(m_listen, 4) != 0) {
      error = "can not listen on the port " + std::to_string(SCRIPTED_PORT) + ": errno " + std::to_string(errno);
      CLOSE_SOCKET(m_listen);
      m_listen = BO_INVALID_SOCKET;
      return false;
    }
    m_thread = std::thread(&ScriptedServer::acceptLoop, this);
    return true;
  }

  void stop() {
    if (m_listen == BO_INVALID_SOCKET) {
      return;
    }
#ifdef _WIN32
    ::shutdown(m_listen, SD_BOTH);
#else
    ::shutdown(m_listen, SHUT_RDWR);
#endif
    CLOSE_SOCKET(m_listen); // accept() fails: the thread ends
    m_listen = BO_INVALID_SOCKET;
    if (m_thread.joinable()) {
      m_thread.join();
    }
  }

private:
  void acceptLoop() {
    for (;;) {
      BoSocketHandle socket = ::accept(m_listen, nullptr, nullptr);
      if (socket == BO_INVALID_SOCKET) {
        return;
      }
      serve(socket);
    }
  }

  // one session: the welcome, the parameters, the snapshot, then the file gets WRONG_MD5
  void serve(BoSocketHandle handle) {
    Socket socket = Socket::fromHandle(handle);
    socket.setTimeouts(10);
    std::string error;
    TlsContext context = TlsContext::createServer(testIdentity().certPath, testIdentity().keyPath, false, error);
    if (!context.isValid() || !socket.startTls(context, true, error)) {
      return;
    }
    if (!socket.sendAll(std::string("Welcome to bo server (") + WSJCPP_APP_VERSION + ")\nTARGET_DIR? ")) {
      return;
    }
    long long cacheSize = 0;
    std::string snapshot;
    for (;;) {
      std::string line;
      if (socket.readLine(line, 1024 * 1024) <= 0) {
        return;
      }
      std::string command = trim(line);
      size_t space = command.find(' ');
      std::string name = space == std::string::npos ? command : command.substr(0, space);
      std::string value = space == std::string::npos ? "" : trim(command.substr(space + 1));
      if (name == "CACHE_SIZE") {
        cacheSize = std::atoll(value.c_str());
      }
      if (name == "CACHE_SEND") { // "ACCEPTED" first, then the data, then "ACCEPTED" again
        if (!socket.sendAll("ACCEPTED") || !receiveBytes(socket, cacheSize, snapshot) || !socket.sendAll("ACCEPTED")) {
          return;
        }
        continue;
      }
      if (name == "ACTION_REQUEST") {
        long long size = 0;
        YamlValue cache;
        std::string yamlError;
        if (yamlParse(snapshot, cache, yamlError)) {
          const YamlValue *entry = cache.find("hello.txt");
          if (entry != nullptr && entry->find("size") != nullptr) {
            entry->find("size")->toLongLong(size);
          }
        }
        std::string data;
        if (!socket.sendAll("ACTION_SEND_ME_FILE hello.txt") || !receiveBytes(socket, size, data)) {
          return;
        }
        socket.sendAll("WRONG_MD5"); // the upload "is damaged": the client has to report it
        return;
      }
      if (!socket.sendAll(name == "TARGET_DIR" ? "ACCEPTED " + value : "ACCEPTED")) {
        return;
      }
    }
  }

  BoSocketHandle m_listen;
  std::thread m_thread;
};

// act as a raw client: send the snapshot and one ACTION_REQUEST.
// Return (all the bytes received after the welcome, did the server close the connection)
std::pair<std::string, bool> rawSyncSession(const std::string &targetDir, const std::string &snapshotText,
                                            const std::string &cacheMd5 = "") {
  RawClient client;
  std::string received;
  std::vector<std::pair<std::string, std::string>> params = {
      {"TARGET_DIR", targetDir},
      {"CACHE_MD5", cacheMd5.empty() ? md5_by_string(snapshotText) : cacheMd5},
      {"CACHE_SIZE", std::to_string(snapshotText.size())},
      {"SEND_BUFFER_SIZE", "512"},
      {"CACHE_SEND", "1"},
  };
  for (const auto &param : params) {
    received += client.cmd(param.first, param.second);
  }
  client.send(snapshotText);
  received += client.recv();
  client.send("ACTION_REQUEST\n");
  std::string data;
  bool closed = client.readAll(data);
  return {received + data, closed};
}

// no temporary files of the server ('.bo-*.tmp') are left in the directory
bool noLeftovers(const std::string &dir) {
  for (const std::string &name : listDir(dir)) {
    if (startsWith(name, ".bo-")) {
      return false;
    }
  }
  return true;
}

// ---------------------------------------------------------------------
// remote run: arguments, quoting, long command, long output line, exit code

void testRemoteRun(const std::string &workdir) {
  RunResult result = runBo({"remote", "run", "echo", "ARG1", "ARG2"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "ARG1 ARG2\n"), "remote run passes several arguments");
  result = runBo({"remote", "run", "echo", "a b", "c"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "a b c\n"), "remote run quotes arguments with spaces");
  result = runBo({"remote", "run", "exit 3"}, workdir);
  check(result.exitCode == 3, "remote run returns the exit code of the remote command (got " +
                                  std::to_string(result.exitCode) + ")");
  std::string longWord(1500, 'a');
  result = runBo({"remote", "run", "echo " + longWord}, workdir);
  check(result.exitCode == 0 && contains(result.output, longWord + "\n"),
        "remote run with a command longer than 1024 bytes");
  result = runBo({"remote", "run", "head -c 20000 /dev/zero | tr '\\0' a"}, workdir);
  std::string longLine(20000, 'a');
  check(result.exitCode == 0 && contains(result.output, longLine) && !contains(result.output, longLine + "a"),
        "remote run with an output line longer than 4096 bytes");
  result = runBo({"remote", "run", "printf '\\xff\\xfe'"}, workdir);
  check(result.exitCode == 0 && !contains(result.output, "Traceback"), "remote run with a non-utf8 output");
}

// ---------------------------------------------------------------------
// a corrupted upload must not damage the file on the server

void testSyncCorruptedUpload(const std::string &workdir, const std::string &targetDir, const std::string &boHome) {
  std::string targetFile = pathJoin(targetDir, "hello.txt");
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "corrupted attempt\n");
  // the client is pointed at the scripted server for one sync: it answers WRONG_MD5
  ScriptedServer scripted;
  std::string error;
  if (!scripted.start(error)) {
    check(false, "the scripted server of the test starts: " + error);
    return;
  }
  writeTestConfig(workdir, targetDir, boHome, SCRIPTED_PORT);
  RunResult result = runBo({"sync"}, workdir, "y\n"); // the question about the key of the scripted server
  scripted.stop();
  check(result.exitCode == 8 && contains(result.output, "WRONG_MD5"),
        "sync reports WRONG_MD5 when the server does not accept the upload (exit " + std::to_string(result.exitCode) +
            ")");
  std::string content;
  check(readFile(targetFile, content) && content == "hello world\n" && noLeftovers(targetDir),
        "the real server is not touched by the refused upload");
  writeTestConfig(workdir, targetDir, boHome); // back to the real server
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && readFile(targetFile, content) && content == "corrupted attempt\n",
        "the next sync retries the file");
}

// ---------------------------------------------------------------------
// empty directories are removed on the server; 'Changes' counts modified files

void testSyncDirsAndCounter(const std::string &workdir, const std::string &targetDir) {
  writeFile(pathJoin(workdir, "sub/deep/deep.txt"), "deep\n");
  RunResult result = runBo({"sync"}, workdir);
  std::string deepFile = pathJoin(targetDir, "sub/deep/deep.txt");
  check(result.exitCode == 0 && isFile(deepFile), "sync creates nested directories");
  sleepSeconds(1.1);
  removeRecursively(pathJoin(workdir, "sub/deep"));
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && !exists(pathJoin(targetDir, "sub")),
        "empty directories are removed on the server after delete");
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "hello v2\n");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Changes:  1 ,"), "Changes counts a modified file");
}

// ---------------------------------------------------------------------
// the files the server can not write are skipped

void testSyncSkippedFile(const std::string &workdir, const std::string &targetDir) {
  writeFile(pathJoin(workdir, "skipped.txt"), "to be synced\n");
  std::string obstacle = pathJoin(targetDir, "skipped.txt");
  makeDirs(obstacle); // a directory where the file must go: the move fails every time
  writeFile(pathJoin(workdir, "blocker/inner.txt"), "inner\n");
  std::string blocker = pathJoin(targetDir, "blocker");
  writeFile(blocker, "a file where the directory must be\n");
  writeFile(pathJoin(workdir, "zz-last.txt"), "last\n");
  std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
  RunResult result = runBo({"sync"}, workdir);
  double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  std::cout << "  (the retries of the server took " << elapsed << " sec)" << std::endl;
  std::string tail = result.output.size() > 500 ? result.output.substr(result.output.size() - 500) : result.output;
  size_t summaryAt = result.output.find("ERROR (7)");
  std::string summary = summaryAt == std::string::npos ? "" : result.output.substr(summaryAt);
  std::string header = "ERROR (7) Sync failed: 2 file(s) could not be written on the server:";
  check(result.exitCode == 7 && startsWith(summary, header),
        "sync exits with 7 and lists the skipped files at the end (got " + std::to_string(result.exitCode) + ": " +
            repr(tail) + ")");
  bool listed = contains(summary, "skipped.txt: could not replace the file:") &&
                contains(summary, "blocker/inner.txt: could not create the directory");
  check(listed, "every skipped file is listed with its reason");
  check(elapsed >= 7.0, "the server retries the move before skipping the file");
  check(isDirectory(obstacle) && isFile(blocker), "the obstacles are not touched");
  std::string content;
  check(readFile(pathJoin(targetDir, "zz-last.txt"), content) && content == "last\n",
        "the files after the skipped ones are synced");
  check(noLeftovers(targetDir), "no temporary files are left in the target dir");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 7 && contains(result.output, "2 file(s) could not be written"),
        "the skipped files are sent again by the next sync");
  removeRecursively(obstacle);
  removeFile(blocker);
  result = runBo({"sync"}, workdir);
  bool synced = readFile(obstacle, content) && content == "to be synced\n" &&
                readFile(pathJoin(targetDir, "blocker/inner.txt"), content) && content == "inner\n";
  check(result.exitCode == 0 && synced, "the files are synced once the obstacles are gone");
#ifndef _WIN32
  if (::geteuid() != 0) { // root may write into a directory without the write permission
    std::string readonly = pathJoin(targetDir, "readonly");
    makeDirs(readonly);
    writeFile(pathJoin(workdir, "readonly/file.txt"), "read only\n");
    setFileMode(readonly, 0555);
    result = runBo({"sync"}, workdir);
    setFileMode(readonly, 0755);
    check(result.exitCode == 7 && contains(result.output, "readonly/file.txt: Could not create a temporary file in"),
          "a directory where nothing can be created: the file is skipped with the reason");
  }
#endif
}

// ---------------------------------------------------------------------
// the directories and files with non-ascii letters in their names

void testSyncUnicodePaths(const std::string &workdir, const std::string &targetDir) {
  std::string relative = "MyApplication/Müllerberg, Bergland/настройки.txt";
  writeFile(pathJoin(workdir, relative), "привет\n");
  writeFile(pathJoin(workdir, "Grüße.txt"), "hello\n");
  std::string targetFile = pathJoin(targetDir, relative);
  RunResult result = runBo({"sync"}, workdir);
  std::string content;
  bool synced = readFile(targetFile, content) && content == "привет\n" &&
                readFile(pathJoin(targetDir, "Grüße.txt"), content) && content == "hello\n";
  check(result.exitCode == 0 && synced,
        "files with non-ascii names are synced (exit " + std::to_string(result.exitCode) + ")");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Changes:  0 ,"),
        "the mtimes of such files survive the cache file");
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, relative), "привет v2\n");
  result = runBo({"sync"}, workdir);
  bool changed = readFile(targetFile, content) && content == "привет v2\n";
  check(result.exitCode == 0 && contains(result.output, "Changes:  1 ,") && changed,
        "a change of such a file is noticed and synced");
}

// ---------------------------------------------------------------------
// the server answers FAILED and closes the connection on a bad snapshot

void testServerRejectsBadCache(const std::string &targetDir) {
  std::pair<std::string, bool> session = rawSyncSession(
      targetDir, snapshot({{"hello.txt", entry({{"required_sync", "\"UPDATE\""}, {"size", "5"}})}}));
  check(contains(session.first, "FAILED") && session.second, "cache entry without md5 -> FAILED + close");
  session = rawSyncSession(targetDir, snapshot({{"../evil.txt",
                                                 entry({{"required_sync", "\"UPDATE\""},
                                                        {"md5", "\"" + std::string(32, '0') + "\""},
                                                        {"size", "5"},
                                                        {"last_modify", "1.0"},
                                                        {"last_modify_formatted", "\"x\""},
                                                        {"version", "0"}})}}));
  std::string evilFile = pathJoin(parentDir(targetDir), "evil.txt");
  check(contains(session.first, "FAILED") && session.second && !exists(evilFile),
        "path with '..' -> FAILED + close, nothing written outside target dir");
  session = rawSyncSession(targetDir, "{[not yaml");
  check(contains(session.first, "FAILED") && session.second, "non-YAML cache -> FAILED + close");
}

// ---------------------------------------------------------------------
// a configured command runs all its steps

bool configHasWorkdir(const std::string &configPath, const std::string &dir, const std::string &command) {
  // command "": is the workdir there; otherwise: has the workdir this command
  std::string content;
  YamlValue config;
  std::string error;
  if (!readFile(configPath, content) || !yamlParse(content, config, error)) {
    return false;
  }
  const YamlValue *workdirs = config.find("workdirs");
  const YamlValue *workdir = workdirs != nullptr ? workdirs->find(dir) : nullptr;
  if (workdir == nullptr) {
    return false;
  }
  if (command.empty()) {
    return true;
  }
  const YamlValue *commands = workdir->find("commands");
  return commands != nullptr && commands->find(command) != nullptr;
}

void testCommandStack(const std::string &workdir, const std::string &boHome) {
  std::string configPath = pathJoin(boHome, "config.yml");
  std::string marker = pathJoin(workdir, "local_marker.txt");
  RunResult result = runBo({"config", "command", "build"}, workdir,
                           "remote-run: echo remote-one\nlocal: touch local_marker.txt\n\n");
  check(result.exitCode == 0 && contains(result.output, "Done."), "config command creates a command");
  result = runBo({"build"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "remote-one\n"), "command stack runs remote-run");
  check(isFile(marker), "command stack runs local after remote-run");
  if (isFile(marker)) {
    removeFile(marker);
  }
  std::string never = pathJoin(workdir, "never.txt");
  result = runBo({"config", "command", "failbuild"}, workdir, "remote-run: exit 5\nlocal: touch never.txt\n\n");
  check(result.exitCode == 0, "config command creates a failing command");
  result = runBo({"failbuild"}, workdir);
  check(result.exitCode != 0 && contains(result.output, "ERROR (703)") && !exists(never),
        "command stack stops after a failed remote command");
}

// ---------------------------------------------------------------------
// config command / remove-command work from a subdirectory of the project

void testCliSubdir(const std::string &workdir, const std::string &boHome) {
  std::string configPath = pathJoin(boHome, "config.yml");
  std::string subdir = pathJoin(workdir, "sub");
  makeDirs(subdir);
  RunResult result = runBo({"config", "command", "subcmd"}, subdir, "local: echo from-sub\n\n");
  check(result.exitCode == 0 && !contains(result.output, "Traceback"), "config command works from a subdirectory");
  bool saved = configHasWorkdir(configPath, workdir, "subcmd") && !configHasWorkdir(configPath, subdir, "");
  check(saved, "the command is saved in the project root, not in the subdirectory");
  result = runBo({"config", "remove-command", "subcmd"}, subdir);
  check(result.exitCode == 0 && !configHasWorkdir(configPath, workdir, "subcmd"),
        "config remove-command works from a subdirectory");
}

// ---------------------------------------------------------------------
// clean errors (no traceback) in a directory that is not initialized

void testCliNotInitialized(const std::string &tmp) {
  std::string emptyDir = pathJoin(tmp, "not_initialized");
  makeDirs(emptyDir);
  RunResult result = runBo({"config", "deinit"}, emptyDir);
  check(result.exitCode == 5 && contains(result.output, "ERROR (5)") && !contains(result.output, "Traceback"),
        "config deinit without init -> error 5");
  result = runBo({"remote", "run", "echo", "hi"}, emptyDir);
  check(result.exitCode == 6 && contains(result.output, "ERROR (6)") && !contains(result.output, "Traceback"),
        "remote run without init -> error 6");
}

// ---------------------------------------------------------------------
// 'bo remote run -b': the command goes on in the background, its output goes to a log

// waits until the file has the text
bool fileHas(const std::string &path, const std::string &text, double seconds) {
  std::string content;
  for (int i = 0; i < static_cast<int>(seconds * 5); i++) {
    if (readFile(path, content) && contains(content, text)) {
      return true;
    }
    sleepSeconds(0.2);
  }
  return false;
}

void testRemoteRunBackground(const std::string &workdir, const std::string &targetDir, const std::string &serverCwd) {
  RunResult result = runBo({"remote", "run", "-b"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "Usage"),
        "'bo remote run -b' without a command: exit code 3");
  result = runBo({"remote", "run", "-b", "-o"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "Expected the file after -o"),
        "'bo remote run -b -o' without the file: exit code 3");
  // bo returns at once, the command goes on
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  result = runBo({"remote", "run", "-b", "sleep 2; echo finished"}, workdir);
  double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  check(result.exitCode == 0 && elapsed < 1.5 && contains(result.output, "Started on the server: pid ") &&
                contains(result.output, "    sleep 2; echo finished\n") &&
                contains(result.output, "The output goes to " + pathJoin(serverCwd, "logs") + "/"),
        "'bo remote run -b' returns at once with the pid, the command and the log (the command needs 2 sec, bo "
            "took " + std::to_string(elapsed) + ")");
  std::vector<std::string> logs = listDir(pathJoin(serverCwd, "logs"));
  std::string logPath = pathJoin(pathJoin(serverCwd, "logs"), logs.empty() ? "none" : logs[0]);
  std::string content;
  bool named = logs.size() == 1 && endsWith(logs[0], ".log") && readFile(logPath, content) &&
               contains(content, "[bo] command: sleep 2; echo finished\n") &&
               contains(content, "[bo] directory: " + targetDir);
  check(named, "'bo remote run -b' without -o: the log is named by the server, in 'logs' next to its settings, "
               "with a header");
  check(!contains(content, "\nfinished\n") && fileHas(logPath, "\nfinished\n", 8),
        "'bo remote run -b': the command was still running when bo was over, its output came into the log");
  // The file named by the client (absolute here: the other tests count the files of the
  // target directory; a relative one is relative to the directory of the command — the
  // protocol test has it): without a header, only the output
  std::string named2 = pathJoin(prepareTestDir("test_bo_remote/background"), "output.log");
  result = runBo({"remote", "run", "--background", "--output", named2, "echo to the file"}, workdir);
  bool written = result.exitCode == 0 && contains(result.output, "The output goes to " + named2) &&
                 fileHas(named2, "to the file", 8) && readFile(named2, content) && trim(content) == "to the file";
  check(written, "'bo remote run -b -o <file>': the output goes to the file the client named, nothing else is "
                 "written into it");
  result = runBo({"remote", "run", "-b", "-o", named2, "echo again"}, workdir);
  bool replaced = result.exitCode == 0 && fileHas(named2, "again", 8) && readFile(named2, content) &&
                  trim(content) == "again";
  check(replaced, "'bo remote run -b -o <file>' of an existing file: it is started anew (the old output is gone)");
  // the options are before the command: after it the words are the arguments of the command
  result = runBo({"remote", "run", "echo", "-b"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "\n-b\n"),
        "'bo remote run echo -b': the command waits as usual");
}

// ---------------------------------------------------------------------
// 'bo remote ps': the processes bo started, their logs, and every process of the server

void testRemotePs(const std::string &workdir) {
  RunResult result = runBo({"remote", "ps", "-x"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "Usage"),
        "'bo remote ps' with an unknown option: exit code 3");
  result = runBo({"remote", "ps"}, workdir);
  bool listed = result.exitCode == 0 && contains(result.output, "The processes bo started on the server:\n") &&
                contains(result.output, "  PID  STATE    STARTED              CLIENT      COMMAND\n") &&
                contains(result.output, "  exited   ") && contains(result.output, "  echo to the file\n");
  check(listed, "'bo remote ps': the processes bo started before ('bo remote run -b'), an ended one is 'exited'");
  result = runBo({"remote", "ps", "-l"}, workdir);
  bool withLogs = result.exitCode == 0 && contains(result.output, "        log: ") &&
                  contains(result.output, "output.log\n") && !contains(result.output, "[bo] command");
  check(withLogs, "'bo remote ps -l': with the log of every process");
  runBo({"remote", "run", "-b", "sleep 2"}, workdir);
  result = runBo({"remote", "ps"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "  running  ") && contains(result.output, "  sleep 2\n"),
        "'bo remote ps': a process that goes on is 'running' (a posix shell)");
  result = runBo({"remote", "ps", "-a"}, workdir);
  bool every = result.exitCode == 0 && contains(result.output, "The processes of the server:\n") &&
               contains(result.output, " PID") && std::count(result.output.begin(), result.output.end(), '\n') > 5;
  check(every, "'bo remote ps -a': every process of the server, as the system tells them");
}

// the list of the processes the server started in the background (what 'bo remote ps' will show)
void testServerProcesses() {
  BoServerProcesses processes;
  check(processes.list().empty() && processes.count() == 0, "the list of the background processes is empty at first");
  StartedProcess system;
  system.pid = 1; // the system itself: it is there as long as the machine is
  system.name = "make build";
  processes.add(system);
  StartedProcess gone;
  gone.pid = 2147483646LL; // more than any number of a process has
  gone.name = "sleep 1";
  processes.add(gone);
  std::vector<StartedProcess> list = processes.list();
  check(processes.count() == 2 && list.size() == 2 && list[0].name == "sleep 1" && list[0].pid == gone.pid &&
            !list[0].running,
        "the last started is the first in the list; a process that is not there any more is not running");
  check(list[1].name == "make build" && list[1].running,
        "... and one that is there is running (found out at the moment of the listing)");
}

// ---------------------------------------------------------------------
// the patterns of 'bo ignore' (the syntax of .gitignore)

void testIgnorePatterns() {
  struct Case {
    std::string pattern;
    std::string text;
    bool expected;
  };
  const std::vector<Case> cases = {
      {"*.o", "a.o", true},
      {"*.o", "dir/a.o", false},
      {"*.o", "a.c", false},
      {"**/a.o", "a.o", true},
      {"**/a.o", "x/y/a.o", true},
      {"a/**/b", "a/b", true},
      {"a/**/b", "a/x/y/b", true},
      {"a/**/b", "a/x/b/c", false},
      {"a/**", "a/x/y", true},
      {"a/**", "a", false},
      {"?.txt", "a.txt", true},
      {"?.txt", "ab.txt", false},
      {"?.txt", "/.txt", false},
      {"[abc].txt", "b.txt", true},
      {"[a-c].txt", "c.txt", true},
      {"[!abc].txt", "b.txt", false},
      {"[!abc].txt", "d.txt", true},
      {"src/*.cpp", "src/a.cpp", true},
      {"src/*.cpp", "src/x/a.cpp", false},
      {"a\\*b", "a*b", true},
      {"a\\*b", "axb", false},
  };
  int passed = 0;
  for (const Case &item : cases) {
    passed += globMatch(item.pattern, item.text) == item.expected;
  }
  check(passed == static_cast<int>(cases.size()),
        "the patterns of 'bo ignore': " + std::to_string(passed) + "/" + std::to_string(cases.size()) + " cases");

  BoIgnore ignore;
  ignore.setPatterns({"*.log", "build/", "/top.txt", "!keep.log", "doc/**/*.md"});
  check(ignore.rules().size() == 5, "'ignore' of the config as the rules: 5 patterns");
  struct RuleCase {
    std::string path;
    bool isDir;
    bool expected;
  };
  const std::vector<RuleCase> ruleCases = {
      {"x/y/a.log", false, true},     // the name at any level
      {"keep.log", false, false},     // '!' includes it back
      {"sub/keep.log", false, false},
      {"build", true, true},          // 'build/': directories only
      {"build", false, false},        // ... a file with that name is not ignored
      {"sub/build", true, true},
      {"sub/build/x.o", false, true}, // a file of an ignored directory
      {"sub/build/keep.log", false, true}, // '!' does not help inside an ignored directory
      {"top.txt", false, true},       // '/top.txt': the root of the project only
      {"sub/top.txt", false, false},
      {"doc/a/b/c.md", false, true},  // 'doc/**/*.md'
      {"doc/x.md", false, true},
      {"other/x.md", false, false},
      {"src/main.cpp", false, false},
  };
  int ok = 0;
  for (const RuleCase &item : ruleCases) {
    ok += ignore.isIgnored(item.path, item.isDir) == item.expected;
  }
  check(ok == static_cast<int>(ruleCases.size()),
        "the rules of the patterns: " + std::to_string(ok) + "/" + std::to_string(ruleCases.size()) + " cases");
  BoIgnore none;
  check(none.empty() && !none.isIgnored("anything", false) && !none.isIgnored("a/b/c", true),
        "without patterns nothing is ignored");
  BoIgnore nothing;
  nothing.setPatterns({"", "   ", "!", "/"});
  check(nothing.rules().empty(), "a pattern that is nothing is passed over");
  BoIgnore spaced;
  spaced.setPatterns({"my dir"}); // a pattern with a space
  check(spaced.isIgnored("a/my dir/x.txt", false) && spaced.isIgnored("top/my dir", true) &&
            !spaced.isIgnored("a/other/x.txt", false) && !spaced.isIgnored("top/my directory", true),
        "a pattern may have a space: the name at any level");
}

// ---------------------------------------------------------------------
// 'bo ignore': add, show, remove; 'bo sync' and 'bo sync back' do not touch what is ignored

void testIgnoreCommand(
    const std::string &workdir, const std::string &targetDir, const std::string &boHome,
    const std::string &serverCwd
) {
  std::string configFile = pathJoin(boHome, "config.yml");
  std::string content;
  std::string emptyDir = prepareTestDir("test_bo_remote/ignore_not_initialized");
  RunResult result = runBo({"ignore"}, emptyDir);
  check(result.exitCode == 6 && contains(result.output, "ERROR (6)"), "'bo ignore' without init -> error 6");
  result = runBo({"ignore"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "The patterns of") && contains(result.output, configFile) &&
                contains(result.output, "(0)") && contains(result.output, "nothing is ignored") &&
                contains(result.output, "Ignored now nothing"),
        "'bo ignore' without patterns: nothing is ignored");
  result = runBo({"ignore", "add"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "Expected a pattern"),
        "'bo ignore add' without a pattern: exit 3");
  result = runBo({"ignore", "list"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "Usage: bo ignore ls|add|rm"),
        "an unknown subcommand of 'bo ignore' is not a pattern: exit 3");
  result = runBo({"ignore", "add", "*.log"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Added '*.log'") && readFile(configFile, content) &&
                contains(content, "\"*.log\""),
        "'bo ignore add <pattern>' writes the pattern into config.yml");
  result = runBo({"ignore", "add", "*.log"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "already"),
        "'bo ignore add' with a pattern that is there already: exit code 3");
  runBo({"ignore", "add", "build/"}, workdir);
  runBo({"ignore", "add", "my dir/"}, workdir); // a pattern with a space: the arguments together
  result = runBo({"ignore", "ls"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "(3)") && contains(result.output, "  1  *.log") &&
                contains(result.output, "  2  build/") && contains(result.output, "  3  my dir/"),
        "'bo ignore ls' shows the patterns as they are written, in their order");
  writeFile(pathJoin(workdir, "ignored/app.log"), "log\n");
  writeFile(pathJoin(workdir, "ignored/deep.log"), "log\n");
  writeFile(pathJoin(workdir, "ignored/keep.txt"), "keep\n");
  writeFile(pathJoin(workdir, "build/x.o"), "o\n");
  writeFile(pathJoin(workdir, "my dir/only.txt"), "only\n");
  result = runBo({"sync"}, workdir);
  bool skipped = !exists(pathJoin(targetDir, "ignored/app.log")) && !exists(pathJoin(targetDir, "ignored/deep.log")) &&
                 !exists(pathJoin(targetDir, "build")) && !exists(pathJoin(targetDir, "my dir")) &&
                 isFile(pathJoin(targetDir, "ignored/keep.txt"));
  check(result.exitCode == 0 && skipped, "'bo sync' does not send what is ignored");
  result = runBo({"ignore"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Ignored now (4)") && contains(result.output, "app.log") &&
                contains(result.output, "deep.log") && contains(result.output, "build/") &&
                contains(result.output, "my dir/"),
        "'bo ignore' shows what is ignored now (a directory as a whole, with '/')");
  result = runBo({"diff"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Nothing to synchronize"),
        "'bo diff' does not count the ignored files");
  result = runBo({"sync", "-f", "ignored/app.log"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "'ignored/app.log' is ignored") &&
                !exists(pathJoin(targetDir, "ignored/app.log")),
        "'bo sync <file>' of an ignored file: it is said, nothing is sent (with -f too)");
  result = runBo({"sync", "build"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "'build' is ignored"), "... the same for an ignored directory");
  result = runBo({"ignore", "rm", "build/"}, workdir);
  // the patterns are quoted in the file: the workdir itself may have 'build/' in its path
  check(result.exitCode == 0 && contains(result.output, "Removed 'build/'") && readFile(configFile, content) &&
            !contains(content, "\"build/\"") && contains(content, "\"my dir/\""),
        "'bo ignore rm <pattern>' removes the pattern, the other settings stay");
  result = runBo({"ignore", "rm", "nothing"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "There is no pattern"),
        "'bo ignore rm' with a pattern that is not there: exit code 3");
  runBo({"ignore", "rm", "*.log"}, workdir);
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && isFile(pathJoin(targetDir, "build/x.o")) &&
                isFile(pathJoin(targetDir, "ignored/app.log")) && isFile(pathJoin(targetDir, "ignored/deep.log")),
        "without the patterns the files are synchronized");
  // a file that was synchronized before stays on the server when it gets ignored
  runBo({"ignore", "add", "*.log"}, workdir);
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && isFile(pathJoin(targetDir, "ignored/app.log")) &&
                isFile(pathJoin(targetDir, "ignored/deep.log")),
        "a file that was synchronized before stays on the server when it is ignored");
  writeFile(pathJoin(workdir, "ignored/app.log"), "changed here\n");
  writeFile(pathJoin(targetDir, "ignored/deep.log"), "changed on the server\n");
  writeFile(pathJoin(targetDir, "ignored/only_on_server.log"), "from the server\n");
  result = runBo({"sync"}, workdir);
  bool left = readFile(pathJoin(targetDir, "ignored/app.log"), content) && content == "log\n";
  check(result.exitCode == 0 && left, "an ignored file is not sent even when it changed here");
  result = runBo({"diff"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Nothing to synchronize"),
        "an ignored file is not something to delete on the server");
  // 'bo sync back' of that directory only: the other files of the server are not its business here
  result = runBo({"sync", "back", "ignored"}, workdir);
  bool notTaken = readFile(pathJoin(workdir, "ignored/app.log"), content) && content == "changed here\n" &&
                  readFile(pathJoin(workdir, "ignored/deep.log"), content) && content == "log\n" &&
                  !exists(pathJoin(workdir, "ignored/only_on_server.log"));
  check(result.exitCode == 0 && notTaken && !contains(result.output, "Ignored:") &&
                !contains(result.output, "Downloaded"),
        "'bo sync back' does not take what is ignored (the server does not even offer it), and what is here is not "
        "touched");
  {
    BoServerCacheFiles cache;
    std::string error;
    cache.open(pathJoin(serverCwd, "bo-server-cache-files.sqlite"), error);
    CachedFile file;
    bool notRead = !cache.find(targetDir, "ignored/only_on_server.log", file) &&
                   cache.find(targetDir, "ignored/keep.txt", file) &&
                   cache.ignorePatterns(targetDir) == std::vector<std::string>{"my dir/", "*.log"};
    check(notRead, "the server keeps the patterns of the client with the target directory and does not read what "
                   "matches them");
  }
  result = runBo({"sync", "back", "ignored/app.log"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "'ignored/app.log' is ignored"),
        "'bo sync back <file>' of an ignored file: it is said, nothing is taken");
  // the file of the server alone is gone by a hand: the server forgets it at the next listing
  removeFile(pathJoin(targetDir, "ignored/only_on_server.log"));
  result = runBo({"sync", "back", "ignored"}, workdir);
  check(result.exitCode == 0 && !contains(result.output, "Downloaded") && !contains(result.output, "Ignored:"),
        "... the command goes on working when such a file is gone from the disk");
  // the pattern is gone and the files are gone: deleted on the server as usual
  runBo({"ignore", "rm", "*.log"}, workdir);
  removeRecursively(pathJoin(workdir, "ignored"));
  removeRecursively(pathJoin(workdir, "build"));
  removeRecursively(pathJoin(workdir, "my dir"));
  result = runBo({"sync"}, workdir);
  bool deleted = !exists(pathJoin(targetDir, "ignored")) && !exists(pathJoin(targetDir, "build")) &&
                 !exists(pathJoin(targetDir, "my dir"));
  check(result.exitCode == 0 && deleted, "after the pattern is gone the files are deleted on the server as usual");
  // 'ignore' has to be the list of the patterns
  std::string broken = "bo_version: test\nworkdirs:\n  " + yamlQuote(workdir) + ":\n    ignore: \"*.log\"\n" +
                       "    servers:\n      base:\n        host: " + yamlQuote(SERVER_HOST) +
                       "\n        port: " + std::to_string(SERVER_PORT) + "\n        target_dir: " +
                       yamlQuote(targetDir) + "\n        cache_path: " +
                       yamlQuote(pathJoin(boHome, "cache-broken.sqlite")) + "\n";
  writeFile(configFile, broken);
  result = runBo({"ignore", "ls"}, workdir);
  check(result.exitCode == 2 && contains(result.output, "'ignore' of the workdir") &&
                contains(result.output, "must be the list"),
        "'ignore' in config.yml that is not a list: exit code 2, the key is named");
  writeTestConfig(workdir, targetDir, boHome); // back to the config without patterns
}

// ---------------------------------------------------------------------
// 'bo diff'

void testDiff(const std::string &workdir, const std::string &targetDir) {
  writeFile(pathJoin(workdir, "difftest/keep.txt"), "keep\n");
  writeFile(pathJoin(workdir, "difftest/other.txt"), "other\n");
  RunResult result = runBo({"sync"}, workdir);
  result = runBo({"diff"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Nothing to synchronize"),
        "'bo diff' after a sync: nothing to do, exit code 0");
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "hello v3\n");
  writeFile(pathJoin(workdir, "difftest/added.txt"), "added\n");
  removeFile(pathJoin(workdir, "difftest/keep.txt"));
  result = runBo({"diff"}, workdir);
  bool listed = contains(result.output, "        new: difftest/added.txt\n") &&
                contains(result.output, "modified:    hello.txt\n") &&
                contains(result.output, "removed:     difftest/keep.txt\n") && !contains(result.output, "other.txt");
  check(result.exitCode == 1 && listed, "'bo diff' lists the new, the changed and the deleted files, exit code 1" +
                                              (listed ? "" : ": " + repr(result.output)));
  std::string summary = "2 file(s) to send (15 bytes), 1 to delete on the server";
  check(contains(result.output, summary),
        "'bo diff' has the summary" + (contains(result.output, summary) ? "" : ": " + repr(result.output)));
  check(isFile(pathJoin(targetDir, "difftest/keep.txt")) && !exists(pathJoin(targetDir, "difftest/added.txt")),
        "'bo diff' does not touch the server");
  result = runBo({"diff"}, pathJoin(workdir, "difftest"));
  check(result.exitCode == 1 && contains(result.output, "        new: added.txt\n") &&
            !contains(result.output, "hello.txt") &&
            !contains(result.output, "sub/"),
        "'bo diff' in a subdirectory shows that directory only");
  result = runBo({"sync"}, workdir);
  std::string content;
  check(result.exitCode == 0 && !exists(pathJoin(targetDir, "difftest/keep.txt")) &&
            readFile(pathJoin(targetDir, "hello.txt"), content) && content == "hello v3\n",
        "'bo diff' does not change the cache: the next sync sends everything");
  result = runBo({"diff"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Nothing to synchronize"),
        "'bo diff' after that sync: nothing to do");
}

// ---------------------------------------------------------------------
// 'bo remote ls'

void testRemoteLs(const std::string &workdir, const std::string &targetDir) {
  writeFile(pathJoin(workdir, "lstest/a.txt"), "abc\n");
  writeFile(pathJoin(workdir, "lstest/deep/b.txt"), "hello\n");
  RunResult result = runBo({"sync"}, workdir);
  check(result.exitCode == 0, "the files for 'bo remote ls' are synchronized");
  result = runBo({"remote", "ls"}, workdir);
  bool oneLevel = contains(result.output, "\nhello.txt\n") && contains(result.output, "\nlstest/\n") &&
                  contains(result.output, "\ndifftest/\n") && !contains(result.output, "lstest/a.txt");
  check(result.exitCode == 0 && oneLevel, "'bo remote ls': the files and the directories of one level");
  result = runBo({"remote", "ls", "-R"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "\nlstest/a.txt\n") &&
            contains(result.output, "\nlstest/deep/\n") && contains(result.output, "\nlstest/deep/b.txt\n"),
        "'bo remote ls -R': all the levels");
  result = runBo({"remote", "ls", "-l", "lstest"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "\n4 a.txt\n") && contains(result.output, "\ndeep/\n") &&
            !contains(result.output, "hello.txt"),
        "'bo remote ls -l <path>': the sizes, and the path of the project");
  result = runBo({"remote", "ls"}, pathJoin(workdir, "lstest"));
  check(result.exitCode == 0 && contains(result.output, "\na.txt\n") && contains(result.output, "\ndeep/\n") &&
            !contains(result.output, "b.txt"),
        "'bo remote ls' in a subdirectory of the project: that directory");
  result = runBo({"remote", "ls", "no-such-dir"}, workdir);
  check(result.exitCode == 1 && contains(result.output, "not found directory"),
        "'bo remote ls' of a missing directory: exit code 1 with the reason");
}

// ---------------------------------------------------------------------
// the cache of the files of the server: what it keeps about the files it has

// Waits until the file is in the cache: the server reads the files of a target directory
// that it sees the first time from the disk aside from the connection
bool cacheWaitsFor(BoServerCacheFiles &cache, const std::string &targetDir, const std::string &path, CachedFile &file) {
  for (int i = 0; i < 50; i++) {
    if (cache.find(targetDir, path, file)) {
      return true;
    }
    sleepSeconds(0.1);
  }
  return false;
}

void testServerCacheFiles(
    const std::string &workdir, const std::string &targetDir, const std::string &serverCwd, const std::string &boHome
) {
  BoServerCacheFiles cache;
  std::string error;
  if (!cache.open(pathJoin(serverCwd, "bo-server-cache-files.sqlite"), error)) {
    check(false, "the cache of the files of the server is opened by the test: " + error);
    return;
  }
  // the machine in the cache of the server: the hash of its public key — of the key of X25519
  // with the own crypto (id-x25519.pub), of the certificate with TLS (id.pub)
  std::vector<std::string> clientKeys;
  Tls::publicKeyHashesFromFile(
      testsUseOwnCrypto() ? crypto::clientKeyFiles(boHome).pubPath : pathJoin(boHome, "id.pub"), clientKeys, error
  );
  std::string client = clientKeys.empty() ? "" : clientKeys[0];
  std::vector<std::string> dirs;
  bool oneTarget = cache.targets(dirs) && dirs == std::vector<std::string>{targetDir};
  check(oneTarget, "the cache knows one target directory, the one of this server (as it was given)");
  if (!oneTarget) {
    return;
  }
  // everything that was synchronized: its md5, size, time and the machine that sent it
  std::map<std::string, std::string> local = listFiles(workdir);
  std::vector<CachedFile> cached;
  cache.list(targetDir, cached);
  std::map<std::string, CachedFile> byPath;
  for (const CachedFile &item : cached) {
    byPath[item.path] = item;
  }
  std::string bad;
  for (const auto &item : local) {
    long long size = 0;
    auto found = byPath.find(item.first);
    bool ok = found != byPath.end() && fileSize(pathJoin(workdir, item.first), size) &&
              found->second.md5 == item.second && found->second.size == size && found->second.client == client &&
              found->second.updatedAt.size() == 19;
    if (!ok) {
      bad = item.first;
      break;
    }
  }
  check(bad.empty(), "the cache of the files of the server has every synchronized file with its md5, size, the time" +
                         (bad.empty() ? "" : " (" + bad + ")"));
  // the file that was on the server before the first connection: read from the disk
  CachedFile file;
  bool found = cacheWaitsFor(cache, targetDir, "made/on/the/server.txt", file);
  check(found && file.md5 == md5_by_string("not from bo\n") && file.client.empty(),
        "a file that was on the disk before the first connection is read by the scan, without a client");
  check(cached.size() == local.size() + 1, "the cache has nothing but the files of the directory");
  // a changed file and a deleted one
  std::string before = byPath.count("hello.txt") != 0 ? byPath["hello.txt"].updatedAt : "";
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "hello v5\n");
  removeFile(pathJoin(workdir, "difftest/other.txt"));
  RunResult result = runBo({"sync"}, workdir);
  bool changed = cache.find(targetDir, "hello.txt", file) && file.md5 == md5_by_string("hello v5\n") &&
                 file.updatedAt > before && file.client == client;
  check(result.exitCode == 0 && changed, "a changed file: its new md5 and a later time in the cache");
  check(!cache.find(targetDir, "difftest/other.txt", file), "a deleted file is not in the cache any more");
}

// ---------------------------------------------------------------------
// 'bo sync <file|dir>' and 'bo sync -f <file|dir>'

// the content of the file ("" when it can not be read)
std::string contentOf(const std::string &path) {
  std::string content;
  readFile(path, content);
  return content;
}

void testSyncPath(const std::string &workdir, const std::string &targetDir) {
  RunResult result = runBo({"sync"}, workdir);
  check(result.exitCode == 0, "everything is synchronized before the test of the paths");
  std::string syncpath = pathJoin(workdir, "syncpath");
  std::string onServer = pathJoin(targetDir, "syncpath");
  std::string hello = pathJoin(targetDir, "hello.txt");
  writeFile(pathJoin(syncpath, "one.txt"), "one\n");
  writeFile(pathJoin(syncpath, "sub/two.txt"), "two\n");
  writeFile(pathJoin(workdir, "lonely.txt"), "lonely\n");
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "hello for the paths\n");

  // one file: the other changes wait in the cache
  result = runBo({"sync", "lonely.txt"}, workdir);
  bool one = result.exitCode == 0 && contains(result.output, ">only: lonely.txt (the file)") &&
             contains(result.output, "Updated 1/1") && contentOf(pathJoin(targetDir, "lonely.txt")) == "lonely\n" &&
             !exists(onServer) && contentOf(hello) == "hello v5\n";
  check(one, "'bo sync <file>': only that file goes to the server, the other changes wait");

  // the directory
  result = runBo({"sync", "syncpath"}, workdir);
  bool dir = result.exitCode == 0 && contains(result.output, ">only: syncpath/ (the directory)") &&
             contains(result.output, "Updated 2/2") && contentOf(pathJoin(onServer, "one.txt")) == "one\n" &&
             contentOf(pathJoin(onServer, "sub/two.txt")) == "two\n" && contentOf(hello) == "hello v5\n";
  check(dir, "'bo sync <dir>': the files of the directory go to the server, the other changes wait");

  // '.' in a subdirectory of the project: the files of that subdirectory
  writeFile(pathJoin(syncpath, "sub/three.txt"), "three\n");
  result = runBo({"sync", "."}, pathJoin(workdir, "syncpath/sub"));
  bool dot = result.exitCode == 0 && contains(result.output, ">only: syncpath/sub/ (the directory)") &&
             contains(result.output, "Updated 1/1") &&
             contentOf(pathJoin(onServer, "sub/three.txt")) == "three\n" && contentOf(hello) == "hello v5\n";
  check(dot, "'bo sync .' in a subdirectory of the project: the files of that subdirectory");

  // there is no key word for "everything": a word that is not a path of the project is a mistake
  result = runBo({"sync", "all"}, workdir);
  check(result.exitCode == 14 && contains(result.output, "'all' is not a file or a directory of the project"),
        "'bo sync all': there is no such key word, it is looked for as a path: exit code 14");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && !contains(result.output, ">only:") && contentOf(hello) == "hello for the paths\n",
        "'bo sync' without a path: everything that changed");
  result = runBo({"diff"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Nothing to synchronize"), "after that nothing is left");

  // -f with a path: only the files of the path go to the server again
  writeFile(pathJoin(targetDir, "lonely.txt"), "changed on the server\n");
  writeFile(pathJoin(onServer, "one.txt"), "changed on the server\n");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && contentOf(pathJoin(onServer, "one.txt")) == "changed on the server\n",
        "a file changed on the server is not sent again by a plain sync: nothing changed locally");
  result = runBo({"sync", "-f", "syncpath"}, workdir);
  bool forced = result.exitCode == 0 && contains(result.output, ">forced:") &&
                contains(result.output, ">only: syncpath/ (the directory)") &&
                contains(result.output, "Updated 3/3") && contentOf(pathJoin(onServer, "one.txt")) == "one\n" &&
                contentOf(pathJoin(targetDir, "lonely.txt")) == "changed on the server\n";
  check(forced, "'bo sync -f <dir>': the files of the directory go to the server again, the others do not");
  result = runBo({"sync", "--force", "lonely.txt"}, workdir);
  check(result.exitCode == 0 && contentOf(pathJoin(targetDir, "lonely.txt")) == "lonely\n",
        "'bo sync --force <file>': the file goes to the server again");
  writeFile(pathJoin(onServer, "sub/two.txt"), "changed on the server\n");
  writeFile(hello, "changed on the server\n");
  result = runBo({"sync", "-f"}, workdir);
  bool allForced = result.exitCode == 0 && contains(result.output, ">forced:") && !contains(result.output, ">only:") &&
                   contentOf(pathJoin(onServer, "sub/two.txt")) == "two\n" &&
                   contentOf(hello) == "hello for the paths\n";
  check(allForced, "'bo sync -f' without a path: every file goes to the server again");

  // deletions
  removeFile(pathJoin(workdir, "syncpath/sub/two.txt"));
  removeFile(pathJoin(workdir, "lonely.txt"));
  result = runBo({"sync", "syncpath"}, workdir);
  bool deleted = result.exitCode == 0 && !exists(pathJoin(onServer, "sub/two.txt")) &&
                 exists(pathJoin(targetDir, "lonely.txt"));
  check(deleted, "'bo sync <dir>': a file deleted locally in the directory is deleted on the server; "
                 "outside the directory it stays until the next sync");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && !exists(pathJoin(targetDir, "lonely.txt")), "the next full sync deletes that one too");

  // the first word may be the server
  result = runBo({"sync", "base", "syncpath"}, workdir);
  check(result.exitCode == 0 && contains(result.output, ">only: syncpath/ (the directory)"),
        "'bo sync <server> <path>': the first word is the server");
  result = runBo({"sync", "base"}, workdir);
  check(result.exitCode == 0 && !contains(result.output, ">only:"), "'bo sync <server>': the whole project");

  // mistakes
  result = runBo({"sync", "no-such-file"}, workdir);
  check(result.exitCode == 14 &&
            contains(result.output, "'no-such-file' is not a file or a directory of the project"),
        "a path that is not in the project: exit code 14 with the reason");
  result = runBo({"sync", "../../../elsewhere"}, pathJoin(workdir, "syncpath/sub"));
  check(result.exitCode == 14, "a path outside the project: exit code 14");
  result = runBo({"sync", "a", "b", "c"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "Usage: bo sync"), "too many words: the usage, exit code 3");
}

// ---------------------------------------------------------------------
// 'bo sync back': from the server to here

void testSyncBack(const std::string &workdir, const std::string &targetDir) {
  RunResult result = runBo({"sync"}, workdir);
  check(result.exitCode == 0, "everything is synchronized before the test of 'bo sync back'");
  removeFile(pathJoin(targetDir, "made/on/the/server.txt")); // of the test of the cache: else it is taken too
  std::string back = pathJoin(workdir, "back");
  std::string onServer = pathJoin(targetDir, "back");
  // what happened on the server: a build made files (a binary one too), a file was changed, one deleted
  writeFile(pathJoin(onServer, "result.txt"), "built on the server\n");
  writeFile(pathJoin(onServer, "sub/data.bin"), std::string("bin\0\1\2data\n", 11));
  std::string hello = pathJoin(targetDir, "hello.txt");
  writeFile(hello, "from the server\n");
  removeFile(pathJoin(targetDir, "lstest/a.txt"));
  // a change of this machine that was not sent yet
  std::string conflict = pathJoin(workdir, "difftest/added.txt");
  sleepSeconds(1.1);
  writeFile(conflict, "changed here\n");

  result = runBo({"sync", "back"}, workdir);
  bool taken = result.exitCode == 0 && contains(result.output, "Downloaded 3/3") &&
               contains(result.output, "GET FILE ") &&
               contentOf(pathJoin(back, "result.txt")) == "built on the server\n" &&
               contentOf(pathJoin(back, "sub/data.bin")) == std::string("bin\0\1\2data\n", 11) &&
               contentOf(hello) == "from the server\n" && contentOf(conflict) == "changed here\n" &&
               contains(result.output, "Not taken") && contains(result.output, "difftest/added.txt");
  check(taken, "'bo sync back': the files made on the server are taken, a file changed there overwrites the one "
               "here that did not change; a file changed here and not sent yet is left alone and named");
  check(isFile(pathJoin(workdir, "lstest/a.txt")),
        "'bo sync back': a file that is not on the server any more stays here");
  result = runBo({"diff"}, workdir);
  bool inStep = result.exitCode == 1 && contains(result.output, "modified:    difftest/added.txt") &&
                !contains(result.output, "hello.txt") && !contains(result.output, "result.txt");
  check(inStep, "after 'bo sync back' the cache is in step with the server: only the unsent change is left to send");
  result = runBo({"sync", "back", "-f", "difftest/added.txt"}, workdir);
  bool forced = result.exitCode == 0 && contains(result.output, "Downloaded 1/1") && contentOf(conflict) == "added\n" &&
                !contains(result.output, "Not taken");
  check(forced, "'bo sync back -f <file>': the version of the server wins over the unsent change of this machine");
  result = runBo({"sync", "back"}, workdir);
  check(result.exitCode == 0 && !contains(result.output, "Downloaded") && !contains(result.output, "Not taken"),
        "'bo sync back' when everything is taken already: nothing to do");
  result = runBo({"diff"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Nothing to synchronize"),
        "... and nothing is left to send: what was taken is not sent back");

  // the path: '.' from a subdirectory, a directory, a file that is not here yet
  writeFile(pathJoin(onServer, "sub/another.txt"), "another\n");
  writeFile(pathJoin(onServer, "later.txt"), "later\n");
  result = runBo({"sync", "back", "."}, pathJoin(workdir, "back/sub"));
  bool dot = result.exitCode == 0 && contains(result.output, ">only: back/sub/") &&
             contentOf(pathJoin(back, "sub/another.txt")) == "another\n" && !exists(pathJoin(back, "later.txt"));
  check(dot, "'bo sync back .' in a subdirectory: only the files under it are taken");
  result = runBo({"sync", "back", "back"}, workdir);
  check(result.exitCode == 0 && contains(result.output, ">only: back/ (the directory)") &&
            contentOf(pathJoin(back, "later.txt")) == "later\n",
        "'bo sync back <dir>': the files of the directory");
  writeFile(pathJoin(onServer, "only-there.txt"), "only there\n");
  result = runBo({"sync", "back", "back/only-there.txt"}, workdir);
  check(result.exitCode == 0 && contentOf(pathJoin(back, "only-there.txt")) == "only there\n",
        "'bo sync back <file>': the path may be one of a file that is not here yet");
  result = runBo({"sync", "back", "base", "back"}, workdir);
  check(result.exitCode == 0 && contains(result.output, ">only: back/ (the directory)"),
        "'bo sync back <server> <path>': the first word is the server");

  // mistakes
  result = runBo({"sync", "back", "no-such-thing"}, workdir);
  bool noPath = result.exitCode == 8 && contains(result.output, "did not list its files") &&
                contains(result.output, "not found");
  check(noPath, "'bo sync back' with a path that is neither here nor on the server: exit code 8 with the reason");
  result = runBo({"sync", "back", "../../../elsewhere"}, pathJoin(workdir, "back/sub"));
  check(result.exitCode == 14, "'bo sync back' with a path outside the project: exit code 14");
  result = runBo({"sync", "back", "a", "b", "c"}, workdir);
  check(result.exitCode == 3 && contains(result.output, "Usage: bo sync back"),
        "'bo sync back' with too many words: the usage, exit code 3");
}

// ---------------------------------------------------------------------
// the rights of a file go to the server with the file ('mode' of the snapshot)

// the cache of the client for this project: the .sqlite file of BO_HOME
std::string cacheFileOf(const std::string &boHome) {
  for (const std::string &name : listDir(boHome)) {
    if (endsWith(name, ".sqlite")) {
      return pathJoin(boHome, name);
    }
  }
  return "";
}

// ---------------------------------------------------------------------
// the cache of the client: 'cache_path' missing from the config, a base that is not one

void testCachePath(const std::string &workdir, const std::string &targetDir, const std::string &boHome) {
  std::string configFile = pathJoin(boHome, "config.yml");
  std::string cacheFile = cacheFileOf(boHome);
  std::string usual = pathJoin(boHome, md5_by_string(workdir + "|" + targetDir + "|" + SERVER_HOST) + ".sqlite");
  check(cacheFile == usual,
        "the cache of the client is <BO_HOME>/<md5 of the workdir, the target dir and the host>.sqlite");
  // no cache_path in the config: the usual place without a question, written into the config
  std::string without = "bo_version: test\nworkdirs:\n  " + yamlQuote(workdir) + ":\n    servers:\n      base:\n" +
                        "        host: " + yamlQuote(SERVER_HOST) + "\n        port: " + std::to_string(SERVER_PORT) +
                        "\n        target_dir: " + yamlQuote(targetDir) + "\n" + tlsImplLine(SERVER_PORT);
  writeFile(configFile, without);
  std::string content;
  RunResult result = runBo({"sync"}, workdir);
  bool made = result.exitCode == 0 && readFile(configFile, content) && contains(content, "cache_path") &&
              contains(content, usual) && contains(result.output, "The config has no cache_path") && isFile(usual) &&
              !exists(pathJoin(workdir, ".to_update.yaml"));
  check(made, "'cache_path' missing from config.yml: the cache gets its usual place without a question, "
              "and the path is written into the config");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Updated 0/0"), "... and the cache is used from there");
  writeTestConfig(workdir, targetDir, boHome); // back to the config of the tests
}

void testCacheBroken(const std::string &workdir, const std::string &targetDir, const std::string &boHome) {
  std::string cacheFile = cacheFileOf(boHome);
  int files = static_cast<int>(listFiles(workdir).size());
  std::string content;
  writeFile(cacheFile, "this is not a database\n");
  RunResult result = runBo({"sync"}, workdir, "n\n");
  // the code 601 does not fit into the exit status of a process (it is 89): the line is checked
  bool refused = contains(result.output, "ERROR (601)") && contains(result.output, "Could not open the base") &&
                 contains(result.output, "Remove it and make a new one?") &&
                 contains(result.output, "not a database") && readFile(cacheFile, content) &&
                 contains(content, "not a database");
  check(refused, "the cache is not a base: the user is offered to make a new one; 'n' — error 601, the file stays");
  result = runBo({"sync"}, workdir, ""); // no answer: a script, cron
  check(contains(result.output, "ERROR (601)") && isFile(cacheFile), "... without an answer it is 'no'");
  result = runBo({"sync"}, workdir, "y\n");
  std::string all = "Updated " + std::to_string(files) + "/" + std::to_string(files);
  bool anew = result.exitCode == 0 && contains(result.output, "made anew") && contains(result.output, all) &&
              isFile(cacheFile) && !exists(cacheFile + ".old");
  check(anew, "... 'y': the cache is made anew and everything is sent once");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Updated 0/0"),
        "... and after that there is nothing left to send");
}

void testFileMode(const std::string &workdir, const std::string &targetDir, const std::string &boHome) {
  if (contains(toLower(envVar("BO_TEST_SERVER")), "wine")) {
    std::cout << "SKIP: the rights of files are a thing of posix systems, not of a windows server" << std::endl;
    return;
  }
  RunResult result = runBo({"sync"}, workdir);
  check(result.exitCode == 0, "everything is synchronized before the test of the rights");
  unsigned int mode = 0;
  std::string hello = pathJoin(workdir, "hello.txt");
  std::string onServer = pathJoin(targetDir, "hello.txt");
  setFileMode(hello, 0751); // only the rights changed
  result = runBo({"sync"}, workdir);
  bool sent = result.exitCode == 0 && contains(result.output, "Updated 1/1") && fileMode(onServer, mode) &&
              mode == 0751;
  check(sent, "the rights of a file changed locally (chmod): 'bo sync' sends the file and the server gets them");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Updated 0/0"), "then there is nothing left to send");
  std::string script = pathJoin(workdir, "mode-script.sh");
  std::string scriptOnServer = pathJoin(targetDir, "mode-script.sh");
  writeFile(script, "#!/bin/sh\necho hi\n");
  setFileMode(script, 0755);
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && fileMode(scriptOnServer, mode) && mode == 0755,
        "a new executable script stays executable on the server");
  std::string secret = pathJoin(workdir, "mode-secret.txt");
  std::string secretOnServer = pathJoin(targetDir, "mode-secret.txt");
  writeFile(secret, "for the owner only\n");
  setFileMode(secret, 0600);
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && fileMode(secretOnServer, mode) && mode == 0600,
        "a file readable by the owner only stays so");

  // The cache is an SQLite base now; one of an earlier version (YAML) is not read: the next
  // synchronization scans everything again and sends all the files once
  std::string cachePath = cacheFileOf(boHome);
  bool removed = !cachePath.empty() && removeFile(cachePath);
  result = runBo({"sync"}, workdir);
  int files = static_cast<int>(listFiles(workdir).size());
  std::string all = "Updated " + std::to_string(files) + "/" + std::to_string(files) + " at";
  bool resent = removed && result.exitCode == 0 && contains(result.output, all) && isFile(cachePath);
  check(resent, "a cache of an earlier version is not read: the next 'bo sync' sends all the files once, "
                "into a new base");
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && contains(result.output, "Updated 0/0"),
        "... and after that there is nothing left to send");
  check(fileMode(scriptOnServer, mode) && mode == 0755, "... and the script on the server is executable as before");
}

// ---------------------------------------------------------------------
// the cache of the client: an SQLite base (BoFilesCache)

void testFilesCache() {
  std::string dir = prepareTestDir("test_bo_remote/files_cache");
  std::string work = pathJoin(dir, "work");
  std::string dbPath = pathJoin(dir, "cache.sqlite");
  writeFile(pathJoin(work, "a.txt"), "a\n");
  writeFile(pathJoin(work, "sub/b.txt"), "b\n");
  writeFile(pathJoin(work, "c.txt"), "c\n");
  setFileMode(pathJoin(work, "c.txt"), 0640);
  std::string error;
  {
    BoFilesCache cache(dbPath);
    cache.load();
    check(isFile(dbPath) && cache.numberOfFilesToUpdate() == 0,
          "load() makes the base of the cache when there is none: nothing is known yet");
    check(cache.rescan(work) == 3 && cache.numberOfFilesToUpdate() == 3, "the first scan: every file is new");
    check(cache.save(error) && error.empty(), "save() writes the whole cache into the base");
    std::string snapshot = cache.snapshot();
    check(contains(snapshot, "\"a.txt\":") && contains(snapshot, "\"sub/b.txt\":"),
          "the snapshot for the server is made from the cache");
    cache.markSynced("a.txt"); // one row at once
    cache.markSynced("sub/b.txt");
    cache.remove("c.txt"); // as when the server deleted it
  }
  {
    BoFilesCache cache(dbPath);
    cache.load();
    bool kept = cache.numberOfFilesToUpdate() == 0 && cache.has("a.txt") && !cache.has("c.txt") &&
                cache.files().at("sub/b.txt").required_sync == "NONE";
    check(kept, "the cache is kept in the base: what was changed one row at a time too");
    check(cache.rescan(work) == 1, "the scan after opening it again: nothing changed on the disk, c.txt is new");
    sleepSeconds(1.1);
    writeFile(pathJoin(work, "a.txt"), "a2\n");
    setFileMode(pathJoin(work, "sub/b.txt"), 0751); // only the rights
    check(cache.rescan(work) == 2, "a modified file and a file with other rights: both are changes");
    check(cache.save(error), "save() replaces the content of the base");
  }
  {
    BoFilesCache cache(dbPath);
    cache.load();
    check(cache.numberOfFilesToUpdate() == 3 && cache.files().at("sub/b.txt").mode == 0751,
          "the rights and the marks are kept in the base with the numbers as they are");
  }
  // a YAML cache of an earlier version is not read: there is nothing to import from
  writeFile(pathJoin(dir, "old.yml"), "\"a.txt\":\n  \"required_sync\": \"NONE\"\n  \"md5\": \"x\"\n");
  BoFilesCache fresh(pathJoin(dir, "new.sqlite"));
  fresh.load();
  check(fresh.rescan(work) == 3 && isFile(pathJoin(dir, "old.yml")),
        "a YAML cache of an earlier version next to the base is not read and not touched");
  // a base of another format under the name of the cache (the python version kept its own
  // there): load() refuses it and names the reason; once the file is removed the cache is
  // made anew in its place
  std::string foreign = pathJoin(dir, "foreign.sqlite");
  {
    sqlite3 *db = nullptr;
    sqlite3_open(foreign.c_str(), &db); // by hand, without the wrapper
    char *sqliteError = nullptr;
    sqlite3_exec(db, "CREATE TABLE files (path TEXT, some_other_column TEXT); INSERT INTO files VALUES ('a', 'b');",
                 nullptr, nullptr, &sqliteError);
    sqlite3_free(sqliteError);
    sqlite3_close_v2(db);
  }
  BoFilesCache cache(foreign);
  error.clear();
  bool refused = !cache.load(error) && contains(error, "Could not open the base") &&
                 contains(error, "another program") && isFile(foreign);
  check(refused, withGot("a base of another format under the name of the cache: load() refuses it, names the "
                        "reason (the wrapper refuses the base), the file stays", error));
  removeFile(foreign);
  check(cache.load(error) && cache.files().empty() && cache.rescan(work) == 3,
        "... once the file is removed the cache is made anew in its place (everything is new)");
  writeFile(foreign, "this is not a database");
  BoFilesCache text(foreign);
  check(!text.load(error) && contains(error, "not a database"),
        "a file that is not a base at all: load() refuses it with the reason of sqlite");
  removeFile(foreign);
}

// ---------------------------------------------------------------------
// the base of the client on the wrapper of sea5kg (bo_client_database): what the cache of
// the files is moved to

// makes a base by hand, without the wrapper (a base of another version or another program)
void makeRawBase(const std::string &path, const std::string &sql) {
  sqlite3 *raw = nullptr;
  sqlite3_open(path.c_str(), &raw);
  char *sqliteError = nullptr;
  sqlite3_exec(raw, sql.c_str(), nullptr, nullptr, &sqliteError);
  sqlite3_free(sqliteError);
  sqlite3_close_v2(raw);
}

void testClientDatabase() {
  std::string dir = prepareTestDir("test_bo_remote/client_database");
  std::string error;
  std::shared_ptr<client_database> db = client_database::create(dir, "cache.db", error);
  check(db != nullptr && isFile(pathJoin(dir, "cache.db")), "create(): the base is made and opened");
  std::vector<file_info> files;
  bool fresh = db && db->get_file_infos(files, error) && files.empty();
  check(fresh, "a new base has no files");
  file_info first;
  first.path = "src/a.txt";
  first.required_sync = required_sync_state::update;
  first.md5 = "md5-a";
  first.size = 10;
  first.last_modify_sec = 1700000000;
  first.last_modify_ns = 123456789;
  first.version = 1;
  first.mode = 0644;
  bool added = db->add_file_info(first, error) && db->get_file_infos(files, error) && files.size() == 1 &&
               files[0] == first;
  check(added, "add_file_info(): the file is written and read back as it was");
  first.required_sync = required_sync_state::none;
  first.version = 2;
  bool replaced = db->add_file_info(first, error) && db->get_file_infos(files, error) && files.size() == 1 &&
                  files[0] == first;
  check(replaced, "add_file_info() of the file that is there already: its row is replaced");
  file_info second = first;
  second.path = "it's a 'quoted' \\ name.txt";
  second.required_sync = required_sync_state::remove;
  second.size = 5000000000ULL; // more than a 32-bit number
  second.mode = -1;
  bool quoted = db->add_file_info(second, error) && db->get_file_infos(files, error) && files.size() == 2 &&
                files[0] == second && files[1] == first;
  check(quoted, "a path with quotes and a size of more than 32 bits are kept; the list is sorted by the path");
  bool removed = db->remove_file_info("src/a.txt", error) && db->get_file_infos(files, error) && files.size() == 1 &&
                 files[0] == second;
  check(removed, "remove_file_info()");
  check(db->remove_file_info("no-such-file", error), "removing a file that is not there is not an error");
  std::vector<file_info> many;
  for (int i = 0; i < 500; i++) {
    file_info fi;
    fi.path = "dir/file-" + std::to_string(1000 + i) + ".txt";
    fi.required_sync = static_cast<required_sync_state>(i % 3);
    fi.md5 = md5_by_string(fi.path);
    fi.size = static_cast<uint64_t>(i);
    fi.last_modify_sec = 1700000000 + static_cast<uint64_t>(i);
    fi.last_modify_ns = 999;
    fi.version = i;
    fi.mode = 0600;
    many.push_back(fi);
  }
  bool all = db->set_file_infos(many, error) && db->get_file_infos(files, error) && files == many;
  check(all, "set_file_infos(): everything is replaced with the given files");
  db.reset(); // closed
  std::shared_ptr<client_database> again = client_database::create(dir, "cache.db", error);
  check(again && again->get_file_infos(files, error) && files == many,
        "the base is kept in the file: the same when it is opened again");
  // the base remembers what updates were installed
  std::string versions;
  {
    sqlite3 *raw = nullptr;
    if (sqlite3_open(pathJoin(dir, "cache.db").c_str(), &raw) == SQLITE_OK) {
      sqlite3_stmt *statement = nullptr;
      if (sqlite3_prepare_v2(raw, "SELECT version_from || '->' || version_to FROM db_version ORDER BY rowid", -1,
                             &statement, nullptr) == SQLITE_OK) {
        while (sqlite3_step(statement) == SQLITE_ROW) {
          versions += " " + std::string(reinterpret_cast<const char *>(sqlite3_column_text(statement, 0)));
        }
        sqlite3_finalize(statement);
      }
      sqlite3_close(raw);
    }
  }
  check(versions == " initial->v001 v001->v002", "the base remembers the updates that were installed (db_version)");

  // a base of the client of an earlier version: the same table, required_sync as a text, no db_version
  makeRawBase(pathJoin(dir, "old.sqlite"),
              "CREATE TABLE files (path TEXT PRIMARY KEY, required_sync TEXT NOT NULL, md5 TEXT NOT NULL, "
              "size INTEGER NOT NULL, last_modify_sec INTEGER NOT NULL, last_modify_ns INTEGER NOT NULL, "
              "version INTEGER NOT NULL, mode INTEGER NOT NULL DEFAULT -1); "
              "INSERT INTO files VALUES ('old/none.txt', 'NONE', 'md5-1', 1, 10, 20, 3, 420), "
              "('old/update.txt', 'UPDATE', 'md5-2', 2, 11, 21, 4, -1), "
              "('old/delete.txt', 'DELETE', 'md5-3', 3, 12, 22, 5, 493);");
  std::shared_ptr<client_database> old = client_database::create(dir, "old.sqlite", error);
  bool moved = old && old->get_file_infos(files, error) && files.size() == 3 && files[0].path == "old/delete.txt" &&
               files[0].required_sync == required_sync_state::remove && files[0].mode == 493 &&
               files[1].path == "old/none.txt" && files[1].required_sync == required_sync_state::none &&
               files[2].path == "old/update.txt" && files[2].required_sync == required_sync_state::update &&
               files[2].md5 == "md5-2" && files[2].mode == -1;
  check(moved, "a base of an earlier version is brought to the new format: NONE / UPDATE / DELETE become numbers");

  // what can not be opened
  makeRawBase(pathJoin(dir, "foreign.sqlite"), "CREATE TABLE files (path TEXT, some_other_column TEXT);");
  std::shared_ptr<client_database> foreign = client_database::create(dir, "foreign.sqlite", error);
  check(foreign == nullptr && contains(error, "another program"),
        "a base of another format: nullptr with the reason");
  writeFile(pathJoin(dir, "text.sqlite"), "this is not a database\n");
  std::shared_ptr<client_database> text = client_database::create(dir, "text.sqlite", error);
  check(text == nullptr && contains(error, "Could not open"), "a file that is not a base: nullptr with the reason");
}

} // namespace

} // namespace test
} // namespace bo

int main() {
    using namespace bo::test;
  initTests();
  std::cout << "=== bo remote/CLI end-to-end test ===" << std::endl;

  std::string tmp = prepareTestDir("test_bo_remote");
  std::string workdir = pathJoin(tmp, "work");
  std::string targetDir = pathJoin(tmp, "target");
  std::string boHome = pathJoin(tmp, "bo_home");
  std::string serverCwd = pathJoin(tmp, "server_cwd");
  bo::makeDirs(workdir);
  bo::makeDirs(targetDir);
  bo::makeDirs(boHome);
  bo::makeDirs(serverCwd);
  setEnvVar("BO_HOME", boHome);
  writeTestConfig(workdir, targetDir, boHome);
  writeFile(pathJoin(workdir, "hello.txt"), "hello world\n");
  writeFile(pathJoin(targetDir, "made/on/the/server.txt"), "not from bo\n"); // older than the server's cache

  TestServer server;
  std::string error;
  if (!server.start(serverCwd, error)) {
    std::cout << "ERROR: " << error << std::endl;
    for (const std::string &line : server.outputTail(20)) {
      std::cout << line;
    }
    check(false, "server did not start");
  } else {
    RunResult first = runBo({"sync"}, workdir, "y\n");
    if (check(first.exitCode == 0, "first sync")) {
      check(contains(first.output, "SEND FILE hello.txt\n"),
            "'bo sync' names the file before it is sent (SEND FILE)");
      bool noSnapshotFile = !exists(pathJoin(workdir, ".to_update.yaml"));
      for (const std::string &name : listDir(boHome)) {
        noSnapshotFile = noSnapshotFile && !contains(name, ".to_update.yaml");
      }
      check(noSnapshotFile, "'bo sync' makes no file with the cache snapshot: it goes from the memory");
      RunResult result = runBo({"sync"}, workdir);
      check(result.exitCode == 0 && contains(result.output, "Changes:  0 ,") &&
                contains(result.output, "Updated 0/0"),
            "a sync without changes has nothing to do (the mtimes survive the cache)");

      testRemoteRun(workdir);
      testRemoteRunBackground(workdir, targetDir, serverCwd);
      testServerProcesses();
      testRemotePs(workdir);
      testSyncCorruptedUpload(workdir, targetDir, boHome);
      testSyncDirsAndCounter(workdir, targetDir);
      testSyncSkippedFile(workdir, targetDir);
      testSyncUnicodePaths(workdir, targetDir);
      testServerRejectsBadCache(targetDir);
      testCommandStack(workdir, boHome);
      testCliSubdir(workdir, boHome);
      testCliNotInitialized(tmp);
      testIgnorePatterns();
      testIgnoreCommand(workdir, targetDir, boHome, serverCwd);
      testCachePath(workdir, targetDir, boHome);
      testCacheBroken(workdir, targetDir, boHome);
      testDiff(workdir, targetDir);
      testRemoteLs(workdir, targetDir);
      testServerCacheFiles(workdir, targetDir, serverCwd, boHome);
      testSyncPath(workdir, targetDir);
      testSyncBack(workdir, targetDir);
      testFileMode(workdir, targetDir, boHome);
      testFilesCache();
      testClientDatabase();
      check(!exists(pathJoin(serverCwd, "test")), "server does not leave a 'test' file in its working directory");
    }
    server.stop();
  }
  return finish(server);
}
