/**********************************************************************************
 *
 * bo v0.2.2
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

#include "bo_server_database.h"

namespace bo {

// One file of the cache of the files of the server
struct CachedFile {
  std::string path;      // relative to the target directory, '/' as the separator
  std::string md5;       // of the content
  long long size = 0;    // in bytes
  std::string updatedAt; // when the file was updated the last time: UTC, "YYYY-MM-DD HH:MM:SS"
  std::string client;    // sha-256 of the public key of the machine that sent the file;
                         // "" — the file was made on the server itself (a build, by hand)
};

// The cache of the files of the server: an SQLite database next to bo-server.yml with every
// file of every target directory — its md5, its size, when it was updated the last time and
// by which machine. A target directory is kept exactly as the clients give it (TARGET_DIR).
// The synchronizations fill it in (updated / deleted) and refresh() brings it in line with
// the disk: the files made on the server itself are read into it too.
// The base is reached through bo_server_database (the tables, the updates and the
// transactions are the business of sea5kg-sqlite3-wrapper); the disk is the business of this
// class.
// The connections are served in their own threads: every method may be called from any
// thread, the database is used by one thread at a time
class BoServerCacheFiles {
public:
  BoServerCacheFiles();
  ~BoServerCacheFiles();
  BoServerCacheFiles(const BoServerCacheFiles &) = delete;
  BoServerCacheFiles &operator=(const BoServerCacheFiles &) = delete;

  // Opens the database (it is made with its tables when there is none; a base of an earlier
  // version gets the columns it lacks — a base of another program is refused). Returns false
  // with the error
  bool open(const std::string &dbPath, std::string &error);

  // Closes the database; the methods below answer false until it is opened again
  void close();

  bool isOpened() const {
    return m_db != nullptr;
  }

  const std::string &path() const {
    return m_path;
  }

  // Brings the rows of the target directory in line with the disk: the files that are new
  // there (made by a build, put by hand) and those whose time of modification changed are
  // read (their md5). A file that did not change is not read — only its time of modification
  // is looked at, so it is quick. Nothing is forgotten here (a directory that can not be
  // read at the moment must not lose its rows): that is done by listOnDisk. Returns false
  // with the error
  bool refresh(const std::string &targetDir, std::string &error);

  // The same as refresh(), but only under the path of the target directory (relative to
  // it): a file, or a directory with everything inside it. The whole directory is not listed
  // then — 'bo sync back <path>' does not need it — and the time of its reading is not
  // touched. Nothing is forgotten here either. Returns false with the error
  bool refreshUnder(const std::string &targetDir, const std::string &path, std::string &error);

  // The same as refresh(), but once for a directory: later on the synchronizations keep its
  // rows (refresh() can be called any time). read: the directory was read by this call.
  // Returns false with the error
  bool scan(const std::string &targetDir, bool &read, std::string &error);

  // The file was received from a client: its md5 (the one that was checked), its size, its
  // time of modification on the disk and the machine that sent it are remembered with the
  // current time. Returns false with the error
  bool updated(
      const std::string &targetDir, const std::string &path, const std::string &md5, long long size,
      long long mtimeSec, long long mtimeNs, const std::string &client, std::string &error
  );

  // The file was deleted on the request of a client: it is not in the cache any more.
  // Returns false with the error (also when the file was not in the cache: nothing to do)
  bool deleted(const std::string &targetDir, const std::string &path, std::string &error);

  // The file of the cache. Returns false when there is no such one (or the database is closed)
  bool find(const std::string &targetDir, const std::string &path, CachedFile &file) const;

  // All the files of the target directory, sorted by the path. Returns false with the error
  bool list(const std::string &targetDir, std::vector<CachedFile> &files) const;

  // The files of the target directory under the path (relative to the directory; "" —
  // everything): exactFile — that file only, otherwise that file and everything inside the
  // directory of that path. Sorted by the path. Returns false with the error
  bool
  listUnder(const std::string &targetDir, const std::string &path, bool exactFile, std::vector<CachedFile> &files)
      const;

  // The same, for giving the files to a client ('bo sync back' asks for them): the rows
  // whose file is not on the disk any more are forgotten and not answered; the files under
  // the patterns of the client are not answered either
  bool
  listOnDisk(const std::string &targetDir, const std::string &path, bool exactFile, std::vector<CachedFile> &files);

  // ---- the patterns of 'bo ignore' of the client

  // The patterns the client sent for the target directory (IGNORE of the protocol) are kept
  // with it: what matches them on the disk of the server is neither read into the cache nor
  // given out by listOnDisk — and the rows of the files that match them are forgotten. The
  // last client of a directory wins. Returns false with the error
  bool setIgnorePatterns(const std::string &targetDir, const std::vector<std::string> &patterns, std::string &error);

  // The patterns kept for the target directory (none when there are none)
  std::vector<std::string> ignorePatterns(const std::string &targetDir) const;

  // The target directories the cache knows — as the clients gave them (TARGET_DIR),
  // sorted. Returns false with the error
  bool targets(std::vector<std::string> &dirs) const;

  // How many files and how many target directories are in the cache (for the log).
  // Returns false with the error
  bool count(int &files, int &targets) const;

private:
  // Brings the listed files of the disk into the cache (the lock of the cache is held by the
  // caller). markRead: the target directory is marked as read from the disk at this moment
  bool applyDisk(
      const std::string &targetDir, const std::vector<server_disk_file> &files, bool markRead, std::string &error
  );

  mutable std::mutex m_mutex;
  std::shared_ptr<server_database> m_db; // nullptr while the cache is closed
  std::string m_path;
};

} // namespace bo
