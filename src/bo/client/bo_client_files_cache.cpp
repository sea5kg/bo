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

#include "bo_client_files_cache.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <system_error>
#include <set>

#include "bo/utils/bo_sqlite.h"
#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"
#include "sqlite3.h"

namespace bo {

namespace {

constexpr const char *CREATE_TABLE_SQL =
    "CREATE TABLE IF NOT EXISTS files ("
    "path TEXT PRIMARY KEY, "
    "required_sync TEXT NOT NULL, "
    "md5 TEXT NOT NULL, "
    "size INTEGER NOT NULL, "
    "last_modify_sec INTEGER NOT NULL, "
    "last_modify_ns INTEGER NOT NULL, "
    "version INTEGER NOT NULL, "
    "mode INTEGER NOT NULL DEFAULT -1);";

constexpr const char *SELECT_FILE_SQL =
    "SELECT path, required_sync, md5, size, last_modify_sec, last_modify_ns, version, mode FROM files";

constexpr const char *INSERT_FILE_SQL =
    "INSERT OR REPLACE INTO files (path, required_sync, md5, size, last_modify_sec, last_modify_ns, version, mode) "
    "VALUES (?, ?, ?, ?, ?, ?, ?, ?)";

// "seconds.nanoseconds": all 9 digits of the fraction, so that the value survives the round
// trip through the snapshot without a loss (a double is not precise enough for it)
std::string formatLastModify(long long seconds, long long nanoseconds) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%lld.%09lld", seconds, nanoseconds);
  return std::string(buf);
}

bool bindFile(SqliteStatement &statement, const std::string &path, const FileInfo &info) {
  return statement.bindText(1, path) && statement.bindText(2, info.required_sync) &&
         statement.bindText(3, info.md5) && statement.bindNumber(4, info.size) &&
         statement.bindNumber(5, info.lastModifySec) && statement.bindNumber(6, info.lastModifyNs) &&
         statement.bindNumber(7, info.version) && statement.bindNumber(8, info.mode);
}

// Has the table of the files the columns of this version of bo? A base without the table is
// fine: the table is made. A base of another format may be under the name of the cache (the
// python version kept its own there) — that one is put aside and the cache starts anew
bool baseIsCompatible(sqlite3 *db) {
  SqliteStatement table(db, "SELECT name FROM sqlite_master WHERE type = 'table' AND name = 'files'");
  if (table.prepared() && sqlite3_step(table.get()) == SQLITE_ROW) {
    SqliteStatement statement(db, (std::string(SELECT_FILE_SQL) + " LIMIT 1").c_str());
    return statement.prepared();
  }
  return true;
}

} // namespace

BoFilesCache::BoFilesCache(const std::string &cachePath) : m_cachePath(cachePath) {
}

BoFilesCache::~BoFilesCache() {
  if (m_db != nullptr) {
    sqlite3_close_v2(m_db);
  }
}

// ---------------------------------------------------------------------
// load / save

void BoFilesCache::load() {
  m_files.clear();
  std::string error;
  if (m_db == nullptr && !openSqlite(m_cachePath, m_db, error)) {
    fatal(601, "Could not open the cache " + m_cachePath + ": " + error);
  }
  if (!baseIsCompatible(m_db)) {
    std::string aside = m_cachePath + ".old";
    std::error_code failure;
    std::filesystem::remove(aside, failure);
    std::filesystem::rename(m_cachePath, aside, failure);
    std::cout << "The cache " << m_cachePath << " is of another format: it is put aside as " << aside
              << (failure ? " — not, the files will be scanned again: " + failure.message() : "") << "\n";
    sqlite3_close_v2(m_db);
    m_db = nullptr;
    if (!openSqlite(m_cachePath, m_db, error)) {
      fatal(601, "Could not open the cache " + m_cachePath + ": " + error);
    }
  }
  char *sqliteError = nullptr;
  if (sqlite3_exec(m_db, CREATE_TABLE_SQL, nullptr, nullptr, &sqliteError) != SQLITE_OK) {
    error = "Could not create the table of the cache " + m_cachePath + ": " +
            (sqliteError != nullptr ? sqliteError : sqlite3_errmsg(m_db));
    sqlite3_free(sqliteError);
    fatal(601, error);
  }
  SqliteStatement statement(m_db, SELECT_FILE_SQL);
  if (!statement.prepared()) {
    fatal(601, std::string("Could not read the cache ") + m_cachePath + ": " + statement.errorText());
  }
  int result = 0;
  while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
    FileInfo file;
    file.required_sync = sqliteColumnText(statement.get(), 1);
    file.md5 = sqliteColumnText(statement.get(), 2);
    file.size = sqlite3_column_int64(statement.get(), 3);
    file.lastModifySec = sqlite3_column_int64(statement.get(), 4);
    file.lastModifyNs = sqlite3_column_int64(statement.get(), 5);
    file.version = static_cast<int>(sqlite3_column_int64(statement.get(), 6));
    file.mode = static_cast<int>(sqlite3_column_int64(statement.get(), 7));
    m_files[sqliteColumnText(statement.get(), 0)] = file;
  }
  if (result != SQLITE_DONE) {
    fatal(601, std::string("Could not read the cache ") + m_cachePath + ": " + sqlite3_errmsg(m_db));
  }
}

