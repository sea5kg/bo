/**********************************************************************************
 *
 * bo v0.2.3
 *
 * ______
 * ___  /_______    ____________  _______________
 * __  __ \  __ \   __  ___/_  / / /_  __ \  ___/
 * _  /_/ / /_/ /   _(__  )_  /_/ /_  / / / /__
 * /_.___/\____/    /____/ _\__, / /_/ /_/\___/
 *                         /____/
 *
 * MIT License
 *
 * Copyright (c) 2025-2026 Evgenii Sopov
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Original repository: https://github.com/sea5kg/bo
 *
 ***********************************************************************************/

#include "sea5kg_sqlite3_wrapper.h"
#include "bo_server_database.h"

#include <map>

#include "bo/utils/bo_utils.h"

// The name of the base in the registry of the updates: the first argument of the macros
// below has to be the same word
constexpr char SERVER_DATABASE_NAME[] = "server_database";

namespace {

// does every commit make the disk flush the base? (server_database::setFsyncOfCommits)
bool g_fsync_of_commits = true;

// The columns the tables had before the wrapper came (the server of version 0.2.1): a table 'files'
// or 'targets' without them is a base of another program
const char *FILE_COLUMNS[] = {"target_dir", "path", "md5", "size", "updated_at", "client"};
const char *TARGET_COLUMNS[] = {"target_dir", "scanned_at"};

// has the table every column of ours? (the names are ours: they go into the text as they are)
bool tableIsOurs(
    sea5kg::sqlite3_wrapper::database_file *db, const char *table, const char **columns, int count, bool &ours,
    std::string &error
) {
  std::string sql = std::string("SELECT COUNT(*) FROM pragma_table_info('") + table + "') WHERE name IN (";
  for (int i = 0; i < count; i++) {
    sql += std::string(i == 0 ? "'" : ", '") + columns[i] + "'";
  }
  sql += ")";
  long long found = 0;
  if (!db->select_sum_or_count(sql, {}, found, error)) {
    return false;
  }
  ours = found == count;
  return true;
}

// adds the column when the table has it not (a base of an earlier version)
bool addColumnWhenMissing(
    sea5kg::sqlite3_wrapper::database_file *db, const char *table, const char *column, const char *definition,
    std::string &error
) {
  long long found = 0;
  std::string sql =
      std::string("SELECT COUNT(*) FROM pragma_table_info('") + table + "') WHERE name = '" + column + "'";
  if (!db->select_sum_or_count(sql, {}, found, error)) {
    return false;
  }
  return found == 1 ||
         db->execute_queries(std::string("ALTER TABLE ") + table + " ADD COLUMN " + definition + ";", error);
}

} // namespace

// prepare updates

CLASS_DATABASE_UPDATE_BEGIN(server_database, initial, v001, "The tables of the cache of the files") {
  // files: one row for every file of every target directory, with the time of its modification
  // on the disk — so that a file made or changed on the server itself (a build) is noticed;
  // targets: the target directories, when they were read from the disk the last time, and
  // the patterns of 'bo ignore' their clients sent
  return db->execute_queries(
    "CREATE TABLE IF NOT EXISTS files ("
    "  target_dir TEXT NOT NULL,"
    "  path TEXT NOT NULL,"
    "  md5 TEXT NOT NULL,"
    "  size INTEGER NOT NULL,"
    "  updated_at TEXT NOT NULL,"
    "  client TEXT NOT NULL,"
    "  mtime_sec INTEGER NOT NULL DEFAULT 0,"
    "  mtime_ns INTEGER NOT NULL DEFAULT 0,"
    "  PRIMARY KEY (target_dir, path)"
    ");"
    "CREATE TABLE IF NOT EXISTS targets ("
    "  target_dir TEXT PRIMARY KEY,"
    "  scanned_at TEXT NOT NULL,"
    "  ignore_patterns TEXT NOT NULL DEFAULT ''"
    ");",
    error
  );
}
CLASS_DATABASE_UPDATE_END()

