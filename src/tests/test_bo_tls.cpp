// End-to-end tests of the security of bo: TLS (STARTTLS, certificate fingerprint pinning)
// and mutual authentication, for any client/server (BO_TEST_CLIENT / BO_TEST_SERVER).
//
// Every case starts its own server (with BO_REQUIRE_TLS or not) and runs the client with
// its settings in config.yml:
//   - the server offers TLS: the client switches to it (automatically, or with the pinned
//     fingerprint), sync and remote commands work inside TLS
//   - a wrong fingerprint: the client refuses the server, nothing is synced
//   - tls 'off': the client stays on the plain connection
//   - BO_REQUIRE_TLS: plain connections are rejected
//   - a server that is not in known_hosts: the client asks "trust this server?" — "y" adds
//     the key to known_hosts (like in ssh), "n" or no answer refuses; a known server with
//     another key is refused without a question
//   - mutual authentication by public keys: the server has authorized_keys (the public keys
//     of the clients, like in ssh), the client has known_hosts (the public keys of servers)
//
// The exit code is 0 when every check passed.

#include <cctype>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>

#include "bo_test_utils.h"

namespace bo {
namespace test {

namespace fs = std::filesystem;

namespace {

const std::string MARKER = "the server certificate sha256 "; // printed by the client after STARTTLS

using Settings = std::vector<std::pair<std::string, std::string>>;
using Checks = std::function<void(const std::string &workdir, const std::string &targetDir)>;

std::string octal(unsigned int mode) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%o", mode);
  return buf;
}

std::string baseName(const std::string &path) {
  return fs::u8path(path).filename().u8string();
}

// the sha-256 fingerprint of the server certificate (BO_HOME/id.crt), "" without TLS
std::string serverFingerprint(const std::string &boHome) {
  std::string cert = pathJoin(boHome, "id.crt");
  if (!isFile(cert)) {
    return "";
  }
  std::string fingerprint;
  std::string error;
  return Tls::certificateFingerprint(cert, fingerprint, error) ? fingerprint : "";
}

// a program with stdinText as its input (it has to be small); stdout + stderr is the output
RunResult runProgram(const std::vector<std::string> &command, const std::string &stdinText) {
  RunResult result;
  Process process;
  std::string error;
  if (!process.startWithStdin(command, "", stdinText, error)) {
    result.exitCode = -2;
    result.output = error;
    return result;
  }
  std::string line;
  while (process.readLine(line)) {
    result.output += line; // the lines keep their '\n': binary output stays as it is
  }
  result.exitCode = process.wait();
  return result;
}

// ---------------------------------------------------------------------
// what a case checks

// the sync works (inside TLS or not) and the remote command too.
// The server is not known to the client at first: "y" answers the question about its key
void expectSynced(const std::string &workdir, const std::string &targetDir, bool tls) {
  RunResult result = runBo({"sync"}, workdir, "y\n", 120);
  check(result.exitCode == 0 && listFiles(workdir) == listFiles(targetDir),
        "sync works (exit " + std::to_string(result.exitCode) + ")");
  check(contains(result.output, MARKER) == tls, tls ? "TLS was used" : "TLS was not used");
  result = runBo({"remote", "run", "echo", "via", "tls"}, workdir, "y\n", 120);
  check(result.exitCode == 0 && contains(result.output, "via tls\n"),
        "remote command works (exit " + std::to_string(result.exitCode) + ")");
  // a line longer than one TLS record (16 KB) has to arrive complete
  result = runBo({"remote", "run", "head -c 20000 /dev/zero | tr '\\0' a"}, workdir, "y\n", 120);
  check(result.exitCode == 0 && contains(result.output, std::string(20000, 'a')),
        "a long output line is not truncated (exit " + std::to_string(result.exitCode) + ")");
}

// the client refuses the server: nothing is synced
void expectRefused(
    const std::string &workdir, const std::string &targetDir, int expectedCode, const std::string &text) {
  RunResult result = runBo({"sync"}, workdir, "", 120);
  check(result.exitCode == expectedCode && contains(result.output, text),
        "the client refused the server (exit " + std::to_string(result.exitCode) + ")");
  check(listFiles(targetDir).empty(), "nothing was synced");
}

// the same as a check function of a case
Checks refused(int expectedCode, const std::string &text) {
  return [expectedCode, text](const std::string &workdir, const std::string &targetDir) {
    expectRefused(workdir, targetDir, expectedCode, text);
  };
}

// start a server (with BO_REQUIRE_TLS or not), prepare the config of the client (the
// fingerprint 'pin' is replaced by the real one) and run the checks
void runCase(
    const std::string &name, const Checks &checks, bool requireTLS = false, const Settings &settings = Settings()
) {
  std::string tmp = prepareTestDir("test_bo_tls");
  std::string boHome = pathJoin(tmp, "bo_home");
  std::string workdir = pathJoin(tmp, "work");
  std::string targetDir = pathJoin(tmp, "target");
  std::string serverCwd = pathJoin(tmp, "server_cwd");
  makeDirs(boHome);
  makeDirs(workdir);
  makeDirs(targetDir);
  makeDirs(serverCwd);
  writeFile(pathJoin(workdir, "hello.txt"), "hello\n");
  setEnvVar("BO_HOME", boHome);
  if (requireTLS) {
    setEnvVar("BO_REQUIRE_TLS", "1");
  } else {
    unsetEnvVar("BO_REQUIRE_TLS");
  }
  std::cout << "--- " << name << " ---" << std::endl;
  TestServer server;
  std::string error;
  if (!server.start(serverCwd, error)) {
    std::cout << "ERROR: " << error << std::endl;
    for (const std::string &line : server.outputTail(20)) {
      std::cout << line;
    }
    check(false, "server did not start");
    return;
  }
  Settings clientSettings = settings;
  for (auto &setting : clientSettings) {
    if (setting.first == "tls_fingerprint" && setting.second == "pin") {
      setting.second = serverFingerprint(boHome);
    }
  }
  writeTestConfig(workdir, targetDir, boHome, SERVER_PORT, clientSettings);
  checks(workdir, targetDir);
  server.stop();
}

// ---------------------------------------------------------------------
// the identities of the machines

// 'bo config pubkey' for boHome: creates the identity of this machine.
// Return (the public key as PEM, its sha-256 as hex)
std::pair<std::string, std::string> publicKey(const std::string &boHome, const std::string &cwd) {
  setEnvVar("BO_HOME", boHome);
  RunResult result = runBo({"config", "pubkey"}, cwd);
  const std::string &out = result.output;
  check(result.exitCode == 0 && contains(out, "-----BEGIN PUBLIC KEY-----"),
        "config pubkey prints the public key (exit " + std::to_string(result.exitCode) + ")");
  const std::string begin = "-----BEGIN PUBLIC KEY-----";
  const std::string end = "-----END PUBLIC KEY-----";
  std::string pem;
  size_t from = out.find(begin);
  if (from != std::string::npos) {
    size_t to = out.find(end, from);
    if (to != std::string::npos) {
      pem = out.substr(from, to + end.size() - from);
    }
  }
  std::string hash;
  const std::string marker = "Public key sha256: ";
  size_t at = out.find(marker);
  for (size_t i = at == std::string::npos ? std::string::npos : at + marker.size();
       i < out.size() && hash.size() < 64 && std::isxdigit(static_cast<unsigned char>(out[i])); i++) {
    hash += static_cast<char>(std::tolower(static_cast<unsigned char>(out[i])));
  }
  // the identity exists now: the second call must work too (it crashed once: the TLS library
  // was not loaded in that path), and a lost id.pub is made again from the certificate
  RunResult again = runBo({"config", "pubkey"}, cwd);
  check(again.exitCode == 0 && contains(again.output, pem),
        "config pubkey works again when the identity exists already (exit " + std::to_string(again.exitCode) + ")");
  removeFile(Identity::inDirectory(boHome).pubPath);
  RunResult restored = runBo({"config", "pubkey"}, cwd);
  check(restored.exitCode == 0 && contains(restored.output, pem) && isFile(Identity::inDirectory(boHome).pubPath),
        "config pubkey makes a lost id.pub again (exit " + std::to_string(restored.exitCode) + ")");
  return {pem, hash};
}

// the files of the identities, the mode of the private key, the hash of the public key
void checkIdentities(
    const std::string &cliHome, const std::string &srvHome, const std::string &otherHome, const std::string &cliPub,
    const std::string &cliHash
) {
  for (const std::string &home : {cliHome, srvHome, otherHome}) {
    std::vector<std::string> identity;
    for (const std::string &name : listDir(home)) {
      if (startsWith(name, "id.")) {
        identity.push_back(name);
      }
    }
    check(identity == std::vector<std::string>({"id.crt", "id.key", "id.pub"}),
          "the identity of " + baseName(home) + " is id.key, id.crt and id.pub");
  }
  unsigned int keyMode = 0;
  check(fileMode(pathJoin(cliHome, "id.key"), keyMode) && keyMode == 0600,
        "the private key is readable by the owner only (mode " + octal(keyMode) + ")");
  std::string openssl = which("openssl");
  if (openssl.empty()) {
    return;
  }
  // the reference: openssl makes the DER form of the public key, the sha-256 of it is the hash
  RunResult der = runProgram({openssl, "pkey", "-pubin", "-outform", "DER"}, cliPub);
  RunResult digest = runProgram({openssl, "dgst", "-sha256"}, der.output);
  std::string reference;
  size_t equals = digest.output.find_last_of('=');
  for (size_t i = equals == std::string::npos ? std::string::npos : equals + 1;
       i < digest.output.size() && reference.size() < 64; i++) {
    unsigned char c = static_cast<unsigned char>(digest.output[i]);
    if (std::isxdigit(c)) {
      reference += static_cast<char>(std::tolower(c));
    }
  }
  check(der.exitCode == 0 && digest.exitCode == 0 && reference == cliHash,
        "the hash of the public key is sha256 of its DER form (as openssl computes it)");
}

// ---------------------------------------------------------------------
// mutual authentication by public keys

// three "machines" with their own BO_HOME (the client, the server, another one) with
// their identities and the config of the client
struct Mtls {
  std::string workdir;
  std::string targetDir;
  std::string serverCwd;
  std::string cliHome;
  std::string srvHome;
  std::string otherHome;
  std::string cliPub;
  std::string srvPub;
  std::string otherPub;
  std::string cliCert;
  std::string srvCert;
  std::string knownHosts;
  std::string authorizedKeys;
};

void prepareMtls(Mtls &m) {
  std::string tmp = prepareTestDir("test_bo_tls");
  m.cliHome = pathJoin(tmp, "cli_home");
  m.srvHome = pathJoin(tmp, "srv_home");
  m.otherHome = pathJoin(tmp, "other_home");
  m.workdir = pathJoin(tmp, "work");
  m.targetDir = pathJoin(tmp, "target");
  m.serverCwd = pathJoin(tmp, "server_cwd");
  for (const std::string &dir : {m.cliHome, m.srvHome, m.otherHome, m.workdir, m.targetDir, m.serverCwd}) {
    makeDirs(dir);
  }
  writeFile(pathJoin(m.workdir, "hello.txt"), "hello\n");
  std::cout << "--- the identities of the machines ---" << std::endl;
  std::pair<std::string, std::string> cli = publicKey(m.cliHome, m.serverCwd);
  m.cliPub = cli.first;
  m.srvPub = publicKey(m.srvHome, m.serverCwd).first;
  m.otherPub = publicKey(m.otherHome, m.serverCwd).first;
  checkIdentities(m.cliHome, m.srvHome, m.otherHome, m.cliPub, cli.second);
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT);
  readFile(pathJoin(m.cliHome, "id.crt"), m.cliCert);
  readFile(pathJoin(m.srvHome, "id.crt"), m.srvCert);
  m.knownHosts = pathJoin(m.cliHome, "known_hosts");
  m.authorizedKeys = pathJoin(m.srvHome, "authorized_keys");
}

// run the client of the mTLS cases (without a standard input: its questions are not answered)
RunResult mtlsClient(const Mtls &m, const std::vector<std::string> &args) {
  setEnvVar("BO_HOME", m.cliHome);
  return runBo(args, m.workdir, "", 120);
}

// the same with the answer typed in
RunResult mtlsClientWithAnswer(const Mtls &m, const std::vector<std::string> &args, const std::string &answer) {
  setEnvVar("BO_HOME", m.cliHome);
  return runBo(args, m.workdir, answer, 120);
}

// the sync works and the server key is pinned by known_hosts
std::string mtlsSyncWorks(const Mtls &m, const std::string &name) {
  RunResult result = mtlsClient(m, {"sync"});
  check(result.exitCode == 0 && listFiles(m.workdir) == listFiles(m.targetDir),
        name + ": sync works (exit " + std::to_string(result.exitCode) + ")");
  bool pinned = contains(result.output, "the server public key sha256") && contains(result.output, "(known_hosts)");
  check(pinned, name + ": the server key is pinned by known_hosts");
  return result.output;
}

// the client is refused with the reason in the output; its public key is shown with the
// instruction to add it to the keys file of the server
void mtlsRefused(const Mtls &m, const std::string &name) {
  RunResult result = mtlsClient(m, {"sync"});
  check(result.exitCode != 0 && contains(result.output, "not in the keys file"),
        name + ": the client is refused (exit " + std::to_string(result.exitCode) + ")");
  bool shown = contains(result.output, "Add this public key to the keys file of the server") &&
               contains(result.output, "-----BEGIN PUBLIC KEY-----") &&
               contains(result.output, "Public key sha256: ");
  check(shown, name + ": the client shows its public key and where to add it");
}

// what the server accepts: authorized_keys
void mtlsCasesAuthorizedKeys(const Mtls &m) {
  std::cout << "--- authorized_keys = the key of the client, known_hosts = the key of the server\n";
  writeFile(m.authorizedKeys, m.cliPub);
  writeFile(m.knownHosts, m.srvPub);
  std::string out = mtlsSyncWorks(m, "mTLS");
  check(contains(out, "MTLS"), "the server announces MTLS in the welcome");
  RunResult result = mtlsClient(m, {"remote", "run", "echo", "via", "mtls"});
  bool ran = result.exitCode == 0 && contains(result.output, "via mtls\n") && contains(result.output, "(known_hosts)");
  check(ran, "a remote command works over mTLS (exit " + std::to_string(result.exitCode) + ")");
  std::cout << "--- authorized_keys = the key of another machine ---\n";
  writeFile(m.authorizedKeys, m.otherPub);
  mtlsRefused(m, "a client with another key");
  std::cout << "--- authorized_keys = comments, the certificate of the client, a second key ---\n";
  writeFile(m.authorizedKeys, "# the client of Alice\n\n" + m.cliCert + "\n# a second key:\n" + m.otherPub);
  mtlsSyncWorks(m, "a certificate instead of the public key");
  std::cout << "--- an empty authorized_keys: nobody is authorized ---\n";
  writeFile(m.authorizedKeys, "");
  mtlsRefused(m, "an empty keys file");
  std::cout << "--- no authorized_keys: any client, without a client certificate ---\n";
  removeFile(m.authorizedKeys);
  result = mtlsClient(m, {"sync"});
  check(result.exitCode == 0 && !contains(result.output, "MTLS"),
        "without authorized_keys any client is accepted (exit " + std::to_string(result.exitCode) + ")");
  std::cout << "--- authorized_keys appears while the server is running ---\n";
  writeFile(m.authorizedKeys, m.otherPub);
  mtlsRefused(m, "a keys file added at run time");
  removeFile(m.authorizedKeys);
}

// a server that is not known: the question about its key
void mtlsCasesUnknownServer(const Mtls &m, const std::string &serverHash) {
  std::cout << "--- a server that is not in known_hosts ---\n";
  removeFile(m.knownHosts); // the server is not known at all
  std::string address = std::string(SERVER_HOST) + ":" + std::to_string(SERVER_PORT);
  RunResult result = mtlsClientWithAnswer(m, {"sync"}, "n\n");
  bool refused = result.exitCode == 12 && contains(result.output, "not trusted") &&
                 contains(result.output, "Trust this server");
  std::string knownHosts;
  bool kept = !exists(m.knownHosts) || (readFile(m.knownHosts, knownHosts) && !contains(knownHosts, serverHash));
  check(refused && kept, "an unknown server: 'n' — the client refuses and known_hosts is not changed");
  result = mtlsClient(m, {"sync"}); // no answer: the standard input is closed
  bool hinted = result.exitCode == 12 && contains(result.output, "in a terminal once") &&
                contains(result.output, address + " " + serverHash);
  check(hinted, "an unknown server without an answer (a script): the client refuses and tells how to trust it");
  result = mtlsClientWithAnswer(m, {"sync"}, "y\n");
  bool asked = result.exitCode == 0 && contains(result.output, "Trust this server and add its key to known_hosts?") &&
               contains(result.output, "added to " + m.knownHosts);
  check(asked, "an unknown server: 'y' — the client trusts it and goes on");
  bool added = readFile(m.knownHosts, knownHosts) && contains(knownHosts, "\n" + address + " " + serverHash + "\n");
  check(added, "'y' adds the line '<host>:<port> <sha-256 of the key>' to known_hosts");
  result = mtlsClient(m, {"sync"});
  bool noQuestion = result.exitCode == 0 && !contains(result.output, "Trust this server") &&
                    contains(result.output, "(known_hosts)");
  check(noQuestion, "the trusted server is not asked about again");

  std::cout << "--- a known server with another key ---\n";
  std::string line = address + " " + serverHash;
  size_t at = knownHosts.find(line);
  if (at != std::string::npos) {
    knownHosts.replace(at, line.size(), address + " " + std::string(64, '0'));
    writeFile(m.knownHosts, knownHosts);
  }
  result = mtlsClientWithAnswer(m, {"sync"}, "y\n"); // would be trusted if the client asked
  bool changed = result.exitCode == 12 && contains(result.output, "has changed") &&
                 !contains(result.output, "Trust this server");
  check(changed, "a known server shows another key: the client refuses without a question");
  writeFile(m.knownHosts, m.srvPub);
}

// what the client trusts: known_hosts
void mtlsCasesKnownHosts(const Mtls &m, const std::string &serverHash) {
  writeFile(m.authorizedKeys, m.cliPub);
  std::cout << "--- known_hosts = the key of another machine ---\n";
  writeFile(m.knownHosts, m.otherPub);
  RunResult unknown = mtlsClient(m, {"sync"}); // the question about its key is not answered
  check(unknown.exitCode != 0 && contains(unknown.output, "known_hosts"),
        "a server that is not known yet: the client is refused (exit " + std::to_string(unknown.exitCode) + ")");
  writeFile(m.knownHosts, m.srvCert);
  mtlsSyncWorks(m, "the certificate of the server instead of its public key");
  std::cout << "--- known_hosts is removed: the client asks about the server again ---\n";
  removeFile(m.knownHosts);
  RunResult result = mtlsClientWithAnswer(m, {"sync"}, "y\n");
  bool askedAgain = result.exitCode == 0 && contains(result.output, "Trust this server") &&
                    contains(result.output, "added to " + m.knownHosts);
  check(askedAgain, "without known_hosts the client asks about the server and 'y' makes a new file");
  writeFile(m.knownHosts, m.srvPub);
  mtlsCasesUnknownServer(m, serverHash);
}

} // namespace

} // namespace test
} // namespace bo