bool BoFilesCache::save(std::string &error) {
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  // everything in one transaction: a half of the cache is not written
  SqliteTransaction transaction(m_db);
  if (!transaction.started()) {
    error = std::string("Could not start writing the cache: ") + sqlite3_errmsg(m_db);
    return false;
  }
  SqliteStatement clear(m_db, "DELETE FROM files");
  SqliteStatement insert(m_db, INSERT_FILE_SQL);
  if (!clear.prepared() || !insert.prepared()) {
    error = std::string("Could not prepare the writing of the cache: ") + sqlite3_errmsg(m_db);
    return false; // the transaction is undone by its destructor
  }
  if (!clear.run(error)) {
    return false;
  }
  for (const auto &item : m_files) {
    if (!bindFile(insert, item.first, item.second) || !insert.run(error)) {
      error = "Could not write the file " + item.first + " into the cache: " + error;
      return false;
    }
    insert.reset();
    error.clear();
  }
  transaction.commit();
  return true;
}

// ---------------------------------------------------------------------
// the single rows

void BoFilesCache::writeRow(const std::string &file) {
  auto it = m_files.find(file);
  if (m_db == nullptr || it == m_files.end()) {
    return;
  }
  SqliteStatement statement(m_db, INSERT_FILE_SQL);
  std::string error;
  if (!bindFile(statement, file, it->second) || !statement.run(error)) {
    fatal(601, "Could not write the file " + file + " into the cache " + m_cachePath + ": " + error);
  }
}

void BoFilesCache::deleteRow(const std::string &file) {
  if (m_db == nullptr) {
    return;
  }
  SqliteStatement statement(m_db, "DELETE FROM files WHERE path = ?");
  std::string error;
  if (!statement.bindText(1, file) || !statement.run(error)) {
    fatal(601, "Could not remove the file " + file + " from the cache " + m_cachePath + ": " + error);
  }
}

// ---------------------------------------------------------------------
// rescan

