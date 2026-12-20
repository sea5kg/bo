// The units of bo without the server — the base of the server on the wrapper of sea5kg (bo_server_database). What the
// cache of the files works through: the files, the disk in one transaction, the patterns, the updates of the base, a
// base of an earlier version, a base of another program. An executable of its own, test_bo_units_base_server; the
// others are the files test_bo_units_*.cpp next to it. The exit code is 0 when every check passed.

#include <iostream>

#include "bo_server_database.h"
#include "sqlite3.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {
namespace {

// ---------------------------------------------------------------------
// the base of the server on the wrapper of sea5kg (bo_server_database): what the cache of
// the files works through

// makes a base by hand, without the wrapper (a base of another version or another program)
void makeRawBase(const std::string &path, const std::string &sql) {
  sqlite3 *raw = nullptr;
  if (sqlite3_open(path.c_str(), &raw) == SQLITE_OK) {
    char *sqliteError = nullptr;
    sqlite3_exec(raw, sql.c_str(), nullptr, nullptr, &sqliteError);
    sqlite3_free(sqliteError);
    sqlite3_close(raw);
  }
}

// the updates the base remembers (the table db_version of the wrapper)
std::string installedUpdates(const std::string &path) {
  std::string versions;
  sqlite3 *raw = nullptr;
  if (sqlite3_open(path.c_str(), &raw) == SQLITE_OK) {
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(raw, "SELECT version_from || '->' || version_to FROM db_version ORDER BY rowid", -1,
                           &statement, nullptr) == SQLITE_OK) {
      while (sqlite3_step(statement) == SQLITE_ROW) {
        versions += " " + std::string(reinterpret_cast<const char *>(sqlite3_column_text(statement, 0)));
      }
      sqlite3_finalize(statement);
    }
    sqlite3_close(raw);
  }
  return versions;
}

bool sameFile(const server_file_info &a, const server_file_info &b) {
  return a.target_dir == b.target_dir && a.path == b.path && a.md5 == b.md5 && a.size == b.size &&
         a.updated_at == b.updated_at && a.client == b.client && a.mtime_sec == b.mtime_sec &&
         a.mtime_ns == b.mtime_ns;
}

} // namespace

