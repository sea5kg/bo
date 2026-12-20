// The conformance test of the protocol of 'bo server' (docs/PROTOCOL.md): the main() and the
// scenarios of the synchronization sessions. The server is started in a subprocess and is
// tested by a raw client over a TLS connection (the client code of bo is not involved).
//
// Covered here:
//   - welcome message (inside TLS), echo of the parameters
//   - snapshot: empty, wrong md5, not YAML, invalid entries, path with '..'
//   - actions: UPDATE (new and existing file, file mode), DELETE, zero-size file
//   - files the server can not write are skipped; paths with non-ascii letters
//   - file upload with a wrong md5 or cut short: nothing is left on the server
// The remote commands are in test_bo_protocol_commands.cpp, TLS and the keys of the server in
// test_bo_protocol_tls.cpp.
//
// The test detects whether the server runs on windows (for example a windows binary under
// wine): there file modes do not exist.

#include <chrono>
#include <cstdio>
#include <iostream>

#include "bo/crypto/bo_keys.h"
#include "bo_global.h"
#include "bo_test_protocol.h"

namespace bo {
namespace test {

namespace {


std::string octal(unsigned int mode) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%o", mode);
  return buf;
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

} // namespace

// ---------------------------------------------------------------------
// welcome message and the parameters

void testWelcomeAndParams(ProtocolState &state) {
  RawClient client;
  std::vector<std::string> lines = split(client.welcome, '\n');
  std::vector<std::string> expected = {"Welcome to bo server (" WSJCPP_APP_VERSION ")", "TARGET_DIR? "};
  check(client.tlsEstablished && lines == expected, "welcome message inside TLS: " + pythonListRepr(lines));
  std::string ofFile;
  if (testsUseOwnCrypto()) {
    // the own crypto: the fingerprint of the key of X25519 of the server
    std::string publicKey;
    if (readFile(pathJoin(state.serverWorkDir, "server-x25519.pub"), publicKey)) {
      std::vector<std::array<uint8_t, 32>> keys = crypto::publicKeysInText(publicKey);
      if (!keys.empty()) {
        ofFile = crypto::fingerprintOf(keys[0]);
      }
    }
  } else {
    std::string certificateError;
    Tls::certificateFingerprint(pathJoin(state.serverWorkDir, "server.crt"), ofFile, certificateError);
  }
  bool shown = client.socket().peerFingerprint(state.fingerprint) && !state.fingerprint.empty();
  check(shown && state.fingerprint == ofFile,
        testsUseOwnCrypto()
            ? "the key of the server (server-x25519.pub in its config directory) is shown in the handshake"
            : "the certificate of the server (server.crt in its config directory) is shown in the handshake");
  checkReply(client.cmd("TARGET_DIR", state.targetDir), "ACCEPTED " + state.targetDir, "TARGET_DIR echo");
  checkReply(client.cmd("SUB_DIR", "sub"), "ACCEPTED sub", "SUB_DIR echo");
  checkReply(client.cmd("SUB_DIR"), "ACCEPTED ", "SUB_DIR without value: 'ACCEPTED ' + space");
  checkReply(client.cmd("CACHE_MD5", "abc"), "ACCEPTED abc", "CACHE_MD5 echo");
  checkReply(client.cmd("CACHE_SIZE", "7"), "ACCEPTED 7", "CACHE_SIZE echo");
  checkReply(client.cmd("SEND_BUFFER_SIZE", "512"), "ACCEPTED 512", "SEND_BUFFER_SIZE echo");
  checkReply(client.cmd("SEND_BUFFER_SIZE", "0"), "ACCEPTED 1", "SEND_BUFFER_SIZE min is 1");
}

// does the server run on windows? its launch command is 'cmd /c' there
void detectWindowsServer(ProtocolState &state) {
  RawClient client;
  client.cmd("TARGET_DIR", state.targetDir);
  client.cmd("SUB_DIR");
  client.cmd("RUN_COMMAND", "[\"echo\", \"hi\"]");
  client.cmd("OUTPUT_REQUEST"); // the directory
  state.serverIsWindows = client.cmd("OUTPUT_REQUEST").find("'cmd'") != std::string::npos;
  if (state.serverIsWindows) {
    std::cout << "NOTE: the server runs on windows: cmd /c, CRLF, no file modes" << std::endl;
  }
  // the connection is closed with the client: the server keeps it otherwise, there is nothing
  // to read to the end of it
}

// ---------------------------------------------------------------------
// the snapshots that must be rejected

void testSnapshotErrors(ProtocolState &state) {
  const std::string &target = state.targetDir;
  {
    RawClient client;
    std::vector<std::string> replies = sendSnapshot(client, target, "{}\n");
    bool allAccepted = true;
    for (const std::string &reply : replies) {
      allAccepted = allAccepted && startsWith(reply, "ACCEPTED");
    }
    check(allAccepted, "empty snapshot: the parameters are accepted");
    checkReply(client.recv(), "ACCEPTED", "empty snapshot (3 bytes): ACCEPTED");
    checkReply(client.cmd("ACTION_REQUEST"), "ACTIONS_COMPLETED", "empty snapshot: ACTIONS_COMPLETED at once");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkReply(client.cmd("ACTION_REQUEST"), "ACTIONS_COMPLETED",
               "ACTION_REQUEST without any snapshot: ACTIONS_COMPLETED");
  }
  {
    RawClient client;
    sendSnapshot(client, target, "{}\n", std::string(32, '0'));
    checkReply(client.recv(), "WRONG_MD5", "snapshot with a wrong md5: WRONG_MD5");
    checkClosed(client, "wrong md5 of the snapshot: closed");
  }
  std::vector<std::pair<std::string, std::string>> badSnapshots = {
      {"not YAML", "{[not yaml"},
      {"not a mapping", "just a string\n"},
      {"entry without md5", snapshot({{"a.txt", entry({{"required_sync", "\"UPDATE\""}, {"size", "1"}})}})},
      {"invalid required_sync", snapshot({{"a.txt", entry({{"required_sync", "\"X\""}})}})},
  };
  for (const auto &bad : badSnapshots) {
    RawClient client;
    sendSnapshot(client, target, bad.second);
    std::string data;
    client.readAll(data);
    checkReply(data, "ACCEPTEDFAILED", "snapshot " + bad.first + ": ACCEPTED, then FAILED and close");
  }
  {
    RawClient client;
    sendSnapshot(client, target, snapshot({{"../evil.txt", updateEntry("e")}}));
    checkReply(client.recv(), "ACCEPTED", "path with '..': the snapshot data is accepted");
    checkReply(client.cmd("ACTION_REQUEST"), "FAILED", "path with '..': FAILED on ACTION_REQUEST");
    checkClosed(client, "path with '..': the connection is closed");
    std::string evilFile = pathJoin(parentDir(target), "evil.txt");
    check(!exists(evilFile), "path with '..': nothing is written outside target");
  }
}

// ---------------------------------------------------------------------
// the actions

void testActions(ProtocolState &state) {
  const std::string &target = state.targetDir;
  std::string staleFile = pathJoin(target, "old/stale.txt");
  std::string modFile = pathJoin(target, "mod.txt");
  writeFile(staleFile, "stale");
  writeFile(modFile, "old content");
  setFileMode(modFile, 0755);
  std::string content = "hello\n";
  std::map<std::string, std::string> entries = {
      {"new.txt", updateEntry(content)},
      {"mod.txt", updateEntry("new content")},
      {"empty.txt", updateEntry("")},
      {"old/stale.txt", deleteEntry()},
      {"gone.txt", deleteEntry()},
  };
  {
    RawClient client;
    sendSnapshot(client, target, snapshot(entries));
    checkReply(client.recv(), "ACCEPTED", "snapshot with actions: ACCEPTED");
    client.send(ACTION_REQUEST);
    checkReply(client.recvUntil("ACCEPTED"), "ACTION_SEND_ME_FILE empty.txtACCEPTED",
               "zero-size file: request and ACCEPTED one after another");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_DELETED gone.txt", "DELETE of a missing file: ACTION_DELETED");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE mod.txt", "UPDATE of an existing file: requested");
    client.send("new content");
    checkReply(client.recv(), "ACCEPTED", "UPDATE of an existing file: ACCEPTED");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE new.txt", "UPDATE of a new file: requested");
    client.send(content);
    checkReply(client.recv(), "ACCEPTED", "UPDATE of a new file: ACCEPTED");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_DELETED old/stale.txt", "DELETE of a file: ACTION_DELETED");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTIONS_COMPLETED", "all actions done: ACTIONS_COMPLETED");
  }
  std::string newFile = pathJoin(target, "new.txt");
  std::string text;
  check(isFile(newFile) && readFile(newFile, text) && text == content, "new file: content");
  if (!state.serverIsWindows) {
    unsigned int mode = 0;
    fileMode(newFile, mode);
    check(mode == 0644, "new file: mode 0644 (got " + octal(mode) + ")");
  }
  check(readFile(modFile, text) && text == "new content", "existing file: content is replaced");
  if (!state.serverIsWindows) {
    unsigned int mode = 0;
    fileMode(modFile, mode);
    check(mode == 0755, "existing file: mode is kept (got " + octal(mode) + ")");
  }
  std::string emptyFile = pathJoin(target, "empty.txt");
  long long size = -1;
  check(isFile(emptyFile) && fileSize(emptyFile, size) && size == 0, "zero-size file: created");
  check(!exists(staleFile) && !exists(parentDir(staleFile)),
        "deleted file: removed together with the directories that became empty");
}

