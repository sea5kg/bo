// End-to-end tests of the security of bo, for any client/server (BO_TEST_CLIENT /
// BO_TEST_SERVER). The connection is TLS from its first byte, the server only accepts the
// machines whose public keys are in its clients directories, and the client trusts a server by
// tls_fingerprint in the config or by known_hosts (the question "trust this server?" like in
// ssh). Covered:
//   - the sync and the remote commands work inside TLS; a line longer than one TLS record
//     arrives complete
//   - the server pinned by tls_fingerprint: no question is asked; a wrong fingerprint: the
//     client refuses the server, nothing is synced
//   - a server that is not known yet: the question — 'y' adds its key to known_hosts, 'n' or
//     no answer (a script) refuses the session; a known server with another key is refused
//     without a question
//   - the keys of the machines: a machine with another key, an empty directory and a missing
//     one are refused — the client shows its public key and where to add it; a certificate
//     works instead of the key; a key added while the server runs is accepted at once
//   - 'bo config pubkey': the files of the identity, the mode of the private key, the hash
//     of the key as openssl computes it
//
// The exit code is 0 when every check passed.

#include <cctype>
#include <cstring>
#include <filesystem>
#include <iostream>

#include "bo/crypto/bo_keys.h"
#include "bo/utils/bo_yaml.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {

namespace fs = std::filesystem;

namespace {

// printed by the client after the handshake: with TLS and with the own crypto alike
const std::string MARKER = "the server public key sha256 ";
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
  auto proc = process::create();
  std::string error;
  if (!proc->start_with_stdin(command, "", stdinText, error)) {
    result.exitCode = -2;
    result.output = error;
    return result;
  }
  std::string line;
  while (proc->read_line(line)) {
    result.output += line; // the lines keep their '\n': binary output stays as it is
  }
  result.exitCode = proc->wait();
  return result;
}

// Three "machines": the client (its BO_HOME), the server (its config directory with the
// settings, the keys of the server and its identity — the server has no BO_HOME) and another one;
// and the config of the client
struct Machines {
  std::string workdir;
  std::string targetDir;
  std::string serverCwd;
  std::string cliHome;
  std::string otherHome;
  std::string cliPub;
  std::string srvPub;
  std::string otherPub;
  std::string cliX25519; // the public keys of X25519 for the own crypto ("" with TLS)
  std::string srvX25519;
  std::string otherX25519;
  std::string cliCert;
  std::string srvCert;
  std::string knownHosts; // of the client
  std::string clientsDir; // of the server: one file per key
};

std::string readOrEmpty(const std::string &path) {
  std::string content;
  readFile(path, content);
  return content;
}

// the files of the keys of a machine in the directory: <prefix>key, <prefix>crt, <prefix>pub —
// "id." for a client, "server." for the server
std::vector<std::string> keyFiles(const std::string &dir, const std::string &prefix) {
  return {pathJoin(dir, prefix + "key"), pathJoin(dir, prefix + "crt"), pathJoin(dir, prefix + "pub")};
}

// keys made in the directory (with the TLS library of the test): the public key and the
// certificate as PEM, "" when the keys could not be made
bool makeKeys(const std::string &dir, const std::string &prefix, std::string &publicKey, std::string &certificate) {
  std::string error;
  std::vector<std::string> files = keyFiles(dir, prefix);
  if (!makeDirs(dir) || !Tls::ensureKeyFiles(files[0], files[1], files[2], error)) {
    check(false, "the keys " + prefix + "* in " + dir + ": " + error);
    return false;
  }
  publicKey = readOrEmpty(files[2]);
  certificate = readOrEmpty(files[1]);
  return !publicKey.empty() && !certificate.empty();
}

// an identity made in the directory (id.key, id.crt, id.pub)
bool makeIdentity(const std::string &dir, std::string &publicKey, std::string &certificate) {
  return makeKeys(dir, "id.", publicKey, certificate);
}

