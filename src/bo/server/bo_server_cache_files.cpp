/**********************************************************************************
 *
 * bo v0.2.1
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

#include "bo_server_cache_files.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <set>

#include "bo/bo_ignore.h"
#include "bo/utils/bo_sqlite.h"
#include "bo/utils/bo_utils.h"
#include "sqlite3.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

// a row of the table 'files' for one file (the synchronizations replace the row of a file)
constexpr const char *INSERT_FILE_SQL =
    "INSERT OR REPLACE INTO files (target_dir, path, md5, size, updated_at, client, mtime_sec, mtime_ns) "
    "VALUES (?, ?, ?, ?, ?, ?, ?, ?)";

constexpr const char *SELECT_FILE_SQL = "SELECT path, md5, size, updated_at, client FROM files";

// "YYYY-MM-DD HH:MM:SS" in UTC
std::string utcTimeText(std::time_t seconds) {
  std::tm tmValue = {};
#ifdef _WIN32
  gmtime_s(&tmValue, &seconds);
#else
  gmtime_r(&seconds, &tmValue);
#endif
  char text[32] = {0};
  std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tmValue);
  return text;
}

std::string nowText() {
  return utcTimeText(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
}

// binds the row of a file to the statement of INSERT_FILE_SQL
bool bindFile(
    SqliteStatement &statement, const std::string &targetDir, const std::string &path, const std::string &md5,
    long long size, const std::string &updatedAt, const std::string &client, long long mtimeSec, long long mtimeNs
) {
  return statement.bindText(1, targetDir) && statement.bindText(2, path) && statement.bindText(3, md5) &&
         statement.bindNumber(4, size) && statement.bindText(5, updatedAt) && statement.bindText(6, client) &&
         statement.bindNumber(7, mtimeSec) && statement.bindNumber(8, mtimeNs);
}

// the current row of SELECT_FILE_SQL as a file
CachedFile currentFile(sqlite3_stmt *statement) {
  CachedFile file;
  file.path = sqliteColumnText(statement, 0);
  file.md5 = sqliteColumnText(statement, 1);
  file.size = sqlite3_column_int64(statement, 2);
  file.updatedAt = sqliteColumnText(statement, 3);
  file.client = sqliteColumnText(statement, 4);
  return file;
}

// reads the rows of SELECT_FILE_SQL (with the parameters bound) into files
bool readFileRows(SqliteStatement &statement, std::vector<CachedFile> &files) {
  files.clear();
  if (!statement.prepared()) {
    return false;
  }
  int result = 0;
  while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
    files.push_back(currentFile(statement.get()));
  }
  return result == SQLITE_DONE;
}

// a file as it is on the disk
struct OnDisk {
  std::string path; // relative to the target directory, '/' as the separator
  std::string full; // on the disk
  long long mtimeSec = 0;
  long long mtimeNs = 0;
};

// is it a temporary file of the server itself ('.bo-*.tmp': a file being received now)?
bool isTemporaryFile(const std::string &path) {
  std::string name = fs::u8path(path).filename().u8string();
  return startsWith(name, ".bo-") && name.size() > 8 && name.compare(name.size() - 4, 4, ".tmp") == 0;
}

// The regular files of the directory dir, recursively ('.git' is skipped like by the
// client), with their time of modification — the content is not read. The paths are relative
// to root, the target directory (dir is the root itself, or a directory inside it). A file
// whose time can not be read is left out, and so is everything under the patterns of the
// client (such a directory is not even looked into). Returns false with the error when the
// directory can not be read
bool listFilesOnDisk(
    const std::string &dir, const std::string &rootDir, const BoIgnore &ignore, std::vector<OnDisk> &files,
    std::string &error
) {
  std::error_code ec;
  fs::path root = fs::u8path(rootDir);
  fs::recursive_directory_iterator it(fs::u8path(dir), fs::directory_options::skip_permission_denied, ec);
  fs::recursive_directory_iterator end;
  while (!ec && it != end) {
    std::error_code ec2;
    bool isDirEntry = it->is_directory(ec2);
    std::error_code ec3;
    fs::path rel = fs::relative(it->path(), root, ec3);
    std::string relPath = ec3 ? "" : rel.generic_u8string();
    if (!ec2 && !ec3 && !relPath.empty()) {
      if (isDirEntry) {
        if (relPath == ".git" || ignore.matches(relPath, true)) {
          it.disable_recursion_pending(); // the whole directory is not the business of the cache
        }
      } else if (
          !ignore.isIgnored(relPath, false) && it->is_regular_file(ec2) && !ec2 && !isTemporaryFile(relPath)
      ) {
        OnDisk file;
        file.path = relPath;
        file.full = it->path().u8string();
        if (fileMtime(file.full, file.mtimeSec, file.mtimeNs)) {
          files.push_back(file);
        }
      }
    }
    it.increment(ec);
  }
  if (ec) {
    error = "Could not read the directory " + dir + ": " + ec.message();
    return false;
  }
  std::sort(files.begin(), files.end(), [](const OnDisk &a, const OnDisk &b) { return a.path < b.path; });
  return true;
}

// has the table the column? (a base of an earlier version may lack it)
bool hasColumn(sqlite3 *db, const char *table, const char *column) {
  SqliteStatement statement(db, "SELECT COUNT(*) FROM pragma_table_info(?) WHERE name = ?");
  return statement.bind({table, column}) && sqlite3_step(statement.get()) == SQLITE_ROW &&
         sqlite3_column_int(statement.get(), 0) == 1;
}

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

// the current row of "SELECT md5, client, mtime_sec, mtime_ns FROM files ...": is the file
// on the disk the one the row remembers?
bool rowIsCurrent(sqlite3_stmt *statement, const OnDisk &file) {
  return sqlite3_column_int64(statement, 2) == file.mtimeSec && sqlite3_column_int64(statement, 3) == file.mtimeNs;
}

// Brings the listed files of the disk into the cache (the lock of the cache is held by the
// caller). markRead: the target directory is marked as read from the disk (a whole refresh;
// one under a path does not mark anything — the time of the reading of the directory stays)
bool applyDisk(
    sqlite3 *db, const std::string &targetDir, const std::vector<OnDisk> &files, bool markRead, std::string &error
) {
  if (db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  // Everything in one transaction. A row that a synchronization writes meanwhile waits for
  // the lock and comes after: it is the newest one. Nothing is forgotten here
  SqliteTransaction transaction(db);
  if (!transaction.started()) {
    error = std::string("Could not start bringing the cache in line with the disk: ") + sqlite3_errmsg(db);
    return false;
  }
  SqliteStatement known(db, "SELECT md5, client, mtime_sec, mtime_ns FROM files WHERE target_dir = ? AND path = ?");
  SqliteStatement write(db, INSERT_FILE_SQL);
  if (!known.prepared() || !write.prepared()) {
    error = std::string("Could not prepare the statements of the cache: ") + sqlite3_errmsg(db);
    return false; // the transaction is undone by its destructor
  }
  std::set<std::string> onDisk;
  for (const OnDisk &file : files) {
    onDisk.insert(file.path);
    known.bind({targetDir, file.path});
    bool current = false;
    std::string client;
    if (sqlite3_step(known.get()) == SQLITE_ROW) {
      current = rowIsCurrent(known.get(), file);
      client = sqliteColumnText(known.get(), 1);
    }
    known.reset();
    if (current) {
      continue; // the file did not change since it was read or received: nothing to read
    }
    std::string md5;
    long long size = 0;
    if (!md5_of_file(file.full, md5) || !fileSize(file.full, size)) {
      continue; // it is being written now, or it is gone: the next refresh sees it
    }
    std::string updatedAt = utcTimeText(static_cast<std::time_t>(file.mtimeSec));
    if (!bindFile(write, targetDir, file.path, md5, size, updatedAt, client, file.mtimeSec, file.mtimeNs) ||
        !write.run(error)) {
      error = "Could not remember the file " + file.path + " of " + targetDir + ": " +
              (error.empty() ? write.errorText() : error);
      return false;
    }
    write.reset();
    error.clear();
  }
  if (markRead) {
    // the patterns of the client that are kept for the directory stay as they are
    SqliteStatement mark(db,
                         "INSERT INTO targets (target_dir, scanned_at, ignore_patterns) VALUES (?, ?, '') "
                         "ON CONFLICT(target_dir) DO UPDATE SET scanned_at = excluded.scanned_at");
    if (!mark.bind({targetDir, nowText()}) || !mark.run(error)) {
      error = "Could not mark " + targetDir + " as read: " + error;
      return false;
    }
  }
  transaction.commit();
  return true;
}

} // namespace

// ---------------------------------------------------------------------
// open / close

BoServerCacheFiles::BoServerCacheFiles() {
}

BoServerCacheFiles::~BoServerCacheFiles() {
  close();
}

bool BoServerCacheFiles::open(const std::string &dbPath, std::string &error) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db != nullptr) {
    error = "The cache " + m_path + " is opened already";
    return false;
  }
  sqlite3 *db = nullptr;
  if (!openSqlite(dbPath, db, error)) {
    return false;
  }
  // files: one row for every file of every target directory, with the time of its modification
  // on the disk — so that a file made or changed on the server itself (a build) is noticed;
  // targets: the target directories, when they were read from the disk the last time, and
  // the patterns of 'bo ignore' their clients sent
  const char *createTables =
      "CREATE TABLE IF NOT EXISTS files ("
      "target_dir TEXT NOT NULL, "
      "path TEXT NOT NULL, "
      "md5 TEXT NOT NULL, "
      "size INTEGER NOT NULL, "
      "updated_at TEXT NOT NULL, "
      "client TEXT NOT NULL, "
      "mtime_sec INTEGER NOT NULL DEFAULT 0, "
      "mtime_ns INTEGER NOT NULL DEFAULT 0, "
      "PRIMARY KEY (target_dir, path));"
      "CREATE TABLE IF NOT EXISTS targets ("
      "target_dir TEXT PRIMARY KEY, "
      "scanned_at TEXT NOT NULL, "
      "ignore_patterns TEXT NOT NULL DEFAULT '');";
  char *sqliteError = nullptr;
  bool ok = sqlite3_exec(db, createTables, nullptr, nullptr, &sqliteError) == SQLITE_OK;
  const char *addColumns[] = {
      "ALTER TABLE files ADD COLUMN mtime_sec INTEGER NOT NULL DEFAULT 0",
      "ALTER TABLE files ADD COLUMN mtime_ns INTEGER NOT NULL DEFAULT 0",
  };
  const char *columnNames[] = {"mtime_sec", "mtime_ns"};
  for (int i = 0; ok && i < 2; i++) {
    if (!hasColumn(db, "files", columnNames[i])) { // a base of an earlier version
      ok = sqlite3_exec(db, addColumns[i], nullptr, nullptr, &sqliteError) == SQLITE_OK;
    }
  }
  if (ok && !hasColumn(db, "targets", "ignore_patterns")) {
    ok = sqlite3_exec(db, "ALTER TABLE targets ADD COLUMN ignore_patterns TEXT NOT NULL DEFAULT ''", nullptr, nullptr,
                      &sqliteError) == SQLITE_OK;
  }
  if (!ok) {
    error = "Could not create the tables of " + dbPath + ": " +
            (sqliteError != nullptr ? sqliteError : sqlite3_errmsg(db));
    sqlite3_free(sqliteError);
    sqlite3_close(db);
    return false;
  }
  m_db = db;
  m_path = dbPath;
  return true;
}

void BoServerCacheFiles::close() {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db != nullptr) {
    sqlite3_close_v2(m_db);
    m_db = nullptr;
  }
  m_path.clear();
}

// ---------------------------------------------------------------------
// the changes made by the synchronizations

bool BoServerCacheFiles::updated(
    const std::string &targetDir, const std::string &path, const std::string &md5, long long size,
    long long mtimeSec, long long mtimeNs, const std::string &client, std::string &error
) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  SqliteStatement statement(m_db, INSERT_FILE_SQL);
  if (!bindFile(statement, targetDir, path, md5, size, nowText(), client, mtimeSec, mtimeNs)) {
    error = std::string("Could not prepare the writing into the cache: ") + statement.errorText();
    return false;
  }
  if (!statement.run(error)) {
    error = "Could not remember the file " + path + ": " + error;
    return false;
  }
  return true;
}

bool BoServerCacheFiles::deleted(const std::string &targetDir, const std::string &path, std::string &error) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  SqliteStatement statement(m_db, "DELETE FROM files WHERE target_dir = ? AND path = ?");
  if (!statement.bind({targetDir, path})) {
    error = std::string("Could not prepare the deleting from the cache: ") + statement.errorText();
    return false;
  }
  if (!statement.run(error)) {
    error = "Could not forget the file " + path + ": " + error;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------
// the disk

bool BoServerCacheFiles::refresh(const std::string &targetDir, std::string &error) {
  // The disk is listed without the lock: it may take a while. The patterns of the client
  // are applied: what matches them is not read
  BoIgnore ignore;
  ignore.setPatterns(ignorePatterns(targetDir));
  std::vector<OnDisk> files;
  if (isDir(targetDir) && !listFilesOnDisk(targetDir, targetDir, ignore, files, error)) {
    return false;
  }
  std::lock_guard<std::mutex> lock(m_mutex);
  return applyDisk(m_db, targetDir, files, true, error);
}

bool BoServerCacheFiles::refreshUnder(const std::string &targetDir, const std::string &path, std::string &error) {
  BoIgnore ignore;
  ignore.setPatterns(ignorePatterns(targetDir));
  std::vector<OnDisk> files;
  fs::path rel = fs::u8path(path).lexically_normal();
  std::string full = (fs::u8path(targetDir) / rel).u8string();
  std::string relPath = rel.generic_u8string();
  if (isFile(full)) { // one file
    OnDisk file;
    file.path = relPath;
    file.full = full;
    if (!ignore.isIgnored(relPath, false) && !isTemporaryFile(relPath) &&
        fileMtime(full, file.mtimeSec, file.mtimeNs)) {
      files.push_back(file);
    }
  } else if (isDir(full)) { // the directory with everything inside it
    if (!listFilesOnDisk(full, targetDir, ignore, files, error)) {
      return false;
    }
  }
  // nothing is there: there is nothing to bring in line
  std::lock_guard<std::mutex> lock(m_mutex);
  return applyDisk(m_db, targetDir, files, false, error);
}

bool BoServerCacheFiles::scan(const std::string &targetDir, bool &read, std::string &error) {
  read = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_db == nullptr) {
      error = "The cache is not opened";
      return false;
    }
    SqliteStatement lookup(m_db, "SELECT scanned_at FROM targets WHERE target_dir = ?");
    if (!lookup.bind({targetDir})) {
      error = std::string("Could not look the target directory up in the cache: ") + lookup.errorText();
      return false;
    }
    // a row with an empty time is one made by the patterns of a client: not read yet
    if (sqlite3_step(lookup.get()) == SQLITE_ROW && !sqliteColumnText(lookup.get(), 0).empty()) {
      return true; // the directory was read already
    }
  }
  if (!refresh(targetDir, error)) {
    return false;
  }
  read = true;
  return true;
}

// ---------------------------------------------------------------------
// the questions

bool BoServerCacheFiles::find(const std::string &targetDir, const std::string &path, CachedFile &file) const {
  std::vector<CachedFile> files;
  if (!listUnder(targetDir, path, true, files) || files.empty()) {
    return false;
  }
  file = files[0];
  return true;
}

bool BoServerCacheFiles::list(const std::string &targetDir, std::vector<CachedFile> &files) const {
  return listUnder(targetDir, "", true, files);
}

bool BoServerCacheFiles::listUnder(
    const std::string &targetDir, const std::string &path, bool exactFile, std::vector<CachedFile> &files
) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  files.clear();
  if (m_db == nullptr) {
    return false;
  }
  std::vector<CachedFile> all;
  SqliteStatement statement(m_db, "SELECT path, md5, size, updated_at, client FROM files WHERE target_dir = ?");
  if (!statement.bind({targetDir}) || !readFileRows(statement, all)) {
    return false;
  }
  for (const CachedFile &file : all) {
    bool taken = path.empty() || file.path == path ||
                 (!exactFile && startsWith(file.path, path + "/")); // the files inside the directory
    if (taken) {
      files.push_back(file);
    }
  }
  std::sort(files.begin(), files.end(), [](const CachedFile &a, const CachedFile &b) { return a.path < b.path; });
  return true;
}

bool BoServerCacheFiles::listOnDisk(
    const std::string &targetDir, const std::string &path, bool exactFile, std::vector<CachedFile> &files
) {
  if (!listUnder(targetDir, path, exactFile, files)) {
    return false;
  }
  // what matches the patterns of the client is not given out (and is not on the disk any
  // more for the cache when it is gone: it is forgotten like a file that is not there)
  BoIgnore ignore;
  ignore.setPatterns(ignorePatterns(targetDir));
  std::string error;
  std::vector<CachedFile> here;
  for (const CachedFile &file : files) {
    if (ignore.isIgnored(file.path, false)) {
      deleted(targetDir, file.path, error);
    } else if (isFile((fs::u8path(targetDir) / fs::u8path(file.path)).u8string())) {
      here.push_back(file);
    } else {
      deleted(targetDir, file.path, error); // it is gone from the disk: a hand, a build cleaning up
    }
  }
  files.swap(here);
  return true;
}

// ---------------------------------------------------------------------
// the patterns of 'bo ignore' of the client

bool BoServerCacheFiles::setIgnorePatterns(
    const std::string &targetDir, const std::vector<std::string> &patterns, std::string &error
) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  SqliteTransaction transaction(m_db);
  if (!transaction.started()) {
    error = std::string("Could not keep the patterns of the client: ") + sqlite3_errmsg(m_db);
    return false;
  }
  // the time of the reading stays as it is (a directory that was not read yet keeps "")
  SqliteStatement keep(m_db,
                       "INSERT INTO targets (target_dir, scanned_at, ignore_patterns) VALUES (?, '', ?) "
                       "ON CONFLICT(target_dir) DO UPDATE SET ignore_patterns = excluded.ignore_patterns");
  if (!keep.bind({targetDir, patternsText(patterns)}) || !keep.run(error)) {
    error = "Could not keep the patterns for " + targetDir + ": " + (error.empty() ? keep.errorText() : error);
    return false; // the transaction is undone by its destructor
  }
  error.clear();
  BoIgnore ignore;
  ignore.setPatterns(patterns);
  if (ignore.empty()) {
    transaction.commit();
    return true;
  }
  // the files of the directory that are under the patterns now are forgotten
  SqliteStatement rows(m_db, "SELECT path FROM files WHERE target_dir = ?");
  SqliteStatement forget(m_db, "DELETE FROM files WHERE target_dir = ? AND path = ?");
  if (!rows.bind({targetDir}) || !forget.prepared()) {
    error = std::string("Could not prepare the forgetting of the files: ") + sqlite3_errmsg(m_db);
    return false;
  }
  std::vector<std::string> matching;
  int result = 0;
  while ((result = sqlite3_step(rows.get())) == SQLITE_ROW) {
    std::string path = sqliteColumnText(rows.get(), 0);
    if (ignore.isIgnored(path, false)) {
      matching.push_back(path);
    }
  }
  if (result != SQLITE_DONE) {
    error = std::string("Could not read the files of the directory: ") + sqlite3_errmsg(m_db);
    return false;
  }
  for (const std::string &path : matching) {
    if (!forget.bind({targetDir, path}) || !forget.run(error)) {
      error = "Could not forget the file " + path + ": " + error;
      return false;
    }
    forget.reset();
    error.clear();
  }
  transaction.commit();
  return true;
}

std::vector<std::string> BoServerCacheFiles::ignorePatterns(const std::string &targetDir) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<std::string> patterns;
  if (m_db == nullptr) {
    return patterns;
  }
  SqliteStatement statement(m_db, "SELECT ignore_patterns FROM targets WHERE target_dir = ?");
  if (!statement.bind({targetDir})) {
    return patterns;
  }
  if (sqlite3_step(statement.get()) == SQLITE_ROW) {
    patterns = patternsOf(sqliteColumnText(statement.get(), 0));
  }
  return patterns;
}

bool BoServerCacheFiles::targets(std::vector<std::string> &dirs) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  dirs.clear();
  if (m_db == nullptr) {
    return false;
  }
  SqliteStatement statement(m_db, "SELECT target_dir FROM files UNION SELECT target_dir FROM targets ORDER BY 1");
  if (!statement.bind({})) {
    return false;
  }
  int result = 0;
  while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
    dirs.push_back(sqliteColumnText(statement.get(), 0));
  }
  return result == SQLITE_DONE;
}

bool BoServerCacheFiles::count(int &files, int &targets) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  files = 0;
  targets = 0;
  if (m_db == nullptr) {
    return false;
  }
  SqliteStatement statement(m_db, "SELECT (SELECT COUNT(*) FROM files), (SELECT COUNT(*) FROM targets)");
  if (!statement.prepared() || sqlite3_step(statement.get()) != SQLITE_ROW) {
    return false;
  }
  files = sqlite3_column_int(statement.get(), 0);
  targets = sqlite3_column_int(statement.get(), 1);
  return true;
}

} // namespace bo
