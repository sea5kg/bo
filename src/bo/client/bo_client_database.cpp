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
#include "bo_client_database.h"

// The name of the base in the registry of the updates: the first argument of the macros
// below has to be the same word
constexpr char CLIENT_DATABASE_NAME[] = "client_database";

// does every commit make the disk flush the base? (client_database::setFsyncOfCommits)
bool g_fsync_of_commits = true;

// prepare updates

CLASS_DATABASE_UPDATE_BEGIN(client_database, initial, v001, "Init table files") {
  // IF NOT EXISTS
  return db->execute_queries(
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

// 'required_sync' becomes a number (0 — none, 1 — update, 2 — remove), so the table is made
// anew. A table 'files' without our columns is a base of another program: it is refused.
// The strings are the ones of the client of version 0.2.1 before the wrapper came
CLASS_DATABASE_UPDATE_BEGIN(client_database, v001, v002, "required_sync as a number") {
  std::string error_of_count;
  long long columns = 0;
  bool ours = db->select_sum_or_count(
      "SELECT COUNT(*) FROM pragma_table_info('files') WHERE name IN "
      "('path', 'required_sync', 'md5', 'size', 'last_modify_sec', 'last_modify_ns', 'version', 'mode')",
      {}, columns, error_of_count
  ) && columns == 8;
  if (!ours) {
    error = "the table 'files' of the base has not the columns of bo: it looks like a base of another program";
    return false;
  }
  return db->execute_queries(
    "CREATE TABLE files_v002 ("
    "  path TEXT PRIMARY KEY,"
    "  required_sync INTEGER NOT NULL,"
    "  md5 TEXT NOT NULL,"
    "  size INTEGER NOT NULL,"
    "  last_modify_sec INTEGER NOT NULL,"
    "  last_modify_ns INTEGER NOT NULL,"
    "  version INTEGER NOT NULL,"
    "  mode INTEGER NOT NULL DEFAULT -1"
    ");"
    "INSERT INTO files_v002 (path, required_sync, md5, size, last_modify_sec, last_modify_ns, version, mode) "
    "SELECT path, CASE required_sync WHEN 'UPDATE' THEN 1 WHEN 'DELETE' THEN 2 ELSE 0 END, "
    "md5, size, last_modify_sec, last_modify_ns, version, mode FROM files;"
    "DROP TABLE files;"
    "ALTER TABLE files_v002 RENAME TO files;",
    error
  );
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

constexpr const char *SELECT_FILES =
    "SELECT path, required_sync, md5, size, last_modify_sec, last_modify_ns, version, mode FROM files ORDER BY path";

// one statement with parameters: the values go through '?', nothing is glued into the text
constexpr const char *INSERT_FILE =
    "INSERT OR REPLACE INTO files (path, required_sync, md5, size, last_modify_sec, last_modify_ns, version, mode) "
    "VALUES (?, ?, ?, ?, ?, ?, ?, ?)";

// the parameters of INSERT_FILE for the file
std::vector<sea5kg::sqlite3_wrapper::query_param> fileParams(const file_info &fi) {
    using sea5kg::sqlite3_wrapper::query_param;
    return {query_param(fi.path), query_param(static_cast<int>(fi.required_sync)), query_param(fi.md5),
            query_param(static_cast<long long>(fi.size)), query_param(static_cast<long long>(fi.last_modify_sec)),
            query_param(static_cast<long long>(fi.last_modify_ns)), query_param(fi.version), query_param(fi.mode)};
}

// the row of SELECT_FILES as a file. Returns false when a value in the base is not what it
// has to be
bool rowToFileInfo(
    const std::shared_ptr<sea5kg::sqlite3_wrapper::rows_iterator> &row, file_info &fi, std::string &error
) {
    fi.path = row->as_string(0);
    long long requiredSync = row->as_int64(1);
    if (requiredSync < 0 || requiredSync > 2) {
        error = "the file " + fi.path + " has a strange required_sync in the base: " + std::to_string(requiredSync);
        return false;
    }
    fi.required_sync = static_cast<required_sync_state>(requiredSync);
    fi.md5 = row->as_string(2);
    fi.size = static_cast<uint64_t>(row->as_int64(3)); // 64 bits on every platform now
    fi.last_modify_sec = static_cast<uint64_t>(row->as_int64(4));
    fi.last_modify_ns = static_cast<uint64_t>(row->as_int64(5));
    fi.version = static_cast<int>(row->as_int64(6));
    fi.mode = static_cast<int>(row->as_int64(7));
    return true;
}

} // namespace

bool operator==(const file_info &a, const file_info &b) {
    return a.path == b.path && a.required_sync == b.required_sync && a.md5 == b.md5 && a.size == b.size &&
           a.last_modify_sec == b.last_modify_sec && a.last_modify_ns == b.last_modify_ns && a.version == b.version &&
           a.mode == b.mode;
}

bool operator!=(const file_info &a, const file_info &b) {
    return !(a == b);
}

class client_database_impl : public client_database {
public:
    client_database_impl(std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db) : m_db(db) {
    }

    bool get_file_infos(std::vector<file_info> &files, std::string &error) override {
        files.clear();
        error.clear();
        std::shared_ptr<sea5kg::sqlite3_wrapper::rows_iterator> row = m_db->select_rows(SELECT_FILES, {}, error);
        if (row == nullptr) {
            // the wrapper names the reason; it is "Database not opened" when the base is closed
            return failed("Could not read the files from the base", error);
        }
        while (row->next()) {
            file_info fi;
            if (!rowToFileInfo(row, fi, error)) {
                files.clear(); // a part of the base is not the base
                return false;
            }
            files.push_back(fi);
        }
        return true;
    }

    bool add_file_info(const file_info &fi, std::string &error) override {
        error.clear();
        if (!m_db->execute_query(INSERT_FILE, fileParams(fi), error)) {
            return failed("Could not write the file " + fi.path + " into the base", error);
        }
        return true;
    }

    bool remove_file_info(const std::string &path, std::string &error) override {
        error.clear();
        if (!m_db->execute_query("DELETE FROM files WHERE path = ?", {path}, error)) {
            return failed("Could not remove the file " + path + " from the base", error);
        }
        return true;
    }

    bool set_file_infos(const std::vector<file_info> &files, std::string &error) override {
        error.clear();
        // the transaction of the wrapper: either every file is written, or the base stays as it was
        if (!m_db->begin_transaction(error)) {
            return failed("Could not start writing the files into the base", error);
        }
        bool written = m_db->execute_queries("DELETE FROM files;", error);
        for (const file_info &fi : files) {
            if (!written) {
                break;
            }
            written = m_db->execute_query(INSERT_FILE, fileParams(fi), error);
        }
        if (written) {
            written = m_db->commit(error);
        } else {
            std::string error_of_undo;
            m_db->rollback(error_of_undo); // the reason of the writing is kept, not of the undo
        }
        return written ? true : failed("Could not write the files into the base", error);
    }

private:
    std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> m_db;
};

std::shared_ptr<client_database> client_database::create(
    const std::string &db_dir, const std::string &filename, std::string &error
) {
    error.clear();
    std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db =
        sea5kg::sqlite3_wrapper::database_file::create(CLIENT_DATABASE_NAME, db_dir, filename);
    if (!db->open(error)) {
        error = "Could not open the base " + db->filepath() + ": " + shortError(error);
        return nullptr;
    }
    if (!g_fsync_of_commits && !db->execute_queries("PRAGMA synchronous = OFF;", error)) {
        error = "Could not switch the fsync of the commits off in the base " + db->filepath() + ": "
            + shortError(error);
        return nullptr;
    }
    return std::make_shared<client_database_impl>(db);
}

std::shared_ptr<client_database> client_database::create_by_path(const std::string &filepath, std::string &error) {
    error.clear();
    std::shared_ptr<sea5kg::sqlite3_wrapper::database_file> db =
        sea5kg::sqlite3_wrapper::database_file::create_by_path(CLIENT_DATABASE_NAME, filepath);
    if (!db->open(error)) {
        error = "Could not open the base " + db->filepath() + ": " + shortError(error);
        return nullptr;
    }
    if (!g_fsync_of_commits && !db->execute_queries("PRAGMA synchronous = OFF;", error)) {
        error = "Could not switch the fsync of the commits off in the base " + db->filepath() + ": "
            + shortError(error);
        return nullptr;
    }
    return std::make_shared<client_database_impl>(db);
}

void client_database::setFsyncOfCommits(bool enabled) {
    g_fsync_of_commits = enabled;
}

} // namespace bo
