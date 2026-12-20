// The settings of the server as the protocol sees them — through a raw socket: who may connect
// (the clients directories with their keys, the keys of the server itself), allowed-dirs, the
// rights, the stop on SIGTERM, and KILL_PROCESS. Every scenario starts a server of its own, on
// ACCESS_PORT, with the settings it needs; the server of the conformance test itself goes on
// on SERVER_PORT. What needs bo as the client is in the scenarios of python
// (libpm/tests/test_scenario_server.py), what needs no server at all in
// libpm/tests/test_command_server.py. Covered:
//   - the default settings: nobody may connect until a key lies in clients; a key file added
//     while the server runs lets the machine in at once
//   - 'port' of the settings
//   - several clients directories with relative paths: an empty one and a missing one, the keys
//     are read on every connection
//   - a machine whose key is in clients is let in, a machine with another key is refused
//   - the keys of the server itself: 'server-key-private', 'server-key-public', the certificate
//     made from the key
//   - 'allowed-dirs': what the server answers to TARGET_DIR, '..' and a symbolic link out of the
//     list, a deletion through a symbolic link
//   - 'rights': remote-run, remote-ps for a client that is named and one that is not
//   - the server stops on SIGTERM, with an idle connection too
//   - KILL_PROCESS / KILL_APPLY: the answers of the server
//
// The exit code is 0 when every check passed.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "bo/bo_tls.h"
#include "bo/crypto/bo_keys.h"
#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"
#include "bo_global.h"
#include "bo_test_protocol.h"

namespace fs = std::filesystem;