// ---------------------------------------------------------------------
// the files the server can not write

void testSkippedFile(ProtocolState &state) {
  const std::string &target = state.targetDir;
  std::string obstacle = pathJoin(target, "skipped.txt");
  makeDirs(obstacle); // a directory where the file must go: the move fails every time
  std::string blocker = pathJoin(target, "blocker");
  writeFile(blocker, "a file where the directory 'blocker' must be created");
  std::map<std::string, std::string> entries = {
      {"after.txt", updateEntry("after")},
      {"blocker/inner.txt", updateEntry("inner")},
      {"skipped.txt", updateEntry("skipped")},
      {"zz-last.txt", updateEntry("last")},
  };
  {
    RawClient client;
    client.setTimeout(30);
    sendSnapshot(client, target, snapshot(entries));
    checkReply(client.recv(), "ACCEPTED", "skipped file: snapshot ACCEPTED");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE after.txt", "skipped file: the first file is requested");
    client.send("after");
    checkReply(client.recv(), "ACCEPTED", "skipped file: the first file is accepted");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE blocker/inner.txt",
               "skipped file: the file without a directory is requested");
    client.send("inner");
    std::string reply = client.recv();
    checkStartsWith(reply, "SKIPPED could not create the directory",
                    "skipped file: the directory can not be created -> SKIPPED");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE skipped.txt",
               "skipped file: the data of the skipped file is discarded, the next file is requested");
    client.send("skipped");
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    reply = client.recv();
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::cout << "  (the server answered in " << elapsed << " sec)" << std::endl;
    checkStartsWith(reply, "SKIPPED could not replace the file",
                    "skipped file: SKIPPED with the reason");
    // the server tries the move again only while the target is busy (a file another program holds
    // for a moment, on windows — not to be made here); a directory in the place of the file
    // does not mend by waiting, so it is said at once
    check(elapsed < 2.0, "skipped file: a directory in the place of the file is said at once, nobody waits for it (" +
                             std::to_string(elapsed) + " sec)");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE zz-last.txt", "skipped file: the session goes on");
    client.send("last");
    checkReply(client.recv(), "ACCEPTED", "skipped file: the next file is accepted");
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTIONS_COMPLETED", "skipped file: ACTIONS_COMPLETED at the end");
  }
  std::string text;
  check(isDir(obstacle), "skipped file: the obstacle is not touched");
  check(readFile(blocker, text) && text == "a file where the directory 'blocker' must be created",
        "skipped file: the file that blocks the directory is not touched");
  check(readFile(pathJoin(target, "zz-last.txt"), text) && text == "last", "skipped file: the next file is written");
  check(noLeftovers(target), "skipped file: no temporary file is left");
  removeRecursively(obstacle);
  removeFile(blocker);
}

