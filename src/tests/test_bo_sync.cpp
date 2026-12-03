// The end-to-end test of bo (the built binary, or BO_TEST_CLIENT / BO_TEST_SERVER):
//   - starts 'bo server' in a subprocess
//   - creates a temporary workdir and a temporary target dir
//   - registers the workdir in an isolated BO_HOME/config.yml
//   - runs 'bo sync' and verifies that the file trees match
//   - modifies files, re-syncs, verifies again; deletes files, re-syncs, verifies again
// The exit code is 0 when the trees match after every stage (3, 4, 5 — after the first,
// the second, the third stage; 2 — the server did not start).

#include <iostream>

#include "bo_test_utils.h"

namespace fs = std::filesystem;

namespace bo {
namespace test {

namespace {

void prepareInitialFiles(const std::string &workdir) {
  writeFile(pathJoin(workdir, "hello.txt"), "hello world\n");
  writeFile(pathJoin(workdir, "sub/nested.txt"), "nested content\n");
  writeFile(pathJoin(workdir, "sub/deep/deep.txt"), "deep content\n");
  writeFile(pathJoin(workdir, "empty.txt"), "");
  // names that need quoting or escaping in the YAML snapshot,
  // and a path longer than 128 characters
  writeFile(pathJoin(workdir, "юникод и пробел.txt"), "unicode\n");
  writeFile(pathJoin(workdir, "it's.txt"), "apostrophe\n");
  writeFile(pathJoin(workdir, "hash # not special.txt"), "special\n");
  std::string longName =
      "long/" + std::string(45, 'x') + "/" + std::string(45, 'y') + "/" + std::string(45, 'z') + ".txt";
  writeFile(pathJoin(workdir, longName), "long path\n");
}

// Runs 'bo sync' from workdir with the isolated BO_HOME. Returns false when it failed.
// The server is not known to the client at first: "y" trusts its key (known_hosts)
bool runSync(const std::string &workdir) {
  RunResult result = runBo({"sync"}, workdir, "y\n");
  std::cout << result.output << std::flush;
  if (result.exitCode != 0) {
    std::cout << "ERROR: bo sync exited with the code " << result.exitCode << std::endl;
    return false;
  }
  return true;
}

void printFiles(const std::map<std::string, std::string> &files) {
  for (const auto &file : files) {
    std::cout << "    " << file.first << ": " << file.second << "\n";
  }
}

// Compares the md5 of the files of both trees. Returns exitCode (0 when they match)
int checkTreesMatch(const std::string &workdir, const std::string &targetDir, const std::string &stageName,
                    int exitCode) {
  std::map<std::string, std::string> expected = listFiles(workdir);
  std::map<std::string, std::string> actual = listFiles(targetDir);
  if (expected == actual) {
    std::cout << "OK: trees match after " << stageName << std::endl;
    return 0;
  }
  std::cout << "MISMATCH after " << stageName << "!\n";
  std::cout << "expected:\n";
  printFiles(expected);
  std::cout << "actual:\n";
  printFiles(actual);
  return exitCode;
}

// three sync stages, the exit code of the test (0 = all good)
int runTestSequence(const std::string &workdir, const std::string &targetDir) {
  std::cout << "\n--- first sync ---\n";
  if (!runSync(workdir)) {
    return 3;
  }
  int exitCode = checkTreesMatch(workdir, targetDir, "first sync", 3);
  if (exitCode != 0) {
    return exitCode;
  }

  std::cout << "\n--- modify and re-sync ---\n";
  sleepSeconds(1.1);
  writeFile(pathJoin(workdir, "hello.txt"), "hello world v2\n");
  writeFile(pathJoin(workdir, "new.txt"), "brand new file\n");
  removeFile(pathJoin(workdir, "empty.txt"));
  writeFile(pathJoin(workdir, "sub/nested.txt"), "nested v2\n");
  writeFile(pathJoin(workdir, "юникод и пробел.txt"), "unicode v2\n");
  if (!runSync(workdir)) {
    return 4;
  }
  exitCode = checkTreesMatch(workdir, targetDir, "second sync", 4);
  if (exitCode != 0) {
    return exitCode;
  }

  std::cout << "\n--- delete and re-sync ---\n";
  sleepSeconds(1.1);
  removeFile(pathJoin(workdir, "new.txt"));
  removeFile(pathJoin(workdir, "it's.txt"));
  removeRecursively(pathJoin(workdir, "sub/deep"));
  if (!runSync(workdir)) {
    return 5;
  }
  exitCode = checkTreesMatch(workdir, targetDir, "third sync", 5);
  if (exitCode != 0) {
    return exitCode;
  }

  std::cout << "\n=== ALL TESTS PASSED ===" << std::endl;
  return 0;
}

} // namespace

} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo end-to-end test ===" << std::endl;

  std::string tmp = prepareTestDir("test_bo_sync");
  std::string workdir = pathJoin(tmp, "work");
  std::string targetDir = pathJoin(tmp, "target");
  std::string boHome = pathJoin(tmp, "bo_home");
  bo::makeDirs(workdir);
  bo::makeDirs(targetDir);
  bo::makeDirs(boHome);
  std::cout << "workdir   : " << workdir << "\n"
            << "target_dir: " << targetDir << "\n"
            << "bo_home   : " << boHome << std::endl;
  prepareInitialFiles(workdir);
  writeTestConfig(workdir, targetDir, boHome);
  setEnvVar("BO_HOME", boHome);

  std::cout << "Starting bo server ..." << std::endl;
  int exitCode = 2;
  TestServer server;
  std::string error;
  if (!server.start(tmp, error)) {
    std::cout << "ERROR: " << error << std::endl;
    for (const std::string &line : server.outputTail(20)) {
      std::cout << line;
    }
  } else {
    std::cout << "Server is up on " << SERVER_HOST << " " << SERVER_PORT << std::endl;
    exitCode = runTestSequence(workdir, targetDir);
    server.stop();
    std::cout << "\nServer stopped" << std::endl;
  }
  removeRecursively(tmp);
  std::cout << "Cleaned up " << tmp << std::endl;
  return exitCode;
}