// The bases the server made before the wrapper came have no db_version: for them the first
// update changes nothing (the tables are there already) and this one adds the columns they
// lack. A table 'files' or 'targets' without our columns is a base of another program: it is
// refused
CLASS_DATABASE_UPDATE_BEGIN(server_database, v001, v002, "The columns of the bases of the earlier versions") {
  bool ours = false;
  if (!tableIsOurs(db, "files", FILE_COLUMNS, 6, ours, error)) {
    return false;
  }
  if (!ours) {
    error = "the table 'files' of the base has not the columns of bo: it looks like a base of another program";
    return false;
  }
  if (!tableIsOurs(db, "targets", TARGET_COLUMNS, 2, ours, error)) {
    return false;
  }
  if (!ours) {
    error = "the table 'targets' of the base has not the columns of bo: it looks like a base of another program";
    return false;
  }
  return addColumnWhenMissing(db, "files", "mtime_sec", "mtime_sec INTEGER NOT NULL DEFAULT 0", error) &&
         addColumnWhenMissing(db, "files", "mtime_ns", "mtime_ns INTEGER NOT NULL DEFAULT 0", error) &&
         addColumnWhenMissing(db, "targets", "ignore_patterns", "ignore_patterns TEXT NOT NULL DEFAULT ''", error);
}
CLASS_DATABASE_UPDATE_END()

namespace bo {

namespace {

// The wrapper repeats the whole SQL in its errors (cut to 200 signs): a long text is cut more
std::string shortError(const std::string &error) {
  return error.size() > 300 ? error.substr(0, 300) + "..." : error;
}

// the reason of a failure: what was done and what the wrapper says
bool failed(const std::string &what, std::string &error) {
  error = what + ": " + shortError(error);
  return false;
}

using sea5kg::sqlite3_wrapper::query_param;
using sea5kg::sqlite3_wrapper::rows_iterator;

constexpr const char *SELECT_FILES =
    "SELECT path, md5, size, updated_at, client, mtime_sec, mtime_ns FROM files WHERE target_dir = ? ORDER BY path";

// what a row remembers about the file on the disk
constexpr const char *SELECT_TIMES = "SELECT path, client, mtime_sec, mtime_ns FROM files WHERE target_dir = ?";

// one statement with parameters: the values go through '?', nothing is glued into the text
constexpr const char *INSERT_FILE =
    "INSERT OR REPLACE INTO files (target_dir, path, md5, size, updated_at, client, mtime_sec, mtime_ns) "
    "VALUES (?, ?, ?, ?, ?, ?, ?, ?)";
constexpr const char *DELETE_FILE = "DELETE FROM files WHERE target_dir = ? AND path = ?";

// the time of the reading is set, the patterns of the clients stay as they are
constexpr const char *KEEP_SCANNED =
    "INSERT INTO targets (target_dir, scanned_at, ignore_patterns) VALUES (?, ?, '') "
    "ON CONFLICT(target_dir) DO UPDATE SET scanned_at = excluded.scanned_at";

// the patterns are set, the time of the reading stays as it is (a directory that was not read
// yet keeps "")
constexpr const char *KEEP_PATTERNS =
    "INSERT INTO targets (target_dir, scanned_at, ignore_patterns) VALUES (?, '', ?) "
    "ON CONFLICT(target_dir) DO UPDATE SET ignore_patterns = excluded.ignore_patterns";

// the parameters of INSERT_FILE for the file
std::vector<query_param> fileParams(const server_file_info &fi) {
  return {query_param(fi.target_dir), query_param(fi.path),      query_param(fi.md5),       query_param(fi.size),
          query_param(fi.updated_at), query_param(fi.client),    query_param(fi.mtime_sec), query_param(fi.mtime_ns)};
}

// what the row of a file remembers about the file on the disk
struct RowTimes {
  std::string client;
  long long mtimeSec = 0;
  long long mtimeNs = 0;
};

// the patterns as one text of the base: one per line — and back
std::string patternsText(const std::vector<std::string> &patterns) {
  std::string text;
  for (const std::string &pattern : patterns) {
    text += pattern + "\n";
  }
  return text;
}

std::vector<std::string> patternsOf(const std::string &text) {
  std::vector<std::string> patterns;
  for (const std::string &pattern : split(text, '\n')) {
    if (!pattern.empty()) {
      patterns.push_back(pattern);
    }
  }
  return patterns;
}

} // namespace

class server_database_impl : public server_database {
public:
  explicit server_database_impl(std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db) : m_db(db) {
  }

