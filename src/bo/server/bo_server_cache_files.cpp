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

#include "bo_server_cache_files.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>

#include "bo/bo_ignore.h"
#include "bo/utils/bo_utils.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

// "YYYY-MM-DD HH:MM:SS" in UTC
std::string utcTimeText(std::time_t seconds) {
  std::tm tmValue = {};
#ifdef _WIN32
  gmtime_s(&tmValue, &seconds);
#else
  gmtime_r(&seconds, &tmValue);
#endif
  char text[32] = {0};
  std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &tmValue);
  return text;
}

std::string nowText() {
  return utcTimeText(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
}

// is it a temporary file of the server itself ('.bo-*.tmp': a file being received now)?
bool isTemporaryFile(const std::string &path) {
  std::string name = fs::u8path(path).filename().u8string();
  return startsWith(name, ".bo-") && name.size() > 8 && name.compare(name.size() - 4, 4, ".tmp") == 0;
}

// The regular files of the directory dir, recursively ('.git' is skipped like by the
// client), with their time of modification — the content is not read. The paths are relative
// to root, the target directory (dir is the root itself, or a directory inside it). A file
// whose time can not be read is left out, and so is everything under the patterns of the
// client (such a directory is not even looked into). Returns false with the error when the
// directory can not be read
bool listFilesOnDisk(
    const std::string &dir, const std::string &rootDir, const BoIgnore &ignore, std::vector<server_disk_file> &files,
    std::string &error
) {
  std::error_code ec;
  fs::path root = fs::u8path(rootDir);
  fs::recursive_directory_iterator it(fs::u8path(dir), fs::directory_options::skip_permission_denied, ec);
  fs::recursive_directory_iterator end;
  while (!ec && it != end) {
    std::error_code ec2;
    bool isDirEntry = it->is_directory(ec2);
    std::error_code ec3;
    fs::path rel = fs::relative(it->path(), root, ec3);
    std::string relPath = ec3 ? "" : rel.generic_u8string();
    if (!ec2 && !ec3 && !relPath.empty()) {
      if (isDirEntry) {
        if (relPath == ".git" || ignore.matches(relPath, true)) {
          it.disable_recursion_pending(); // the whole directory is not the business of the cache
        }
      } else if (
          !ignore.isIgnored(relPath, false) && it->is_regular_file(ec2) && !ec2 && !isTemporaryFile(relPath)
      ) {
        server_disk_file file;
        file.path = relPath;
        file.full = it->path().u8string();
        if (fileMtime(file.full, file.mtime_sec, file.mtime_ns)) {
          file.updated_at = utcTimeText(static_cast<std::time_t>(file.mtime_sec));
          files.push_back(file);
        }
      }
    }
    it.increment(ec);
  }
  if (ec) {
    error = "Could not read the directory " + dir + ": " + ec.message();
    return false;
  }
  std::sort(files.begin(), files.end(), [](const server_disk_file &a, const server_disk_file &b) {
    return a.path < b.path;
  });
  return true;
}

// the file of the base as the cache answers it
CachedFile cachedFile(const server_file_info &fi) {
  CachedFile file;
  file.path = fi.path;
  file.md5 = fi.md5;
  file.size = fi.size;
  file.updatedAt = fi.updated_at;
  file.client = fi.client;
  return file;
}

} // namespace

// ---------------------------------------------------------------------
// open / close

BoServerCacheFiles::BoServerCacheFiles() {
}

BoServerCacheFiles::~BoServerCacheFiles() {
  close();
}

bool BoServerCacheFiles::open(const std::string &dbPath, std::string &error) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db != nullptr) {
    error = "The cache " + m_path + " is opened already";
    return false;
  }
  m_db = server_database::create_by_path(dbPath, error);
  if (m_db == nullptr) {
    return false;
  }
  m_path = dbPath;
  return true;
}

void BoServerCacheFiles::close() {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_db.reset(); // the base is closed when the last reference to it goes
  m_path.clear();
}

// ---------------------------------------------------------------------
// the changes made by the synchronizations