namespace bo {
namespace test {

namespace {

constexpr int ACCESS_PORT = 4321; // the servers of these scenarios listen here
constexpr int OTHER_PORT = 4339; // for the scenario of 'port' of the settings

// the temporary directory of a scenario: recreated empty
std::string scenarioDir(const std::string &name) {
  return prepareTestDir(pathJoin("test_bo_protocol_server", name));
}

// starts the server in the directory on ACCESS_PORT; when it did not start, the reason is in the message
bool checkStarted(TestServer &server, const std::string &dir, const std::string &message) {
  server.setPort(ACCESS_PORT);
  std::string error;
  bool started = server.start(dir, error); // first: the message is made of the error then
  return check(started, error.empty() ? message : message + ": " + error);
}

// the settings of 'bo server init' are for the default port: the scenario needs its own
void settingsForThisPort(const std::string &dir) {
  std::string path = pathJoin(dir, "bo-server.yml");
  std::string settings;
  if (readFile(path, settings)) {
    const std::string defaultPort = "port: 4319";
    size_t at = settings.find(defaultPort);
    if (at != std::string::npos) {
      settings.replace(at, defaultPort.size(), "port: " + std::to_string(ACCESS_PORT));
      writeFile(path, settings);
    }
  }
}

// the last lines of the output of the server, one string; a windows server prints the
// path with backslashes — they are made '/'
std::string joinedTail(TestServer &server) {
  std::string output;
  for (const std::string &line : server.outputTail(50)) {
    output += line;
  }
  for (char &c : output) {
    if (c == '\\') {
      c = '/';
    }
  }
  return output;
}

// SIGTERM is delivered to a posix process only: a windows binary under wine is killed at once
// (a windows service is stopped through the service manager instead, by the same BoServer::stop)
bool serverIsWindowsBinary() {
  return contains(toLower(trim(envVar("BO_TEST_SERVER"))), "wine");
}

// the key of the raw clients of the tests as a file of a clients directory gets it: the PEM
// block, and the block of X25519 next to it
std::string rawClientsKey() {
  std::string publicKey;
  std::string ownCryptoKey;
  readFile(testIdentity().pubPath, publicKey);
  readFile(testIdentityX25519().pubPath, ownCryptoKey);
  return publicKey + ownCryptoKey;
}

// the answer of the server to TARGET_DIR of a raw client: "ACCEPTED ..." or "FAILED ..."
std::string targetDirAnswer(const std::string &targetDir) {
  RawClient client(ACCESS_PORT);
  if (!client.tlsEstablished) {
    return "no TLS: " + client.welcome;
  }
  return client.cmd("TARGET_DIR", targetDir);
}

// the list of the processes the server answers: one PROCESS_REQUEST per line
std::vector<std::string> readProcessList(RawClient &client) {
  std::vector<std::string> lines;
  for (int i = 0; i < 10000; i++) {
    std::string reply = client.cmd("PROCESS_REQUEST");
    if (reply == "PROCESSES_COMPLETED") {
      return lines;
    }
    lines.push_back(reply);
  }
  return lines;
}

// the list of KILL_PROCESS: every line comes on PROCESS_REQUEST, then KILL_READY or FAILED (end)
std::vector<std::string> readKillList(RawClient &client, std::string &end) {
  std::vector<std::string> lines;
  for (int i = 0; i < 1000; i++) {
    std::string reply = client.cmd("PROCESS_REQUEST");
    if (reply == "KILL_READY" || startsWith(reply, "FAILED")) {
      end = reply;
      return lines;
    }
    lines.push_back(reply);
  }
  return lines;
}

} // namespace

// ---------------------------------------------------------------------
// the default settings

void testAccessDefaultSettings() {
  std::string dir = scenarioDir("default_settings");
  makeDirs(dir);
  runBo({"server", "init"}, dir); // the clients directory is empty until the keys are put there
  settingsForThisPort(dir);
  TestServer server;
  if (!checkStarted(server, dir, "the server starts with the default settings")) {
    return;
  }
  {
    RawClient client(ACCESS_PORT);
    check(startsWith(client.welcome, "FAILED the public key of this client is not in the keys file"),
          withGot("with the default settings nobody may connect: there are no keys, the client is refused",
                  client.welcome));
  }
  std::string log = joinedTail(server);
  check(contains(log, "nobody is accepted") && contains(log, pathJoin(dir, "clients")),
        "the log of the server tells that there are no keys and where they have to be put");
  writeFile(pathJoin(pathJoin(dir, "clients"), "test-machine.pub"), rawClientsKey());
  RawClient accepted(ACCESS_PORT);
  check(accepted.tlsEstablished && startsWith(accepted.welcome, "Welcome to bo server"),
        withGot("a key file put into the clients directory while the server runs lets the machine in at once",
                accepted.welcome));
}

// ---------------------------------------------------------------------
// the port of the settings

void testAccessPort() {
  std::string dir = scenarioDir("port");
  makeDirs(dir);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(OTHER_PORT) + "\n");
  TestServer server;
  server.setPort(OTHER_PORT);
  std::string error;
  bool started = server.start(dir, error);
  if (!check(started, error.empty() ? "'port' of the settings: the server listens on it"
                                    : "'port' of the settings: the server listens on it: " + error)) {
    return;
  }
  RawClient client(OTHER_PORT);
  check(startsWith(client.welcome, "Welcome to bo server"), "the server answers on the port of the settings");
  std::string connectError;
  Socket other = Socket::connect(SERVER_HOST, ACCESS_PORT, 1, connectError);
  bool closed = !other.isValid();
  other.close();
  check(closed, "the port is not taken when the settings name another one");
}

// ---------------------------------------------------------------------
// the clients directories: who may connect

void testAccessClientsDirs() {
  std::string dir = scenarioDir("clients_dirs");
  makeDirs(dir);
  std::string first = pathJoin(dir, "keys/first");
  std::string second = pathJoin(dir, "keys/second");
  std::string publicKey;
  readFile(testIdentity().pubPath, publicKey);
  // two directories with relative paths: the first one is empty, the second one does not exist
  makeDirs(first);
  writeFile(pathJoin(dir, "bo-server.yml"),
            "port: " + std::to_string(ACCESS_PORT) + "\nclients:\n  - keys/first\n  - keys/second\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "two clients directories with relative paths: the server starts")) {
      return;
    }
    RawClient client(ACCESS_PORT);
    check(startsWith(client.welcome, "FAILED the public key of this client"),
          "a clients directory that is empty and one that is missing: nobody may connect");
  }
  writeFile(pathJoin(first, "machine.pub"), publicKey);
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts")) {
      return;
    }
    RawClient client(ACCESS_PORT);
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "a key file put into the first directory lets the machine in");
  }
  removeRecursively(first);
  makeDirs(second);
  writeFile(pathJoin(second, "machine.pub"), publicKey);
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts")) {
      return;
    }
    RawClient client(ACCESS_PORT);
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "a key file in the second directory of the list lets the machine in");
    removeRecursively(second);
    RawClient refused(ACCESS_PORT);
    check(startsWith(refused.welcome, "FAILED the public key of this client"),
          "a clients directory that disappears: nobody may connect");
  }
}

