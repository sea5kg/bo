/**********************************************************************************
 * MIT License
 *
 * Copyright (c) 2025-2026 Evgenii Sopov <mrseakg@gmail.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 *all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Official Source Code: https://github.com/sea5kg/sea5kg-sqlite3-wrapper
 *
 ***********************************************************************************/

#include "sea5kg_sqlite3_wrapper.h"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sqlite3.h>

namespace sea5kg {

namespace sqlite3_wrapper {

query_param::query_param(std::nullptr_t) : m_type(query_param_type::QPT_NULL) {
}
query_param::query_param(long long value) : m_type(query_param_type::QPT_NUMBER), m_number(value) {
}
query_param::query_param(int value) : m_type(query_param_type::QPT_NUMBER), m_number(value) {
}
query_param::query_param(const std::string &value) : m_type(query_param_type::QPT_TEXT), m_text(value) {
}
query_param::query_param(const char *value) : m_type(query_param_type::QPT_TEXT), m_text(value) {
}

bool query_param::is_null() const {
  return m_type == query_param_type::QPT_NULL;
}

bool query_param::is_number() const {
  return m_type == query_param_type::QPT_NUMBER;
}

bool query_param::is_text() const {
  return m_type == query_param_type::QPT_TEXT;
}

long long query_param::number() const {
  return m_number;
}

const std::string &query_param::text() const {
  return m_text;
}

database_update_info::database_update_info(
  const std::string &version_from, const std::string &version_to, const std::string &description
)
    : m_version_from(version_from), m_version_to(version_to), m_description(description) {
}

const std::string &database_update_info::version_from() const {
  return m_version_from;
}

const std::string &database_update_info::version_to() const {
  return m_version_to;
}

const std::string &database_update_info::description() const {
  return m_description;
}

bool __file_exists(const std::string &filepath) {
  std::error_code ec;
  return std::filesystem::is_regular_file(std::filesystem::u8path(filepath), ec);
}

bool __dir_exists(const std::string &sDirname) {
  std::error_code ec;
  return std::filesystem::is_directory(std::filesystem::u8path(sDirname), ec);
}

bool __make_dir(const std::string &sDirname) {
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::u8path(sDirname), ec);
  return !ec; // true also when the directory is there already
}

bool __copy_file(const std::string &sSourceFilename, const std::string &sTargetFilename) {
  if (!__file_exists(sSourceFilename)) {
    // WsjcppLog::err("copyFile", "File '" + sSourceFilename + "' did not exists");
    return false;
  }

  if (__file_exists(sTargetFilename)) {
    // WsjcppLog::err("copyFile", "File '" + sTargetFilename + "' already exists");
    return false;
  }

  std::ifstream src(std::filesystem::u8path(sSourceFilename), std::ios::binary);
  if (!src.is_open()) {
    // WsjcppLog::err("copyFile", "Could not open file '" + sSourceFilename + "' for read");
    return false;
  }

  std::ofstream dst(std::filesystem::u8path(sTargetFilename), std::ios::binary);
  if (!dst.is_open()) {
    // WsjcppLog::err("copyFile", "Could not open file '" + sTargetFilename + "' for write");
    return false;
  }

  dst << src.rdbuf();
  return true;
}

std::map<std::string, std::vector<std::shared_ptr<database_update_fabric_base>>> *g_database_updates_fabric = nullptr;

// static
void global::registry_database_update_fabric(
  const std::string &db_name, std::shared_ptr<database_update_fabric_base> fab
) {
  if (g_database_updates_fabric == nullptr) {
    g_database_updates_fabric = new std::map<std::string, std::vector<std::shared_ptr<database_update_fabric_base>>>();
  }
  if (g_database_updates_fabric->count(db_name) == 0) {
    g_database_updates_fabric->insert(
      std::pair<std::string, std::vector<std::shared_ptr<database_update_fabric_base>>>(db_name, {})
    );
  }
  g_database_updates_fabric->at(db_name).push_back(fab);
}

std::map<std::string, database_file *> *g_opened_database_files = nullptr;

// static
void global::add_opened_database_file(const std::string &name, database_file *db) {
  if (g_opened_database_files == nullptr) {
    // sea5kg::log::info(std::string(), "Create employees map");
    g_opened_database_files = new std::map<std::string, database_file *>();
  }
  if (g_opened_database_files->find(name) != g_opened_database_files->end()) {
    // "Already registered '" + name + "'";
  } else {
    g_opened_database_files->insert(std::pair<std::string, database_file *>(name, db));
  }
}

// static
void global::remove_opened_database_file(const std::string &name) {
  if (g_opened_database_files != nullptr) {
    g_opened_database_files->erase(name); // not there any more: the pointer must not stay in the list
  }
}

// static
bool global::init_driver_sqlite3(int &ret) {
  ret = sqlite3_initialize();
  return SQLITE_OK == ret;
}

// static
void global::shutdown_driver_sqlite3() {
  // will be automatically closed all opened databases
  if (g_opened_database_files != nullptr) {
    // close() takes the base out of the list itself: so every one leaves it before it is closed
    for (auto it = g_opened_database_files->begin(); it != g_opened_database_files->end();) {
      database_file *db = it->second;
      it = g_opened_database_files->erase(it);
      db->close();
    }
  }
  sqlite3_shutdown();
}

database_update::database_update(
  const std::string &db_name,
  const std::string &version_from,
  const std::string &version_to,
  const std::string &description
)
    : m_update_info(version_from, version_to, description), m_db_name(db_name) {
}

const database_update_info &database_update::info() {
  return m_update_info;
};

const std::string &database_update::db_name() const {
  return m_db_name;
};

class impl_rows_iterator : public rows_iterator {
public:
  impl_rows_iterator();
  ~impl_rows_iterator();
  void set_stmt(sqlite3_stmt *stmt);
  void *stmt();
  virtual bool next() override;
  virtual bool is_null(int column_idx) override;
  virtual std::string as_string(int column_idx) override;
  virtual long as_long(int column_idx) override;
  virtual long long as_int64(int column_idx) override;
  virtual double as_double(int column_idx) override;
  virtual int column_count() override;

private:
  sqlite3_stmt *m_stmt;
};

impl_rows_iterator::impl_rows_iterator() {
  m_stmt = nullptr;
}

impl_rows_iterator::~impl_rows_iterator() {
  if (m_stmt != nullptr) {
    sqlite3_finalize(m_stmt);
  }
}

void impl_rows_iterator::set_stmt(sqlite3_stmt *stmt) {
  m_stmt = stmt;
}

void *impl_rows_iterator::stmt() {
  return m_stmt;
}

bool impl_rows_iterator::next() {
  return sqlite3_step(m_stmt) == SQLITE_ROW;
}

bool impl_rows_iterator::is_null(int column_idx) {
  return sqlite3_column_type(m_stmt, column_idx) == SQLITE_NULL;
}

std::string impl_rows_iterator::as_string(int column_idx) {
  const unsigned char *value = sqlite3_column_text(m_stmt, column_idx);
  return value != nullptr ? std::string((const char *)value) : "";
}

long impl_rows_iterator::as_long(int column_idx) {
  return sqlite3_column_int64(m_stmt, column_idx);
}

long long impl_rows_iterator::as_int64(int column_idx) {
  return sqlite3_column_int64(m_stmt, column_idx);
}

double impl_rows_iterator::as_double(int column_idx) {
  return sqlite3_column_double(m_stmt, column_idx);
}

int impl_rows_iterator::column_count() {
  return sqlite3_column_count(m_stmt);
}

namespace {

std::string sql_for_error(const std::string &sql) {
  const size_t nMax = 200;
  return sql.size() > nMax ? sql.substr(0, nMax) + "..." : sql;
}

bool bind_params(sqlite3_stmt *stmt, const std::vector<query_param> &params, std::string &error) {
  int expected = sqlite3_bind_parameter_count(stmt);
  if (expected != (int)params.size()) {
    error =
      "The query has " + std::to_string(expected) + " '?' and got " + std::to_string(params.size()) + " parameter(s)";
    return false;
  }
  for (int i = 0; i < (int)params.size(); i++) {
    const query_param &param = params[i];
    int ret = SQLITE_OK;
    if (param.is_null()) {
      ret = sqlite3_bind_null(stmt, i + 1);
    } else if (param.is_number()) {
      ret = sqlite3_bind_int64(stmt, i + 1, param.number());
    } else {
      const std::string &text = param.text();
      ret = sqlite3_bind_text(stmt, i + 1, text.c_str(), (int)text.size(), SQLITE_TRANSIENT);
    }
    if (ret != SQLITE_OK) {
      error = "Could not bind the parameter " + std::to_string(i + 1) + ": " + sqlite3_errmsg(sqlite3_db_handle(stmt));
      return false;
    }
  }
  return true;
}

// prepares the one statement of the sql with its parameters; the statement is finalized by the caller
bool prepare_with_params(
  sqlite3 *db, const std::string &sql, const std::vector<query_param> &params, sqlite3_stmt **stmt, std::string &error
) {
  const char *tail = nullptr;
  if (sqlite3_prepare_v2(db, sql.c_str(), -1, stmt, &tail) != SQLITE_OK) {
    error = "Failed to prepare the query with parameters: '" + std::string(sqlite3_errmsg(db)) + "'. SQL: '" +
            sql_for_error(sql) + "'";
    return false;
  }
  while (tail != nullptr && *tail != '\0' && (std::isspace(static_cast<unsigned char>(*tail)) != 0 || *tail == ';')) {
    tail++;
  }
  if (tail != nullptr && *tail != '\0') {
    error = "A query with parameters is one statement. SQL: '" + sql_for_error(sql) + "'";
    sqlite3_finalize(*stmt);
    *stmt = nullptr;
    return false;
  }
  if (!bind_params(*stmt, params, error)) {
    sqlite3_finalize(*stmt);
    *stmt = nullptr;
    return false;
  }
  return true;
}

} // namespace

// ---------------------------------------------------------------------
// database_file_impl

class database_file_impl : public database_file {
public:
  database_file_impl(
    const std::string &db_name, const std::string &db_dir = "./", const std::string &filename = "", long backup_freq = 0
  );
  database_file_impl(const std::string &db_name, bool in_memory, bool temporary);
  ~database_file_impl();
  virtual bool is_in_memory() const override;
  virtual bool is_temporary() const override;
  virtual const std::string &filename() const override;
  virtual const std::string &filepath() const override;
  virtual bool open(std::string &error) override;
  virtual bool is_opened() const override;
  virtual void close() override;
  virtual bool begin_transaction(std::string &error) override;
  virtual bool commit(std::string &error) override;
  virtual bool rollback(std::string &error) override;
  virtual bool is_in_transaction() const override;
  virtual bool contains_table(const std::string &table_name, std::string &error) override;
  virtual bool execute_queries(const std::string &sql, std::string &error) override;
  virtual bool execute_queries_in_transaction(const std::string &sql, std::string &error) override;
  virtual bool
  execute_query(const std::string &sql, const std::vector<query_param> &params, std::string &error) override;
  virtual bool select_sum_or_count(
    const std::string &sql, const std::vector<query_param> &params, long long &value, std::string &error
  ) override;
  virtual std::shared_ptr<rows_iterator>
  select_rows(const std::string &sql, const std::vector<query_param> &params, std::string &error) override;
  virtual bool copy_database_to_backup(std::string &error) override;
  virtual bool has_error(std::string &error) override;

private:
  void find_updates();
  bool create_table_db_version(std::string &error);
  bool install_updates(std::string &error);
  bool insert_db_version(const database_update_info &info, std::string &error);

