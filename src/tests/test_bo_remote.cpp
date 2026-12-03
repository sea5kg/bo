// End-to-end tests for bo: remote commands, error handling and CLI.
//
// The client talks to the server through a small TCP proxy (it can corrupt an uploaded
// file, so TLS is switched off for this client: the proxy must see the protocol). Covered:
//   - remote run: arguments, quoted arguments, long command, long output line, exit code
//   - sync: corrupted upload (WRONG_MD5) keeps the old file on the server, next sync retries
//   - sync: empty directories are removed on the server, 'Changes' counter
//   - files the server can not write are skipped and listed at the end; non-ascii paths
//   - server answers FAILED and closes the connection on: invalid cache entry,
//     path with '..', non-YAML cache
//   - a command stack runs all its commands (remote-run + local)
//   - CLI from a subdirectory and without an initialized directory
//   - the server does not leave a 'test' file in its working directory
//
// The exit code is 0 when every check passed.

#include <chrono>
#include <iostream>

#include "bo/bo_yaml.h"
#include "bo_test_protocol.h"
#include "bo_test_utils.h"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace bo {
namespace test {

namespace {

constexpr int TAP_PORT = 4320; // the clients connect here (proxy to SERVER_PORT)

// act as a raw client: send the snapshot and one ACTION_REQUEST.
// Return (all the bytes received after the welcome, did the server close the connection)
std::pair<std::string, bool> rawSyncSession(const std::string &targetDir, const std::string &snapshotText,
                                            const std::string &cacheMd5 = "") {
  RawClient client(TAP_PORT);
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

void testSyncCorruptedUpload(const std::string &workdir, const std::string &targetDir, TcpTap &tap) {
  std::string targetFile = pathJoin(targetDir, "hello.txt");
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "corrupted attempt\n");
  tap.setCorruptFile("hello.txt");
  RunResult result = runBo({"sync"}, workdir);
  tap.setCorruptFile("");
  check(result.exitCode != 0 && contains(result.output, "WRONG_MD5"), "sync reports WRONG_MD5 on a corrupted upload");
  std::string content;
  check(readFile(targetFile, content) && content == "hello world\n",
        "the old file is kept on the server after WRONG_MD5");
  check(noLeftovers(targetDir), "no temporary files are left in the target dir");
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
  writeTestConfig(workdir, targetDir, boHome, TAP_PORT, {{"tls", "off"}});
  writeFile(pathJoin(workdir, "hello.txt"), "hello world\n");

  // the proxy is made before the server: it is stopped after the server is gone
  TcpTap tap(TAP_PORT, SERVER_PORT);
  TestServer server;
  std::string error;
  if (!server.start(serverCwd, error)) {
    std::cout << "ERROR: " << error << std::endl;
    for (const std::string &line : server.outputTail(20)) {
      std::cout << line;
    }
    check(false, "server did not start");
  } else {
    if (check(runBo({"sync"}, workdir).exitCode == 0, "first sync")) {
      RunResult result = runBo({"sync"}, workdir);
      check(result.exitCode == 0 && contains(result.output, "Changes:  0 ,") &&
                contains(result.output, "Updated 0/0"),
            "a sync without changes has nothing to do (the mtimes survive the cache)");

      testRemoteRun(workdir);
      testSyncCorruptedUpload(workdir, targetDir, tap);
      testSyncDirsAndCounter(workdir, targetDir);
      testSyncSkippedFile(workdir, targetDir);
      testSyncUnicodePaths(workdir, targetDir);
      testServerRejectsBadCache(targetDir);
      testCommandStack(workdir, boHome);
      testCliSubdir(workdir, boHome);
      testCliNotInitialized(tmp);
      check(!exists(pathJoin(serverCwd, "test")), "server does not leave a 'test' file in its working directory");
    }
    server.stop();
  }
  tap.stop();
  return finish(server);
}
