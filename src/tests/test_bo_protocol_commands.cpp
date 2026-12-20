// The scenarios of the conformance test with remote commands (see test_bo_protocol.cpp):
//   - an unknown command gets the exact reply and closes the connection
//   - wrong order of commands, garbage in the parameters, errors around RUN_COMMAND
//   - a command line longer than the limit closes the connection
//   - the full exchange of a remote command and its exit code
//   - two clients at the same time do not interfere; the server keeps working after all
//     the error cases
//   - the list of the files: LIST_FILES and LIST_FILES_MD5, the errors around them
//   - the rights of a file: 'mode' of a snapshot entry
//   - the cache of the files of the server: LIST_CACHED_FILES (the disk compared by the time of
//     modification) and GET_FILE (the file from the server to the client)
//   - a snapshot the server can not use: FAILED, and the connection is closed
//   - a corrupted upload: a server of the test answers WRONG_MD5 to the real client, and the
//     real server is not touched by it

#include <algorithm>
#include <cstring>
#include <iostream>
#include <thread>

#include "bo/bo_tls.h"
#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"
#include "bo_global.h"
#include "bo_test_protocol.h"

namespace bo {
namespace test {

namespace {

constexpr int SCRIPTED_PORT = 4320; // the scripted server of the test listens here

} // namespace

// ---------------------------------------------------------------------
// an unknown command

void testUnknownCommand(ProtocolState &state) {
  (void)state;
  RawClient client;
  client.cmd("TARGET_DIR", smallTargetDir());
  checkReply(client.cmd("FOO", "bar"), "\n 'FOO' unknown command\n\n", "unknown command reply");
  checkClosed(client, "unknown command: the connection is closed");
}

// ---------------------------------------------------------------------
// the errors around the commands

void testCommandErrors(ProtocolState &state) {
  const std::string &target = state.targetDir;
  {
    RawClient client;
    client.send("CACHE_SEND 1\n");
    std::string data;
    client.readAll(data);
    checkReply(data, "ACCEPTEDFAILED", "CACHE_SEND without the cache parameters: ACCEPTED, FAILED");
  }
  for (const std::string &name : {"CACHE_SIZE", "SEND_BUFFER_SIZE"}) {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    std::string reply = client.cmd(name, "abc");
    std::string data;
    bool closed = client.readAll(data);
    bool refused = reply == "FAILED" && closed && data.empty();
    check(refused, refused ? name + " with garbage: FAILED and close"
                           : name + " with garbage: FAILED and close (got " + repr(reply) + ", " + repr(data) + ")");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkReply(client.cmd("RUN_COMMAND", "not json"), "FAILED", "invalid JSON: FAILED");
    checkClosed(client, "invalid JSON: the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("SUB_DIR");
    checkReply(client.cmd("RUN_COMMAND", "[\"echo hi\"]"), "ACCEPTED ['echo hi']", "RUN_COMMAND echo");
    checkReply(client.cmd("ACTION_REQUEST"), "FAILED", "not OUTPUT_REQUEST after RUN_COMMAND: FAILED");
    checkClosed(client, "not OUTPUT_REQUEST after RUN_COMMAND: closed");
  }
  for (const std::string &value : {"\"echo hi\"", "[]", "[1]"}) {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("RUN_COMMAND", value);
    checkReply(client.cmd("OUTPUT_REQUEST"), "OUTPUT_FAILED command must be a non-empty array of strings",
               "RUN_COMMAND " + value + ": OUTPUT_FAILED");
    checkClosed(client, "RUN_COMMAND " + value + ": the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("SUB_DIR", "..");
    client.cmd("RUN_COMMAND", "[\"echo hi\"]");
    std::string reply = client.cmd("OUTPUT_REQUEST");
    checkStartsWith(reply, "OUTPUT_FAILED Path must be relative", "SUB_DIR '..'");
    checkClosed(client, "SUB_DIR with '..': the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("SUB_DIR", "no-such-dir");
    client.cmd("RUN_COMMAND", "[\"echo hi\"]");
    std::string missing = pathJoin(target, "no-such-dir");
    checkReply(client.cmd("OUTPUT_REQUEST"), "OUTPUT_FAILED " + missing + " - not found directory",
               "SUB_DIR with a missing dir: OUTPUT_FAILED");
    checkClosed(client, "SUB_DIR with a missing dir: the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    std::string reply = client.cmd("RUN_COMMAND", "[\"" + std::string(500, 'a') + "\"]");
    check(reply.size() == std::string("ACCEPTED ").size() + 200, "the echo of RUN_COMMAND is cut to 200 chars");
  }
}

// ---------------------------------------------------------------------
// a command line longer than the limit

void testTooLongCommand(ProtocolState &state) {
  RawClient client;
  client.cmd("TARGET_DIR", state.targetDir);
  // may fail: the server may close the connection while the client is still sending
  client.send("RUN_COMMAND [" + std::string(2 * 1024 * 1024, 'a') + "]\n");
  std::string data;
  bool closed = client.readAll(data);
  bool refused = closed && (data.empty() || endsWith(data, "FAILED"));
  check(refused, refused ? "command longer than 1 MB: the connection is closed"
                         : withGot("command longer than 1 MB: the connection is closed", data));
}

// ---------------------------------------------------------------------
// the full exchange of a remote command

void testRemoteCommand(ProtocolState &state) {
  const std::string &target = state.targetDir;
#if defined(__linux__)
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("SUB_DIR");
    client.cmd("RUN_COMMAND", "[\"echo hi\"]");
    std::string launch = launchRepr({"echo hi"}, state.serverIsWindows);
    std::vector<std::string> expected = {
        "OUTPUT >>>> Directory: " + target + "\n", // the lines of the server itself: always LF
        "OUTPUT >>>> Command: " + launch + "\n",
        "OUTPUT >>>> Output: " + launch + "\n",
        "OUTPUT hi\n", // the line of the command (CRLF on windows, normalized by checkOutput)
        "OUTPUT_FINISHED 0",
    };
    for (size_t index = 0; index < expected.size(); index++) {
      checkOutput(client.cmd("OUTPUT_REQUEST"), expected[index], "remote command: message " + std::to_string(index));
    }
    client.setTimeout(1);
    std::string data;
    bool closed = client.readAll(data);
    check(!closed, "remote command: the server waits for the client");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("RUN_COMMAND", "[\"exit 3\"]");
    std::vector<std::string> replies = client.readOutput();
    std::string last = replies.empty() ? "" : replies.back();
    checkReply(last, "OUTPUT_FINISHED 3", "exit code of the command");
  }
#else
  (void)target;
  std::cout << "SKIP: the launch command is linux specific" << std::endl;
#endif
}

// ---------------------------------------------------------------------
// a command in the background: RUN_COMMAND_NOWAIT

// the path with '/' as the separator (the server answers with '\' on windows)
std::string withSlashes(std::string path) {
  std::replace(path.begin(), path.end(), '\\', '/');
  return path;
}

void testBackgroundCommand(ProtocolState &state) {
  const std::string &target = state.targetDir;
  {
    RawClient client;
    client.cmd("RUN_COMMAND_NOWAIT", "[\"echo hi\"]");
    std::string data;
    bool closed = client.readAll(data);
    check(closed && !startsWith(data, "ACCEPTED"),
          "RUN_COMMAND_NOWAIT without TARGET_DIR: not started, the connection is closed");
  }
  for (const std::string &value : {"not json", "\"echo hi\"", "[]", "[1]"}) {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkReply(
        client.cmd("RUN_COMMAND_NOWAIT", value), "FAILED RUN_COMMAND_NOWAIT must be a non-empty array of strings",
        "RUN_COMMAND_NOWAIT " + value + ": FAILED"
    );
    checkClosed(client, "RUN_COMMAND_NOWAIT " + value + ": the connection is closed");
  }
  {
    // the file named by the client, relative to the directory of the command
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkReply(client.cmd("NOWAIT_OUTPUT", "bg/output.log"), "ACCEPTED bg/output.log", "NOWAIT_OUTPUT");
    std::string reply = client.cmd("RUN_COMMAND_NOWAIT", "[\"echo hi\"]");
    std::string log = pathJoin(target, "bg/output.log");
    // the path in the answer is the one of the system of the server: '\' on windows
    bool ok = startsWith(reply, "ACCEPTED ") && endsWith(withSlashes(reply), "/bg/output.log");
    std::string content;
    for (int i = 0; i < 50 && !contains(content, "hi"); i++) {
      sleepSeconds(0.1);
      readFile(log, content);
    }
    check(ok && trim(content) == "hi",
          withGot("RUN_COMMAND_NOWAIT: the answer is the pid and the log, the output comes there", reply + " / " +
                                                                                                        content));
    reply = client.cmd("RUN_COMMAND_NOWAIT", "[\"echo hi\"]");
    check(startsWith(reply, "ACCEPTED ") && endsWith(withSlashes(reply), "/bg/output.log"),
          withGot("RUN_COMMAND_NOWAIT once more in the same connection: the file of NOWAIT_OUTPUT is used again",
                  reply));
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    std::string reply = client.cmd("RUN_COMMAND_NOWAIT", "[\"echo hi\"]");
    bool ok = startsWith(reply, "ACCEPTED ") && withSlashes(reply).find("/logs/bo-") != std::string::npos;
    check(ok, withGot("RUN_COMMAND_NOWAIT without NOWAIT_OUTPUT: the log is named by the server in its 'logs'", reply));
  }
}

// ---------------------------------------------------------------------
// the processes of the server: LIST_PROCESSES

// reads the list: one PROCESS_REQUEST per line, until PROCESSES_COMPLETED
std::vector<std::string> readProcesses(RawClient &client) {
  std::vector<std::string> lines;
  for (int i = 0; i < 10000; i++) {
    std::string reply = client.cmd("PROCESS_REQUEST");
    if (reply == "PROCESSES_COMPLETED") {
      return lines;
    }
    if (!startsWith(reply, "PROCESS ")) {
      lines.push_back("STRANGE " + reply);
      return lines;
    }
    lines.push_back(reply.substr(8));
  }
  return lines;
}

void testProcesses(ProtocolState &state) {
  (void)state;
  {
    RawClient client;
    checkReply(client.cmd("LIST_PROCESSES", "everybody"), "FAILED LIST_PROCESSES must be bo, bo-long or all",
               "LIST_PROCESSES with a wrong scope");
    checkClosed(client, "LIST_PROCESSES with a wrong scope: the connection is closed");
  }
  {
    RawClient client;
    checkReply(client.cmd("LIST_PROCESSES"), "ACCEPTED bo", "LIST_PROCESSES without a value: the processes of bo");
    checkReply(client.cmd("LIST_FILES"), "FAILED", "not PROCESS_REQUEST after LIST_PROCESSES: FAILED");
    checkClosed(client, "not PROCESS_REQUEST after LIST_PROCESSES: the connection is closed");
  }
  const std::string header = "  PID  STATE    STARTED              CLIENT      COMMAND";
  std::vector<std::string> ofBo;
  {
    RawClient client;
    checkReply(client.cmd("LIST_PROCESSES", "bo"), "ACCEPTED bo", "LIST_PROCESSES bo");
    ofBo = readProcesses(client);
  }
  bool started = ofBo.size() >= 4 && ofBo[0] == header && contains(ofBo[1], "echo hi") &&
                 (contains(ofBo[1], "running") || contains(ofBo[1], "exited"));
  check(started, "LIST_PROCESSES bo: the processes started before are there (the last first) with the state");
  {
    RawClient client;
    checkReply(client.cmd("LIST_PROCESSES", "bo-long"), "ACCEPTED bo-long", "LIST_PROCESSES bo-long");
    std::vector<std::string> lines = readProcesses(client);
    check(lines.size() == ofBo.size() * 2 - 1 && startsWith(lines[2], "        log: "),
          "LIST_PROCESSES bo-long: after every process comes the line with its log");
  }
  {
    RawClient client;
    checkReply(client.cmd("LIST_PROCESSES", "all"), "ACCEPTED all", "LIST_PROCESSES all");
    std::vector<std::string> lines = readProcesses(client);
    bool every = lines.size() > 3 && contains(lines[0], "PID");
    check(every, "LIST_PROCESSES all: the processes of the whole system, as the system tells them");
  }
}

// ---------------------------------------------------------------------
// the list of the files of the server

// This server has no 'rights': nothing may be stopped. The right 'remote-kill' is checked in
// test_bo_protocol_server.cpp (testAccessKillProcess) and in the scenarios of python
// (test_scenario_remote.py)
void testKillProcess(ProtocolState &state) {
  const std::string noRight = "FAILED remote kill-process is not allowed for this client by the rights of the server";
  {
    RawClient client;
    client.cmd("TARGET_DIR", state.targetDir);
    checkReply(client.cmd("KILL_PROCESS", "sleep"), noRight, "KILL_PROCESS without the right remote-kill: refused");
    checkClosed(client, "KILL_PROCESS without the right: the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", state.targetDir);
    checkReply(client.cmd("KILL_APPLY"), "FAILED KILL_APPLY without KILL_PROCESS before",
               "KILL_APPLY before KILL_PROCESS: FAILED");
    checkClosed(client, "KILL_APPLY before KILL_PROCESS: the connection is closed");
  }
}

void testListFiles(ProtocolState &state) {
  const std::string &target = state.targetDir;
  writeFile(pathJoin(target, "list/b.txt"), "hello\n");
  writeFile(pathJoin(target, "list/a.txt"), "abc\n");
  makeDirs(pathJoin(target, "list/empty"));
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkReply(client.cmd("LIST_FILES", "list"), "ACCEPTED list", "LIST_FILES: ACCEPTED with the path");
    checkReply(client.cmd("FILE_REQUEST"), "FILE 4 - a.txt", "LIST_FILES: a file, its md5 is '-'");
    checkReply(client.cmd("FILE_REQUEST"), "FILE 6 - b.txt", "LIST_FILES: the second file");
    checkReply(client.cmd("FILE_REQUEST"), "DIR empty", "LIST_FILES: a directory");
    checkReply(client.cmd("FILE_REQUEST"), "FILES_COMPLETED", "LIST_FILES: the end of the list");
    client.setTimeout(1);
    std::string data;
    bool closed = client.readAll(data);
    check(!closed, "LIST_FILES: the server waits for the client after the list");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("LIST_FILES_MD5", "list");
    checkReply(client.cmd("FILE_REQUEST"), "FILE 4 " + md5_by_string("abc\n") + " a.txt",
               "LIST_FILES_MD5: with the md5 of the file");
    checkReply(client.cmd("FILE_REQUEST"), "FILE 6 " + md5_by_string("hello\n") + " b.txt",
               "LIST_FILES_MD5: the next file, sorted by the path");
    checkReply(client.cmd("FILE_REQUEST"), "DIR empty", "LIST_FILES_MD5: a directory");
    checkReply(client.cmd("FILE_REQUEST"), "FILES_COMPLETED", "LIST_FILES_MD5: the end of the list");
  }
  {
    // the root: TARGET_DIR itself, with everything inside
    writeFile(pathJoin(target, "listroot.txt"), "root\n");
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkStartsWith(client.cmd("LIST_FILES", ""), "ACCEPTED", "LIST_FILES without a path: the root of the target");
    std::string all;
    for (int i = 0; i < 100; i++) {
      std::string reply = client.cmd("FILE_REQUEST");
      if (reply == "FILES_COMPLETED") {
        break;
      }
      all += reply + "\n";
    }
    bool root = contains(all, "FILE 5 - listroot.txt\n") && contains(all, "DIR list\n") &&
                contains(all, "FILE 4 - list/a.txt\n");
    check(root, "LIST_FILES of the root: everything inside, the paths relative to it" + (root ? "" : ": " + repr(all)));
    removeFile(pathJoin(target, "listroot.txt"));
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    std::string missing = pathJoin(target, "no-such-dir");
    checkReply(client.cmd("LIST_FILES", "no-such-dir"), "FAILED " + missing + " - not found directory",
               "LIST_FILES of a missing directory: FAILED");
    checkClosed(client, "LIST_FILES of a missing directory: the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkStartsWith(client.cmd("LIST_FILES", ".."), "FAILED Path must be relative", "LIST_FILES '..'");
    checkClosed(client, "LIST_FILES '..': the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.cmd("LIST_FILES", "list");
    checkReply(client.cmd("ACTION_REQUEST"), "FAILED", "not FILE_REQUEST after LIST_FILES: FAILED");
    checkClosed(client, "not FILE_REQUEST after LIST_FILES: the connection is closed");
  }
  removeRecursively(pathJoin(target, "list"));
}

// ---------------------------------------------------------------------
// the rights of a file: 'mode' of a snapshot entry

// sends the snapshot with the entry for "rights.txt" and the bytes of the file.
// Returns the last reply: ACCEPTED, or FAILED when the entry was refused
std::string uploadRights(const std::string &target, const std::string &fileEntry) {
  RawClient client;
  sendSnapshot(client, target, snapshot({{"rights.txt", fileEntry}}));
  client.recv(); // the answer to the snapshot
  client.send(ACTION_REQUEST);
  std::string reply = client.recv();
  if (startsWith(reply, "ACTION_SEND_ME_FILE")) {
    client.send("rights\n");
    reply = client.recv();
  }
  return reply;
}

// the entry of an update with the rights of the file
std::string rightsEntry(const std::string &mode) {
  return entry({
      {"required_sync", "\"UPDATE\""},
      {"md5", "\"" + md5_by_string("rights\n") + "\""},
      {"size", std::to_string(std::string("rights\n").size())},
      {"mode", mode},
  });
}

void testFileMode(ProtocolState &state) {
  const std::string &target = state.targetDir;
  if (state.serverIsWindows) {
    std::cout << "SKIP: the rights of files are a thing of posix systems" << std::endl;
    return;
  }
  std::string path = pathJoin(target, "rights.txt");
  unsigned int mode = 0;
  check(uploadRights(target, rightsEntry("489")) == "ACCEPTED" && fileMode(path, mode) && mode == 0751,
        "'mode' of a snapshot entry: the rights of the file are set on the server (489 = 0751)");
  check(uploadRights(target, rightsEntry("438")) == "ACCEPTED" && fileMode(path, mode) && mode == 0666,
        "the next update with other rights: they are set (438 = 0666)");
  check(uploadRights(target, updateEntry("rights\n")) == "ACCEPTED" && fileMode(path, mode) && mode == 0666,
        "an entry without 'mode' (a client that does not send the rights): the rights of the existing file are kept");
  RawClient client;
  sendSnapshot(client, target, snapshot({{"rights-new.txt", updateEntry("new\n")}}));
  client.recv();
  client.send(ACTION_REQUEST);
  client.recv();
  client.send("new\n");
  bool fresh = client.recv() == "ACCEPTED" && fileMode(pathJoin(target, "rights-new.txt"), mode) && mode == 0644;
  check(fresh, "a new file without 'mode' gets the usual 0644");
  for (const std::string &wrong : {"999", "-1", "\"abc\""}) {
    check(uploadRights(target, rightsEntry(wrong)) == "FAILED",
          "a wrong 'mode' (" + wrong + "): the snapshot is refused with FAILED");
  }
  check(uploadRights(target, entry({{"required_sync", "\"DELETE\""}, {"mode", "493"}})) == "ACTION_DELETED rights.txt",
        "'mode' in an entry of a deletion is allowed and means nothing");
  removeFile(pathJoin(target, "rights-new.txt"));
}

// ---------------------------------------------------------------------
// the cache of the files of the server and taking a file from it ('bo sync back')

// reads exactly size bytes from the socket
bool receiveBytes(Socket &socket, long long size, std::string &data) {
  data.clear();
  while (static_cast<long long>(data.size()) < size) {
    std::string chunk;
    long long left = size - static_cast<long long>(data.size());
    if (socket.readSome(chunk, static_cast<size_t>(left)) <= 0) {
      return false;
    }
    data += chunk;
  }
  return true;
}

// reads the list the server gives until FILES_COMPLETED: the lines "FILE ..." and "DIR ..."
std::vector<std::string> readList(RawClient &client) {
  std::vector<std::string> lines;
  for (int i = 0; i < 1000; i++) {
    std::string reply = client.cmd("FILE_REQUEST");
    if (reply == "FILES_COMPLETED") {
      break;
    }
    lines.push_back(reply);
  }
  return lines;
}

bool hasLine(const std::vector<std::string> &lines, const std::string &line) {
  return std::find(lines.begin(), lines.end(), line) != lines.end();
}

bool hasLineWith(const std::vector<std::string> &lines, const std::string &end) {
  for (const std::string &item : lines) {
    if (endsWith(item, end)) {
      return true;
    }
  }
  return false;
}

void testCachedFiles(ProtocolState &state) {
  const std::string &target = state.targetDir;
  std::string cached = "cached-by-bo.txt";
  std::string made = "made-by-hand.txt";
  std::string empty = "empty-cached.txt";
  writeFile(pathJoin(target, made), "made here\n");
  writeFile(pathJoin(target, empty), "");
  {
    // a file received from a client goes into the cache
    RawClient client;
    sendSnapshot(client, target, snapshot({{cached, updateEntry("abc\n")}}));
    client.recv(); // the answer to the snapshot
    client.send(ACTION_REQUEST);
    checkReply(client.recv(), "ACTION_SEND_ME_FILE " + cached, "a file for the cache: the server asks for it");
    client.send("abc\n");
    checkReply(client.recv(), "ACCEPTED", "a file for the cache: ACCEPTED");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkStartsWith(client.cmd("LIST_CACHED_FILES", ""), "ACCEPTED", "LIST_CACHED_FILES without a path: ACCEPTED");
    std::vector<std::string> lines = readList(client);
    std::string cachedLine = "FILE 4 " + md5_by_string("abc\n") + " " + cached;
    std::string madeLine = "FILE 10 " + md5_by_string("made here\n") + " " + made;
    std::string emptyLine = "FILE 0 " + md5_by_string("") + " " + empty;
    bool noDirs = true;
    for (const std::string &item : lines) {
      noDirs = noDirs && startsWith(item, "FILE ");
    }
    bool listed = hasLine(lines, cachedLine) && hasLine(lines, madeLine) && hasLine(lines, emptyLine);
    check(listed && noDirs,
          "LIST_CACHED_FILES: every file of the directory with its md5 — the one received, the one made by hand, "
          "the empty one; no directories");
    // a file changed by hand since is read again: the disk is compared by the time of modification
    writeFile(pathJoin(target, cached), "changed by hand\n");
    client.cmd("LIST_CACHED_FILES", "");
    lines = readList(client);
    std::string changedLine = "FILE 16 " + md5_by_string("changed by hand\n") + " " + cached;
    check(hasLine(lines, changedLine), "LIST_CACHED_FILES: a file changed on the disk is read again");
    removeFile(pathJoin(target, made));
    client.cmd("LIST_CACHED_FILES", "");
    lines = readList(client);
    check(!hasLineWith(lines, " " + made) && hasLine(lines, emptyLine),
          "LIST_CACHED_FILES: a file that is gone from the disk is not answered any more");
    client.cmd("LIST_CACHED_FILES", cached);
    lines = readList(client);
    check(lines.size() == 1 && hasLine(lines, changedLine), "LIST_CACHED_FILES <file>: that file only");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    std::string missing = pathJoin(target, "no-such-dir");
    checkReply(client.cmd("LIST_CACHED_FILES", "no-such-dir"), "FAILED " + missing + " - not found",
               "LIST_CACHED_FILES of a missing path: FAILED");
    checkClosed(client, "LIST_CACHED_FILES of a missing path: the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkStartsWith(client.cmd("LIST_CACHED_FILES", ".."), "FAILED Path must be relative",
                    "LIST_CACHED_FILES '..': FAILED");
    checkClosed(client, "LIST_CACHED_FILES '..': the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    client.send("GET_FILE " + cached + "\n");
    std::string header;
    std::string data;
    bool headerOk =
        client.socket().readLine(header, 1024) == 1 && header == "ACCEPTED 16 " + md5_by_string("changed by hand\n");
    check(headerOk, "GET_FILE: the header with the size and the md5 (it ends with a newline)");
    check(receiveBytes(client.socket(), 16, data) && data == "changed by hand\n",
          "GET_FILE: the bytes of the file follow the header");
    // a file of zero size: the header only, nothing follows
    client.send("GET_FILE " + empty + "\n");
    bool emptyOk = client.socket().readLine(header, 1024) == 1 && header == "ACCEPTED 0 " + md5_by_string("");
    client.send("GET_FILE " + cached + "\n");
    emptyOk = emptyOk && client.socket().readLine(header, 1024) == 1 && startsWith(header, "ACCEPTED 16 ");
    check(emptyOk, "GET_FILE of a file of zero size: nothing but the header — the next command is read in step");
    receiveBytes(client.socket(), 16, data);
    // what can not be sent: SKIPPED with the reason, the session goes on
    std::vector<std::string> headers;
    client.send("GET_FILE no-such-file.txt\n");
    headers.push_back(client.socket().readLine(header, 1024) == 1 ? header : "no line");
    client.send("GET_FILE ../outside.txt\n");
    headers.push_back(client.socket().readLine(header, 1024) == 1 ? header : "no line");
    client.send("GET_FILE " + cached + "\n");
    headers.push_back(client.socket().readLine(header, 1024) == 1 ? header : "no line");
    bool skipped = headers[0] == "SKIPPED no-such-file.txt - not found on the server" &&
                  startsWith(headers[1], "SKIPPED ") && startsWith(headers[2], "ACCEPTED 16 ");
    check(skipped,
          "GET_FILE of a file that is not there and of a path outside the target directory: SKIPPED with the "
          "reason, the session goes on" +
              (skipped ? "" : " (" + repr(headers[0]) + " | " + repr(headers[1]) + " | " + repr(headers[2]) + ")"));
  }
  removeFile(pathJoin(target, cached));
  removeFile(pathJoin(target, empty));
}

// ---------------------------------------------------------------------
// the patterns of the client: IGNORE

void testClientIgnore(ProtocolState &state) {
  const std::string &target = state.targetDir;
  {
    RawClient client;
    checkReply(client.cmd("IGNORE", "[]"), "FAILED", "IGNORE without TARGET_DIR: FAILED");
    checkClosed(client, "IGNORE without TARGET_DIR: the connection is closed");
  }
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkReply(client.cmd("IGNORE", "not json"), "FAILED IGNORE must be a JSON array of strings",
               "IGNORE that is not a JSON array: FAILED");
    checkClosed(client, "IGNORE that is not a JSON array: the connection is closed");
  }
  std::string ignored = "bo-ignored-one.tmp";
  writeFile(pathJoin(target, ignored), "ignored by the client\n");
  {
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkReply(client.cmd("IGNORE", "[\"bo-ignored-*.tmp\"]"), "ACCEPTED 1",
               "IGNORE: the patterns are taken, their number is the echo");
    checkStartsWith(client.cmd("LIST_CACHED_FILES", ""), "ACCEPTED", "LIST_CACHED_FILES after IGNORE");
    std::vector<std::string> lines = readList(client);
    check(!hasLineWith(lines, " " + ignored), "a file under the patterns of the client is not given out");
  }
  {
    // the patterns stay with the directory for the next connection; an empty list clears them
    RawClient client;
    client.cmd("TARGET_DIR", target);
    checkStartsWith(client.cmd("LIST_CACHED_FILES", ""), "ACCEPTED", "LIST_CACHED_FILES in the next connection");
    std::vector<std::string> lines = readList(client);
    bool kept = !hasLineWith(lines, " " + ignored);
    checkReply(client.cmd("IGNORE", "[]"), "ACCEPTED 0", "IGNORE with an empty list");
    checkStartsWith(client.cmd("LIST_CACHED_FILES", ""), "ACCEPTED", "LIST_CACHED_FILES without the patterns");
    lines = readList(client);
    check(kept && hasLineWith(lines, " " + ignored),
          "the patterns stay with the directory; without them the file is given out again");
  }
  removeFile(pathJoin(target, ignored));
}

// ---------------------------------------------------------------------
// a snapshot the server can not use: FAILED, and the connection is closed

// A raw client sends the snapshot and one ACTION_REQUEST.
// Return (all the bytes received after the welcome, did the server close the connection)
std::pair<std::string, bool> rawSyncSession(const std::string &targetDir, const std::string &snapshotText) {
  RawClient client;
  std::string received;
  std::vector<std::pair<std::string, std::string>> params = {
      {"TARGET_DIR", targetDir},
      {"CACHE_MD5", md5_by_string(snapshotText)},
      {"CACHE_SIZE", std::to_string(snapshotText.size())},
      {"SEND_BUFFER_SIZE", "512"},
      {"CACHE_SEND", "1"},
  };
  for (const auto &param : params) {
    received += client.cmd(param.first, param.second);
  }
  client.send(snapshotText);
  received += client.recv();
  client.send(ACTION_REQUEST);
  std::string data;
  bool closed = client.readAll(data);
  return {received + data, closed};
}

void testSnapshotRefused(ProtocolState &state) {
  const std::string &target = state.targetDir;
  std::pair<std::string, bool> session = rawSyncSession(
      target, snapshot({{"hello.txt", entry({{"required_sync", "\"UPDATE\""}, {"size", "5"}})}}));
  check(contains(session.first, "FAILED") && session.second, "a cache entry without md5 -> FAILED + close");
  session = rawSyncSession(target, snapshot({{"../evil.txt",
                                              entry({{"required_sync", "\"UPDATE\""},
                                                     {"md5", "\"" + std::string(32, '0') + "\""},
                                                     {"size", "5"},
                                                     {"last_modify", "1.0"},
                                                     {"last_modify_formatted", "\"x\""},
                                                     {"version", "0"}})}}));
  std::string evilFile = pathJoin(parentDir(target), "evil.txt");
  check(contains(session.first, "FAILED") && session.second && !exists(evilFile),
        "path with '..' -> FAILED + close, nothing written outside target dir");
  session = rawSyncSession(target, "{[not yaml");
  check(contains(session.first, "FAILED") && session.second, "non-YAML cache -> FAILED + close");
}

// ---------------------------------------------------------------------
// a corrupted upload must not damage the file on the server

// A server of the test for one session. It speaks the protocol like the real one up to the
// upload of one file ("hello.txt") and answers WRONG_MD5 to it: so the reaction of the real
// client to a refused upload is checked. Its certificate is the identity of the raw clients
// of the tests; the certificate of the client is not checked here
class ScriptedServer {
public:
  ScriptedServer() : m_listen(BO_INVALID_SOCKET) {
  }

  ~ScriptedServer() {
    stop();
  }

  ScriptedServer(const ScriptedServer &) = delete;
  ScriptedServer &operator=(const ScriptedServer &) = delete;

  // listens on SCRIPTED_PORT
  bool start(std::string &error) {
    m_listen = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_listen == BO_INVALID_SOCKET) {
      error = "socket() failed";
      return false;
    }
    int reuse = 1;
    ::setsockopt(m_listen, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(SCRIPTED_PORT));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(m_listen, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 || ::listen(m_listen, 4) != 0) {
      error = "can not listen on the port " + std::to_string(SCRIPTED_PORT) + ": errno " + std::to_string(errno);
      CLOSE_SOCKET(m_listen);
      m_listen = BO_INVALID_SOCKET;
      return false;
    }
    m_thread = std::thread(&ScriptedServer::acceptLoop, this);
    return true;
  }

  void stop() {
    if (m_listen == BO_INVALID_SOCKET) {
      return;
    }
#ifdef _WIN32
    ::shutdown(m_listen, SD_BOTH);
#else
    ::shutdown(m_listen, SHUT_RDWR);
#endif
    CLOSE_SOCKET(m_listen); // accept() fails: the thread ends
    m_listen = BO_INVALID_SOCKET;
    if (m_thread.joinable()) {
      m_thread.join();
    }
  }

private:
  void acceptLoop() {
    for (;;) {
      BoSocketHandle socket = ::accept(m_listen, nullptr, nullptr);
      if (socket == BO_INVALID_SOCKET) {
        return;
      }
      serve(socket);
    }
  }

  // one session: the welcome, the parameters, the snapshot, then the file gets WRONG_MD5
  void serve(BoSocketHandle handle) {
    Socket socket = Socket::fromHandle(handle);
    socket.setTimeouts(10);
    std::string error;
    TlsContext context = TlsContext::createServer(testIdentity().certPath, testIdentity().keyPath, false, error);
    if (!context.isValid() || !socket.startTls(context, true, error)) {
      return;
    }
    if (!socket.sendAll(std::string("Welcome to bo server (") + WSJCPP_APP_VERSION + ")\nTARGET_DIR? ")) {
      return;
    }
    long long cacheSize = 0;
    std::string snapshotText;
    for (;;) {
      std::string line;
      if (socket.readLine(line, 1024 * 1024) <= 0) {
        return;
      }
      std::string command = trim(line);
      size_t space = command.find(' ');
      std::string name = space == std::string::npos ? command : command.substr(0, space);
      std::string value = space == std::string::npos ? "" : trim(command.substr(space + 1));
      if (name == "CACHE_SIZE") {
        cacheSize = std::atoll(value.c_str());
      }
      if (name == "CACHE_SEND") { // "ACCEPTED" first, then the data, then "ACCEPTED" again
        if (!socket.sendAll("ACCEPTED") || !receiveBytes(socket, cacheSize, snapshotText) ||
            !socket.sendAll("ACCEPTED")) {
          return;
        }
        continue;
      }
      if (name == "ACTION_REQUEST") {
        long long size = 0;
        YamlValue cache;
        std::string yamlError;
        if (yamlParse(snapshotText, cache, yamlError)) {
          const YamlValue *entry = cache.find("hello.txt");
          if (entry != nullptr && entry->find("size") != nullptr) {
            entry->find("size")->toLongLong(size);
          }
        }
        std::string data;
        if (!socket.sendAll("ACTION_SEND_ME_FILE hello.txt") || !receiveBytes(socket, size, data)) {
          return;
        }
        socket.sendAll("WRONG_MD5"); // the upload "is damaged": the client has to report it
        return;
      }
      if (!socket.sendAll(name == "TARGET_DIR" ? "ACCEPTED " + value : "ACCEPTED")) {
        return;
      }
    }
  }

  BoSocketHandle m_listen;
  std::thread m_thread;
};

// no temporary files of the server ('.bo-*.tmp') are left in the directory
bool noLeftovers(const std::string &dir) {
  for (const std::string &name : listDir(dir)) {
    if (startsWith(name, ".bo-")) {
      return false;
    }
  }
  return true;
}

void testCorruptedUpload(ProtocolState &state) {
  std::string workdir = pathJoin(state.testDir, "corrupted/project");
  std::string targetDir = pathJoin(state.testDir, "corrupted/target");
  makeDirs(workdir);
  makeDirs(targetDir);
  writeFile(pathJoin(workdir, "hello.txt"), "hello world\n");
  writeTestConfig(workdir, targetDir, state.serverHome);
  RunResult first = runBo({"sync"}, workdir, "y\n"); // the question about the key of the server
  std::string targetFile = pathJoin(targetDir, "hello.txt");
  std::string content;
  check(first.exitCode == 0 && readFile(targetFile, content) && content == "hello world\n",
        withGot("a corrupted upload: the file is synchronized before", first.output));
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "corrupted attempt\n");
  // the client is pointed at the scripted server for one sync: it answers WRONG_MD5
  ScriptedServer scripted;
  std::string error;
  if (!scripted.start(error)) {
    check(false, "the scripted server of the test starts: " + error);
    return;
  }
  writeTestConfig(workdir, targetDir, state.serverHome, SCRIPTED_PORT);
  RunResult result = runBo({"sync"}, workdir, "y\n"); // the question about the key of the scripted server
  scripted.stop();
  check(result.exitCode == 8 && contains(result.output, "WRONG_MD5"),
        "sync reports WRONG_MD5 when the server does not accept the upload (exit " + std::to_string(result.exitCode) +
            ")");
  check(readFile(targetFile, content) && content == "hello world\n" && noLeftovers(targetDir),
        "the real server is not touched by the refused upload");
  writeTestConfig(workdir, targetDir, state.serverHome); // back to the real server
  result = runBo({"sync"}, workdir);
  check(result.exitCode == 0 && readFile(targetFile, content) && content == "corrupted attempt\n",
        "the next sync retries the file");
}

// ---------------------------------------------------------------------
// two clients at the same time

void testTwoClients(ProtocolState &state) {
  const std::string &target = state.targetDir;
  {
    RawClient first;
    RawClient second;
    sendSnapshot(first, target, snapshot({{"first.txt", updateEntry("first")}}));
    sendSnapshot(second, target, snapshot({{"second.txt", updateEntry("second")}}));
    std::string firstReply = first.recv();
    std::string secondReply = second.recv();
    check(firstReply == "ACCEPTED" && secondReply == "ACCEPTED", "two clients: both snapshots are accepted");
    first.send(ACTION_REQUEST);
    second.send(ACTION_REQUEST);
    checkReply(first.recv(), "ACTION_SEND_ME_FILE first.txt", "two clients: the 1st gets its action");
    checkReply(second.recv(), "ACTION_SEND_ME_FILE second.txt", "two clients: the 2nd gets its action");
    first.send("first");
    second.send("second");
    firstReply = first.recv();
    secondReply = second.recv();
    check(firstReply == "ACCEPTED" && secondReply == "ACCEPTED", "two clients: uploads ok");
    std::string firstContent;
    std::string secondContent;
    bool read = readFile(pathJoin(target, "first.txt"), firstContent) &&
                readFile(pathJoin(target, "second.txt"), secondContent);
    check(read && firstContent == "first" && secondContent == "second",
          "two clients: both files have the right content");
  }
#if defined(__linux__)
  // the second command runs while the first one is still running
  std::string slowCommand = state.serverIsWindows
                                ? "[\"ping\", \"-n\", \"2\", \"127.0.0.1\", \">\", \"NUL\", \"&\", \"echo\", \"slow\"]"
                                : "[\"sleep 1; echo slow\"]";
  {
    RawClient slow;
    RawClient fast;
    slow.cmd("TARGET_DIR", target);
    slow.cmd("RUN_COMMAND", slowCommand);
    slow.readOutput(3);
    fast.cmd("TARGET_DIR", target);
    fast.cmd("RUN_COMMAND", "[\"echo fast\"]");
    fast.readOutput(3);
    checkOutput(fast.cmd("OUTPUT_REQUEST"), "OUTPUT fast\n",
                "two clients: the 2nd command runs while the 1st one is still running");
    checkOutput(slow.cmd("OUTPUT_REQUEST"), "OUTPUT slow\n", "two clients: the 1st command finishes");
    std::vector<std::string> slowReplies = slow.readOutput();
    std::vector<std::string> fastReplies = fast.readOutput();
    bool finished = !slowReplies.empty() && !fastReplies.empty() && slowReplies.back() == "OUTPUT_FINISHED 0" &&
                    fastReplies.back() == "OUTPUT_FINISHED 0";
    check(finished, "two clients: both are finished");
  }
#endif
}

// ---------------------------------------------------------------------
// the server still works after all the error cases

void testServerAlive(ProtocolState &state) {
  RawClient client;
  sendSnapshot(client, state.targetDir, snapshot({{"alive.txt", updateEntry("yes")}}));
  client.recv();
  client.send(ACTION_REQUEST);
  std::string requested = client.recv();
  client.send("yes");
  std::string accepted = client.recv();
  check(requested == "ACTION_SEND_ME_FILE alive.txt" && accepted == "ACCEPTED",
        "the server works after all the error cases");
}

} // namespace test
} // namespace bo
