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

#include "bo/utils/bo_utils.h"
#include "sqlite3.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

constexpr int BUSY_TIMEOUT_MS = 5000;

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

// A prepared statement: it is finalized when it goes out of scope
class Statement {
public:
  Statement(sqlite3 *db, const char *sql) : m_db(db) {
    m_prepared = sqlite3_prepare_v2(db, sql, -1, &m_statement, nullptr) == SQLITE_OK;
  }

  ~Statement() {
    sqlite3_finalize(m_statement);
  }

  Statement(const Statement &) = delete;
  Statement &operator=(const Statement &) = delete;

  bool prepared() const {
    return m_prepared;
  }

  // Binds the text to the parameter (1, 2, ...). Returns false when the statement could not
  // be prepared
  bool bindText(int parameter, const std::string &text) {
    if (!m_prepared) {
      return false;
    }
    sqlite3_bind_text(m_statement, parameter, text.c_str(), -1, SQLITE_TRANSIENT);
    return true;
  }

  // Binds the number to the parameter. Returns false when the statement could not be prepared
  bool bindNumber(int parameter, long long number) {
    if (!m_prepared) {
      return false;
    }
    sqlite3_bind_int64(m_statement, parameter, number);
    return true;
  }

  // Binds the texts to the parameters 1, 2, ... (a statement of parameters that are all
  // texts). Returns false when the statement could not be prepared
  bool bind(const std::vector<std::string> &texts) {
    if (!m_prepared) {
      return false;
    }
    for (size_t i = 0; i < texts.size(); i++) {
      sqlite3_bind_text(m_statement, static_cast<int>(i + 1), texts[i].c_str(), -1, SQLITE_TRANSIENT);
    }
    return true;
  }

  // Makes the statement ready for the next run (after run(), or after a row was read)
  void reset() {
    if (m_prepared) {
      sqlite3_reset(m_statement);
    }
  }

  // Runs the statement of a change (INSERT, DELETE, UPDATE). Returns false with the reason
  bool run(std::string &error) {
    if (sqlite3_step(m_statement) != SQLITE_DONE) {
      error = sqlite3_errmsg(m_db);
      return false;
    }
    return true;
  }

  sqlite3_stmt *get() const {
    return m_statement;
  }

  // the reason of the database (for a statement that could not be prepared)
  const char *errorText() const {
    return sqlite3_errmsg(m_db);
  }

private:
  sqlite3 *m_db;
  sqlite3_stmt *m_statement = nullptr;
  bool m_prepared = false;
};

// binds the row of a file to the statement of INSERT_FILE_SQL
bool bindFile(
    Statement &statement, const std::string &targetDir, const std::string &path, const std::string &md5,
    long long size, const std::string &updatedAt, const std::string &client, long long mtimeSec, long long mtimeNs
) {
  return statement.bindText(1, targetDir) && statement.bindText(2, path) && statement.bindText(3, md5) &&
         statement.bindNumber(4, size) && statement.bindText(5, updatedAt) && statement.bindText(6, client) &&
         statement.bindNumber(7, mtimeSec) && statement.bindNumber(8, mtimeNs);
}

// The changes between its creating and its end are one transaction: committed by commit(),
// undone when the object goes away without it
class Transaction {
public:
  explicit Transaction(sqlite3 *db) : m_db(db) {
    m_started = sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr) == SQLITE_OK;
  }

  ~Transaction() {
    if (m_started) {
      sqlite3_exec(m_db, m_committed ? "COMMIT" : "ROLLBACK", nullptr, nullptr, nullptr);
    }
  }

  Transaction(const Transaction &) = delete;
  Transaction &operator=(const Transaction &) = delete;

  bool started() const {
    return m_started;
  }

  void commit() {
    m_committed = true;
  }

private:
  sqlite3 *m_db;
  bool m_started = false;
  bool m_committed = false;
};

// the column of the current row as a string ("" for NULL)
std::string columnText(sqlite3_stmt *statement, int column) {
  const unsigned char *text = sqlite3_column_text(statement, column);
  return text != nullptr ? reinterpret_cast<const char *>(text) : "";
}

// the current row of SELECT_FILE_SQL as a file
CachedFile currentFile(sqlite3_stmt *statement) {
  CachedFile file;
  file.path = columnText(statement, 0);
  file.md5 = columnText(statement, 1);
  file.size = sqlite3_column_int64(statement, 2);
  file.updatedAt = columnText(statement, 3);
  file.client = columnText(statement, 4);
  return file;
}

