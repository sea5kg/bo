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

#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "bo/bo_ignore.h"
#include "bo_client_database.h"

namespace bo {

// What a synchronization takes: everything, the files of one directory or one file
struct SyncPath {
  std::string path;    // relative to the root of the project, '/' as the separator; "" — everything
  bool isDir = false;  // the files of a directory (path is not "") or one file

  // Is the file (its path relative to the root of the project) a part of it? A directory
  // takes the file of the same path too: the path may be one of a file that is not here yet
  bool matches(const std::string &file) const {
    if (path.empty()) {
      return true;
    }
    return isDir ? file == path || file.compare(0, path.size() + 1, path + "/") == 0 : file == path;
  }
};

struct FileInfo {
  std::string required_sync = "NONE"; // NONE / UPDATE / DELETE
  std::string md5;
  long long size = 0;
  long long lastModifySec = 0;
  long long lastModifyNs = 0;
  int version = 0;
  int mode = -1; // the rights of the file (the permission bits, 0..0777); -1 — not known: the
                 // first scan, or a system without file modes (windows)
};

// The client's cache of the project files: an SQLite database (the path comes from the
// config, 'bo config init' writes <BO_HOME>/<md5>.sqlite) with what is known about every
// file of the project — and the snapshot of the files that need syncing (the format of the
// protocol, see docs/PROTOCOL.md) is made from it.
// The base is reached through bo_client_database (the table, the updates and the
// transactions are the business of sea5kg-sqlite3-wrapper); the whole cache is in the
// memory: load() reads it from the base, save() writes it back after a rescan, and
// remove() / markSynced() / markDownloaded() write their one row at once
class BoFilesCache {
public:
  explicit BoFilesCache(const std::string &cachePath);
  ~BoFilesCache() = default; // the base is closed when the last reference to it goes

  BoFilesCache(const BoFilesCache &) = delete;
  BoFilesCache &operator=(const BoFilesCache &) = delete;

  const std::string &cachePath() const {
    return m_cachePath;
  }

  // Opens the base (it is made when there is none) and reads the whole cache from it.
  // Returns false with the reason when it can not be done: the file is not a base, or is
  // broken, or is of another format — a new one can be made in its place then (the file is
  // removed and load() is called again)
  bool load(std::string &error);

  // the same; calls fatal(601) when it can not be done
  void load();

  // Writes the whole cache into the base (after a rescan). Returns false with the error
  bool save(std::string &error);

  // Rescans the workdir: new, modified and deleted files are marked — and a file whose
  // rights changed (chmod). Returns the number of the changes found in this scan. force: the
  // files of that path are marked for update even when they did not change (everything, with
  // an empty path). ignore: the patterns of 'bo ignore' — what matches them is neither sent
  // nor deleted: such a file is not looked for, and its entry in the cache is set to NONE
  int rescan(
      const std::string &workdir, const std::optional<SyncPath> &force = std::nullopt,
      const BoIgnore &ignore = BoIgnore()
  );

  // What goes to the server: only the entries under the path (everything with an empty
  // path). The other entries stay marked in the cache and go with the next synchronization
  void setSyncPath(const SyncPath &syncPath);

  // The YAML snapshot (sent to the server) of the entries that need syncing and are under
  // the sync path
  std::string snapshot() const;
  int numberOfFilesToUpdate() const;

  // all the files of the cache: the relative path and what is known about it
  const std::map<std::string, FileInfo> &files() const {
    return m_files;
  }

  // The file was taken from the server ('bo sync back'): it is in step with the server now,
  // the next synchronization does not send it back — the entry is made or brought up to date.
  // mode: the rights of the file as they are here after the taking (-1 — not known)
  void markDownloaded(
      const std::string &file, const std::string &md5, long long size, long long sec, long long ns, int mode
  );

  bool has(const std::string &file) const {
    return m_files.find(file) != m_files.end();
  }
  void remove(const std::string &file);
  void markSynced(const std::string &file);

private:
  // writes the one row (or removes it); calls fatal() when the base can not be written
  void writeRow(const std::string &file);
  void deleteRow(const std::string &file);

  std::string m_cachePath;
  std::shared_ptr<client_database> m_db; // nullptr until the base is opened
  std::map<std::string, FileInfo> m_files;
  SyncPath m_syncPath; // "" — everything
};

} // namespace bo