// The keys of X25519 of the three machines, for the own crypto of bo: made when there are
// none, next to the keys of openssl
bool makeOwnKeys(Machines &m) {
  crypto::X25519KeyPair pair;
  std::string error;
  auto one = [&error, &pair](const std::string &dir, const std::string &stem, std::string &block) {
    crypto::X25519KeyFiles files = {pathJoin(dir, stem + "-x25519.key"), pathJoin(dir, stem + "-x25519.pub")};
    return crypto::ensureKeyPair(files, pair, error) && readFile(files.pubPath, block);
  };
  return one(m.cliHome, "id", m.cliX25519) && one(m.serverCwd, "server", m.srvX25519) &&
         one(m.otherHome, "id", m.otherX25519);
}

// the fingerprint of the one key of X25519 in a block
std::string fingerprintOfBlock(const std::string &block) {
  std::vector<std::array<uint8_t, 32>> keys = crypto::publicKeysInText(block);
  return keys.empty() ? "" : crypto::fingerprintOf(keys[0]);
}

// What 'tls_fingerprint' pins: the sha-256 of the certificate of the server with TLS, the
// fingerprint of its key of X25519 with the own crypto
std::string serverFingerprint(const Machines &m) {
  if (testsUseOwnCrypto()) {
    return fingerprintOfBlock(m.srvX25519);
  }
  std::string fingerprint;
  std::string error;
  Tls::certificateFingerprint(pathJoin(m.serverCwd, "server.crt"), fingerprint, error);
  return fingerprint;
}

// the hash of the public key of the server: what known_hosts keeps
std::string serverKeyHash(const Machines &m) {
  if (testsUseOwnCrypto()) {
    return fingerprintOfBlock(m.srvX25519);
  }
  std::string hash;
  Tls::publicKeyHashOfPem(m.srvPub, hash);
  return hash;
}

// The key of the server as a file of known_hosts can hold it: its PEM block with TLS, its
// block of X25519 with the own crypto
std::string serverKeyBlock(const Machines &m) {
  return testsUseOwnCrypto() ? m.srvX25519 : m.srvPub;
}

// The keys for the clients directory of the server: the PEM blocks given, and with the own
// crypto the blocks of X25519 of the same machines next to them
std::string keysFor(const Machines &m, const std::string &pem) {
  std::string keys = pem;
  if (testsUseOwnCrypto()) {
    if (pem.find(m.cliPub) != std::string::npos) {
      keys += m.cliX25519;
    }
    if (pem.find(m.otherPub) != std::string::npos) {
      keys += m.otherX25519;
    }
  }
  return keys;
}

// the temporary directory with the three machines and the config of the client
bool prepareMachines(Machines &m) {
  std::string tmp = prepareTestDir("test_bo_tls");
  m.cliHome = pathJoin(tmp, "cli_home");
  m.otherHome = pathJoin(tmp, "other_home");
  m.workdir = pathJoin(tmp, "work");
  m.targetDir = pathJoin(tmp, "target");
  m.serverCwd = pathJoin(tmp, "server_cwd");
  makeDirs(m.targetDir);
  makeDirs(m.serverCwd);
  writeFile(pathJoin(m.workdir, "hello.txt"), "hello\n");
  bool ok = makeIdentity(m.cliHome, m.cliPub, m.cliCert);
  ok = makeKeys(m.serverCwd, "server.", m.srvPub, m.srvCert) && ok; // the server finds it there and keeps it
  ok = makeIdentity(m.otherHome, m.otherPub, m.otherPub) && ok; // the certificate is not needed here
  if (testsUseOwnCrypto()) {
    ok = makeOwnKeys(m) && ok;
  }
  m.knownHosts = pathJoin(m.cliHome, "known_hosts");
  m.clientsDir = pathJoin(m.serverCwd, "clients");
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT);
  setEnvVar("BO_HOME", m.cliHome);
  return ok;
}

