// End-to-end tests of the security of bo, for any client/server (BO_TEST_CLIENT /
// BO_TEST_SERVER). The connection is TLS from its first byte, the server only accepts the
// machines whose public keys are in its keys file, and the client trusts a server by
// tls_fingerprint in the config or by known_hosts (the question "trust this server?" like in
// ssh). Covered:
//   - the sync and the remote commands work inside TLS; a line longer than one TLS record
//     arrives complete
//   - the server pinned by tls_fingerprint: no question is asked; a wrong fingerprint: the
//     client refuses the server, nothing is synced
//   - a server that is not known yet: the question — 'y' adds its key to known_hosts, 'n' or
//     no answer (a script) refuses the session; a known server with another key is refused
//     without a question
//   - the keys file of the server: a machine with another key, an empty file and a missing
//     file are refused — the client shows its public key and where to add it; a certificate
//     works instead of the key; a key added while the server runs is accepted at once
//   - 'bo config pubkey': the files of the identity, the mode of the private key, the hash
//     of the key as openssl computes it
//
// The exit code is 0 when every check passed.

#include <cctype>
#include <cstring>
#include <filesystem>
#include <iostream>

#include "bo/bo_yaml.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {

namespace fs = std::filesystem;

namespace {

const std::string MARKER = "the server certificate sha256 "; // printed by the client after the handshake
const std::string REFUSED_KEY = "The server does not accept the key of this machine";

std::string octal(unsigned int mode) {
  char buf[16];
  std::snprintf(buf, sizeof(buf), "%o", mode);
  return buf;
}

std::string baseName(const std::string &path) {
  return fs::u8path(path).filename().u8string();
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

// three "machines" with their own BO_HOME and identity: the client, the server, another one;
// the config of the client; the keys file of the server (it lives next to its settings)
struct Machines {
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
  std::string knownHosts; // of the client
  std::string keysFile;   // of the server
};

std::string readOrEmpty(const std::string &path) {
  std::string content;
  readFile(path, content);
  return content;
}

// an identity made in the directory (with the TLS library of the test): its public key and
// certificate as PEM, "" when the identity could not be made
bool makeIdentity(const std::string &dir, std::string &publicKey, std::string &certificate) {
  std::string error;
  if (!makeDirs(dir) || !Tls::ensureIdentity(dir, error)) {
    check(false, "the identity in " + dir + ": " + error);
    return false;
  }
  publicKey = readOrEmpty(pathJoin(dir, "id.pub"));
  certificate = readOrEmpty(pathJoin(dir, "id.crt"));
  return !publicKey.empty() && !certificate.empty();
}

// the sha-256 of the certificate of the server (what 'tls_fingerprint' pins)
std::string serverFingerprint(const Machines &m) {
  std::string fingerprint;
  std::string error;
  Tls::certificateFingerprint(pathJoin(m.srvHome, "id.crt"), fingerprint, error);
  return fingerprint;
}

std::string serverKeyHash(const Machines &m) {
  std::string hash;
  Tls::publicKeyHashOfPem(m.srvPub, hash);
  return hash;
}

// the temporary directory with the three machines and the config of the client
bool prepareMachines(Machines &m) {
  std::string tmp = prepareTestDir("test_bo_tls");
  m.cliHome = pathJoin(tmp, "cli_home");
  m.srvHome = pathJoin(tmp, "srv_home");
  m.otherHome = pathJoin(tmp, "other_home");
  m.workdir = pathJoin(tmp, "work");
  m.targetDir = pathJoin(tmp, "target");
  m.serverCwd = pathJoin(tmp, "server_cwd");
  makeDirs(m.targetDir);
  makeDirs(m.serverCwd);
  writeFile(pathJoin(m.workdir, "hello.txt"), "hello\n");
  bool ok = makeIdentity(m.cliHome, m.cliPub, m.cliCert);
  ok = makeIdentity(m.srvHome, m.srvPub, m.srvCert) && ok;
  ok = makeIdentity(m.otherHome, m.otherPub, m.otherPub) && ok; // the certificate is not needed here
  m.knownHosts = pathJoin(m.cliHome, "known_hosts");
  m.keysFile = pathJoin(m.serverCwd, "auth_keys");
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT);
  setEnvVar("BO_HOME", m.cliHome);
  return ok;
}

// starts the server of the machines with the given content of its keys file
bool startServer(const Machines &m, const std::string &keys, TestServer &server) {
  writeFile(m.keysFile, keys); // may be empty: then nobody may connect
  setEnvVar("BO_HOME", m.srvHome);
  std::string error;
  bool started = server.start(m.serverCwd, error);
  setEnvVar("BO_HOME", m.cliHome);
  return check(started, error.empty() ? "the server starts" : "the server starts: " + error);
}

RunResult client(const Machines &m, const std::vector<std::string> &args, const std::string &answer) {
  setEnvVar("BO_HOME", m.cliHome);
  return runBo(args, m.workdir, answer, 120);
}

// the sync works and the remote command too; answer is typed in (the question about the key
// of the server is answered with it)
void expectSynced(const Machines &m, const std::string &answer) {
  RunResult result = client(m, {"sync"}, answer);
  check(result.exitCode == 0 && listFiles(m.workdir) == listFiles(m.targetDir),
        "sync works (exit " + std::to_string(result.exitCode) + ")");
  check(contains(result.output, MARKER), "TLS: the certificate of the server is shown");
  result = client(m, {"remote", "run", "echo", "via", "tls"}, answer);
  check(result.exitCode == 0 && contains(result.output, "via tls\n"),
        "remote command works (exit " + std::to_string(result.exitCode) + ")");
  // a line longer than one TLS record (16 KB) has to arrive complete
  result = client(m, {"remote", "run", "head -c 20000 /dev/zero | tr '\\0' a"}, answer);
  check(result.exitCode == 0 && contains(result.output, std::string(20000, 'a')),
        "a long output line is not truncated (exit " + std::to_string(result.exitCode) + ")");
}

// the client refuses the server: nothing is synced
void expectRefused(const Machines &m, int expectedCode, const std::string &text) {
  RunResult result = client(m, {"sync"}, "");
  check(result.exitCode == expectedCode && contains(result.output, text),
        "the client refused the server (exit " + std::to_string(result.exitCode) + ")");
  check(listFiles(m.targetDir).empty(), "nothing was synced");
}

// the server refuses the key of the client: the client says so, shows its public key and
// where to add it
void expectKeyRefused(const Machines &m, const std::string &name) {
  RunResult result = client(m, {"sync"}, "");
  bool refused = result.exitCode == 12 && contains(result.output, REFUSED_KEY) &&
                 contains(result.output, "Add this public key to the keys file of the server") &&
                 contains(result.output, "-----BEGIN PUBLIC KEY-----") &&
                 contains(result.output, "Public key sha256: ");
  check(refused, name + ": the client is refused and shows its public key and where to add it (exit " +
                     std::to_string(result.exitCode) + ")");
}

// ---------------------------------------------------------------------
// the client without settings, and the server pinned by tls_fingerprint

void caseTrustOnQuestion(Machines &m) {
  std::cout << "--- the client without settings: the sync works, the server is trusted on the question ---\n";
  TestServer server;
  if (!startServer(m, m.cliPub, server)) {
    return;
  }
  expectSynced(m, "y\n"); // the first contact: the question about the key of the server
  RunResult result = client(m, {"sync"}, "");
  check(result.exitCode == 0 && !contains(result.output, "Trust this server"),
        "the server is in known_hosts now: it is not asked about again");
  std::string knownHosts = readOrEmpty(m.knownHosts);
  check(contains(knownHosts, "127.0.0.1:" + std::to_string(SERVER_PORT) + " " + serverKeyHash(m)),
        "known_hosts has the line '<host>:<port> <sha-256 of the key of the server>'");
}

void casePinnedFingerprint(Machines &m) {
  std::cout << "--- the server pinned by tls_fingerprint ---\n";
  removeFile(m.knownHosts);
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT, {{"tls_fingerprint", serverFingerprint(m)}});
  TestServer server;
  if (!startServer(m, m.cliPub, server)) {
    return;
  }
  expectSynced(m, ""); // pinned: there is no question to answer
  check(!exists(m.knownHosts), "a server pinned by tls_fingerprint is not asked about: known_hosts is not made");
}

