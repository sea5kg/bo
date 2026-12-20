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

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bo {

// One file of the cache of the files of the server, as the base keeps it (the table 'files')
struct server_file_info {
  std::string target_dir;  // as the clients give it (TARGET_DIR)
  std::string path;        // relative to the target directory, '/' as the separator
  std::string md5;         // of the content
  long long size = 0;      // in bytes
  std::string updated_at;  // when the file was updated the last time: UTC, "YYYY-MM-DD HH:MM:SS"
  std::string client;      // sha-256 of the public key of the machine that sent the file;
                           // "" — the file was made on the server itself (a build, by hand)
  long long mtime_sec = 0; // the time of its modification on the disk at that moment
  long long mtime_ns = 0;
};

// A file as it is on the disk of the server (for apply_disk_files)
struct server_disk_file {
  std::string path;       // relative to the target directory, '/' as the separator
  std::string full;       // on the disk
  long long mtime_sec = 0;
  long long mtime_ns = 0;
  std::string updated_at; // the time of the modification as the base keeps it
};

// Reads the file of the disk: its md5 and its size. Returns false when it can not be read
using server_disk_reader = std::function<bool(const std::string &fullPath, std::string &md5, long long &size)>;

// The base of the server: the cache of its files — the tables 'files' and 'targets'. Every
// file of every target directory with its md5, its size, when it was updated the last time,
// by which machine and with its time of modification on the disk; and the target directories
// with the time of their last reading from the disk and the patterns of 'bo ignore' of
// their clients.
// The base is made and brought up to date by the updates of sea5kg-sqlite3-wrapper
// (bo_server_database.cpp): a change of the tables is a new update, an update that is
// committed already is not changed
class server_database {
public:
  // Opens the base by its full path (it is made when there is none) and installs the
  // updates it lacks — a base of an earlier version gets the columns it lacks. Returns
  // nullptr with the reason when it can not be done: the file is not a base, or is a base
  // of another program
  static std::shared_ptr<server_database> create_by_path(const std::string &filepath, std::string &error);

  // Every commit of a base makes the disk flush what was written (the default): the base
  // survives a crash of the machine. The tests switch it off for the bases they open — they
  // try what the base keeps, not whether it survives a power loss, and thousands of small
  // commits, a fsync each, take half a minute on a slow disk
  static void setFsyncOfCommits(bool enabled);

  virtual ~server_database() = default;

  // All the files of the target directory, sorted by the path
  virtual bool
  get_file_infos(const std::string &targetDir, std::vector<server_file_info> &files, std::string &error) = 0;
  // Writes the file: a new row, or in place of the one that is there already
  virtual bool add_file_info(const server_file_info &fi, std::string &error) = 0;
  // Forgets the file (it is not an error when there is no such one)
  virtual bool remove_file_info(const std::string &targetDir, const std::string &path, std::string &error) = 0;

  // Brings the files of the disk into the base — in one transaction. A file whose row
  // remembers the same time of modification is left as it is; every other one is read
  // through the reader and written with the machine its row remembered — a file the reader
  // can not read is left out. With markScanned the target directory is remembered as read
  // from the disk at scannedAt; the patterns of its clients stay as they are
  virtual bool apply_disk_files(
      const std::string &targetDir, const std::vector<server_disk_file> &files, bool markScanned,
      const std::string &scannedAt, const server_disk_reader &reader, std::string &error
  ) = 0;

  // Was the target directory read from the disk already? A row with an empty time is one
  // made by the patterns of a client: not read yet
  virtual bool is_scanned(const std::string &targetDir, bool &scanned, std::string &error) = 0;

  // Keeps the patterns of 'bo ignore' of the client with the target directory (the last
  // client of a directory wins) — in one transaction with forgetting the files forgotten
  // (the paths of that target directory). The time of the reading of the directory stays
  // as it is
  virtual bool set_ignore_patterns(
      const std::string &targetDir, const std::vector<std::string> &patterns,
      const std::vector<std::string> &forgotten, std::string &error
  ) = 0;

  // The patterns kept for the target directory (none when there are none)
  virtual bool
  get_ignore_patterns(const std::string &targetDir, std::vector<std::string> &patterns, std::string &error) = 0;

  // The target directories the base knows — as the clients gave them, sorted
  virtual bool get_target_dirs(std::vector<std::string> &dirs, std::string &error) = 0;

  // How many files and how many target directories are in the base
  virtual bool count(int &files, int &targets, std::string &error) = 0;
};

} // namespace bo
