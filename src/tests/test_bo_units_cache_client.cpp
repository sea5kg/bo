// The units of bo without the server — the cache of the client (BoFilesCache, an SQLite base). Made by load(), kept in
// the file, the single rows are written at once; a base of another program, a YAML cache of an earlier version. An
// executable of its own, test_bo_units_cache_client; the others are the files test_bo_units_*.cpp next to it. The exit
// code is 0 when every check passed.

#include <iostream>

#include "bo/client/bo_client_files_cache.h"
#include "bo_client_database.h"
#include "sqlite3.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {
// ---------------------------------------------------------------------
// the cache of the client: an SQLite base (BoFilesCache)

void testFilesCache() {
  std::string dir = prepareTestDir("test_bo_units/files_cache");
  std::string work = pathJoin(dir, "work");
  std::string dbPath = pathJoin(dir, "cache.sqlite");
  writeFile(pathJoin(work, "a.txt"), "a\n");
  writeFile(pathJoin(work, "sub/b.txt"), "b\n");
  writeFile(pathJoin(work, "c.txt"), "c\n");
  setFileMode(pathJoin(work, "c.txt"), 0640);
  std::string error;
  {
    BoFilesCache cache(dbPath);
    cache.load();
    check(isFile(dbPath) && cache.numberOfFilesToUpdate() == 0,
          "load() makes the base of the cache when there is none: nothing is known yet");
    check(cache.rescan(work) == 3 && cache.numberOfFilesToUpdate() == 3, "the first scan: every file is new");
    check(cache.save(error) && error.empty(), "save() writes the whole cache into the base");
    std::string snapshot = cache.snapshot();
    check(contains(snapshot, "\"a.txt\":") && contains(snapshot, "\"sub/b.txt\":"),
          "the snapshot for the server is made from the cache");
    cache.markSynced("a.txt"); // one row at once
    cache.markSynced("sub/b.txt");
    cache.remove("c.txt"); // as when the server deleted it
  }
  {
    BoFilesCache cache(dbPath);
    cache.load();
    bool kept = cache.numberOfFilesToUpdate() == 0 && cache.has("a.txt") && !cache.has("c.txt") &&
                cache.files().at("sub/b.txt").required_sync == "NONE";
    check(kept, "the cache is kept in the base: what was changed one row at a time too");
    check(cache.rescan(work) == 1, "the scan after opening it again: nothing changed on the disk, c.txt is new");
    sleepSeconds(1.1);
    writeFile(pathJoin(work, "a.txt"), "a2\n");
    setFileMode(pathJoin(work, "sub/b.txt"), 0751); // only the rights
    check(cache.rescan(work) == 2, "a modified file and a file with other rights: both are changes");
    check(cache.save(error), "save() replaces the content of the base");
  }
  {
    BoFilesCache cache(dbPath);
    cache.load();
    check(cache.numberOfFilesToUpdate() == 3 && cache.files().at("sub/b.txt").mode == 0751,
          "the rights and the marks are kept in the base with the numbers as they are");
  }
  // a YAML cache of an earlier version is not read: there is nothing to import from
  writeFile(pathJoin(dir, "old.yml"), "\"a.txt\":\n  \"required_sync\": \"NONE\"\n  \"md5\": \"x\"\n");
  BoFilesCache fresh(pathJoin(dir, "new.sqlite"));
  fresh.load();
  check(fresh.rescan(work) == 3 && isFile(pathJoin(dir, "old.yml")),
        "a YAML cache of an earlier version next to the base is not read and not touched");
  // a base of another format under the name of the cache (the python version kept its own
  // there): load() refuses it and names the reason; once the file is removed the cache is
  // made anew in its place
  std::string foreign = pathJoin(dir, "foreign.sqlite");
  {
    sqlite3 *db = nullptr;
    sqlite3_open(foreign.c_str(), &db); // by hand, without the wrapper
    char *sqliteError = nullptr;
    sqlite3_exec(db, "CREATE TABLE files (path TEXT, some_other_column TEXT); INSERT INTO files VALUES ('a', 'b');",
                 nullptr, nullptr, &sqliteError);
    sqlite3_free(sqliteError);
    sqlite3_close_v2(db);
  }
  BoFilesCache cache(foreign);
  error.clear();
  bool refused = !cache.load(error) && contains(error, "Could not open the base") &&
                 contains(error, "another program") && isFile(foreign);
  check(refused, withGot("a base of another format under the name of the cache: load() refuses it, names the "
                        "reason (the wrapper refuses the base), the file stays", error));
  removeFile(foreign);
  check(cache.load(error) && cache.files().empty() && cache.rescan(work) == 3,
        "... once the file is removed the cache is made anew in its place (everything is new)");
  writeFile(foreign, "this is not a database");
  BoFilesCache text(foreign);
  check(!text.load(error) && contains(error, "not a database"),
        "a file that is not a base at all: load() refuses it with the reason of sqlite");
  removeFile(foreign);
}
} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  // the bases are tried for what they keep, not for surviving a power loss: without the fsync
  // of every commit the test takes seconds, not half a minute
  bo::client_database::setFsyncOfCommits(false);
  std::cout << "=== bo units: the cache of the client ===" << std::endl;

  testFilesCache();

  TestServer noServer; // there is no server here: only the summary is needed of it
  return finish(noServer);
}