bool BoServerCacheFiles::updated(
    const std::string &targetDir, const std::string &path, const std::string &md5, long long size,
    long long mtimeSec, long long mtimeNs, const std::string &client, std::string &error
) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  server_file_info fi;
  fi.target_dir = targetDir;
  fi.path = path;
  fi.md5 = md5;
  fi.size = size;
  fi.updated_at = nowText();
  fi.client = client;
  fi.mtime_sec = mtimeSec;
  fi.mtime_ns = mtimeNs;
  if (!m_db->add_file_info(fi, error)) {
    error = "Could not remember the file " + path + ": " + error;
    return false;
  }
  return true;
}

bool BoServerCacheFiles::deleted(const std::string &targetDir, const std::string &path, std::string &error) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  if (!m_db->remove_file_info(targetDir, path, error)) {
    error = "Could not forget the file " + path + ": " + error;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------
// the disk

// Brings the listed files of the disk into the cache (the lock of the cache is held by the
// caller). markRead: the target directory is marked as read from the disk (a whole refresh;
// one under a path does not mark anything — the time of the reading of the directory stays)
bool BoServerCacheFiles::applyDisk(
    const std::string &targetDir, const std::vector<server_disk_file> &files, bool markRead, std::string &error
) {
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  // The content of a file is read by the base itself, and only for a file whose time of
  // modification changed — inside the transaction of the base
  server_disk_reader reader = [](const std::string &full, std::string &md5, long long &size) {
    return md5_of_file(full, md5) && fileSize(full, size);
  };
  return m_db->apply_disk_files(targetDir, files, markRead, nowText(), reader, error);
}

bool BoServerCacheFiles::refresh(const std::string &targetDir, std::string &error) {
  // The disk is listed without the lock: it may take a while. The patterns of the client
  // are applied: what matches them is not read
  BoIgnore ignore;
  ignore.setPatterns(ignorePatterns(targetDir));
  std::vector<server_disk_file> files;
  if (isDir(targetDir) && !listFilesOnDisk(targetDir, targetDir, ignore, files, error)) {
    return false;
  }
  std::lock_guard<std::mutex> lock(m_mutex);
  return applyDisk(targetDir, files, true, error);
}

bool BoServerCacheFiles::refreshUnder(const std::string &targetDir, const std::string &path, std::string &error) {
  BoIgnore ignore;
  ignore.setPatterns(ignorePatterns(targetDir));
  std::vector<server_disk_file> files;
  fs::path rel = fs::u8path(path).lexically_normal();
  std::string full = (fs::u8path(targetDir) / rel).u8string();
  std::string relPath = rel.generic_u8string();
  if (isFile(full)) { // one file
    server_disk_file file;
    file.path = relPath;
    file.full = full;
    if (!ignore.isIgnored(relPath, false) && !isTemporaryFile(relPath) &&
        fileMtime(full, file.mtime_sec, file.mtime_ns)) {
      file.updated_at = utcTimeText(static_cast<std::time_t>(file.mtime_sec));
      files.push_back(file);
    }
  } else if (isDir(full)) { // the directory with everything inside it
    if (!listFilesOnDisk(full, targetDir, ignore, files, error)) {
      return false;
    }
  }
  // nothing is there: there is nothing to bring in line
  std::lock_guard<std::mutex> lock(m_mutex);
  return applyDisk(targetDir, files, false, error);
}

bool BoServerCacheFiles::scan(const std::string &targetDir, bool &read, std::string &error) {
  read = false;
  {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_db == nullptr) {
      error = "The cache is not opened";
      return false;
    }
    // a target directory that was not read yet (or one known by the patterns of its client
    // only) is read now
    bool scanned = false;
    if (!m_db->is_scanned(targetDir, scanned, error)) {
      error = "Could not look the target directory up in the cache: " + error;
      return false;
    }
    if (scanned) {
      return true; // the directory was read already
    }
  }
  if (!refresh(targetDir, error)) {
    return false;
  }
  read = true;
  return true;
}