int BoFilesCache::rescan(
    const std::string &workdir, const std::optional<SyncPath> &force, const BoIgnore &ignore
) {
  std::cout << "Scanning files...\n" << std::flush;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

  std::vector<std::string> current = listFilesRecursive(workdir, ignore);
  std::sort(current.begin(), current.end());
  std::set<std::string> currentSet(current.begin(), current.end());
  int changes = 0;
  for (const std::string &rel : current) {
    std::string full = (std::filesystem::u8path(workdir) / std::filesystem::u8path(rel)).u8string();
    auto it = m_files.find(rel);
    long long sec = 0;
    long long ns = 0;
    unsigned int rights = 0;
    if (!fileMtime(full, sec, ns)) {
      continue; // disappeared or not readable
    }
    // the rights of the file: -1 where there are none (windows)
    int mode = fileMode(full, rights) ? static_cast<int>(rights) : -1;
    if (it == m_files.end()) {
      FileInfo info;
      info.required_sync = "UPDATE";
      md5_of_file(full, info.md5);
      fileSize(full, info.size);
      info.lastModifySec = sec;
      info.lastModifyNs = ns;
      info.version = 0;
      info.mode = mode;
      m_files[rel] = info;
      changes++;
    } else if (sec != it->second.lastModifySec || ns != it->second.lastModifyNs) {
      it->second.required_sync = "UPDATE";
      md5_of_file(full, it->second.md5);
      fileSize(full, it->second.size);
      it->second.lastModifySec = sec;
      it->second.lastModifyNs = ns;
      it->second.mode = mode;
      it->second.version++;
      changes++;
    } else if (it->second.mode >= 0 && mode >= 0 && it->second.mode != mode) {
      // only the rights changed (chmod): the content does not, but the file goes to the server
      // again — that is how the rights reach it
      it->second.required_sync = "UPDATE";
      it->second.mode = mode;
      it->second.version++;
      changes++;
    } else {
      it->second.mode = mode;
      if (force && force->matches(rel)) {
        it->second.required_sync = "UPDATE"; // forced: the file goes to the server again
        it->second.version++;
        changes++;
      }
    }
  }
  for (auto &item : m_files) {
    if (ignore.isIgnored(item.first, false)) {
      // while the file is ignored it is neither sent nor deleted; the entry stays in the cache,
      // so the file is deleted on the server later — when it is gone here and not ignored
      item.second.required_sync = "NONE";
    } else if (currentSet.find(item.first) == currentSet.end()) {
      if (item.second.required_sync != "DELETE") {
        changes++; // a deleted (not synced yet) file is counted only once
      }
      item.second.required_sync = "DELETE";
      item.second.version++;
    }
  }

  double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::cout << "Done. Found all files: " << current.size() << ". \n"
            << "   Changes:  " << changes << " , Elapsed " << elapsed << "sec\n";
  return changes;
}

// ---------------------------------------------------------------------
// snapshot

void BoFilesCache::setSyncPath(const SyncPath &syncPath) {
  m_syncPath = syncPath;
}

std::string BoFilesCache::snapshot() const {
  YamlValue root = YamlValue::makeMap();
  for (const auto &item : m_files) {
    const FileInfo &info = item.second;
    if (info.required_sync == "NONE" || !m_syncPath.matches(item.first)) {
      continue;
    }
    YamlValue node = YamlValue::makeMap();
    YamlValue lastModify;
    lastModify.scalar = formatLastModify(info.lastModifySec, info.lastModifyNs);
    node.set("last_modify", lastModify);
    node.set("last_modify_formatted", YamlValue::makeString(formatCtime(info.lastModifySec)));
    node.set("md5", YamlValue::makeString(info.md5));
    node.set("required_sync", YamlValue::makeString(info.required_sync));
    node.set("size", YamlValue::makeNumber(info.size));
    node.set("version", YamlValue::makeNumber(info.version));
    if (info.mode >= 0) { // the rights of the file: the server sets them where file modes exist
      node.set("mode", YamlValue::makeNumber(info.mode));
    }
    root.set(item.first, node);
  }
  return yamlToString(root);
}

int BoFilesCache::numberOfFilesToUpdate() const {
  int count = 0;
  for (const auto &item : m_files) {
    if (item.second.required_sync != "NONE" && m_syncPath.matches(item.first)) {
      count++;
    }
  }
  return count;
}

void BoFilesCache::markDownloaded(
    const std::string &file, const std::string &md5, long long size, long long sec, long long ns, int mode
) {
  FileInfo &info = m_files[file];
  info.required_sync = "NONE";
  info.md5 = md5;
  info.size = size;
  info.lastModifySec = sec;
  info.lastModifyNs = ns;
  info.mode = mode;
  info.version++;
  writeRow(file);
}

void BoFilesCache::remove(const std::string &file) {
  m_files.erase(file);
  deleteRow(file);
}

void BoFilesCache::markSynced(const std::string &file) {
  auto it = m_files.find(file);
  if (it != m_files.end()) {
    it->second.required_sync = "NONE";
    it->second.version++;
    writeRow(file);
  }
}

} // namespace bo