void testAccessClientsKey() {
  std::string dir = scenarioDir("clients_key");
  makeDirs(dir);
  std::string identities = pathJoin(dir, "identities");
  std::string knownDir = pathJoin(identities, "known");
  std::string unknownDir = pathJoin(identities, "unknown");
  makeDirs(knownDir);
  makeDirs(unknownDir);
  std::string error;
  if (!Tls::ensureIdentity(knownDir, error) || !Tls::ensureIdentity(unknownDir, error)) {
    check(false, "the identities of the clients: " + error);
    return;
  }
  std::string publicKey;
  readFile(pathJoin(knownDir, "id.pub"), publicKey);
  writeFile(pathJoin(pathJoin(dir, "clients"), "known-machine.pub"), "# the machine of the test\n" + publicKey);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(ACCESS_PORT) + "\n");
  TestServer server;
  if (!checkStarted(server, dir, "the server starts with a key file in the clients directory")) {
    return;
  }
  {
    RawClient client(ACCESS_PORT, knownDir);
    checkReply(client.welcome, "Welcome to bo server (" WSJCPP_APP_VERSION ")\nTARGET_DIR? ",
               "a machine whose key is in the clients directory is let in");
    std::string targetDir = smallTargetDir();
    checkReply(client.cmd("TARGET_DIR", targetDir), "ACCEPTED " + targetDir, "... and the session goes on");
  }
  {
    RawClient client(ACCESS_PORT, unknownDir);
    check(startsWith(client.welcome, "FAILED the public key of this client is not in the keys file"),
          "a machine with another key is refused with the reason");
    std::string data;
    check(client.readAll(data) && data.empty(), "... nothing else is answered, the connection is closed");
  }
}

// ---------------------------------------------------------------------
// the keys of the server itself: 'server-key-private', 'server-key-public'

void testAccessServerKeys() {
  std::string dir = scenarioDir("server_keys");
  makeDirs(dir);
  std::string keysDir = pathJoin(dir, "mykeys");
  std::string keyPath = pathJoin(keysDir, "id.key");
  std::string certPath = pathJoin(keysDir, "id.crt");
  std::string pubPath = pathJoin(keysDir, "server.pub");
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string error;
  makeDirs(keysDir);
  Tls::ensureIdentity(keysDir, error); // its id.key is taken as the key of the server
  writeFile(pathJoin(pathJoin(dir, "clients"), "test-machine.pub"), rawClientsKey());
  std::string header = "port: " + std::to_string(ACCESS_PORT) + "\n";

  // the public key is made from the private key, the certificate next to it is used
  writeFile(configPath, header + "server-key-private: mykeys/id.key\nserver-key-public: mykeys/server.pub\n");
  std::string fingerprint;
  Tls::certificateFingerprint(certPath, fingerprint, error);
  {
    TestServer server;
    if (checkStarted(server, dir, "'server-key-private': the server starts with the key")) {
      std::string output = joinedTail(server);
      check(isFile(pubPath), "'server-key-public' with a file that does not exist: it is made from the private key");
      // under wine the path has the drive letter in front: only the rest of it is looked for
      bool told = contains(output, "the private key ") && contains(output, keyPath) &&
                  contains(output, "the certificate ") && contains(output, certPath) &&
                  contains(output, "certificate sha256 " + fingerprint);
      check(told, "the log of the server tells the key and the certificate it uses" +
                      (told ? "" : ": expected " + keyPath + ", " + certPath + ", sha256 " + fingerprint));
      RawClient client(ACCESS_PORT);
      check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
            "the server works with these keys: the client connects");
    }
  }

  // the certificate is made from the key when it is missing
  removeFile(certPath);
  {
    TestServer server;
    if (checkStarted(server, dir, "the server starts without a certificate next to the key")) {
      std::string made;
      Tls::certificateFingerprint(certPath, made, error);
      check(isFile(certPath) && !made.empty() && contains(joinedTail(server), "certificate sha256 " + made),
            "the certificate is made from the private key (the same path with .crt)");
    }
  }

  // without 'server-key-public' the public key of the server is the one of its certificate
  removeFile(certPath);
  writeFile(configPath, header + "server-key-private: mykeys/id.key\n");
  TestServer server;
  if (checkStarted(server, dir, "'server-key-private' alone: the server starts")) {
    RawClient client(ACCESS_PORT);
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "the certificate is made from the key and is enough for the server");
  }
}