  bool get_file_infos(
      const std::string &targetDir, std::vector<server_file_info> &files, std::string &error
  ) override {
    files.clear();
    error.clear();
    std::shared_ptr<rows_iterator> row = m_db->select_rows(SELECT_FILES, {targetDir}, error);
    if (row == nullptr) {
      // the wrapper names the reason; it is "Database not opened" when the base is closed
      return failed("Could not read the files of " + targetDir + " from the base", error);
    }
    while (row->next()) {
      server_file_info fi;
      fi.target_dir = targetDir;
      fi.path = row->as_string(0);
      fi.md5 = row->as_string(1);
      fi.size = row->as_int64(2);
      fi.updated_at = row->as_string(3);
      fi.client = row->as_string(4);
      fi.mtime_sec = row->as_int64(5);
      fi.mtime_ns = row->as_int64(6);
      files.push_back(fi);
    }
    return true;
  }

  bool add_file_info(const server_file_info &fi, std::string &error) override {
    error.clear();
    if (!m_db->execute_query(INSERT_FILE, fileParams(fi), error)) {
      return failed("Could not write the file " + fi.path + " of " + fi.target_dir + " into the base", error);
    }
    return true;
  }

  bool remove_file_info(const std::string &targetDir, const std::string &path, std::string &error) override {
    error.clear();
    if (!m_db->execute_query(DELETE_FILE, {targetDir, path}, error)) {
      return failed("Could not remove the file " + path + " of " + targetDir + " from the base", error);
    }
    return true;
  }

  bool apply_disk_files(
      const std::string &targetDir, const std::vector<server_disk_file> &files, bool markScanned,
      const std::string &scannedAt, const server_disk_reader &reader, std::string &error
  ) override {
    error.clear();
    // Everything in one transaction. A row that a synchronization writes meanwhile waits for
    // the lock and comes after: it is the newest one. Nothing is forgotten here
    if (!m_db->begin_transaction(error)) {
      return failed("Could not start bringing the base in line with the disk", error);
    }
    std::shared_ptr<rows_iterator> row = m_db->select_rows(SELECT_TIMES, {targetDir}, error);
    if (row == nullptr) {
      return undone("Could not read the files of " + targetDir + " from the base", error);
    }
    std::map<std::string, RowTimes> known;
    while (row->next()) {
      RowTimes times;
      times.client = row->as_string(1);
      times.mtimeSec = row->as_int64(2);
      times.mtimeNs = row->as_int64(3);
      known[row->as_string(0)] = times;
    }
    row.reset(); // the reading is over before the writing starts
    for (const server_disk_file &file : files) {
      auto it = known.find(file.path);
      if (it != known.end() && it->second.mtimeSec == file.mtime_sec && it->second.mtimeNs == file.mtime_ns) {
        continue; // the file did not change since it was read or received: nothing to read
      }
      server_file_info fi;
      fi.target_dir = targetDir;
      fi.path = file.path;
      fi.updated_at = file.updated_at;
      fi.client = it != known.end() ? it->second.client : "";
      fi.mtime_sec = file.mtime_sec;
      fi.mtime_ns = file.mtime_ns;
      if (!reader(file.full, fi.md5, fi.size)) {
        continue; // it is being written now, or it is gone: the next refresh sees it
      }
      if (!m_db->execute_query(INSERT_FILE, fileParams(fi), error)) {
        return undone("Could not remember the file " + file.path + " of " + targetDir + " in the base", error);
      }
    }
    if (markScanned && !m_db->execute_query(KEEP_SCANNED, {targetDir, scannedAt}, error)) {
      return undone("Could not mark " + targetDir + " as read in the base", error);
    }
    return done("Could not bring the base in line with the disk", error);
  }