void caseWrongFingerprint(Machines &m) {
  std::cout << "--- a wrong fingerprint in the config ---\n";
  removeFile(m.knownHosts);
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT, {{"tls_fingerprint", std::string(64, '0')}});
  TestServer server;
  if (!startServer(m, m.cliPub, server)) {
    return;
  }
  expectRefused(m, 12, "does not match");
}

// ---------------------------------------------------------------------
// a server that is not known yet: the question

void caseQuestion(Machines &m) {
  std::cout << "--- a server that is not in known_hosts ---\n";
  std::string address = "127.0.0.1:" + std::to_string(SERVER_PORT);
  std::string hash = serverKeyHash(m);
  TestServer server;
  if (!startServer(m, m.cliPub, server)) {
    return;
  }
  RunResult result = client(m, {"sync"}, "n\n");
  check(result.exitCode == 12 && contains(result.output, "not trusted") && contains(result.output, "Trust this server"),
        "an unknown server: 'n' — the client refuses");
  check(!exists(m.knownHosts), "an unknown server: 'n' — known_hosts is not made");
  result = client(m, {"sync"}, ""); // no answer: the standard input is closed (a script)
  bool hinted = result.exitCode == 12 && contains(result.output, "in a terminal once") &&
                contains(result.output, address + " " + hash);
  check(hinted, "an unknown server without an answer (a script): the client refuses and tells how to trust it");
  result = client(m, {"sync"}, "y\n");
  check(result.exitCode == 0 && contains(result.output, "Trust this server and add its key to known_hosts?") &&
            contains(result.output, "added to " + m.knownHosts),
        "an unknown server: 'y' — the client trusts it and goes on");
  check(contains(readOrEmpty(m.knownHosts), "\n" + address + " " + hash + "\n"),
        "'y' adds the line '<host>:<port> <sha-256 of the key>' to known_hosts");
  result = client(m, {"sync"}, "");
  bool quiet = result.exitCode == 0 && !contains(result.output, "Trust this server") &&
               contains(result.output, "(known_hosts)");
  check(quiet, "the trusted server is not asked about again");

  std::cout << "--- a known server with another key ---\n";
  std::string knownHosts = readOrEmpty(m.knownHosts);
  std::string line = address + " " + hash;
  size_t at = knownHosts.find(line);
  if (at != std::string::npos) {
    knownHosts.replace(at, line.size(), address + " " + std::string(64, '0'));
    writeFile(m.knownHosts, knownHosts);
  }
  result = client(m, {"sync"}, "y\n"); // would be trusted if the client asked
  bool changed =
      result.exitCode == 12 && contains(result.output, "has changed") && !contains(result.output, "Trust this server");
  check(changed, "a known server shows another key: the client refuses without a question");

  std::cout << "--- known_hosts with the key of the server as PEM ---\n";
  writeFile(m.knownHosts, m.srvPub);
  expectSynced(m, "");
  result = client(m, {"sync"}, "");
  check(contains(result.output, "(known_hosts)"), "a PEM key in known_hosts: the server is trusted on any address");
}