// ---------------------------------------------------------------------
// the paths with non-ascii letters

void testUnicodePaths(ProtocolState &state) {
  const std::string &target = state.targetDir;
  std::vector<std::pair<std::string, std::string>> cases = {
      {"raw utf-8", "Müllerberg, Bergland/настройки.txt"},
      {"escaped", "Grüße/файл.txt"},
  };
  for (const auto &testCase : cases) {
    const std::string &form = testCase.first;
    const std::string &name = testCase.second;
    std::string content = name; // the content of the file is its name
    std::string label = "unicode path (" + form + ")";
    {
      RawClient client;
      sendSnapshot(client, target, snapshot({{name, updateEntry(content)}}, form == "escaped"));
      checkReply(client.recv(), "ACCEPTED", label + ": snapshot ACCEPTED");
      client.send(ACTION_REQUEST);
      checkReply(client.recv(), "ACTION_SEND_ME_FILE " + name, label + ": the file is requested by its name");
      client.send(content);
      checkReply(client.recv(), "ACCEPTED", label + ": ACCEPTED");
      client.send(ACTION_REQUEST);
      checkReply(client.recv(), "ACTIONS_COMPLETED", label + ": ACTIONS_COMPLETED");
    }
    std::string written = pathJoin(target, name);
    std::string text;
    check(isFile(written) && readFile(written, text) && text == content,
          label + ": the file is written inside the directory with non-ascii letters");
  }
  std::vector<std::string> created;
  for (const std::string &name : listDir(target)) {
    if (name.find("Müllerberg") != std::string::npos || startsWith(name, "Gr")) {
      created.push_back(name);
    }
  }
  check(created == std::vector<std::string>({"Grüße", "Müllerberg, Bergland"}),
        "unicode path: only the directories with the right names are created (got " + pythonListRepr(created) + ")");
}