// starts the server of the machines with the given keys
// The keys of the server: one file with the given keys (several PEM blocks); "" — an empty
// directory, then nobody may connect
void setKeys(const Machines &m, const std::string &keys) {
  removeRecursively(m.clientsDir);
  makeDirs(m.clientsDir);
  if (!keys.empty()) {
    writeFile(pathJoin(m.clientsDir, "key.pub"), keysFor(m, keys));
  }
}

bool startServer(const Machines &m, const std::string &keys, TestServer &server) {
  setKeys(m, keys); // may be empty: then nobody may connect
  setEnvVar("BO_HOME", m.cliHome);
  std::string error;
  bool started = server.start(m.serverCwd, error);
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
                 contains(result.output, "Save it as a file in a directory listed under 'clients'") &&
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

// 'tls_impl' of the config of the client: openssl is the default and works; the own crypto
// against a server of openssl does not — the two do not understand each other. The own
// crypto on both sides is in the python scenarios (tests/scenarios/test_self_crypto.py)
void caseImplSetting(Machines &m) {
  std::cout << "--- 'tls_impl' of the config of the client ---\n";
  removeFile(m.knownHosts);
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT,
                  {{"tls_fingerprint", serverFingerprint(m)}, {"tls_impl", "openssl"}});
  TestServer server;
  if (!startServer(m, m.cliPub, server)) {
    return;
  }
  // the implementation of the server named in the config: the sync works; the other one: the
  // handshake fails at once and the client says what to look at (what is said first depends
  // on the other implementation: an alert of TLS that is not of this protocol, or just the
  // end of the connection — the hint about tls_impl is there in both cases)
  const bool own = testsUseOwnCrypto();
  const char *same = own ? "self-crypto" : "openssl";
  const char *other = own ? "openssl" : "self-crypto";
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT,
                  {{"tls_fingerprint", serverFingerprint(m)}, {"tls_impl", same}});
  RunResult result = client(m, {"sync"}, "");
  bool works = result.exitCode == 0 && listFiles(m.workdir) == listFiles(m.targetDir) &&
               contains(result.output, std::string("TLS (") + same + "): ");
  check(works, withGot(std::string("tls_impl: ") + same + " — the sync works as without the key", result.output));
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT, {{"tls_impl", other}});
  result = client(m, {"sync"}, "");
  check(result.exitCode == 12 && contains(result.output, "tls_impl of this server in config.yml has to be the one") &&
            !exists(m.knownHosts) && listFiles(m.targetDir) == listFiles(m.workdir),
        withGot(std::string("tls_impl: ") + other + " against a server of " + same +
                    ": the handshake fails at once, the client says what to look at (tls_impl), exit code 12",
                result.output));
  writeTestConfig(m.workdir, m.targetDir, m.cliHome, SERVER_PORT, {{"tls_impl", "self"}});
  result = client(m, {"sync"}, "");
  check(result.exitCode == 2 && contains(result.output, "'tls_impl' of the server 'base'") &&
            contains(result.output, "openssl or self-crypto (got 'self')"),
        "tls_impl with another value: the config error names it, exit code 2");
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
  writeFile(m.knownHosts, serverKeyBlock(m));
  expectSynced(m, "");
  result = client(m, {"sync"}, "");
  check(contains(result.output, "(known_hosts)"), "a PEM key in known_hosts: the server is trusted on any address");
}

// ---------------------------------------------------------------------
// the keys of the machines