  bool is_scanned(const std::string &targetDir, bool &scanned, std::string &error) override {
    error.clear();
    std::shared_ptr<rows_iterator> row =
        m_db->select_rows("SELECT scanned_at FROM targets WHERE target_dir = ?", {targetDir}, error);
    if (row == nullptr) {
      return failed("Could not look " + targetDir + " up in the base", error);
    }
    scanned = row->next() && !row->as_string(0).empty();
    return true;
  }

  bool set_ignore_patterns(
      const std::string &targetDir, const std::vector<std::string> &patterns,
      const std::vector<std::string> &forgotten, std::string &error
  ) override {
    error.clear();
    if (!m_db->begin_transaction(error)) {
      return failed("Could not start keeping the patterns of " + targetDir + " in the base", error);
    }
    bool kept = m_db->execute_query(KEEP_PATTERNS, {targetDir, patternsText(patterns)}, error);
    for (const std::string &path : forgotten) {
      if (kept) {
        kept = m_db->execute_query(DELETE_FILE, {targetDir, path}, error);
      }
    }
    return kept ? done("Could not keep the patterns of " + targetDir + " in the base", error)
                : undone("Could not keep the patterns of " + targetDir + " in the base", error);
  }

  bool get_ignore_patterns(
      const std::string &targetDir, std::vector<std::string> &patterns, std::string &error
  ) override {
    error.clear();
    patterns.clear();
    std::shared_ptr<rows_iterator> row =
        m_db->select_rows("SELECT ignore_patterns FROM targets WHERE target_dir = ?", {targetDir}, error);
    if (row == nullptr) {
      return failed("Could not read the patterns of " + targetDir + " from the base", error);
    }
    if (row->next()) {
      patterns = patternsOf(row->as_string(0));
    }
    return true;
  }

  bool get_target_dirs(std::vector<std::string> &dirs, std::string &error) override {
    error.clear();
    dirs.clear();
    std::shared_ptr<rows_iterator> row =
        m_db->select_rows("SELECT target_dir FROM files UNION SELECT target_dir FROM targets ORDER BY 1", {}, error);
    if (row == nullptr) {
      return failed("Could not read the target directories from the base", error);
    }
    while (row->next()) {
      dirs.push_back(row->as_string(0));
    }
    return true;
  }

  bool count(int &files, int &targets, std::string &error) override {
    error.clear();
    files = 0;
    targets = 0;
    std::shared_ptr<rows_iterator> row =
        m_db->select_rows("SELECT (SELECT COUNT(*) FROM files), (SELECT COUNT(*) FROM targets)", {}, error);
    if (row == nullptr) {
      return failed("Could not count the files of the base", error);
    }
    if (row->next()) {
      files = static_cast<int>(row->as_int64(0));
      targets = static_cast<int>(row->as_int64(1));
    }
    return true;
  }

private:
  // The transaction is over: the changes are committed. Returns false with the reason
  bool done(const std::string &what, std::string &error) {
    if (!m_db->commit(error)) {
      return undone(what, error); // the transaction may be open still
    }
    return true;
  }

  // everything since the start of the transaction is undone; the reason of the change is
  // named, not of the undo
  bool undone(const std::string &what, std::string &error) {
    std::string errorOfUndo;
    m_db->rollback(errorOfUndo);
    return failed(what, error);
  }

  std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> m_db;
};

std::shared_ptr<server_database> server_database::create_by_path(const std::string &filepath, std::string &error) {
  error.clear();
  std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db =
      sea5kg::sqlite3_wrapper::database_file::create_by_path(SERVER_DATABASE_NAME, filepath);
  if (!db->open(error)) {
    error = "Could not open the base " + db->filepath() + ": " + shortError(error);
    return nullptr;
  }
  if (!g_fsync_of_commits && !db->execute_queries("PRAGMA synchronous = OFF;", error)) {
    error = "Could not switch the fsync of the commits off in the base " + db->filepath() + ": " + shortError(error);
    return nullptr;
  }
  return std::make_shared<server_database_impl>(db);
}

void server_database::setFsyncOfCommits(bool enabled) {
  g_fsync_of_commits = enabled;
}

} // namespace bo
