// The scenarios of the conformance test with TLS (see test_bo_protocol.cpp):
//   - TLS: the fingerprint announced in the welcome, STARTTLS, the session inside TLS
//   - MTLS: with authorized_keys every connection has to show a certificate of one of its keys
//     (the identities of the clients are made with Tls::ensureIdentity)

#include <iostream>

#include "bo_test_protocol.h"

namespace bo {
namespace test {

namespace {

// STARTTLS on the raw client and the TLS handshake with the identity ("" for none).
// Returns false when the handshake failed (the server refused the client): the client does
// not talk any more then, its answers are ""
bool startTls(RawClient &client, const std::string &certPath, const std::string &keyPath) {
  if (client.cmd("STARTTLS") != "OK") {
    return false; // the connection stays plain: the caller sees the answer of the server
  }
  std::string error;
  TlsContext context = TlsContext::createClient(certPath, keyPath, error);
  if (!context.isValid() || !client.socket().startTls(context, false, error)) {
    client.close();
    return false;
  }
  return true;
}

// a client with an authorized key works inside TLS; with another key it is refused
void testMtlsWithCertificate(ProtocolState &state, const Identity &identity, bool authorized) {
  RawClient client;
  startTls(client, identity.certPath, identity.keyPath);
  std::string first = client.cmd("TARGET_DIR", state.targetDir);
  if (!authorized) {
    std::string data;
    bool closed = client.readAll(data);
    bool refused = startsWith(first, "FAILED") && closed && data.empty();
    check(refused, refused ? "MTLS: a client whose key is not in authorized_keys is refused"
                           : withGot("MTLS: a client whose key is not in authorized_keys is refused", first));
    return;
  }
  checkStartsWith(first, "ACCEPTED", "MTLS: a client with an authorized key works inside TLS");
  sendSnapshot(client, state.targetDir, snapshot({{"secret.txt", updateEntry("mtls")}}));
  checkReply(client.recv(), "ACCEPTED", "MTLS: the snapshot is accepted inside TLS");
  client.send(ACTION_REQUEST);
  client.recv();
  client.send("mtls");
  checkReply(client.recv(), "ACCEPTED", "MTLS: the file is accepted inside TLS");
  client.send(ACTION_REQUEST);
  checkReply(client.recv(), "ACTIONS_COMPLETED", "MTLS: the sync completes inside TLS");
}

// a client without a certificate is refused
void testMtlsWithoutCertificate(ProtocolState &state) {
  RawClient client;
  bool announced = false;
  for (const std::string &line : split(client.welcome, '\n')) {
    announced = announced || line == "MTLS";
  }
  check(announced, "MTLS is announced in the welcome when authorized_keys exists");
  bool handshakeOk = startTls(client, "", "");
  std::string reply = handshakeOk ? client.cmd("TARGET_DIR", state.targetDir) : "";
  bool refused = !startsWith(reply, "ACCEPTED");
  check(refused, "MTLS: a client without a certificate is refused");
}

} // namespace

// ---------------------------------------------------------------------
// STARTTLS

void testStartTls(ProtocolState &state) {
  if (state.fingerprint.empty()) {
    std::cout << "SKIP: the server does not offer TLS" << std::endl;
    return;
  }
  RawClient client;
  bool accepted = startsWith(client.cmd("TARGET_DIR", state.targetDir), "ACCEPTED");
  check(accepted, "TLS: a plain command before STARTTLS");
  checkReply(client.cmd("STARTTLS"), "OK", "TLS: STARTTLS answered with OK");
  std::string error;
  TlsContext context = TlsContext::createClient("", "", error);
  if (!context.isValid() || !client.socket().startTls(context, false, error)) {
    check(false, "TLS: the handshake failed: " + error);
    return;
  }
  std::string got;
  client.socket().peerFingerprint(got);
  check(got == state.fingerprint, "TLS: the certificate matches the announced fingerprint (got " + got + ")");
  sendSnapshot(client, state.targetDir, snapshot({{"secret.txt", updateEntry("via tls")}}));
  checkReply(client.recv(), "ACCEPTED", "TLS: the snapshot is accepted inside TLS");
  client.send(ACTION_REQUEST);
  checkReply(client.recv(), "ACTION_SEND_ME_FILE secret.txt", "TLS: the file is requested inside TLS");
  client.send("via tls");
  checkReply(client.recv(), "ACCEPTED", "TLS: the file is accepted inside TLS");
  client.send(ACTION_REQUEST);
  checkReply(client.recv(), "ACTIONS_COMPLETED", "TLS: the sync completes inside TLS");
  std::string secretFile = pathJoin(state.targetDir, "secret.txt");
  std::string content;
  check(readFile(secretFile, content) && content == "via tls", "TLS: the file content is intact");
  std::string reply = client.cmd("STARTTLS");
  std::string data;
  bool closed = client.readAll(data);
  check(reply == "FAILED" && closed && data.empty(),
        "TLS: a second STARTTLS is rejected and the connection is closed (got " + repr(reply) + ")");
}

// ---------------------------------------------------------------------
// MTLS

// Must be the last scenario: it switches the server to client certificates
void testMtls(ProtocolState &state) {
  std::string knownDir = pathJoin(pathJoin(state.testDir, "mtls"), "known-client");
  std::string unknownDir = pathJoin(pathJoin(state.testDir, "mtls"), "unknown-client");
  makeDirs(knownDir);
  makeDirs(unknownDir);
  std::string error;
  if (!Tls::ensureIdentity(knownDir, error) || !Tls::ensureIdentity(unknownDir, error)) {
    std::cout << "SKIP: the TLS libraries are needed for the identities of the clients: " << error << std::endl;
    return;
  }
  Identity known = Identity::inDirectory(knownDir);
  Identity unknown = Identity::inDirectory(unknownDir);
  std::string publicKey;
  if (!readFile(known.pubPath, publicKey)) {
    check(false, "MTLS: the public key of the client identity could not be read");
    return;
  }
  std::string authorizedKeys = pathJoin(state.serverHome, "authorized_keys");
  writeFile(authorizedKeys, "# a raw client of the test\n" + publicKey);
  testMtlsWithoutCertificate(state);
  testMtlsWithCertificate(state, known, true);
  testMtlsWithCertificate(state, unknown, false);
  removeFile(authorizedKeys);
}

} // namespace test
} // namespace bo
