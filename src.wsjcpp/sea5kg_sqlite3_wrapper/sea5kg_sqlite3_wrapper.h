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
 * Official Source Code: https://github.com/sea5kg/sea5kg-sql-builder
 *
 ***********************************************************************************/

#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#define SEA5KG_SQLITE3_WRAPPER_VER_0
#define SEA5KG_SQLITE3_WRAPPER_VER_0_1
#define SEA5KG_SQLITE3_WRAPPER_VER_0_1_1

namespace sea5kg {

namespace sqlite3_wrapper {

enum class query_param_type {
  QPT_NULL,
  QPT_NUMBER,
  QPT_TEXT,
};

class query_param {
public:
  query_param(std::nullptr_t);
  query_param(long long value);
  query_param(int value);
  query_param(const std::string &value);
  query_param(const char *value);

  bool is_null() const;
  bool is_number() const;
  bool is_text() const;
  long long number() const;
  const std::string &text() const;

private:
  query_param_type m_type;
  long long m_number = 0;
  std::string m_text;
};

class database_update_info {
public:
  database_update_info(const std::string &version_from, const std::string &version_to, const std::string &description);
  const std::string &version_from() const;
  const std::string &version_to() const;
  const std::string &description() const;

private:
  std::string m_version_from;
  std::string m_version_to;
  std::string m_description;
};

class database_file;
class database_update;

class database_update_fabric_base {
public:
  virtual std::shared_ptr<database_update> create_update() = 0;
};

template <typename T> class database_update_fabric : public database_update_fabric_base {
public:
  virtual std::shared_ptr<database_update> create_update() override {
    return std::make_shared<T>();
  }
};

extern std::map<std::string, std::vector<std::shared_ptr<database_update_fabric_base>>> *g_database_updates_fabric;
extern std::map<std::string, database_file *> *g_opened_database_files;

class global {
public:
  static void registry_database_update_fabric(const std::string &db_name, std::shared_ptr<database_update_fabric_base>);
  static void add_opened_database_file(const std::string &name, database_file *db);
  static void remove_opened_database_file(const std::string &name);
  static bool init_driver_sqlite3(int &ret);
  static void shutdown_driver_sqlite3();
};

class database_update {
public:
  database_update(
    const std::string &db_name,
    const std::string &version_from,
    const std::string &version_to,
    const std::string &description
  );
  const database_update_info &info();
  const std::string &db_name() const;
  virtual bool apply_update(database_file *db, std::string &error) = 0;

protected:
  std::string TAG;

private:
  database_update_info m_update_info;
  std::string m_db_name;
};

#define CLASS_DATABASE_UPDATE_BEGIN(class_name, ver_from, ver_to, description) \
  class db_update_##class_name##_##ver_from##_##ver_to; \
  struct registry_db_update_fabric_##class_name##_##ver_from##_##ver_to { \
    registry_db_update_fabric_##class_name##_##ver_from##_##ver_to() { \
      std::shared_ptr<sea5kg::sqlite3_wrapper::database_update_fabric_base> ptr = std::make_shared< \
        sea5kg::sqlite3_wrapper::database_update_fabric<db_update_##class_name##_##ver_from##_##ver_to>>(); \
      sea5kg::sqlite3_wrapper::global::registry_database_update_fabric(#class_name, ptr); \
    } \
  } registry_db_update_fabric_##class_name##_##ver_from##_##ver_to##__; \
  class db_update_##class_name##_##ver_from##_##ver_to : public sea5kg::sqlite3_wrapper::database_update { \
  public: \
    db_update_##class_name##_##ver_from##_##ver_to() \
        : sea5kg::sqlite3_wrapper::database_update(#class_name, #ver_from, #ver_to, description) { \
    } \
    virtual bool apply_update(sea5kg::sqlite3_wrapper::database_file * db, std::string & error) override

#define CLASS_DATABASE_UPDATE_END() \
  } \
  ;

#define CLASS_DATABASE_UPDATE_NEXT(class_name, ver_from, ver_to, description) \
  CLASS_DATABASE_UPDATE_END() \
  CLASS_DATABASE_UPDATE_BEGIN(class_name, ver_from, ver_to, description)

class rows_iterator {
public:
  virtual ~rows_iterator() = default;
  virtual bool next() = 0;
  virtual bool is_null(int column_idx) = 0;
  virtual std::string as_string(int column_idx) = 0;
  virtual long as_long(int column_idx) = 0;
  virtual long long as_int64(int column_idx) = 0; // long is 32 bits on windows
  virtual double as_double(int column_idx) = 0;
  virtual int column_count() = 0; // how many columns the select gives
};

class database_file {
public:
  static std::shared_ptr<database_file> create(
    const std::string &db_name, const std::string &db_dir = "./", const std::string &filename = "", long backup_freq = 0
  );
  static std::shared_ptr<database_file>
  create_by_path(const std::string &db_name, const std::string &filepath, long backup_freq = 0);
  static std::shared_ptr<database_file> create_in_temp_dir(const std::string &db_name, long backup_freq = 0);
  static std::shared_ptr<database_file> create_in_memory(const std::string &db_name);
  static std::shared_ptr<database_file> create_temporary(const std::string &db_name);

  virtual bool is_in_memory() const = 0;
  virtual bool is_temporary() const = 0;
  virtual const std::string &filename() const = 0;
  virtual const std::string &filepath() const = 0;
  virtual bool open(std::string &error) = 0;
  virtual bool is_opened() const = 0;
  virtual void close() = 0;
  virtual bool begin_transaction(std::string &error) = 0; // BEGIN IMMEDIATE
  virtual bool commit(std::string &error) = 0;
  virtual bool rollback(std::string &error) = 0; // return true, if transaction not exists
  virtual bool is_in_transaction() const = 0;
  virtual bool contains_table(const std::string &table_name, std::string &error) = 0;
  virtual bool execute_queries(const std::string &sql, std::string &error) = 0;
  virtual bool execute_queries_in_transaction(const std::string &sql, std::string &error) = 0;
  virtual bool execute_query(const std::string &sql, const std::vector<query_param> &params, std::string &error) = 0;
  virtual bool select_sum_or_count(
    const std::string &sql, const std::vector<query_param> &params, long long &value, std::string &error
  ) = 0;
  virtual std::shared_ptr<rows_iterator>
  select_rows(const std::string &sql, const std::vector<query_param> &params, std::string &error) = 0;
  virtual bool copy_database_to_backup(std::string &error) = 0;
  virtual bool has_error(std::string &error) = 0;
};

} // namespace sqlite3_wrapper

} // namespace sea5kg