// reads the rows of SELECT_FILE_SQL (with the parameters bound) into files
bool readFileRows(Statement &statement, std::vector<CachedFile> &files) {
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

// The regular files of the directory, recursively ('.git' is skipped like by the client),
// with their time of modification — the content is not read. A file whose time can not be
// read is left out. Returns false with the error when the directory can not be read
bool listFilesOnDisk(const std::string &dir, std::vector<OnDisk> &files, std::string &error) {
  std::error_code ec;
  fs::path root = fs::u8path(dir);
  fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
  fs::recursive_directory_iterator end;
  while (!ec && it != end) {
    std::error_code ec2;
    bool isDirEntry = it->is_directory(ec2);
    std::error_code ec3;
    fs::path rel = fs::relative(it->path(), root, ec3);
    std::string relPath = ec3 ? "" : rel.generic_u8string();
    if (!ec2 && !ec3 && !relPath.empty()) {
      if (isDirEntry) {
        if (relPath == ".git") {
          it.disable_recursion_pending();
        }
      } else if (it->is_regular_file(ec2) && !ec2 && !isTemporaryFile(relPath)) {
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

// has the table 'files' the column? (a base of an earlier version may lack it)
bool hasColumn(sqlite3 *db, const char *column) {
  Statement statement(db, "SELECT COUNT(*) FROM pragma_table_info('files') WHERE name = ?");
  return statement.bindText(1, column) && sqlite3_step(statement.get()) == SQLITE_ROW &&
         sqlite3_column_int(statement.get(), 0) == 1;
}

// the current row of "SELECT md5, client, mtime_sec, mtime_ns FROM files ...": is the file
// on the disk the one the row remembers?
bool rowIsCurrent(sqlite3_stmt *statement, const OnDisk &file) {
  return sqlite3_column_int64(statement, 2) == file.mtimeSec && sqlite3_column_int64(statement, 3) == file.mtimeNs;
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
  int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
  if (sqlite3_open_v2(dbPath.c_str(), &db, flags, nullptr) != SQLITE_OK) {
    error = "Could not open " + dbPath + ": " + (db != nullptr ? sqlite3_errmsg(db) : "unknown error");
    sqlite3_close(db);
    return false;
  }
  sqlite3_busy_timeout(db, BUSY_TIMEOUT_MS);
  // files: one row for every file of every target directory, with the time of its modification
  // on the disk — so that a file made or changed on the server itself (a build) is noticed;
  // targets: the target directories and when they were read from the disk the last time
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
      "scanned_at TEXT NOT NULL);";
  char *sqliteError = nullptr;
  bool ok = sqlite3_exec(db, createTables, nullptr, nullptr, &sqliteError) == SQLITE_OK;
  const char *addColumns[] = {
      "ALTER TABLE files ADD COLUMN mtime_sec INTEGER NOT NULL DEFAULT 0",
      "ALTER TABLE files ADD COLUMN mtime_ns INTEGER NOT NULL DEFAULT 0",
  };
  const char *columnNames[] = {"mtime_sec", "mtime_ns"};
  for (int i = 0; ok && i < 2; i++) {
    if (!hasColumn(db, columnNames[i])) { // a base of an earlier version
      ok = sqlite3_exec(db, addColumns[i], nullptr, nullptr, &sqliteError) == SQLITE_OK;
    }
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
  Statement statement(m_db, INSERT_FILE_SQL);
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
  Statement statement(m_db, "DELETE FROM files WHERE target_dir = ? AND path = ?");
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
  // The disk is listed without the lock: it may take a while
  std::vector<OnDisk> files;
  if (isDir(targetDir) && !listFilesOnDisk(targetDir, files, error)) {
    return false;
  }
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  // Everything in one transaction. A row that a synchronization writes meanwhile waits for
  // the lock and comes after: it is the newest one. Nothing is forgotten here
  Transaction transaction(m_db);
  if (!transaction.started()) {
    error = std::string("Could not start bringing the cache in line with the disk: ") + sqlite3_errmsg(m_db);
    return false;
  }
  Statement known(m_db, "SELECT md5, client, mtime_sec, mtime_ns FROM files WHERE target_dir = ? AND path = ?");
  Statement write(m_db, INSERT_FILE_SQL);
  if (!known.prepared() || !write.prepared()) {
    error = std::string("Could not prepare the statements of the cache: ") + sqlite3_errmsg(m_db);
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
      client = columnText(known.get(), 1);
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
  Statement mark(m_db, "INSERT OR REPLACE INTO targets (target_dir, scanned_at) VALUES (?, ?)");
  if (!mark.bind({targetDir, nowText()}) || !mark.run(error)) {
    error = "Could not mark " + targetDir + " as read: " + error;
    return false;
  }
  transaction.commit();
  return true;
}

bool BoServerCacheFiles::scan(const std::string &targetDir, bool &read, std::string &error) {
  read = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_db == nullptr) {
      error = "The cache is not opened";
      return false;
    }
    Statement lookup(m_db, "SELECT scanned_at FROM targets WHERE target_dir = ?");
    if (!lookup.bind({targetDir})) {
      error = std::string("Could not look the target directory up in the cache: ") + lookup.errorText();
      return false;
    }
    if (sqlite3_step(lookup.get()) == SQLITE_ROW) {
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
  Statement statement(m_db, "SELECT path, md5, size, updated_at, client FROM files WHERE target_dir = ?");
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
  std::string error;
  std::vector<CachedFile> here;
  for (const CachedFile &file : files) {
    if (isFile((fs::u8path(targetDir) / fs::u8path(file.path)).u8string())) {
      here.push_back(file);
    } else {
      deleted(targetDir, file.path, error); // it is gone from the disk: a hand, a build cleaning up
    }
  }
  files.swap(here);
  return true;
}

bool BoServerCacheFiles::targets(std::vector<std::string> &dirs) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  dirs.clear();
  if (m_db == nullptr) {
    return false;
  }
  Statement statement(m_db, "SELECT target_dir FROM files UNION SELECT target_dir FROM targets ORDER BY 1");
  if (!statement.bind({})) {
    return false;
  }
  int result = 0;
  while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
    dirs.push_back(columnText(statement.get(), 0));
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
  Statement statement(m_db, "SELECT (SELECT COUNT(*) FROM files), (SELECT COUNT(*) FROM targets)");
  if (!statement.prepared() || sqlite3_step(statement.get()) != SQLITE_ROW) {
    return false;
  }
  files = sqlite3_column_int(statement.get(), 0);
  targets = sqlite3_column_int(statement.get(), 1);
  return true;
}

} // namespace bo
