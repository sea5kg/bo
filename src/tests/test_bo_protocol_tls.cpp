// The scenarios of the conformance test about TLS (see test_bo_protocol.cpp). The connection
// is TLS from its first byte and the client has to be one of the machines of the keys of the server
// of the server. Covered:
//   - nothing is said in the open: a plaintext client gets no welcome
//   - a client without a certificate: the handshake is refused
//   - a client with a key that is not in the keys of the server: FAILED with the reason, then closed
//   - the keys are read on every connection: a key added or removed is in force at once;
//     an empty file and a missing file let nobody in

#include <iostream>

#include "bo/crypto/bo_keys.h"
#include "bo_test_protocol.h"

namespace bo {
namespace test {

namespace {

// the identity of a machine that is not in the keys of the server (made by testTls)
std::string g_stranger;

// The keys of the server: the keys of every file of the directory; setKeys makes the
// directory with one file ("" — an empty directory)
std::string allKeys(const std::string &dir) {
  std::string keys;
  for (const std::string &name : listDir(dir)) {
    std::string content;
    if (readFile(pathJoin(dir, name), content)) {
      keys += content;
    }
  }
  return keys;
}

void setKeys(const std::string &dir, const std::string &keys) {
  removeRecursively(dir);
  makeDirs(dir);
  if (!keys.empty()) {
    writeFile(pathJoin(dir, "key.pub"), keys);
  }
}

} // namespace

void testTls(ProtocolState &state) {
  {
    // a client of the old protocol: it sends a command in the open and waits for the welcome
    std::string error;
    Socket plain = Socket::connect(SERVER_HOST, SERVER_PORT, 5, error);
    // a welcome would come at once; the server closes the connection only at its timeout of the
    // handshake (10 seconds), and that is not what is checked here — so a second is enough
    plain.setTimeouts(1);
    plain.sendAll("TARGET_DIR /tmp\n");
    std::string answer;
    int r = plain.recv(answer, 256);
    plain.close();
    check(r <= 0 || !startsWith(answer, "Welcome to bo server"),
          "nothing is said in the open: a plaintext client gets no welcome");
  }
  {
    // with TLS 1.3 the client does not notice the refusal in its handshake: it sees it when
    // the server sends nothing (the handshake fails on the side of the server)
    RawClient client(SERVER_PORT, NO_CERTIFICATE);
    check(!startsWith(client.welcome, "Welcome to bo server"),
          "a client without a certificate: the server refuses it, there is no welcome");
  }
  g_stranger = pathJoin(state.testDir, "stranger");
  std::string error;
  makeDirs(g_stranger);
  crypto::X25519KeyPair ownKey;
  if (!Tls::ensureIdentity(g_stranger, error) ||
      !crypto::ensureKeyPair(crypto::clientKeyFiles(g_stranger), ownKey, error)) {
    check(false, "the identity of a stranger: " + error);
    return;
  }
  RawClient client(SERVER_PORT, g_stranger);
  std::string data;
  bool closed = client.tlsEstablished && client.readAll(data);
  check(
    client.tlsEstablished &&
        startsWith(client.welcome, "FAILED the public key of this client is not in the keys file of the server"),
    withGot("a client with a key that is not in the keys of the server: FAILED with the reason", client.welcome)
  );
  check(closed && data.empty(), "... then the connection is closed and nothing else is answered");
}

void testClients(ProtocolState &state) {
  std::string keysDir = pathJoin(state.serverWorkDir, "clients");
  std::string keys = allKeys(keysDir);
  std::string strangerPub;
  std::string ownKey;
  if (keys.empty() || !readFile(pathJoin(g_stranger, "id.pub"), strangerPub) ||
      !readFile(crypto::clientKeyFiles(g_stranger).pubPath, ownKey)) {
    check(false, "the keys of the test server and the key of the stranger are read");
    return;
  }
  writeFile(pathJoin(keysDir, "stranger.pub"), strangerPub + ownKey); // both keys of the stranger
  {
    RawClient client(SERVER_PORT, g_stranger);
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "a key file added to the clients directory while the server runs lets the machine in at once");
  }
  removeFile(pathJoin(keysDir, "stranger.pub"));
  {
    RawClient client(SERVER_PORT, g_stranger);
    check(startsWith(client.welcome, "FAILED the public key of this client"),
          "a key file removed from the clients directory: refused at once");
  }
  setKeys(keysDir, "");
  {
    RawClient client;
    check(startsWith(client.welcome, "FAILED the public key of this client"),
          "an empty clients directory: nobody may connect");
  }
  removeRecursively(keysDir);
  {
    RawClient client;
    check(startsWith(client.welcome, "FAILED the public key of this client"),
          "a missing clients directory: nobody may connect");
  }
  setKeys(keysDir, keys);
  {
    RawClient client;
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "the keys back: the machine is let in again");
  }
}

} // namespace test
} // namespace bo