int main() {
    using namespace bo::test;
  initTests();
  std::cout << "=== bo security (TLS, auth token) end-to-end test ===" << std::endl;

  Checks syncedTls = [](const std::string &workdir, const std::string &targetDir) {
    expectSynced(workdir, targetDir, true);
  };
  Checks syncedPlain = [](const std::string &workdir, const std::string &targetDir) {
    expectSynced(workdir, targetDir, false);
  };

  runCase("TLS offered, client without settings", syncedTls);
  runCase("TLS offered, client with the pinned fingerprint", syncedTls, false, {{"tls_fingerprint", "pin"}});
  runCase("TLS offered, tls 'off' in the config", syncedPlain, false, {{"tls", "off"}});
  runCase("wrong fingerprint in the config", refused(12, "does not match"), false,
          {{"tls_fingerprint", std::string(32, '0')}});
  runCase("BO_REQUIRE_TLS, the client stays plain", refused(45, "FAILED"), true, {{"tls", "off"}});

  // the server accepts only the machines of its keys file, the client trusts only
  // the servers of its known_hosts
  Mtls m;
  prepareMtls(m);
  unsetEnvVar("BO_REQUIRE_TLS");
  setEnvVar("BO_HOME", m.srvHome);
  TestServer server;
  std::string error;
  if (!server.start(m.serverCwd, error)) {
    std::cout << "ERROR: " << error << std::endl;
    for (const std::string &line : server.outputTail(20)) {
      std::cout << line;
    }
    check(false, "server did not start");
  } else {
    mtlsCasesAuthorizedKeys(m);
    std::string serverHash;
    bo::Tls::publicKeyHashOfPem(m.srvPub, serverHash);
    mtlsCasesKnownHosts(m, serverHash);
    server.stop();
  }
  return finish(server);
}