  std::mutex m_mutex;
  sqlite3 *m_db;
  std::string m_db_name;
  bool m_in_memory = false;
  bool m_temporary = false;
  std::string m_filename;
  std::string m_initial_version;
  std::string m_filepath;
  std::string m_basename_backup_filepath;
  std::string m_last_error;
  long m_last_backup_time;
  long m_backup_freq_in_seconds;
  std::vector<std::shared_ptr<database_update>> m_db_updates;
};

database_file_impl::database_file_impl(const std::string &db_name, bool in_memory, bool temporary)
    : m_db(nullptr), m_backup_freq_in_seconds(0), m_last_backup_time(0), m_initial_version("initial"),
      m_db_name(db_name), m_in_memory(in_memory), m_temporary(temporary) {
  m_filename = in_memory ? ":memory:" : ""; // SQLite: ':memory:' is the base in the memory, '' is a temporary one
  m_filepath = m_filename;
  find_updates();
}

database_file_impl::database_file_impl(
  const std::string &db_name, const std::string &db_dir, const std::string &filename, long backup_freq
)
    : m_db(nullptr), m_backup_freq_in_seconds(backup_freq), m_last_backup_time(0), m_initial_version("initial"),
      m_db_name(db_name) {
  m_filename = filename != "" ? filename : db_name + ".db";

  std::string sDatabaseDir = db_dir;
  m_filepath = sDatabaseDir + "/" + m_filename;

  if (m_backup_freq_in_seconds > 0) {
    std::string sDatabaseBackupDir = db_dir + "/backups";
    if (!__dir_exists(sDatabaseBackupDir)) {
      if (!__make_dir(sDatabaseBackupDir)) {
        m_last_error = "Could not create database dir";
        return;
      }
    }
    m_basename_backup_filepath = sDatabaseBackupDir + "/" + m_filename;
  }

  if (g_database_updates_fabric != nullptr) {
    if (g_database_updates_fabric->count(m_db_name)) {
      std::vector<std::shared_ptr<database_update_fabric_base>> fabs = g_database_updates_fabric->at(m_db_name);
      for (auto it : fabs) {
        // std::cout << "Found update" << std::endl;
        m_db_updates.push_back(it->create_update());
      }
    }
  }

  // check chain updates
  for (const auto &upd : m_db_updates) {
    const std::string &sVersionFrom = upd->info().version_from();
    bool bHasPredecessor = sVersionFrom == m_initial_version;
    for (const auto &other : m_db_updates) {
      bHasPredecessor = bHasPredecessor || other->info().version_to() == sVersionFrom;
    }
    if (!bHasPredecessor) {
      m_last_error = "The update " + sVersionFrom + " -> " + upd->info().version_to() +
                     " can not be applied: no update brings the base to " + sVersionFrom;
      return;
    }
  }

  if (!__dir_exists(db_dir)) {
    m_last_error = "Not found db dir: " + db_dir;
    return;
  }
};

database_file_impl::~database_file_impl() {
  close();
}

bool database_file_impl::is_in_memory() const {
  return m_in_memory;
}

bool database_file_impl::is_temporary() const {
  return m_temporary;
}

const std::string &database_file_impl::filename() const {
  return m_filename;
}

const std::string &database_file_impl::filepath() const {
  return m_filepath;
}

bool database_file_impl::contains_table(const std::string &table_name, std::string &error) {
  sqlite3 *db = (sqlite3 *)m_db;
  long long cnt = 0;
  if (!select_sum_or_count(
        "SELECT count(*) FROM sqlite_master WHERE type='table' AND name = ?", {table_name}, cnt, error
      )) {
    error = "Could not say whether the table " + table_name + " is there: " + error;
    return false;
  }
  return cnt == 1;
}

bool database_file_impl::open(std::string &error) {
  error.clear();
  if (!m_last_error.empty()) {
    // the constructor could not do something: it is said here, and not by a strange failure further on
    error = m_last_error;
    return false;
  }
  m_db = nullptr;
  // TODO if could not open but has backup try open backup
  // sqlite3 *db = (sqlite3 *)m_db;
  sqlite3 *db = nullptr;
  int nRet =
    sqlite3_open_v2(m_filepath.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
  if (nRet != SQLITE_OK) {
    error = "Failed to open database " + m_filepath + ": " +
            (db != nullptr ? sqlite3_errmsg(db) : "code " + std::to_string(nRet));
    sqlite3_close_v2(db); // even a handle that failed has to be closed
    m_db = nullptr;
    return false;
  }
  m_db = db;

  sqlite3_busy_timeout(db, 5000);

  // Everything the opening changes goes in one transaction: when an update fails, the
  // file stays as it was - also a file of another program (it would get db_version otherwise)
  if (!this->begin_transaction(error)) {
    close();
    return false;
  }

  bool bReady = create_table_db_version(error) && install_updates(error);
  if (bReady) {
    bReady = this->commit(error);
  }

  if (!bReady) {
    std::string error_of_rollback;
    this->rollback(error_of_rollback);
    close();
    return false;
  }

  if (!copy_database_to_backup(error)) {
    close();
    return false;
  }

  sea5kg::sqlite3_wrapper::global::add_opened_database_file(m_filepath, this);
  return true;
}

bool database_file_impl::is_opened() const {
  return m_db != nullptr;
}

void database_file_impl::close() {
  if (is_opened()) {
    sqlite3_close_v2((sqlite3 *)m_db);
    m_db = nullptr;
  }
  sea5kg::sqlite3_wrapper::global::remove_opened_database_file(m_filepath);
}

bool database_file_impl::begin_transaction(std::string &error) {
  error.clear();
  if (is_in_transaction()) {
    error = "The transaction is open already";
    return false;
  }
  return this->execute_query("BEGIN IMMEDIATE;", {}, error);
}

bool database_file_impl::commit(std::string &error) {
  error.clear();
  if (!is_in_transaction()) {
    error = "There is no transaction to commit";
    return false;
  }
  return this->execute_query("COMMIT;", {}, error);
}

bool database_file_impl::rollback(std::string &error) {
  error.clear();
  if (!is_in_transaction()) {
    return true; // there is nothing to undo
  }
  return this->execute_query("ROLLBACK;", {}, error);
}

bool database_file_impl::is_in_transaction() const {
  return is_opened() && sqlite3_get_autocommit((sqlite3 *)m_db) == 0;
}

bool database_file_impl::execute_queries(const std::string &sql, std::string &error) {
  if (!is_opened()) {
    error = "Database not opened";
    return false;
  }
  if (!copy_database_to_backup(error)) {
    return false;
  }
  char *errMsg = 0;
  sqlite3 *db = (sqlite3 *)m_db;
  bool wasInTransaction = sqlite3_get_autocommit(db) == 0;
  int ret = sqlite3_exec(db, sql.c_str(), 0, 0, &errMsg);
  if (ret != SQLITE_OK) {
    error = "Problem with execute sql=query: '" + std::string(errMsg != nullptr ? errMsg : sqlite3_errmsg(db)) +
            "'. Incoming SQL: " + sql_for_error(sql);
    sqlite3_free(errMsg);
    if (!wasInTransaction && sqlite3_get_autocommit(db) == 0) {
      // the query opened a transaction by its own "BEGIN" and did not get to its "COMMIT":
      // it is undone here, otherwise it would stay open and lock the base for the others
      sqlite3_exec(db, "ROLLBACK;", 0, 0, 0);
    }
    return false;
  }
  return true;
}

bool database_file_impl::execute_queries_in_transaction(const std::string &sql, std::string &error) {
  if (!this->begin_transaction(error)) {
    return false;
  }
  if (!this->execute_queries(sql, error)) {
    std::string error_of_rollback;
    this->rollback(error_of_rollback); // the reason of the script is kept, not of the rollback
    return false;
  }
  return this->commit(error);
}

bool database_file_impl::execute_query(
  const std::string &sql, const std::vector<query_param> &params, std::string &error
) {
  if (!is_opened()) {
    error = "Database not opened";
    return false;
  }
  if (!copy_database_to_backup(error)) {
    return false;
  }
  sqlite3 *db = (sqlite3 *)m_db;
  sqlite3_stmt *stmt = nullptr;
  if (!prepare_with_params(db, sql, params, &stmt, error)) {
    return false;
  }
  int ret = sqlite3_step(stmt);
  bool ok = ret == SQLITE_DONE; // a row would be a SELECT: select_rows is for it
  if (!ok) {
    error = ret == SQLITE_ROW ? "The query with parameters returns rows: select_rows is for such a query. SQL: '" +
                                  sql_for_error(sql) + "'"
                              : "Problem with execute the query with parameters: '" + std::string(sqlite3_errmsg(db)) +
                                  "'. SQL: '" + sql_for_error(sql) + "'";
  }
  sqlite3_finalize(stmt);
  return ok;
}

bool database_file_impl::select_sum_or_count(
  const std::string &sql, const std::vector<query_param> &params, long long &value, std::string &error
) {
  value = 0;
  error.clear();
  if (!is_opened()) {
    error = "Database not opened";
    return false;
  }
  sqlite3 *db = (sqlite3 *)m_db;
  sqlite3_stmt *stmt = nullptr;
  if (!prepare_with_params(db, sql, params, &stmt, error)) {
    return false;
  }
  if (sqlite3_step(stmt) != SQLITE_ROW) {
    error = "Failed to step for select count or sum: '" + std::string(sqlite3_errmsg(db)) + "'. SQL: '" +
            sql_for_error(sql) + "'";
    sqlite3_finalize(stmt);
    return false;
  }
  value = sqlite3_column_int64(stmt, 0);
  sqlite3_finalize(stmt);
  return true;
}

std::shared_ptr<rows_iterator>
database_file_impl::select_rows(const std::string &sql, const std::vector<query_param> &params, std::string &error) {
  if (!is_opened()) {
    error = "Database not opened";
    return nullptr;
  }
  sqlite3 *db = (sqlite3 *)m_db;
  sqlite3_stmt *stmt = nullptr;
  if (!prepare_with_params(db, sql, params, &stmt, error)) {
    return nullptr;
  }
  auto ret = std::make_shared<impl_rows_iterator>();
  ret->set_stmt(stmt); // the iterator finalizes the statement in its destructor
  return ret;
}

bool database_file_impl::install_updates(std::string &error) {
  if (!is_opened()) {
    error = "Database not opened";
    return false;
  }
  sqlite3 *db = (sqlite3 *)m_db;

  // Installed updates
  std::vector<database_update_info> installedUpdates;
  {
    sqlite3_stmt *pQuery = nullptr;
    const std::string sql = "SELECT version_from, version_to, description FROM db_version ORDER BY rowid";
    int ret = sqlite3_prepare_v2(db, sql.c_str(), -1, &pQuery, NULL);
    if (ret != SQLITE_OK) {
      error = "Failed to prepare: " + std::string(sqlite3_errmsg(db)) + "\n SQL-query: " + sql_for_error(sql);
      return false;
    }
    ret = sqlite3_step(pQuery);
    while (ret == SQLITE_ROW) {
      database_update_info info(
        std::string((const char *)sqlite3_column_text(pQuery, 0)), // from
        std::string((const char *)sqlite3_column_text(pQuery, 1)), // to
        std::string((const char *)sqlite3_column_text(pQuery, 2))  // decr
      );
      installedUpdates.push_back(info);
      ret = sqlite3_step(pQuery);
    }
    if (pQuery != nullptr)
      sqlite3_finalize(pQuery);
  }

  std::vector<std::string> installedVersionsTo;
  installedVersionsTo.push_back(m_initial_version);
  for (int i = 0; i < installedUpdates.size(); i++) {
    installedVersionsTo.push_back(installedUpdates[i].version_to());
  }

  // install updates
  bool bInstalledNewUpdates = true;
  while (bInstalledNewUpdates) {
    bInstalledNewUpdates = false;
    std::vector<std::string> installedNewUpdates;

    for (const auto &upd : m_db_updates) {
      const std::string &sVersionFrom = upd->info().version_from();
      const std::string &sVersionTo = upd->info().version_to();

      for (int iv = 0; iv < installedVersionsTo.size(); iv++) {
        if (sVersionFrom == installedVersionsTo[iv]) {
          auto it = std::find(installedVersionsTo.begin(), installedVersionsTo.end(), sVersionTo);
          if (it == installedVersionsTo.end()) {
            std::string sSavepoint = "update_"; // the name: letters and digits only
            for (char c : sVersionTo) {
              if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
                sSavepoint += c;
              }
            }
            if (!this->execute_query("SAVEPOINT " + sSavepoint + ";", {}, error)) {
              error += " (Could not start the transaction for the update " + sVersionFrom + " -> " + sVersionTo + ")";
              return false;
            }
            bool installed = upd->apply_update(this, error) && insert_db_version(upd->info(), error);
            if (installed) {
              installed = this->execute_query("RELEASE " + sSavepoint + ";", {}, error);
            }
            if (!installed) {
              std::string error_of_rollback;
              // the update is undone as a whole
              this->execute_query("ROLLBACK TO " + sSavepoint + ";", {}, error_of_rollback);
              this->execute_query("RELEASE " + sSavepoint + ";", {}, error_of_rollback);
              error += " (Could not install update " + sVersionFrom + " -> " + sVersionTo + ")";
              return false;
            }
            installedNewUpdates.push_back(sVersionTo);
          } else {
            // skip update
          }
        }
      }
    }
    bInstalledNewUpdates = installedNewUpdates.size() > 0;
    for (int i = 0; i < installedNewUpdates.size(); i++) {
      installedVersionsTo.push_back(installedNewUpdates[i]);
    }
  }

  return true;
}

bool database_file_impl::insert_db_version(const database_update_info &info, std::string &error) {
  if (!is_opened()) {
    error = "Database not opened";
    return false;
  }
  long long nCurrentTime =
    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  return this->execute_query(
    "INSERT INTO db_version (version_from, version_to, description, dt) VALUES (?, ?, ?, ?)",
    {info.version_from(), info.version_to(), info.description(), nCurrentTime},
    error
  );
}

bool database_file_impl::copy_database_to_backup(std::string &error) {
  if (m_backup_freq_in_seconds <= 0) {
    return true;
  }

  std::lock_guard<std::mutex> lock(m_mutex);
  long nCurrentTime =
    std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  if (nCurrentTime - m_last_backup_time < m_backup_freq_in_seconds) {
    return true;
  }
  m_last_backup_time = nCurrentTime;

  // TODO must be configurable
  int nMaxBackupsFiles = 9;
  std::string sFilebackup = m_basename_backup_filepath + "." + std::to_string(nMaxBackupsFiles);
  if (__file_exists(sFilebackup)) {
    if (!std::filesystem::remove(std::filesystem::u8path(sFilebackup))) {
      error = "Could not remove file " + sFilebackup;
      return false;
    }
  }
  for (int i = nMaxBackupsFiles - 1; i >= 0; i--) {
    std::string sFilebackupFrom = m_basename_backup_filepath + "." + std::to_string(i);
    std::string sFilebackupTo = m_basename_backup_filepath + "." + std::to_string(i + 1);
    if (__file_exists(sFilebackupFrom)) {
      std::error_code ecOfRename;
      std::filesystem::rename(
        std::filesystem::u8path(sFilebackupFrom), std::filesystem::u8path(sFilebackupTo), ecOfRename
      );
      if (ecOfRename) {
        error = "Could not rename from " + sFilebackupFrom + " to " + sFilebackupTo;
        return false;
      }
    }
  }
  sFilebackup = m_basename_backup_filepath + "." + std::to_string(0);
  if (!__copy_file(m_filepath, sFilebackup)) {
    error = "Failed copy file to backup for " + m_filepath;
    return false;
  }
  return true;
}

bool database_file_impl::has_error(std::string &error) {
  if (m_last_error != "") {
    error = m_last_error;
    return true;
  }
  return false;
}

void database_file_impl::find_updates() {
  if (g_database_updates_fabric != nullptr && g_database_updates_fabric->count(m_db_name)) {
    std::vector<std::shared_ptr<database_update_fabric_base>> fabs = g_database_updates_fabric->at(m_db_name);
    for (auto it : fabs) {
      m_db_updates.push_back(it->create_update());
    }
  }
}

bool database_file_impl::create_table_db_version(std::string &error) {
  if (!is_opened()) {
    error = "Database not opened";
    return false;
  }
  if (!contains_table("db_version", error)) {
    // create db_version
    sqlite3 *db = (sqlite3 *)m_db;
    const std::string sql = "CREATE TABLE IF NOT EXISTS db_version ( "
                            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
                            "  version_from VARCHAR(64),"
                            "  version_to VARCHAR(64),"
                            "  dt INTEGER NOT NULL,"
                            "  description VARCHAR(2048) NOT NULL"
                            ");";
    char *zErrMsg = 0;
    int nRet = sqlite3_exec(db, sql.c_str(), 0, 0, &zErrMsg);
    if (nRet != SQLITE_OK) {
      error = "Problem with create table: " + std::string(zErrMsg);
      return false;
    }
  }
  return true;
}

// ---------------------------------------------------------------------
// static database_file

std::shared_ptr<database_file> database_file::create(
  const std::string &db_name, const std::string &db_dir, const std::string &filename, long backup_freq
) {
  return std::make_shared<database_file_impl>(db_name, db_dir, filename, backup_freq);
}


std::shared_ptr<database_file>
database_file::create_by_path(const std::string &db_name, const std::string &filepath, long backup_freq) {
  std::filesystem::path p = std::filesystem::u8path(filepath);
  return std::make_shared<database_file_impl>(
    db_name, p.parent_path().u8string(), p.filename().u8string(), backup_freq
  );
}

std::shared_ptr<database_file> database_file::create_in_temp_dir(const std::string &db_name, long backup_freq) {
  std::error_code ec;
  std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
  long long nNow =
    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  std::filesystem::path p = (ec ? std::filesystem::path(".") : dir) / (db_name + "_" + std::to_string(nNow) + ".db");
  return std::make_shared<database_file_impl>(
    db_name, p.parent_path().u8string(), p.filename().u8string(), backup_freq
  );
}

std::shared_ptr<database_file> database_file::create_in_memory(const std::string &db_name) {
  return std::make_shared<database_file_impl>(db_name, true, false);
}

std::shared_ptr<database_file> database_file::create_temporary(const std::string &db_name) {
  return std::make_shared<database_file_impl>(db_name, false, true);
}

} // namespace sqlite3_wrapper

} // namespace sea5kg