// ---------------------------------------------------------------------
// an upload with a wrong md5 or cut short

void testFileErrors(ProtocolState &state) {
  const std::string &target = state.targetDir;
  std::string keepFile = pathJoin(target, "keep.txt");
  writeFile(keepFile, "keep");
  setFileMode(keepFile, 0600);
  {
    RawClient client;
    sendSnapshot(client, target, snapshot({{"keep.txt", entry({{"required_sync", "\"UPDATE\""},
                                                               {"md5", "\"" + std::string(32, '0') + "\""},
                                                               {"size", "6"}})}}));
    client.recv();
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE keep.txt", "wrong md5: the file is requested");
    client.send("WRONG!");
    checkReply(client.recv(), "WRONG_MD5", "wrong md5 of a file: WRONG_MD5");
    checkClosed(client, "wrong md5 of a file: closed without ACTIONS_COMPLETED");
  }
  std::string text;
  unsigned int mode = 0;
  check(readFile(keepFile, text) && text == "keep" && fileMode(keepFile, mode) && mode == 0600,
        "wrong md5 of a file: the existing file is not touched");
  std::string cutFile = pathJoin(target, "cut.txt");
  {
    RawClient client;
    sendSnapshot(client, target, snapshot({{"cut.txt", updateEntry("0123456789")}}));
    client.recv();
    client.send(ACTION_REQUEST);
    client.recv();
    client.send("01234");
    client.shutdownWrite(); // the upload is cut short: "no more data", the answers are still read
    std::string data;
    bool closed = client.readAll(data);
    checkReply(closed ? data : "", "WRONG_MD5", "upload cut short: WRONG_MD5");
  }
  check(!exists(cutFile), "upload cut short: no file is created");
  {
    // the connection just breaks (a crash, a lost network): no file and no garbage is left
    RawClient client;
    sendSnapshot(client, target, snapshot({{"cut.txt", updateEntry("0123456789")}}));
    client.recv();
    client.send(ACTION_REQUEST);
    client.recv();
    client.send("01234");
    client.close();
  }
  sleepSeconds(0.5); // the server needs a moment to see the end of the connection
  check(!exists(cutFile), "a broken connection: no file is created");
  check(noLeftovers(target), "no temporary files are left in the target dir");
}

} // namespace test
} // namespace bo

