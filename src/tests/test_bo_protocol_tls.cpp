// The scenarios of the conformance test about TLS (see test_bo_protocol.cpp). The connection
// is TLS from its first byte and the client has to be one of the machines of the keys file
// of the server. Covered:
//   - nothing is said in the open: a plaintext client gets no welcome
//   - a client without a certificate: the handshake is refused
//   - a client with a key that is not in the keys file: FAILED with the reason, then closed
//   - the keys file is read on every connection: a key added or removed is in force at once;
//     an empty file and a missing file let nobody in

#include <iostream>

#include "bo_test_protocol.h"

namespace bo {
namespace test {

namespace {

// the identity of a machine that is not in the keys file (made by testTls)
std::string g_stranger;

} // namespace

void testTls(ProtocolState &state) {
  {
    // a client of the old protocol: it sends a command in the open and waits for the welcome
    std::string error;
    Socket plain = Socket::connect(SERVER_HOST, SERVER_PORT, 5, error);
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
  if (!Tls::ensureIdentity(g_stranger, error)) {
    check(false, "the identity of a stranger: " + error);
    return;
  }
  RawClient client(SERVER_PORT, g_stranger);
  std::string data;
  bool closed = client.tlsEstablished && client.readAll(data);
  check(
    client.tlsEstablished &&
        startsWith(client.welcome, "FAILED the public key of this client is not in the keys file of the server"),
    withGot("a client with a key that is not in the keys file: FAILED with the reason", client.welcome)
  );
  check(closed && data.empty(), "... then the connection is closed and nothing else is answered");
}

void testClients(ProtocolState &state) {
  std::string keysPath = pathJoin(state.serverWorkDir, "auth_keys");
  std::string keys;
  std::string strangerPub;
  if (!readFile(keysPath, keys) || !readFile(pathJoin(g_stranger, "id.pub"), strangerPub)) {
    check(false, "the keys file of the test server and the key of the stranger are read");
    return;
  }
  writeFile(keysPath, keys + "# the stranger\n" + strangerPub + "\n");
  {
    RawClient client(SERVER_PORT, g_stranger);
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "a key added to the keys file while the server runs lets the machine in at once");
  }
  writeFile(keysPath, keys);
  {
    RawClient client(SERVER_PORT, g_stranger);
    check(startsWith(client.welcome, "FAILED the public key of this client"),
          "a key removed from the keys file is refused at once");
  }
  writeFile(keysPath, "");
  {
    RawClient client;
    check(startsWith(client.welcome, "FAILED the public key of this client"), "an empty keys file: nobody may connect");
  }
  removeFile(keysPath);
  {
    RawClient client;
    check(startsWith(client.welcome, "FAILED the public key of this client"),
          "a missing keys file: nobody may connect");
  }
  writeFile(keysPath, keys);
  {
    RawClient client;
    check(client.tlsEstablished && startsWith(client.welcome, "Welcome to bo server"),
          "the keys file back: the machine is let in again");
  }
}

} // namespace test
} // namespace bo
