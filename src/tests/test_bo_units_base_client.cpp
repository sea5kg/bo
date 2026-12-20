// The units of bo without the server — the base of the client on the wrapper of sea5kg (bo_client_database). What the
// cache of the files is moved to: the files are written, read back, replaced and removed; the updates of the base; a
// foreign base. An executable of its own, test_bo_units_base_client; the others are the files test_bo_units_*.cpp next
// to it. The exit code is 0 when every check passed.

#include <iostream>

#include "bo_client_database.h"
#include "bo_global.h"
#include "sqlite3.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {
namespace {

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

} // namespace

// ---------------------------------------------------------------------
// the base of the client on the wrapper of sea5kg (bo_client_database): what the cache of
// the files is moved to

void testClientDatabase() {
  std::string dir = prepareTestDir("test_bo_units/client_database");
  std::string error;
  std::shared_ptr<client_database> db = client_database::create(dir, "cache.db", error);
  check(db != nullptr && isFile(pathJoin(dir, "cache.db")), "create(): the base is made and opened");
  std::vector<file_info> files;
  bool fresh = db && db->get_file_infos(files, error) && files.empty();
  check(fresh, "a new base has no files");
  file_info first;
  first.path = "src/a.txt";
  first.required_sync = required_sync_state::update;
  first.md5 = "md5-a";
  first.size = 10;
  first.last_modify_sec = 1700000000;
  first.last_modify_ns = 123456789;
  first.version = 1;
  first.mode = 0644;
  bool added = db->add_file_info(first, error) && db->get_file_infos(files, error) && files.size() == 1 &&
               files[0] == first;
  check(added, "add_file_info(): the file is written and read back as it was");
  first.required_sync = required_sync_state::none;
  first.version = 2;
  bool replaced = db->add_file_info(first, error) && db->get_file_infos(files, error) && files.size() == 1 &&
                  files[0] == first;
  check(replaced, "add_file_info() of the file that is there already: its row is replaced");
  file_info second = first;
  second.path = "it's a 'quoted' \\ name.txt";
  second.required_sync = required_sync_state::remove;
  second.size = 5000000000ULL; // more than a 32-bit number
  second.mode = -1;
  bool quoted = db->add_file_info(second, error) && db->get_file_infos(files, error) && files.size() == 2 &&
                files[0] == second && files[1] == first;
  check(quoted, "a path with quotes and a size of more than 32 bits are kept; the list is sorted by the path");
  bool removed = db->remove_file_info("src/a.txt", error) && db->get_file_infos(files, error) && files.size() == 1 &&
                 files[0] == second;
  check(removed, "remove_file_info()");
  check(db->remove_file_info("no-such-file", error), "removing a file that is not there is not an error");
  std::vector<file_info> many;
  for (int i = 0; i < 500; i++) {
    file_info fi;
    fi.path = "dir/file-" + std::to_string(1000 + i) + ".txt";
    fi.required_sync = static_cast<required_sync_state>(i % 3);
    fi.md5 = md5_by_string(fi.path);
    fi.size = static_cast<uint64_t>(i);
    fi.last_modify_sec = 1700000000 + static_cast<uint64_t>(i);
    fi.last_modify_ns = 999;
    fi.version = i;
    fi.mode = 0600;
    many.push_back(fi);
  }
  bool all = db->set_file_infos(many, error) && db->get_file_infos(files, error) && files == many;
  check(all, "set_file_infos(): everything is replaced with the given files");
  db.reset(); // closed
  std::shared_ptr<client_database> again = client_database::create(dir, "cache.db", error);
  check(again && again->get_file_infos(files, error) && files == many,
        "the base is kept in the file: the same when it is opened again");
  // the base remembers what updates were installed
  std::string versions;
  {
    sqlite3 *raw = nullptr;
    if (sqlite3_open(pathJoin(dir, "cache.db").c_str(), &raw) == SQLITE_OK) {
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
  }
  check(versions == " initial->v001 v001->v002", "the base remembers the updates that were installed (db_version)");

  // a base of the client of an earlier version: the same table, required_sync as a text, no db_version
  makeRawBase(pathJoin(dir, "old.sqlite"),
              "CREATE TABLE files (path TEXT PRIMARY KEY, required_sync TEXT NOT NULL, md5 TEXT NOT NULL, "
              "size INTEGER NOT NULL, last_modify_sec INTEGER NOT NULL, last_modify_ns INTEGER NOT NULL, "
              "version INTEGER NOT NULL, mode INTEGER NOT NULL DEFAULT -1); "
              "INSERT INTO files VALUES ('old/none.txt', 'NONE', 'md5-1', 1, 10, 20, 3, 420), "
              "('old/update.txt', 'UPDATE', 'md5-2', 2, 11, 21, 4, -1), "
              "('old/delete.txt', 'DELETE', 'md5-3', 3, 12, 22, 5, 493);");
  std::shared_ptr<client_database> old = client_database::create(dir, "old.sqlite", error);
  bool moved = old && old->get_file_infos(files, error) && files.size() == 3 && files[0].path == "old/delete.txt" &&
               files[0].required_sync == required_sync_state::remove && files[0].mode == 493 &&
               files[1].path == "old/none.txt" && files[1].required_sync == required_sync_state::none &&
               files[2].path == "old/update.txt" && files[2].required_sync == required_sync_state::update &&
               files[2].md5 == "md5-2" && files[2].mode == -1;
  check(moved, "a base of an earlier version is brought to the new format: NONE / UPDATE / DELETE become numbers");

  // what can not be opened
  makeRawBase(pathJoin(dir, "foreign.sqlite"), "CREATE TABLE files (path TEXT, some_other_column TEXT);");
  std::shared_ptr<client_database> foreign = client_database::create(dir, "foreign.sqlite", error);
  check(foreign == nullptr && contains(error, "another program"),
        "a base of another format: nullptr with the reason");
  writeFile(pathJoin(dir, "text.sqlite"), "this is not a database\n");
  std::shared_ptr<client_database> text = client_database::create(dir, "text.sqlite", error);
  check(text == nullptr && contains(error, "Could not open"), "a file that is not a base: nullptr with the reason");
}
} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  // the bases are tried for what they keep, not for surviving a power loss: without the fsync
  // of every commit the test takes seconds, not half a minute
  bo::client_database::setFsyncOfCommits(false);
  std::cout << "=== bo units: the base of the client ===" << std::endl;

  testClientDatabase();

  TestServer noServer; // there is no server here: only the summary is needed of it
  return finish(noServer);
}