void testServerDatabase() {
  std::string dir = unitsDir("server_database");
  std::string dbPath = pathJoin(dir, "cache.db");
  std::string error;
  std::shared_ptr<server_database> db = server_database::create_by_path(dbPath, error);
  check(db != nullptr && isFile(dbPath), "create_by_path(): the base is made and opened");
  std::vector<server_file_info> files;
  bool fresh = db && db->get_file_infos("/t", files, error) && files.empty();
  check(fresh, "a new base has no files");
  server_file_info first;
  first.target_dir = "/t";
  first.path = "src/a.txt";
  first.md5 = "md5-a";
  first.size = 10;
  first.updated_at = "2026-12-16 10:00:00";
  first.client = "client-1";
  first.mtime_sec = 1700000000;
  first.mtime_ns = 5;
  server_file_info second = first;
  second.path = "it's a 'quoted' \\ name.txt";
  second.size = 5000000000LL; // more than a 32-bit number
  second.client = "";
  second.mtime_sec = 1700000001;
  second.mtime_ns = 0;
  server_file_info other = first;
  other.target_dir = "/t2/"; // as the clients give it: with a '/' at the end it is another one
  bool added = db->add_file_info(first, error) && db->add_file_info(second, error) &&
               db->add_file_info(other, error) && db->get_file_infos("/t", files, error) && files.size() == 2 &&
               sameFile(files[0], second) && sameFile(files[1], first);
  check(added, withGot("add_file_info(): the files are written and read back as they were, sorted by the path; "
                       "the target directories do not mix", error));
  first.md5 = "md5-a2";
  check(db->add_file_info(first, error) && db->get_file_infos("/t", files, error) && files.size() == 2 &&
            sameFile(files[1], first),
        "add_file_info() of the file that is there already: its row is replaced");
  check(db->remove_file_info("/t", "src/a.txt", error) && db->get_file_infos("/t", files, error) &&
            files.size() == 1 && sameFile(files[0], second) && db->remove_file_info("/t", "no-such-file", error),
        "remove_file_info(); removing a file that is not there is not an error");
  int count = 0;
  int targets = 0;
  std::vector<std::string> dirs;
  bool counted = db->count(count, targets, error) && count == 2 && targets == 0 &&
                 db->get_target_dirs(dirs, error) && dirs == (std::vector<std::string>{"/t", "/t2/"});
  check(counted, "count() and get_target_dirs(): the files of both directories, nothing read from the disk yet");

  // the files of the disk: the row of 'second' remembers the same time of modification, so
  // it is not read; a changed one is read and keeps its client; a new one is read; one that
  // can not be read is left out
  server_file_info changed = first;
  changed.path = "changed.txt";
  changed.client = "client-x";
  changed.mtime_sec = 100;
  changed.mtime_ns = 0;
  db->add_file_info(changed, error);
  std::vector<server_disk_file> disk;
  auto onDisk = [&disk](const std::string &path, long long sec, long long ns) {
    server_disk_file file;
    file.path = path;
    file.full = "/disk/" + path;
    file.mtime_sec = sec;
    file.mtime_ns = ns;
    file.updated_at = "2026-12-16 12:00:00";
    disk.push_back(file);
  };
  onDisk("changed.txt", 200, 0);
  onDisk("gone.txt", 300, 0);
  onDisk("new.txt", 400, 1);
  onDisk(second.path, second.mtime_sec, second.mtime_ns);
  int read = 0;
  server_disk_reader reader = [&read](const std::string &full, std::string &md5, long long &size) {
    read++;
    md5 = "md5-of " + full;
    size = 7;
    return full != "/disk/gone.txt"; // it is being written now, or it is gone
  };
  bool scanned = true;
  bool applied = db->is_scanned("/t", scanned, error) && !scanned &&
                 db->apply_disk_files("/t", disk, true, "2026-12-16 11:00:00", reader, error) &&
                 db->get_file_infos("/t", files, error);
  server_file_info fromDisk = changed;
  fromDisk.md5 = "md5-of /disk/changed.txt";
  fromDisk.size = 7;
  fromDisk.updated_at = "2026-12-16 12:00:00";
  fromDisk.mtime_sec = 200;
  fromDisk.mtime_ns = 0;
  server_file_info made = fromDisk;
  made.path = "new.txt";
  made.client = "";
  made.md5 = "md5-of /disk/new.txt";
  made.mtime_sec = 400;
  made.mtime_ns = 1;
  check(applied && read == 3 && files.size() == 3 && sameFile(files[0], fromDisk) && sameFile(files[1], second) &&
            sameFile(files[2], made),
        withGot("apply_disk_files(): what did not change is not read, what changed keeps its client, "
                "what can not be read is left out", error));
  check(db->is_scanned("/t", scanned, error) && scanned,
        "apply_disk_files() with markScanned: the directory is read since then");

  // the patterns of 'bo ignore'
  std::vector<std::string> patterns = {"*.log", "build/"};
  std::vector<std::string> kept;
  bool withPatterns = db->set_ignore_patterns("/t", patterns, {"new.txt"}, error) &&
                      db->get_ignore_patterns("/t", kept, error) && kept == patterns &&
                      db->get_file_infos("/t", files, error) && files.size() == 2 &&
                      db->is_scanned("/t", scanned, error) && scanned;
  check(withPatterns, withGot("set_ignore_patterns(): the patterns are kept, the forgotten files are removed, "
                              "the time of the reading stays", error));
  bool onlyPatterns = db->set_ignore_patterns("/t2/", {"*.tmp"}, {}, error) &&
                      db->get_ignore_patterns("/t2/", kept, error) &&
                      kept == std::vector<std::string>{"*.tmp"} && db->is_scanned("/t2/", scanned, error) &&
                      !scanned && db->count(count, targets, error) && targets == 2;
  check(onlyPatterns, "... a directory known by the patterns of its client only is not read: the time stays empty");
  check(db->set_ignore_patterns("/t2/", {}, {}, error) && db->get_ignore_patterns("/t2/", kept, error) &&
            kept.empty(),
        "patterns that are none: the directory keeps its row and has no patterns");
  check(installedUpdates(dbPath) == " initial->v001 v001->v002",
        "the base remembers the updates that were installed (db_version)");
  db.reset(); // closed
  std::shared_ptr<server_database> again = server_database::create_by_path(dbPath, error);
  check(again && again->get_file_infos("/t", files, error) && files.size() == 2 && sameFile(files[0], fromDisk) &&
            again->get_ignore_patterns("/t", kept, error) && kept == patterns,
        "the base is kept in the file: the same when it is opened again");

  // a base of the server of an earlier version: no db_version, 'files' without the time of
  // modification, 'targets' without the patterns
  std::string oldPath = pathJoin(dir, "old.db");
  makeRawBase(oldPath,
              "CREATE TABLE files (target_dir TEXT NOT NULL, path TEXT NOT NULL, md5 TEXT NOT NULL, "
              "size INTEGER NOT NULL, updated_at TEXT NOT NULL, client TEXT NOT NULL, "
              "PRIMARY KEY (target_dir, path)); "
              "CREATE TABLE targets (target_dir TEXT PRIMARY KEY, scanned_at TEXT NOT NULL); "
              "INSERT INTO files VALUES ('/old/target', 'x.txt', 'md5-x', 3, '2026-12-05 10:00:00', 'client-x');");
  server_file_info oldRow = first;
  oldRow.target_dir = "/old/target";
  oldRow.path = "x.txt";
  oldRow.md5 = "md5-x";
  oldRow.size = 3;
  oldRow.updated_at = "2026-12-05 10:00:00";
  oldRow.client = "client-x";
  oldRow.mtime_sec = 0;
  oldRow.mtime_ns = 0;
  std::shared_ptr<server_database> old = server_database::create_by_path(oldPath, error);
  bool migrated = old && old->get_file_infos("/old/target", files, error) && files.size() == 1 &&
                  sameFile(files[0], oldRow) && old->add_file_info(second, error) &&
                  old->set_ignore_patterns("/old/target", {"*.tmp"}, {}, error) &&
                  installedUpdates(oldPath) == " initial->v001 v001->v002";
  check(migrated, withGot("a base of an earlier version is opened: the columns it lacks are added by the updates, "
                          "the rows stay", error));

  // a base of another program, and a file that is not a base at all
  std::string foreign = pathJoin(dir, "foreign.db");
  makeRawBase(foreign, "CREATE TABLE files (id INTEGER PRIMARY KEY, name TEXT); INSERT INTO files VALUES (1, 'a');");
  std::shared_ptr<server_database> no = server_database::create_by_path(foreign, error);
  check(!no && contains(error, "Could not open the base") && contains(error, "another program") &&
            installedUpdates(foreign).empty(),
        withGot("a base of another program: it is refused, the reason is named, nothing is written into it", error));
  std::string text = pathJoin(dir, "text.db");
  writeFile(text, "this is not a database\n");
  no = server_database::create_by_path(text, error);
  check(!no && contains(error, "not a database"), "a file that is not a base at all: the reason of sqlite");
}
} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  // the bases are tried for what they keep, not for surviving a power loss: without the fsync
  // of every commit the test takes seconds, not half a minute
  bo::server_database::setFsyncOfCommits(false);
  std::cout << "=== bo units: the base of the server ===" << std::endl;

  testServerDatabase();

  TestServer noServer; // there is no server here: only the summary is needed of it
  return finish(noServer);
}
