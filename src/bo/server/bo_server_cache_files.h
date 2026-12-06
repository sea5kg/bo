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

#include <mutex>
#include <string>
#include <vector>

struct sqlite3;

namespace bo {

// One file of the cache of the files of the server
struct CachedFile {
  std::string path;      // relative to the target directory, '/' as the separator
  std::string md5;       // of the content
  long long size = 0;    // in bytes
  std::string updatedAt; // when the file was updated the last time: UTC, "YYYY-MM-DD HH:MM:SS"
  std::string client;    // sha-256 of the public key of the machine that sent the file;
                         // "" — the file was on the disk already and was read by the scan
};

// The cache of the files of the server: an SQLite database next to bo-server.yml with every
// file of every target directory — its md5, its size, when it was updated the last time and
// by which machine. A target directory is kept exactly as the clients give it (TARGET_DIR).
// The cache is filled by the synchronizations (updated / deleted); the files that are in a
// target directory on the disk already when it is seen the first time are read into it by
// the scan.
// The connections are served in their own threads: every method may be called from any
// thread, the database is used by one thread at a time
class BoServerCacheFiles {
public:
  BoServerCacheFiles();
  ~BoServerCacheFiles();
  BoServerCacheFiles(const BoServerCacheFiles &) = delete;
  BoServerCacheFiles &operator=(const BoServerCacheFiles &) = delete;

  // Opens the database (it is made with its tables when there is none). Returns false with
  // the error
  bool open(const std::string &dbPath, std::string &error);

  // Closes the database; the methods below answer false until it is opened again
  void close();

  bool isOpened() const {
    return m_db != nullptr;
  }

  const std::string &path() const {
    return m_path;
  }

  // Reads the files that are on the disk in the target directory into the cache — once for
  // a directory: later on only the synchronizations change its rows (updated, deleted).
  // The time of the last update of such a file is the time of its modification on the disk.
  // read: the directory was read by this call (false: it had been read already).
  // Returns false with the error
  bool scan(const std::string &targetDir, bool &read, std::string &error);

  // The file was received from a client: its md5 (the one that was checked), its size and
  // the machine that sent it are remembered with the current time. Returns false with the error
  bool updated(
      const std::string &targetDir, const std::string &path, const std::string &md5, long long size,
      const std::string &client, std::string &error
  );

  // The file was deleted on the request of a client: it is not in the cache any more.
  // Returns false with the error (also when the file was not in the cache: nothing to do)
  bool deleted(const std::string &targetDir, const std::string &path, std::string &error);

  // The file of the cache. Returns false when there is no such one (or the database is closed)
  bool find(const std::string &targetDir, const std::string &path, CachedFile &file) const;

  // All the files of the target directory, sorted by the path. Returns false with the error
  bool list(const std::string &targetDir, std::vector<CachedFile> &files) const;

  // The target directories the cache knows — as the clients gave them (TARGET_DIR),
  // sorted. Returns false with the error
  bool targets(std::vector<std::string> &dirs) const;

  // How many files and how many target directories are in the cache (for the log).
  // Returns false with the error
  bool count(int &files, int &targets) const;

private:
  mutable std::mutex m_mutex;
  sqlite3 *m_db = nullptr;
  std::string m_path;
};

} // namespace bo