// ---------------------------------------------------------------------
// allowed-dirs: the directories the clients may work in

void testAccessAllowedDirs() {
  std::string dir = scenarioDir("allowed_dirs");
  makeDirs(dir);
  std::string allowed = pathJoin(dir, "allowed");
  std::string deep = pathJoin(dir, "allowed/deep/inside");
  std::string other = pathJoin(dir, "other");
  std::string sibling = pathJoin(dir, "allowed2"); // begins like the allowed one, but is not inside it
  makeDirs(allowed);
  makeDirs(deep);
  makeDirs(other);
  makeDirs(sibling);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string portLine = "port: " + std::to_string(ACCESS_PORT) + "\n";

  // without the key any directory is allowed
  writeFile(configPath, portLine);
  {
    TestServer server;
    if (!checkStarted(server, dir, "without allowed-dirs: the server starts")) {
      return;
    }
    check(startsWith(targetDirAnswer(other), "ACCEPTED"), "without allowed-dirs: a client may work in any directory");
    check(contains(joinedTail(server), "Allowed directories: any"), "the log says that any directory is allowed");
  }

  // the list
  writeFile(configPath, portLine + "allowed-dirs:\n  - " + allowed + "\n  - " + deep + "\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "allowed-dirs: the server starts")) {
      return;
    }
    // a windows server under wine prints the paths with its drive letter: the ends are compared
    std::string log = joinedTail(server);
    bool named = contains(log, "Allowed directories (allowed-dirs): ") &&
                 contains(log, "/allowed_dirs/allowed, ") && contains(log, "/allowed/deep/inside");
    check(named, "the log names the allowed directories" + (named ? "" : ": " + repr(log)));
    bool inside = startsWith(targetDirAnswer(allowed), "ACCEPTED") &&
                  startsWith(targetDirAnswer(pathJoin(deep, "not-created-yet")), "ACCEPTED") &&
                  startsWith(targetDirAnswer(allowed + "/"), "ACCEPTED") &&
                  startsWith(targetDirAnswer(allowed + "/../allowed/x"), "ACCEPTED");
    check(inside, "the allowed directory, a directory inside it (also with a '/' at the end, with '..'): allowed");
    std::string refused = targetDirAnswer(other);
    check(startsWith(refused, "FAILED the target directory is not in allowed-dirs"),
          "a directory outside the list: FAILED with the reason");
    bool outside = startsWith(targetDirAnswer(sibling), "FAILED") && startsWith(targetDirAnswer(dir), "FAILED") &&
                   startsWith(targetDirAnswer(allowed + "/../other"), "FAILED");
    check(outside, "a directory that only begins like an allowed one, the one above, '..' out of it: FAILED");
#ifndef _WIN32
    std::string link = pathJoin(allowed, "link");
    if (serverIsWindowsBinary()) {
      std::cout << "SKIP: a symbolic link to a directory outside the list is not resolved by a windows server under "
                   "wine"
                << std::endl;
    } else if (::symlink(other.c_str(), link.c_str()) != 0) {
      check(false, "the symbolic link of the test is made");
    } else {
      check(startsWith(targetDirAnswer(link), "FAILED"),
            "a symbolic link to a directory outside the list: FAILED");
      removeFile(link);
    }
#endif
  }

  // a relative path is relative to the config directory
  std::string targets = pathJoin(dir, "targets");
  makeDirs(targets);
  writeFile(configPath, portLine + "allowed-dirs:\n  - ./targets\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "a relative allowed-dirs: the server starts")) {
      return;
    }
    bool relative = startsWith(targetDirAnswer(pathJoin(targets, "proj")), "ACCEPTED") &&
                    startsWith(targetDirAnswer(other), "FAILED");
    check(relative, "a relative path in allowed-dirs is relative to the config directory");
  }

  // one directory without a list
  writeFile(configPath, portLine + "allowed-dirs: " + allowed + "\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "allowed-dirs with one directory: the server starts")) {
      return;
    }
    bool one = startsWith(targetDirAnswer(allowed), "ACCEPTED") && startsWith(targetDirAnswer(other), "FAILED") &&
               contains(joinedTail(server), "NOTE: 'allowed-dirs'");
    check(one, "allowed-dirs with one directory: the same as a list with one path, a note in the log");
  }

  // an empty list: nobody
  for (int variant = 0; variant < 2; variant++) {
    writeFile(configPath, portLine + (variant == 0 ? "allowed-dirs:\n" : "allowed-dirs: []\n"));
    TestServer server;
    if (!checkStarted(server, dir, "allowed-dirs with an empty list: the server starts")) {
      return;
    }
    bool nobody = startsWith(targetDirAnswer(allowed), "FAILED") &&
                  contains(joinedTail(server), "Allowed directories: none");
    check(nobody, std::string(variant == 0 ? "'allowed-dirs:' without a value" : "'allowed-dirs: []'") +
                      ": nobody may work anywhere");
  }