// ---------------------------------------------------------------------
// the keys file of the server

void caseKeysFile(Machines &m) {
  std::cout << "--- the keys file of the server ---\n";
  writeFile(m.knownHosts, m.srvPub); // the client trusts the server
  TestServer server;
  if (!startServer(m, m.cliPub, server)) {
    return;
  }
  expectSynced(m, "");
  writeFile(m.keysFile, m.otherPub);
  expectKeyRefused(m, "the key of another machine is in the keys file");
  writeFile(m.keysFile, "# the machine of Alice\n\n" + m.cliCert + "\n# a second key:\n" + m.otherPub);
  expectSynced(m, "");
  RunResult result = client(m, {"sync"}, "");
  check(result.exitCode == 0, "a certificate instead of the public key lets the machine in (exit " +
                                  std::to_string(result.exitCode) + ")");
  writeFile(m.keysFile, "");
  expectKeyRefused(m, "an empty keys file");
  removeFile(m.keysFile);
  expectKeyRefused(m, "a missing keys file");
  writeFile(m.keysFile, m.otherPub);
  writeFile(m.keysFile, m.otherPub + m.cliPub); // added while the server runs
  result = client(m, {"sync"}, "");
  check(result.exitCode == 0, "a key added to the keys file while the server runs lets the machine in at once (exit " +
                                  std::to_string(result.exitCode) + ")");
}

// ---------------------------------------------------------------------
// 'bo config pubkey'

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

void casePublicKey(Machines &m) {
  std::cout << "--- 'bo config pubkey' and the identities of the machines ---\n";
  std::string cwd = m.serverCwd;
  std::pair<std::string, std::string> cli = publicKey(m.cliHome, cwd);
  publicKey(m.srvHome, cwd);
  publicKey(m.otherHome, cwd);
  checkIdentities(m.cliHome, m.srvHome, m.otherHome, cli.first, cli.second);
  setEnvVar("BO_HOME", m.cliHome);
}

} // namespace

} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo security (TLS, the keys file, known_hosts) end-to-end test ===" << std::endl;
  unsetEnvVar("BO_REQUIRE_TLS");

  struct Case {
    const char *name;
    void (*run)(Machines &m);
  };
  std::vector<Case> cases = {
      {"the client without settings", caseTrustOnQuestion},
      {"the server pinned by tls_fingerprint", casePinnedFingerprint},
      {"a wrong fingerprint in the config", caseWrongFingerprint},
      {"a server that is not known yet", caseQuestion},
      {"the keys file of the server", caseKeysFile},
      {"'bo config pubkey'", casePublicKey},
  };
  for (const Case &item : cases) {
    Machines m;
    if (!prepareMachines(m)) {
      continue;
    }
    item.run(m);
  }
  TestServer noServer; // the output of the last server is not needed for the summary
  return finish(noServer);
}
