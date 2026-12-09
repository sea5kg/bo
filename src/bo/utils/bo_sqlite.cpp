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

#include "bo_sqlite.h"

#include "sqlite3.h"

namespace bo {

namespace {

constexpr int BUSY_TIMEOUT_MS = 5000;

} // namespace

bool openSqlite(const std::string &dbPath, sqlite3 *&db, std::string &error) {
  db = nullptr;
  int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
  if (sqlite3_open_v2(dbPath.c_str(), &db, flags, nullptr) != SQLITE_OK) {
    error = "Could not open " + dbPath + ": " + (db != nullptr ? sqlite3_errmsg(db) : "unknown error");
    sqlite3_close(db);
    db = nullptr;
    return false;
  }
  sqlite3_busy_timeout(db, BUSY_TIMEOUT_MS);
  return true;
}

std::string sqliteColumnText(sqlite3_stmt *statement, int column) {
  const unsigned char *text = sqlite3_column_text(statement, column);
  return text != nullptr ? reinterpret_cast<const char *>(text) : "";
}

SqliteStatement::SqliteStatement(sqlite3 *db, const char *sql) : m_db(db) {
  m_prepared = sqlite3_prepare_v2(db, sql, -1, &m_statement, nullptr) == SQLITE_OK;
}

SqliteStatement::~SqliteStatement() {
  sqlite3_finalize(m_statement);
}

bool SqliteStatement::prepared() const {
  return m_prepared;
}

bool SqliteStatement::bindText(int parameter, const std::string &text) {
  if (!m_prepared) {
    return false;
  }
  sqlite3_bind_text(m_statement, parameter, text.c_str(), -1, SQLITE_TRANSIENT);
  return true;
}

bool SqliteStatement::bindNumber(int parameter, long long number) {
  if (!m_prepared) {
    return false;
  }
  sqlite3_bind_int64(m_statement, parameter, number);
  return true;
}

bool SqliteStatement::bind(const std::vector<std::string> &texts) {
  if (!m_prepared) {
    return false;
  }
  for (size_t i = 0; i < texts.size(); i++) {
    sqlite3_bind_text(m_statement, static_cast<int>(i + 1), texts[i].c_str(), -1, SQLITE_TRANSIENT);
  }
  return true;
}

void SqliteStatement::reset() {
  if (m_prepared) {
    sqlite3_reset(m_statement);
  }
}

bool SqliteStatement::run(std::string &error) {
  if (sqlite3_step(m_statement) != SQLITE_DONE) {
    error = sqlite3_errmsg(m_db);
    return false;
  }
  return true;
}

sqlite3_stmt *SqliteStatement::get() const {
  return m_statement;
}

const char *SqliteStatement::errorText() const {
  return sqlite3_errmsg(m_db);
}

SqliteTransaction::SqliteTransaction(sqlite3 *db) : m_db(db) {
  m_started = sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr) == SQLITE_OK;
}

SqliteTransaction::~SqliteTransaction() {
  if (m_started) {
    sqlite3_exec(m_db, m_committed ? "COMMIT" : "ROLLBACK", nullptr, nullptr, nullptr);
  }
}

bool SqliteTransaction::started() const {
  return m_started;
}

void SqliteTransaction::commit() {
  m_committed = true;
}

} // namespace bo