#ifndef _WIN32
  // A symbolic link inside the target directory that leads out of the allowed directories:
  // a file is not deleted through it either
  if (serverIsWindowsBinary()) {
    std::cout << "SKIP: a symbolic link inside the target directory is not resolved by a windows server under wine"
              << std::endl;
    return;
  }
  makeDirs(pathJoin(allowed, "proj"));
  std::string link2 = pathJoin(allowed, "proj/victim-link");
  if (::symlink(other.c_str(), link2.c_str()) != 0) {
    check(false, "the symbolic link of the test is made");
    return;
  }
  writeFile(configPath, portLine + "allowed-dirs:\n  - " + allowed + "\n");
  TestServer server;
  if (checkStarted(server, dir, "the server with allowed-dirs starts for the deletion through a link")) {
    std::string victim = pathJoin(other, "victim.txt");
    writeFile(victim, "keep me\n");
    RawClient client(ACCESS_PORT);
    sendSnapshot(client, pathJoin(allowed, "proj"), snapshot({{"victim-link/victim.txt", deleteEntry()}}));
    client.recv(); // the answer to the snapshot
    client.send(ACTION_REQUEST);
    std::string reply = client.recv();
    check(startsWith(reply, "FAILED the path leads outside allowed-dirs") && isFile(victim),
          "a deletion through a symbolic link outside the allowed directories: FAILED, the file stays");
    checkClosed(client, "after that the connection is closed");
  }
  removeFile(link2);
#endif
}

// ---------------------------------------------------------------------
// the rights in work: what a client may do on the server

void testAccessRights() {
  std::string dir = scenarioDir("remote_rights");
  makeDirs(dir);
  std::string clientsDir = pathJoin(dir, "clients");
  makeDirs(clientsDir);
  std::string keyFile = pathJoin(clientsDir, "test-machine.pub");
  std::string publicKey;
  readFile(testIdentity().pubPath, publicKey);
  writeFile(keyFile, publicKey);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string header = "port: " + std::to_string(ACCESS_PORT) + "\n";
  writeFile(configPath, header + "rights:\n"
                              "  default:\n"
                              "    remote-run: false\n"
                              "    remote-ps: none\n"
                              "  clients:\n"
                              "    test-machine:\n"
                              "      remote-run: true\n"
                              "      remote-ps: bo\n");
  const std::string byRights = " by the rights of the server";
  const std::string noRun = "FAILED remote run is not allowed for this client" + byRights;
  const std::string noPs = "FAILED remote ps is not allowed for this client" + byRights;
  std::string otherFile = pathJoin(clientsDir, "stranger.pub");
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts with 'rights'")) {
      return;
    }
    std::string output;
    for (const std::string &line : server.outputTail(60)) {
      output += line;
    }
    check(contains(output, "Rights (rights): a client that is not named") && contains(output, "'test-machine'"),
          "the log of the server tells the rights");
    {
      RawClient client(ACCESS_PORT); // the key of the test lies in test-machine.pub
      client.cmd("TARGET_DIR", smallTargetDir());
      checkReply(client.cmd("RUN_COMMAND", "[\"echo hi\"]"), "ACCEPTED ['echo hi']",
                 "rights: a client with remote-run may run a command");
      std::vector<std::string> outputLines = client.readOutput();
      check(!outputLines.empty() && startsWith(outputLines.back(), "OUTPUT_FINISHED 0"),
            "... and the command is over");
      checkReply(client.cmd("LIST_PROCESSES"), "ACCEPTED bo", "rights: remote-ps: bo shows the processes of bo");
      std::vector<std::string> ofBo = readProcessList(client);
      check(ofBo.size() == 2 && contains(ofBo.back(), "nothing was started by bo"),
            "... (there are none in this server)");
      checkReply(client.cmd("LIST_PROCESSES", "all"),
                 "FAILED the processes of the whole system are not for this client (remote-ps must be all)" +
                     byRights,
                 "rights: remote-ps: bo does not show the processes of the whole system");
      std::string data;
      check(client.readAll(data) && data.empty(), "... and the connection is closed");
    }
    // the same key in a file of another name is another client for 'rights' (the keys are
    // read on every connection)
    std::filesystem::rename(keyFile, otherFile);
    {
      RawClient client(ACCESS_PORT);
      checkReply(client.cmd("RUN_COMMAND", "[\"echo hi\"]"), noRun,
                 "rights: a client that is not named gets 'default': no remote run");
      std::string data;
      check(client.readAll(data) && data.empty(), "... and the connection is closed");
    }
    {
      RawClient client(ACCESS_PORT);
      checkReply(client.cmd("RUN_COMMAND_NOWAIT", "[\"echo hi\"]"), noRun,
                 "rights: the same for the command in the background");
      std::string data;
      check(client.readAll(data) && data.empty(), "... and the connection is closed");
    }
    {
      RawClient client(ACCESS_PORT);
      checkReply(client.cmd("LIST_PROCESSES"), noPs, "rights: remote-ps: none shows nothing");
    }
  }
  std::filesystem::rename(otherFile, keyFile);
  writeFile(configPath, header + "rights:\n  default:\n    remote-ps: all\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "'rights' with remote-ps: all: the server starts")) {
      return;
    }
    RawClient client(ACCESS_PORT);
    checkReply(client.cmd("LIST_PROCESSES", "all"), "ACCEPTED all",
               "rights: remote-ps: all shows the processes of the whole system");
    std::vector<std::string> lines = readProcessList(client);
    bool listed = !lines.empty() && startsWith(lines[0], "PROCESS ") && contains(lines[0], "PID");
    check(listed, "... and the list is not empty (the first line names the columns)");
  }
}

