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

#include "sea5kg_sqlite3_wrapper.h"
#include "bo_client_database.h"

// prepare updates

CLASS_DATABASE_UPDATE_BEGIN(client_database_dir, initial, v001, "Init table files") {
  // IF NOT EXISTS
  return db->execute_query(
    "CREATE TABLE IF NOT EXISTS files ("
    "  path TEXT PRIMARY KEY,"
    "  required_sync TEXT NOT NULL,"
    "  md5 TEXT NOT NULL,"
    "  size INTEGER NOT NULL,"
    "  last_modify_sec INTEGER NOT NULL,"
    "  last_modify_ns INTEGER NOT NULL,"
    "  version INTEGER NOT NULL,"
    "  mode INTEGER NOT NULL DEFAULT -1"
    ");",
    error
  );
}
CLASS_DATABASE_UPDATE_END()

// TODO split base dir and subpath
// CLASS_DATABASE_UPDATE_NEXT(sea5kg_sqlite3_wrapper, v001, v002, "Init table roles") {
//   // IF NOT EXISTS
//   return db->execute_query(
//     "CREATE TABLE IF NOT EXISTS files ("
//     "  path TEXT PRIMARY KEY, "
//     "  required_sync TEXT NOT NULL, "
//     "  md5 TEXT NOT NULL, "
//     "  size INTEGER NOT NULL, "
//     "  last_modify_sec INTEGER NOT NULL, "
//     "  last_modify_ns INTEGER NOT NULL, "
//     "  version INTEGER NOT NULL, "
//     "  mode INTEGER NOT NULL DEFAULT -1"
//     ");",
//     error
//   );
// }
// CLASS_DATABASE_UPDATE_END()

namespace bo {

class client_database_impl : public client_database {
public:
  client_database_impl(std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db);
  virtual bool add_file_info(const file_info &fi, std::string &error) override;
private:
  std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> m_db;
};

client_database_impl::client_database_impl(std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db) : m_db(db) {
  // TODO if need some for work
}

bool client_database_impl::add_file_info(const file_info &fi, std::string &error) {
  // TODO impl
  // constexpr const char *INSERT_FILE_SQL =
  //   "INSERT OR REPLACE INTO files (path, required_sync, md5, size, last_modify_sec, last_modify_ns, version, mode) "
  //   "VALUES (?, ?, ?, ?, ?, ?, ?, ?)";
  return false;
}

std::shared_ptr<client_database> client_database::create(const std::string &db_dir, const std::string &filename, std::string &error) {
  std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db = std::make_shared<sea5kg::sqlite3_wrapper::database_file>("client_target_dir", db_dir, filename);
  if (!db->open(error)) {
    // std::cerr << error << std::endl;
    return nullptr;
  }
  return std::make_shared<client_database_impl>(db);
}

} // namespace bo