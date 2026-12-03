// The settings of the server: bo-server.yml ('bo server init' creates the default one,
// 'bo server --config-dir <dir>' tells where it is). Covered:
//   - without bo-server.yml the server does not start and says where to get it
//   - 'bo server init': the default file with an empty keys file; an existing one is kept
//   - port, require_tls and clients of the file; a relative path of the keys file
//   - the keys file decides who may connect (mTLS); BO_REQUIRE_TLS over require_tls
//   - an invalid file: the server does not start and says what is wrong
//   - the server stops on SIGTERM properly (what the windows service asks for too)
//   - 'bo win-service': the log, and on other systems the answers that need no service manager
//
// The exit code is 0 when every check passed.

#include <chrono>
#include <iostream>

#include "bo/bo_server.h"
#include "bo/bo_yaml.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {

namespace {

// the temporary directory of a scenario: recreated empty
std::string scenarioDir(const std::string &name) {
  return prepareTestDir(pathJoin("test_bo_server", name));
}

// starts the server in the directory; when it did not start, the reason is in the message
bool checkStarted(TestServer &server, const std::string &dir, const std::string &message) {
  std::string error;
  return check(server.start(dir, error), error.empty() ? message : message + ": " + error);
}

// 'bo server' in the directory: the server has to exit at once (a broken configuration)
RunResult serverExitsAtOnce(const std::string &dir, const std::vector<std::string> &extraArgs = {}) {
  std::vector<std::string> args = {"server"};
  for (const std::string &arg : extraArgs) {
    args.push_back(arg);
  }
  return runBo(args, dir, "", 20);
}

// ---------------------------------------------------------------------
// without the settings the server does not start

void testWithoutConfig() {
  std::string dir = scenarioDir("without_config");
  RunResult result = serverExitsAtOnce(dir);
  check(result.exitCode == 22 && contains(result.output, "bo-server.yml is not found") &&
            contains(result.output, "bo server init"),
        "'bo server' without bo-server.yml: does not start, exit code 22 (got " + std::to_string(result.exitCode) +
            ": " + repr(result.output) + ")");
  std::string other = pathJoin(dir, "elsewhere");
  makeDirs(other);
  result = serverExitsAtOnce(dir, {"--config-dir", other});
  check(result.exitCode == 22 && contains(result.output, other),
        "'bo server --config-dir <dir>' without bo-server.yml: the directory is named in the error");
}

// ---------------------------------------------------------------------
// 'bo server init'

void testInit() {
  std::string dir = scenarioDir("init");
  RunResult result = runBo({"server", "init"}, dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string keysPath = pathJoin(dir, "auth_keys");
  bool created = result.exitCode == 0 && isFile(configPath) && isFile(keysPath);
  check(created, "'bo server init': creates bo-server.yml and auth_keys (exit " + std::to_string(result.exitCode) +
                    ")");
  ServerSettings settings;
  std::string error;
  bool loaded = loadServerSettings(dir, settings, error) && settings.port == 4319 && settings.requireTls &&
                settings.clientsPath == keysPath;
  check(loaded, "the default settings: port 4319, require_tls true, clients ./auth_keys" +
                    (loaded ? "" : ": " + error));
  std::string keys;
  check(readFile(keysPath, keys) && keys.empty(), "the default keys file is empty: nobody may connect yet");
  std::string config;
  bool shown = readFile(configPath, config) && contains(result.output, configPath) && contains(result.output, keysPath);
  check(shown, "'bo server init' prints the created files");
}

void testInitExisting() {
  std::string dir = scenarioDir("init_existing");
  RunResult result = runBo({"server", "init"}, dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string before = "port: 4321\n";
  writeFile(configPath, before);
  result = runBo({"server", "init"}, dir);
  std::string after;
  bool kept = result.exitCode == 24 && readFile(configPath, after) && after == before &&
              contains(result.output, "already exists");
  check(kept, "'bo server init' with an existing bo-server.yml: nothing is changed, exit code 24");
}

void testInitOtherDir() {
  std::string dir = scenarioDir("init_other_dir");
  std::string other = pathJoin(dir, "new/nested");
  RunResult result = runBo({"server", "init", "--config-dir", other}, dir);
  bool created =
      result.exitCode == 0 && isFile(pathJoin(other, "bo-server.yml")) && isFile(pathJoin(other, "auth_keys"));
  check(created, "'bo server init --config-dir <dir>': creates the directory with the files");
}

// ---------------------------------------------------------------------
// the server with the default settings

void testDefaultSettings() {
  std::string dir = scenarioDir("default_settings");
  makeDirs(dir);
  runBo({"server", "init"}, dir);
  TestServer server;
  std::string error;
  if (!checkStarted(server, dir, "the server starts with the default settings")) {
    return;
  }
  {
    RawClient client;
    check(contains(client.welcome, "TLS ") && contains(client.welcome, "MTLS\n"),
          "with the default settings the server offers TLS and asks for a client certificate");
    checkReply(client.cmd("TARGET_DIR", "/tmp"), "FAILED", "require_tls: a plain connection is not served");
  }
  std::string output;
  for (const std::string &line : server.outputTail(50)) {
    output += line;
  }
  for (char &c : output) { // a windows server prints the path with backslashes
    if (c == '\\') {
      c = '/';
    }
  }
  check(contains(output, "nobody is accepted") && contains(output, pathJoin(dir, "auth_keys")),
        "the log of the server tells that the keys file is empty and where it is");
}

// ---------------------------------------------------------------------
// the port and the directory of the settings

void testPort() {
  std::string dir = scenarioDir("port");
  makeDirs(dir);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: 4339\n");
  TestServer server;
  server.setPort(4339);
  std::string error;
  if (!checkStarted(server, dir, "'port' of the settings: the server listens on it")) {
    return;
  }
  RawClient client(4339);
  check(startsWith(client.welcome, "Welcome to bo server"), "the server answers on the port of the settings");
  std::string connectError;
  Socket defaultPort = Socket::connect(SERVER_HOST, SERVER_PORT, 1, connectError);
  bool closed = !defaultPort.isValid();
  defaultPort.close();
  check(closed, "the default port is not used when the settings say another one");
}

void testConfigDir() {
  std::string dir = scenarioDir("config_dir");
  std::string configDir = pathJoin(dir, "settings");
  std::string serverDir = pathJoin(dir, "elsewhere");
  makeDirs(configDir);
  makeDirs(serverDir);
  writeFile(pathJoin(configDir, "bo-server.yml"), "port: " + std::to_string(SERVER_PORT) + "\n");
  TestServer server;
  server.setExtraArgs({"--config-dir", configDir});
  std::string error;
  checkStarted(server, serverDir, "'bo server --config-dir <dir>': the settings are taken from another directory");
}

// ---------------------------------------------------------------------
// the keys file: who may connect

void testClientsFile() {
  std::string dir = scenarioDir("clients_file");
  makeDirs(dir);
  std::string config = "port: " + std::to_string(SERVER_PORT) + "\nclients: keys/clients.txt\n";
  writeFile(pathJoin(dir, "bo-server.yml"), config);
  writeFile(pathJoin(dir, "keys/clients.txt"), "# the keys come here\n");
  {
    // a relative path is relative to the directory of the settings
    TestServer server;
    std::string error;
    if (!checkStarted(server, dir, "a relative 'clients' path: the server starts")) {
      return;
    }
    RawClient client;
    check(contains(client.welcome, "MTLS\n"), "a relative 'clients' path: the keys file is found next to the settings");
  }
  writeFile(pathJoin(dir, "bo-server.yml"),
            config + "require_tls: false\nclients: " + yamlQuote(pathJoin(dir, "no-such-file")) + "\n");
  {
    // a missing keys file: any client
    TestServer server;
    std::string error;
    if (!checkStarted(server, dir, "a missing keys file: the server starts")) {
      return;
    }
    RawClient client;
    check(!contains(client.welcome, "MTLS"), "a missing keys file: any client may connect (no client certificate)");
  }
}

void testClientsKey() {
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
  writeFile(pathJoin(dir, "auth_keys"), "# the machine of the test\n" + publicKey);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(SERVER_PORT) + "\n");
  TestServer server;
  if (!checkStarted(server, dir, "the server starts with a key in auth_keys")) {
    return;
  }
  for (const std::string &identityDir : {knownDir, unknownDir}) {
    Identity identity = Identity::inDirectory(identityDir);
    std::string tlsError;
    TlsContext context = TlsContext::createClient(identity.certPath, identity.keyPath, tlsError);
    RawClient client;
    client.cmd("STARTTLS");
    std::string reply;
    if (context.isValid() && client.socket().startTls(context, false, tlsError)) {
      reply = client.cmd("TARGET_DIR", "/tmp");
    }
    if (identityDir == knownDir) {
      checkReply(reply, "ACCEPTED /tmp", "a machine whose key is in the keys file works inside TLS");
    } else {
      check(startsWith(reply, "FAILED"), withGot("a machine with another key is refused", reply));
    }
  }
}

// ---------------------------------------------------------------------
// a broken settings file

void testInvalidSettings() {
  std::string dir = scenarioDir("invalid_settings");
  makeDirs(dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::vector<std::pair<std::string, std::string>> cases = {
      {"must be a number from 1 to 65535", "port: abc\n"},
      {"must be true or false", "require_tls: maybe\n"},
      {"Unknown key 'prot'", "prot: 1\n"},
      {"is not a YAML mapping", "{[not yaml"},
  };
  for (const auto &testCase : cases) {
    writeFile(configPath, testCase.second);
    RunResult result = serverExitsAtOnce(dir);
    check(result.exitCode == 23 && contains(result.output, testCase.first),
          "a broken bo-server.yml (" + repr(testCase.second) + "): the server does not start, exit code 23");
  }
}

// ---------------------------------------------------------------------
// BO_REQUIRE_TLS over require_tls

void testEnvOverSettings() {
  std::string dir = scenarioDir("env_over_settings");
  makeDirs(dir);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(SERVER_PORT) + "\nrequire_tls: false\n");
  setEnvVar("BO_REQUIRE_TLS", "1");
  TestServer server;
  std::string error;
  bool started = server.start(dir, error);
  unsetEnvVar("BO_REQUIRE_TLS");
  if (!check(started, error.empty() ? "BO_REQUIRE_TLS with require_tls off: the server starts"
                                    : "BO_REQUIRE_TLS with require_tls off: the server starts: " + error)) {
    return;
  }
  RawClient client;
  checkReply(client.cmd("TARGET_DIR", "/tmp"), "FAILED", "BO_REQUIRE_TLS switches TLS on even when require_tls is off");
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

// SIGTERM is delivered to a posix process only: a windows binary under wine is killed at once
// (a windows service is stopped through the service manager instead, by the same BoServer::stop)
bool serverIsWindowsBinary() {
  return contains(toLower(trim(envVar("BO_TEST_SERVER"))), "wine");
}

void testGracefulStop() {
#ifndef _WIN32
  if (serverIsWindowsBinary()) {
    std::cout << "SKIP: SIGTERM is not delivered to a windows server (under wine it is killed at once)" << std::endl;
    return;
  }
  std::string dir = scenarioDir("graceful_stop");
  makeDirs(dir);
  writeFile(pathJoin(dir, "bo-server.yml"), "port: " + std::to_string(SERVER_PORT) + "\n");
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
    RawClient client; // connected and silent: the server has to close this connection itself
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    int exitCode = server.stopGracefully(15);
    double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    check(exitCode == 0 && elapsed >= 4.5 && elapsed < 12,
          "with an idle connection the server waits some seconds, closes it and exits with 0 (took " +
              std::to_string(elapsed) + " sec)");
    check(contains(serverOutput(server), "Closing 1 connection"), "the log names the connection that had to be closed");
  }
#endif
}

// ---------------------------------------------------------------------
// 'bo win-service': what can be checked without the service manager

void testWinServiceLog() {
  std::string dir = scenarioDir("win_service_log");
  makeDirs(dir);
  RunResult result = runBo({"win-service", "log"}, dir);
  check(result.exitCode == 80 && contains(result.output, "--config-dir"),
        "'bo win-service log' without --config-dir: exit code 80 with the hint");
  writeFile(pathJoin(dir, "bo-server.log"), "first\nsecond\nthird\n");
  result = runBo({"win-service", "log", "-n", "2", "--config-dir", dir}, dir);
  check(result.exitCode == 0 && contains(result.output, "second\nthird\n") && !contains(result.output, "first"),
        "'bo win-service log -n 2': the last two lines of the log");
  result = runBo({"win-service", "log", "--config-dir", dir}, dir);
  check(result.exitCode == 0 && contains(result.output, "first\nsecond\nthird\n"),
        "'bo win-service log': the whole log when it is short");
  result = runBo({"win-service"}, dir);
  check(result.exitCode == 1 && contains(result.output, "Usage"), "'bo win-service' without an action: the usage");
  result = runBo({"win-service", "fly"}, dir);
  check(result.exitCode == 3, "an unknown action of 'bo win-service': exit code 3");
}

#ifndef _WIN32
void testWinServiceOnOtherSystem() {
  std::string dir = scenarioDir("win_service");
  makeDirs(dir);
  RunResult result = runBo({"win-service", "install"}, dir);
  check(result.exitCode == 80 && contains(result.output, "--config-dir"),
        "'bo win-service install' without --config-dir: exit code 80 with the hint");
  result = runBo({"win-service", "install", "--config-dir", dir, "--startup", "never"}, dir);
  check(result.exitCode == 80 && contains(result.output, "--startup must be auto or manual"),
        "'bo win-service install': --startup has to be auto or manual");
  result = runBo({"win-service", "install", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "bo-server.yml is not found"),
        "'bo win-service install': the settings are checked before anything is registered");
  runBo({"server", "init", "--config-dir", dir}, dir);
  result = runBo({"win-service", "install", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service install' with good settings: on another system it says that it is for windows");
  result = runBo({"win-service", "status"}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service status': for windows only");
  result = runBo({"win-service", "uninstall"}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service uninstall': for windows only");
  result = runBo({"win-service", "run", "--config-dir", dir}, dir);
  check(result.exitCode == 80 && contains(result.output, "for windows only"),
        "'bo win-service run': for windows only");
}
#endif

} // namespace

} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo server: the settings (bo-server.yml) ===" << std::endl;
  setEnvVar("BO_HOME", pathJoin(prepareTestDir("test_bo_server"), "bo_home"));

  testWithoutConfig();
  testInit();
  testInitExisting();
  testInitOtherDir();
  testDefaultSettings();
  testPort();
  testConfigDir();
  testClientsFile();
  testClientsKey();
  testInvalidSettings();
  testEnvOverSettings();
  testGracefulStop();
  testWinServiceLog();
#ifndef _WIN32
  testWinServiceOnOtherSystem();
#endif

  TestServer noServer; // the output of the last server is not needed for the summary
  return finish(noServer);
}