// ---------------------------------------------------------------------
// the server stops on SIGTERM (what the windows service asks for too)

std::string serverOutput(TestServer &server) {
  std::string output;
  for (const std::string &line : server.outputTail(50)) {
    output += line;
  }
  return output;
}

void testAccessGracefulStop() {
#ifndef _WIN32
  if (serverIsWindowsBinary()) {
    std::cout << "SKIP: SIGTERM is not delivered to a windows server (under wine it is killed at once)" << std::endl;
    return;
  }
  std::string dir = scenarioDir("graceful_stop");
  makeDirs(dir);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(ACCESS_PORT) + "\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts (to be stopped with SIGTERM)")) {
      return;
    }
    int exitCode = server.stopGracefully(10);
    check(exitCode == 0, "'bo server' stopped with SIGTERM: exit code 0 (got " + std::to_string(exitCode) + ")");
    check(contains(serverOutput(server), "Server stopped"), "the server says that it stopped");
  }
  {
    TestServer server;
    if (!checkStarted(server, dir, "the server starts again")) {
      return;
    }
    RawClient client(ACCESS_PORT); // connected and silent: the server has to close this connection itself
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    int exitCode = server.stopGracefully(15);
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    check(exitCode == 0 && elapsed >= 4.5 && elapsed < 12,
          "with an idle connection the server waits some seconds, closes it and exits with 0 (took " +
              std::to_string(elapsed) + " sec)");
    check(contains(serverOutput(server), "Closing 1 connection"),
          "the log names the connection that had to be closed");
  }
#endif
}

// ---------------------------------------------------------------------
// KILL_PROCESS / KILL_APPLY: the answers of the server