// ---------------------------------------------------------------------
// the questions

bool BoServerCacheFiles::find(const std::string &targetDir, const std::string &path, CachedFile &file) const {
  std::vector<CachedFile> files;
  if (!listUnder(targetDir, path, true, files) || files.empty()) {
    return false;
  }
  file = files[0];
  return true;
}

bool BoServerCacheFiles::list(const std::string &targetDir, std::vector<CachedFile> &files) const {
  return listUnder(targetDir, "", true, files);
}

bool BoServerCacheFiles::listUnder(
    const std::string &targetDir, const std::string &path, bool exactFile, std::vector<CachedFile> &files
) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  files.clear();
  if (m_db == nullptr) {
    return false;
  }
  std::vector<server_file_info> infos;
  std::string error;
  if (!m_db->get_file_infos(targetDir, infos, error)) {
    return false;
  }
  for (const server_file_info &fi : infos) {
    bool taken = path.empty() || fi.path == path ||
                 (!exactFile && startsWith(fi.path, path + "/")); // the files inside the directory
    if (taken) {
      files.push_back(cachedFile(fi));
    }
  }
  std::sort(files.begin(), files.end(), [](const CachedFile &a, const CachedFile &b) { return a.path < b.path; });
  return true;
}

bool BoServerCacheFiles::listOnDisk(
    const std::string &targetDir, const std::string &path, bool exactFile, std::vector<CachedFile> &files
) {
  if (!listUnder(targetDir, path, exactFile, files)) {
    return false;
  }
  // what matches the patterns of the client is not given out (and is not on the disk any
  // more for the cache when it is gone: it is forgotten like a file that is not there)
  BoIgnore ignore;
  ignore.setPatterns(ignorePatterns(targetDir));
  std::string error;
  std::vector<CachedFile> here;
  for (const CachedFile &file : files) {
    if (ignore.isIgnored(file.path, false)) {
      deleted(targetDir, file.path, error);
    } else if (isFile((fs::u8path(targetDir) / fs::u8path(file.path)).u8string())) {
      here.push_back(file);
    } else {
      deleted(targetDir, file.path, error); // it is gone from the disk: a hand, a build cleaning up
    }
  }
  files.swap(here);
  return true;
}

// ---------------------------------------------------------------------
// the patterns of 'bo ignore' of the client

bool BoServerCacheFiles::setIgnorePatterns(
    const std::string &targetDir, const std::vector<std::string> &patterns, std::string &error
) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  // the files of the directory that are under the patterns now are forgotten
  std::vector<std::string> forgotten;
  BoIgnore ignore;
  ignore.setPatterns(patterns);
  if (!ignore.empty()) {
    std::vector<server_file_info> infos;
    if (!m_db->get_file_infos(targetDir, infos, error)) {
      error = "Could not read the files of the directory from the cache: " + error;
      return false;
    }
    for (const server_file_info &fi : infos) {
      if (ignore.isIgnored(fi.path, false)) {
        forgotten.push_back(fi.path);
      }
    }
  }
  if (!m_db->set_ignore_patterns(targetDir, patterns, forgotten, error)) {
    error = "Could not keep the patterns for " + targetDir + ": " + error;
    return false;
  }
  return true;
}

std::vector<std::string> BoServerCacheFiles::ignorePatterns(const std::string &targetDir) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<std::string> patterns;
  if (m_db == nullptr) {
    return patterns;
  }
  std::string error;
  m_db->get_ignore_patterns(targetDir, patterns, error); // none when they can not be read
  return patterns;
}

bool BoServerCacheFiles::targets(std::vector<std::string> &dirs) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  dirs.clear();
  if (m_db == nullptr) {
    return false;
  }
  std::string error;
  return m_db->get_target_dirs(dirs, error);
}

bool BoServerCacheFiles::count(int &files, int &targets) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  files = 0;
  targets = 0;
  if (m_db == nullptr) {
    return false;
  }
  std::string error;
  return m_db->count(files, targets, error);
}

} // namespace bo
