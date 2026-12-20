#pragma once

// The common part of the scenarios of the conformance test of the protocol (docs/PROTOCOL.md):
// the state shared by the scenarios, the cache snapshots and the declarations of the scenarios.
// The scenarios are in test_bo_protocol.cpp (the sessions of synchronization),
// test_bo_protocol_commands.cpp (the remote commands) and test_bo_protocol_tls.cpp (TLS, mTLS).

#include <map>
#include <string>
#include <vector>

#include "bo_test_utils.h"

namespace bo {
namespace test {

// ---------------------------------------------------------------------
// the state shared by the scenarios

struct ProtocolState {
  std::string testDir;           // the temporary directory of the test
  std::string targetDir;         // TARGET_DIR of the sessions
  std::string serverHome;        // BO_HOME set while the server runs (the server does not use it)
  std::string serverWorkDir;     // where the server was started
  std::string fingerprint;       // of the certificate of the server: set by testWelcomeAndParams
  bool serverIsWindows = false;  // set by detectWindowsServer
};

// ---------------------------------------------------------------------
// the cache snapshots

constexpr const char *ACTION_REQUEST = "ACTION_REQUEST\n";

// one entry of the snapshot: the lines "  name: value" of the mapping
using Entry = std::vector<std::pair<std::string, std::string>>;

// the value is written as given: "\"UPDATE\"" for a string, "1" for a number
std::string entry(const Entry &fields);

// required_sync: DELETE
std::string deleteEntry();

// an entry for a file with the content that must be updated (UPDATE, its md5 and size)
std::string updateEntry(const std::string &content);

// The YAML of the snapshot: path -> entry, sorted by the path like the client of bo sends it.
// escaped: the non-ascii letters of the paths as \uXXXX (a YAML writer is allowed to do so)
std::string snapshot(const std::map<std::string, std::string> &entries, bool escaped = false);

// Sends TARGET_DIR, the cache parameters, CACHE_SEND and the snapshot itself.
// Returns the replies to the five commands (the reply to the data is not read)
std::vector<std::string>
sendSnapshot(RawClient &client, const std::string &targetDir, const std::string &snapshotText,
             const std::string &md5 = "");

// the launch command of the server as the python list repr printed in its headers
std::string launchRepr(const std::vector<std::string> &commands, bool serverIsWindows);

// the file mode bits (false on windows, where they do not exist)
bool fileMode(const std::string &path, unsigned int &mode);

// a check with the line endings of a windows server normalized (CRLF -> LF)
void checkOutput(const std::string &reply, const std::string &expected, const std::string &message);

// ---------------------------------------------------------------------
// the scenarios (in the order of main())

// test_bo_protocol.cpp: the sessions of synchronization
void testWelcomeAndParams(ProtocolState &state);
void detectWindowsServer(ProtocolState &state);
void testSnapshotErrors(ProtocolState &state);
void testActions(ProtocolState &state);
void testSkippedFile(ProtocolState &state);
void testUnicodePaths(ProtocolState &state);
void testFileErrors(ProtocolState &state);

// test_bo_protocol_commands.cpp: the remote commands
void testUnknownCommand(ProtocolState &state);
void testCommandErrors(ProtocolState &state);
void testTooLongCommand(ProtocolState &state);
void testRemoteCommand(ProtocolState &state);
void testListFiles(ProtocolState &state);
void testFileMode(ProtocolState &state);
void testBackgroundCommand(ProtocolState &state);
void testProcesses(ProtocolState &state);
void testKillProcess(ProtocolState &state);
void testClientIgnore(ProtocolState &state);
void testSnapshotRefused(ProtocolState &state);
void testCorruptedUpload(ProtocolState &state);
void testCachedFiles(ProtocolState &state);
void testTwoClients(ProtocolState &state);
void testServerAlive(ProtocolState &state);

// test_bo_protocol_tls.cpp: the connection is TLS and the client has to be in the keys of the server
void testTls(ProtocolState &state);
void testClients(ProtocolState &state);

// test_bo_protocol_server.cpp: the settings of the server as the protocol sees them — every
// scenario starts a server of its own (on another port than the server of the test)
void testAccessDefaultSettings();
void testAccessPort();
void testAccessClientsDirs();
void testAccessClientsKey();
void testAccessServerKeys();
void testAccessAllowedDirs();
void testAccessRights();
void testAccessGracefulStop();
void testAccessKillProcess();

} // namespace test
} // namespace bo