void testAccessKillProcess() {
  const bool windows = serverIsWindowsBinary();
  std::string dir = scenarioDir("remote_kill");
  makeDirs(dir);
  runBo({"server", "init"}, dir); // the keys of the server
  settingsForThisPort(dir);
  std::string clientsDir = pathJoin(dir, "clients");
  std::string publicKey;
  std::string error;
  readFile(testIdentity().pubPath, publicKey);
  writeFile(pathJoin(clientsDir, "test-machine.pub"), publicKey);
  std::string home = parentDir(testIdentity().keyPath); // the CLI uses the same identity as the raw clients
  std::string work = prepareTestDir("test_bo_protocol_server/remote_kill/project");
  std::string target = prepareTestDir("test_bo_protocol_server/remote_kill/target");
  std::string fingerprint;
  Tls::certificateFingerprint(pathJoin(dir, "server.crt"), fingerprint, error);
  setEnvVar("BO_HOME", home);
  writeTestConfig(work, target, home, ACCESS_PORT, {{"tls_fingerprint", fingerprint}});
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string header = "port: " + std::to_string(ACCESS_PORT) + "\n";
  const std::string noRight = "FAILED remote kill-process is not allowed for this client by the rights of the server";
  const std::string listHeader = "  PID  STATE    STARTED              CLIENT      COMMAND";
  {
    TestServer server; // without 'rights': nothing may be stopped
    if (!checkStarted(server, dir, "the server without 'rights' starts (nothing may be stopped)")) {
      return;
    }
    RawClient client(ACCESS_PORT);
    client.cmd("TARGET_DIR", smallTargetDir());
    checkReply(client.cmd("KILL_PROCESS", "sleep"), noRight,
               "remote-kill: without 'rights' a client may not stop anything");
    std::string data;
    check(client.readAll(data) && data.empty(), "... and the connection is closed");
  }

  // remote-kill: bo — the processes bo started
  writeFile(configPath, header + "rights:\n  default:\n    remote-kill: bo\n");
  std::string sleeper = windows ? "ping -n 60 127.0.0.1" : "sleep 60";
  std::string sleeperRe = windows ? "^ping -n 60 127" : "^sleep 60$";
  {
    TestServer server;
    if (!checkStarted(server, dir, "'rights' with remote-kill: bo: the server starts")) {
      return;
    }
    {
      RawClient client(ACCESS_PORT);
      client.cmd("TARGET_DIR", smallTargetDir());
      checkReply(client.cmd("KILL_PROCESS"), "FAILED KILL_PROCESS needs a regular expression",
                 "KILL_PROCESS without an expression: FAILED");
      checkClosed(client, "... and the connection is closed");
    }
    {
      RawClient client(ACCESS_PORT);
      client.cmd("TARGET_DIR", smallTargetDir());
      std::string reply = client.cmd("KILL_PROCESS", "([");
      check(startsWith(reply, "FAILED KILL_PROCESS is not a regular expression: "),
            withGot("KILL_PROCESS with a broken expression: FAILED with the reason", reply));
      checkClosed(client, "... and the connection is closed");
    }
    RunResult started = runBo({"remote", "run", "-b", sleeper}, work, "y\n"); // the first contact: the question
    check(started.exitCode == 0 && contains(started.output, "Started on the server: pid "),
          withGot("a process is started by bo in the background", started.output));
    {
      RawClient client(ACCESS_PORT); // the exchange itself
      client.cmd("TARGET_DIR", smallTargetDir());
      checkReply(client.cmd("KILL_PROCESS", sleeperRe), "ACCEPTED KILL 1",
                 "KILL_PROCESS: ACCEPTED KILL <how many processes match>");
      std::string end;
      std::vector<std::string> lines = readKillList(client, end);
      bool theList = lines.size() == 2 && startsWith(lines[0], "PROCESS " + listHeader) &&
                     contains(lines[1], "  running  ") && contains(lines[1], sleeper) && end == "KILL_READY";
      check(theList, "... the list with its header comes on PROCESS_REQUEST, then KILL_READY");
      checkReply(client.cmd("KILL_APPLY", "at once"), "FAILED KILL_APPLY must be empty or 'hard'",
                 "KILL_APPLY with another word: FAILED");
      checkClosed(client, "... and the connection is closed");
    }
    runBo({"remote", "kill-process", "-y", sleeperRe}, work, ""); // what was started is not left in the system
  }

  // remote-kill: all — the server goes on answering after a list with nothing in it
  writeFile(configPath, header + "rights:\n  default:\n    remote-kill: all\n");
  {
    TestServer server;
    if (!checkStarted(server, dir, "'rights' with remote-kill: all: the server starts")) {
      return;
    }
    RawClient alive(ACCESS_PORT);
    alive.cmd("TARGET_DIR", smallTargetDir());
    checkReply(alive.cmd("KILL_PROCESS", "^nothing-such-60317$"), "ACCEPTED KILL 0",
               "... and the server goes on answering");
    checkReply(alive.cmd("PROCESS_REQUEST"), "FAILED nothing matches '^nothing-such-60317$'",
               "KILL_PROCESS with nothing matching: the count is 0, then FAILED with the reason");
  }
}

} // namespace test
} // namespace bo
