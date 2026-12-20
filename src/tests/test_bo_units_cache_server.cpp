// The units of bo without the server — the cache of the files of the server (BoServerCacheFiles). The files received,
// deleted, read from the disk by the scan and by the refresh, kept in the file, a base of an earlier version, written
// from several threads. An executable of its own, test_bo_units_cache_server; the others are the files
// test_bo_units_*.cpp next to it. The exit code is 0 when every check passed.

#include <algorithm>
#include <iostream>
#include <thread>

#include "bo/server/bo_server_cache_files.h"
#include "bo_server_database.h"
#include "bo_global.h"
#include "sqlite3.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {
// ---------------------------------------------------------------------
// the cache of the files of the server (BoServerCacheFiles)

void testCacheFiles() {
  std::string dir = unitsDir("cache_files");
  std::string target = pathJoin(dir, "target");
  std::string dbPath = pathJoin(dir, "cache.db");
  std::string error;
  BoServerCacheFiles cache;
  CachedFile file;
  std::vector<CachedFile> files;
  int count = 0;
  int targets = 0;
  bool read = false;
  std::vector<std::string> dirs;
  check(!cache.find(target, "a.txt", file) && !cache.list(target, files) &&
            !cache.updated(target, "a.txt", "x", 1, 0, 0, "", error) && contains(error, "not opened"),
        "the cache answers false while it is not opened");
  check(cache.open(dbPath, error) && isFile(dbPath), "the cache is made by open()");
  check(cache.updated(target, "src/a.txt", "md5-a", 10, 0, 0, "client-1", error) &&
            cache.find(target, "src/a.txt", file) && file.md5 == "md5-a" && file.size == 10 &&
            file.client == "client-1" && file.updatedAt.size() == 19,
        "a received file is remembered with its md5, size, the time and the client");
  check(cache.updated(target, "src/a.txt", "md5-a2", 12, 0, 0, "client-2", error) &&
            cache.find(target, "src/a.txt", file) && file.md5 == "md5-a2" && file.size == 12 &&
            file.client == "client-2",
        "the next update of the file replaces its row");
  check(cache.updated(target, "b.txt", "md5-b", 2, 0, 0, "client-1", error) && cache.list(target, files) &&
            files.size() == 2 && files[0].path == "b.txt" && files[1].path == "src/a.txt",
        "the files of the target directory, sorted by the path");
  check(cache.listUnder(target, "src", false, files) && files.size() == 1 && files[0].path == "src/a.txt" &&
            cache.listUnder(target, "src/a.txt", true, files) && files.size() == 1 && files[0].md5 == "md5-a2" &&
            cache.listUnder(target, "", true, files) && files.size() == 2,
        "listUnder: the files inside a directory, one file exactly, everything without a path");
  check(!cache.find(target + "/", "b.txt", file),
        "a target directory is kept as it is given: with a '/' at the end it is another one");
  check(cache.deleted(target, "b.txt", error) && !cache.find(target, "b.txt", file) && cache.list(target, files) &&
            files.size() == 1,
        "a deleted file is forgotten");
  check(cache.deleted(target, "b.txt", error), "deleting a file that is not in the cache is not an error");
  std::string target2 = pathJoin(dir, "target2");
  bool separate = cache.updated(target2, "b.txt", "other", 1, 0, 0, "c", error) && cache.count(count, targets) &&
                  count == 2 && targets == 0 && cache.targets(dirs) &&
                  dirs == std::vector<std::string>{target, target2}; // sorted
  check(separate, "the files of different target directories do not mix; nothing was read from the disk yet");

  // the scan: the files that are on the disk in the directory already
  writeFile(pathJoin(target, "old/one.txt"), "one\n");
  writeFile(pathJoin(target, "old/two.txt"), "two\n");
  makeDirs(pathJoin(target, ".git/objects"));
  writeFile(pathJoin(target, ".git/config"), "[core]\n");
  check(cache.scan(target, read, error) && read, "the scan of a target directory");
  check(cache.find(target, "old/one.txt", file) && file.md5 == md5_by_string("one\n") && file.size == 4 &&
            file.client.empty() && file.updatedAt.size() == 19,
        "a file from the disk: its md5, its size, the time of its modification, no client");
  check(!cache.find(target, ".git/config", file) && cache.find(target, "src/a.txt", file) && file.md5 == "md5-a2",
        "'.git' is not read; the row written by a client is kept");
  check(cache.count(count, targets) && count == 4 && targets == 1, // with the file of target2
        "the count of the files and of the target directories that were read");
  writeFile(pathJoin(target, "later.txt"), "later\n");
  check(cache.scan(target, read, error) && !read && !cache.find(target, "later.txt", file),
        "a target directory is read from the disk once: the scan alone does not see later changes");
  std::string notYet = pathJoin(dir, "not-created-yet");
  check(cache.scan(notYet, read, error) && read, "the scan of a directory that does not exist yet: no error");

  // refresh(): what changed on the disk since — a build, a hand
  writeFile(pathJoin(target, "made/by-the-build.txt"), "built\n");
  writeFile(pathJoin(target, "old/one.txt"), "one more line\n");
  removeFile(pathJoin(target, "old/two.txt"));
  writeFile(pathJoin(target, ".bo-1234.tmp"), "a file being received now\n");
  check(cache.refresh(target, error), "refresh() brings the cache in line with the disk");
  bool made = cache.find(target, "made/by-the-build.txt", file) && file.md5 == md5_by_string("built\n") &&
              file.client.empty() && cache.find(target, "later.txt", file);
  bool changed = cache.find(target, "old/one.txt", file) && file.md5 == md5_by_string("one more line\n");
  check(made && changed, "a file made on the server since and a file changed on the disk: read into the cache");
  check(!cache.find(target, ".bo-1234.tmp", file),
        "a temporary file of the server (a file being received) is not read");
  removeFile(pathJoin(target, ".bo-1234.tmp"));
  bool kept = cache.find(target, "old/two.txt", file) && cache.find(target, "src/a.txt", file) && file.md5 == "md5-a2";
  check(kept, "refresh() forgets nothing: the rows of the files that are not on the disk stay");
  check(cache.listOnDisk(target, "old", false, files) && files.size() == 1 && files[0].path == "old/one.txt" &&
            !cache.find(target, "old/two.txt", file),
        "listOnDisk: the row of a file that is gone from the disk is forgotten and not answered");
  bool counted = cache.count(count, targets) && count == 5 && targets == 2; // target and "not-created-yet"
  check(counted, "after the refresh: a.txt, old/one.txt, later.txt, the built one — and the file of target2");
  check(cache.refresh(notYet, error), "the refresh of a directory that does not exist is no error");

  // the cache is kept in the file
  cache.close();
  check(!cache.find(target, "old/one.txt", file) && cache.path().empty(), "the cache is closed: no answers");
  BoServerCacheFiles again;
  check(again.open(dbPath, error) && again.find(target, "src/a.txt", file) && file.md5 == "md5-a2" &&
            again.find(target, "made/by-the-build.txt", file) && !again.find(target, "old/two.txt", file),
        "the cache is kept in the file: the same when it is opened again");
  check(again.scan(target, read, error) && !read, "... and the target directory is not scanned again");

  // mistakes
  BoServerCacheFiles bad;
  check(!bad.open(pathJoin(dir, "no-such-dir/cache.db"), error) && contains(error, "Could not open"),
        "a database in a directory that does not exist: the error");
  check(!again.open(dbPath, error) && contains(error, "opened already"), "opening twice: the error");

  // a base of an earlier version: 'files' without the time of modification
  std::string oldPath = pathJoin(dir, "old-cache.db");
  sqlite3 *old = nullptr;
  bool oldMade = sqlite3_open(oldPath.c_str(), &old) == SQLITE_OK;
  if (oldMade) {
    oldMade = sqlite3_exec(
               old,
               "CREATE TABLE files (target_dir TEXT NOT NULL, path TEXT NOT NULL, md5 TEXT NOT NULL, "
               "size INTEGER NOT NULL, updated_at TEXT NOT NULL, client TEXT NOT NULL, "
               "PRIMARY KEY (target_dir, path)); "
               "CREATE TABLE targets (target_dir TEXT PRIMARY KEY, scanned_at TEXT NOT NULL); "
               "INSERT INTO files VALUES ('/old/target', 'x.txt', 'md5-x', 3, '2026-12-05 10:00:00', 'client-x');",
               nullptr, nullptr, nullptr
           ) == SQLITE_OK;
    sqlite3_close(old);
  }
  BoServerCacheFiles migrated;
  check(oldMade && migrated.open(oldPath, error) && migrated.find("/old/target", "x.txt", file) &&
            file.md5 == "md5-x" && file.client == "client-x" &&
            migrated.updated("/old/target", "y.txt", "md5-y", 1, 5, 6, "c", error) &&
            migrated.refresh("/old/target", error) && migrated.list("/old/target", files) && files.size() == 2,
        "a base of an earlier version is opened: the columns it lacks are added, the rows stay");
  check(migrated.setIgnorePatterns("/old/target", {"*.tmp"}, error) &&
            migrated.ignorePatterns("/old/target") == std::vector<std::string>{"*.tmp"},
        "... the table 'targets' gets the column of the patterns too");
  migrated.close();

  // the connections write from their own threads
  std::vector<std::thread> threads;
  for (int t = 0; t < 4; t++) {
    threads.emplace_back([&again, target, t]() {
      std::string threadError;
      for (int i = 0; i < 200; i++) {
        std::string path = "thread-" + std::to_string(t) + "/file-" + std::to_string(i) + ".txt";
        again.updated(target, path, "md5", i, 0, 0, "thread", threadError);
        if (i % 2 == 0) {
          again.deleted(target, path, threadError);
        }
      }
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  check(again.list(target, files) && files.size() == 4 + 4 * 100, // what was there + what every thread left
        "four threads write and delete at the same time: every file is in the cache exactly once");
  again.deleted(target2, "b.txt", error); // not needed by the other tests

  // the patterns of the client ('bo ignore'): what matches them is neither read nor given out
  std::vector<std::string> patterns = {"*.log", "build/"};
  bool patternsKept = again.setIgnorePatterns(target, patterns, error) && again.ignorePatterns(target) == patterns;
  check(patternsKept, "setIgnorePatterns(): the patterns are kept with the target directory");
  writeFile(pathJoin(target, "build/x.o"), "o\n");
  writeFile(pathJoin(target, "app.log"), "log\n");
  writeFile(pathJoin(target, "fresh.txt"), "fresh\n");
  bool notRead = again.refresh(target, error) && !again.find(target, "build/x.o", file) &&
                 !again.find(target, "app.log", file) && again.find(target, "fresh.txt", file);
  check(notRead, "refresh(): what matches the patterns is not read from the disk, the rest is");
  check(again.ignorePatterns(target) == patterns, "... and the patterns stay (the refresh does not touch them)");
  bool forgotten = again.setIgnorePatterns(target, {"fresh.txt"}, error) &&
                   !again.find(target, "fresh.txt", file) &&
                   again.ignorePatterns(target) == std::vector<std::string>{"fresh.txt"};
  check(forgotten, "other patterns: the rows of the files that match them are forgotten");
  bool hidden = again.setIgnorePatterns(target, {"made/"}, error) &&
                !again.find(target, "made/by-the-build.txt", file) &&
                again.updated(target, "made/by-hand.txt", "md5-h", 1, 0, 0, "c", error) &&
                again.listOnDisk(target, "", true, files) && !again.find(target, "made/by-hand.txt", file) &&
                std::none_of(files.begin(), files.end(), [](const CachedFile &item) {
                  return startsWith(item.path, "made/");
                });
  check(hidden, "listOnDisk: what matches the patterns is not given out — and is forgotten");
  check(again.setIgnorePatterns(target, {}, error) && again.ignorePatterns(target).empty(),
        "no patterns: an empty list clears them");
  std::string withPatterns = pathJoin(dir, "target-with-patterns-only");
  makeDirs(withPatterns);
  writeFile(pathJoin(withPatterns, "x.txt"), "x\n");
  bool stillRead = again.setIgnorePatterns(withPatterns, {"*.log"}, error) && again.scan(withPatterns, read, error) &&
                   read && again.find(withPatterns, "x.txt", file);
  check(stillRead, "the patterns of a directory that was not read yet: the scan still reads it");
  // refreshUnder(): only what was asked for is brought in line with the disk
  writeFile(pathJoin(target, "under/inside.txt"), "inside\n");
  writeFile(pathJoin(target, "outside.txt"), "outside\n");
  bool under = again.refreshUnder(target, "under", error) && again.find(target, "under/inside.txt", file) &&
               !again.find(target, "outside.txt", file);
  check(under, "refreshUnder(<directory>): only that directory is read");
  bool oneFile = again.refreshUnder(target, "outside.txt", error) && again.find(target, "outside.txt", file) &&
                 file.md5 == md5_by_string("outside\n");
  check(oneFile, "refreshUnder(<file>): that file");
  bool ignoredUnder = again.setIgnorePatterns(target, {"under/"}, error) &&
                      again.refreshUnder(target, "under", error) && !again.find(target, "under/inside.txt", file);
  check(ignoredUnder, "refreshUnder(): the patterns of the client count here too");
  check(again.setIgnorePatterns(target, {}, error) && again.refreshUnder(target, "no-such-thing", error),
        "refreshUnder() of a path that is not there: no error");
  again.close();
}
} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  // the bases are tried for what they keep, not for surviving a power loss: without the fsync
  // of every commit the test takes seconds, not half a minute
  bo::server_database::setFsyncOfCommits(false);
  std::cout << "=== bo units: the cache of the files of the server ===" << std::endl;

  testCacheFiles();

  TestServer noServer; // there is no server here: only the summary is needed of it
  return finish(noServer);
}