// ---------------------------------------------------------------------

int main() {
  bo::test::initTests();
  std::cout << "=== bo server protocol conformance test ===" << std::endl;
  bo::test::ProtocolState state;
  state.testDir = bo::test::prepareTestDir("test_bo_protocol");
  state.targetDir = bo::test::pathJoin(state.testDir, "target");
  state.serverHome = bo::test::pathJoin(state.testDir, "bo_home");
  state.serverWorkDir = bo::test::pathJoin(state.testDir, "server_cwd");
  bo::makeDirs(state.targetDir);
  bo::makeDirs(state.serverWorkDir);
  bo::makeDirs(state.serverHome); // the identity of the client of the test is made there by the start of the server
  bo::test::setEnvVar("BO_HOME", state.serverHome);

  bo::test::TestServer server;
  std::string error;
  if (!server.start(state.serverWorkDir, error)) {
    std::cout << "ERROR: " << error << std::endl;
    for (const std::string &line : server.outputTail(20)) {
      std::cout << line;
    }
    bo::test::check(false, "server did not start");
  } else {
    bo::test::testWelcomeAndParams(state);
    bo::test::detectWindowsServer(state);
    bo::test::testTls(state);
    bo::test::testUnknownCommand(state);
    bo::test::testSnapshotErrors(state);
    bo::test::testSnapshotRefused(state);
    bo::test::testActions(state);
    bo::test::testSkippedFile(state);
    bo::test::testCorruptedUpload(state);
    bo::test::testUnicodePaths(state);
    bo::test::testFileErrors(state);
    bo::test::testFileMode(state);
    bo::test::testCommandErrors(state);
    bo::test::testTooLongCommand(state);
    bo::test::testRemoteCommand(state);
    bo::test::testBackgroundCommand(state);
    bo::test::testProcesses(state);
    bo::test::testKillProcess(state);
    bo::test::testClientIgnore(state);
    bo::test::testListFiles(state);
    bo::test::testCachedFiles(state);
    bo::test::testTwoClients(state);
    bo::test::testServerAlive(state);
    bo::test::testClients(state);
    // the settings of the server as the protocol sees them: every scenario starts a server of
    // its own, on another port — the server of the test itself goes on
    bo::test::testAccessDefaultSettings();
    bo::test::testAccessPort();
    bo::test::testAccessClientsDirs();
    bo::test::testAccessClientsKey();
    bo::test::testAccessServerKeys();
    bo::test::testAccessAllowedDirs();
    bo::test::testAccessRights();
    bo::test::testAccessGracefulStop();
    bo::test::testAccessKillProcess();
    bo::test::check(!bo::test::exists(bo::test::pathJoin(state.serverWorkDir, "test")),
                    "the server does not leave a 'test' file in its working directory");
  }
  return bo::test::finish(server);
}