void caseKeysFile(Machines &m) {
  std::cout << "--- the keys of the machines ---\n";
  writeFile(m.knownHosts, serverKeyBlock(m)); // the client trusts the server
  TestServer server;
  if (!startServer(m, m.cliPub, server)) {
    return;
  }
  expectSynced(m, "");
  setKeys(m, m.otherPub);
  expectKeyRefused(m, "the key of another machine is in the keys");
  // a certificate instead of the public key lets the machine in (TLS); with the own crypto
  // there are no certificates: the key in a file with comments does
  setKeys(m, "# the machine of Alice\n\n" + (testsUseOwnCrypto() ? m.cliPub : m.cliCert) + "\n# a second key:\n" +
              m.otherPub);
  expectSynced(m, "");
  RunResult result = client(m, {"sync"}, "");
  std::string letIn = testsUseOwnCrypto() ? "the key of the machine in a file with comments and another key lets it in"
                                          : "a certificate instead of the public key lets the machine in";
  check(result.exitCode == 0, letIn + " (exit " + std::to_string(result.exitCode) + ")");
  setKeys(m, ""); // one file per machine: only the other one
  writeFile(pathJoin(m.clientsDir, "other.pub"), m.otherPub);
  expectKeyRefused(m, "a file of another machine in the clients directory");
  writeFile(pathJoin(m.clientsDir, "this-machine.pub"), keysFor(m, m.cliPub)); // added while the server runs
  result = client(m, {"sync"}, "");
  check(result.exitCode == 0, "a file with the key of the machine added to the clients directory while the server "
                              "runs lets it in at once (exit " + std::to_string(result.exitCode) + ")");
  setKeys(m, "");
  expectKeyRefused(m, "an empty clients directory");
  removeRecursively(m.clientsDir);
  expectKeyRefused(m, "a missing clients directory");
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
    const std::string &cliHome, const std::string &otherHome, const std::string &serverDir, const std::string &cliPub,
    const std::string &cliHash
) {
  const std::vector<std::pair<std::string, std::string>> machines = {
      {cliHome, "id."}, {otherHome, "id."}, {serverDir, "server."}};
  const bool own = testsUseOwnCrypto();
  for (const auto &machine : machines) {
    std::string stem = machine.second.substr(0, machine.second.size() - 1); // "id", "server"
    std::vector<std::string> found;
    for (const std::string &name : listDir(machine.first)) {
      // with the own crypto the pair of X25519 is there too: <stem>-x25519.key and .pub
      if (startsWith(name, stem) && (own || name.find("-x25519") == std::string::npos)) {
        found.push_back(name);
      }
    }
    std::vector<std::string> expected = {machine.second + "crt", machine.second + "key", machine.second + "pub"};
    if (own) {
      expected.insert(expected.begin(), {stem + "-x25519.key", stem + "-x25519.pub"});
    }
    check(found == expected,
          "the keys of " + baseName(machine.first) + " are " + (own ? "the pair of X25519, " : "") +
              machine.second + "key, " + machine.second + "crt and " + machine.second + "pub");
    unsigned int keyMode = 0;
    check(fileMode(pathJoin(machine.first, machine.second + "key"), keyMode) && keyMode == 0600,
          "the private key of " + baseName(machine.first) + " is readable by the owner only (mode " +
              octal(keyMode) + ")");
  }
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
  std::string cwd = m.otherHome;
  std::pair<std::string, std::string> cli = publicKey(m.cliHome, cwd);
  publicKey(m.otherHome, cwd);
  // the keys of the server are in its config directory, next to its settings
  // ('bo server init' makes the settings there and keeps the keys)
  RunResult init = runBo({"server", "init", "--config-dir", m.serverCwd}, m.otherHome);
  checkIdentities(m.cliHome, m.otherHome, m.serverCwd, cli.first, cli.second);
  check(init.exitCode == 0 && isFile(pathJoin(m.serverCwd, "bo-server.yml")) && isDir(m.clientsDir),
        "the config directory of the server: its settings and the clients directory, the keys are kept");
  setEnvVar("BO_HOME", m.cliHome);
}

} // namespace

} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo security (TLS, the keys of the machines, known_hosts) end-to-end test ===" << std::endl;

  struct Case {
    const char *name;
    void (*run)(Machines &m);
  };
  std::vector<Case> cases = {
      {"the client without settings", caseTrustOnQuestion},
      {"the server pinned by tls_fingerprint", casePinnedFingerprint},
      {"a wrong fingerprint in the config", caseWrongFingerprint},
      {"'tls_impl' of the config of the client", caseImplSetting},
      {"a server that is not known yet", caseQuestion},
      {"the keys of the machines", caseKeysFile},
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
