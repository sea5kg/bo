// The scenarios of the conformance test with remote commands (see test_bo_protocol.cpp):
//   - an unknown command gets the exact reply and closes the connection
//   - wrong order of commands, garbage in the parameters, errors around RUN_COMMAND
//   - a command line longer than the limit closes the connection
//   - the full exchange of a remote command and its exit code
//   - two clients at the same time do not interfere; the server keeps working after all
//     the error cases
//   - the list of the files: LIST_FILES and LIST_FILES_MD5, the errors around them

#include <iostream>

#include "bo_test_protocol.h"

namespace bo {
namespace test {

// ---------------------------------------------------------------------
// an unknown command

void testUnknownCommand(ProtocolState &state) {
  (void)state;
  RawClient client;
  client.cmd("TARGET_DIR", "/tmp");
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
// the list of the files of the server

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
