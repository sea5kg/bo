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

#pragma once

#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace bo {

// Opens the SQLite database at the path (it is made when there is none). The connection may
// be used from several threads (the library serializes them); a second process that holds a
// lock is waited for, for some seconds. Returns false with the error
bool openSqlite(const std::string &dbPath, sqlite3 *&db, std::string &error);

// the column of the current row as a string ("" for NULL)
std::string sqliteColumnText(sqlite3_stmt *statement, int column);

// A prepared statement: it is finalized when it goes out of scope
class SqliteStatement {
public:
  SqliteStatement(sqlite3 *db, const char *sql);
  ~SqliteStatement();

  SqliteStatement(const SqliteStatement &) = delete;
  SqliteStatement &operator=(const SqliteStatement &) = delete;

  bool prepared() const;

  // Binds the text to the parameter (1, 2, ...). Returns false when the statement could not
  // be prepared
  bool bindText(int parameter, const std::string &text);

  // Binds the number to the parameter. Returns false when the statement could not be prepared
  bool bindNumber(int parameter, long long number);

  // Binds the texts to the parameters 1, 2, ... (a statement of parameters that are all
  // texts). Returns false when the statement could not be prepared
  bool bind(const std::vector<std::string> &texts);

  // Makes the statement ready for the next run (after run(), or after a row was read)
  void reset();

  // Runs the statement of a change (INSERT, DELETE, UPDATE). Returns false with the reason
  bool run(std::string &error);

  sqlite3_stmt *get() const;

  // the reason of the database (for a statement that could not be prepared)
  const char *errorText() const;

private:
  sqlite3 *m_db;
  sqlite3_stmt *m_statement = nullptr;
  bool m_prepared = false;
};

// The changes between its creating and its end are one transaction: committed by commit(),
// undone when the object goes away without it
class SqliteTransaction {
public:
  explicit SqliteTransaction(sqlite3 *db);
  ~SqliteTransaction();

  SqliteTransaction(const SqliteTransaction &) = delete;
  SqliteTransaction &operator=(const SqliteTransaction &) = delete;

  bool started() const;

  void commit();

private:
  sqlite3 *m_db;
  bool m_started = false;
  bool m_committed = false;
};

} // namespace bo
