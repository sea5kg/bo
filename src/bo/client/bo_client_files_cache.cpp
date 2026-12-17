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

#include "bo_client_files_cache.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <set>

#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"

namespace bo {

namespace {

// "seconds.nanoseconds": all 9 digits of the fraction, so that the value survives the round
// trip through the snapshot without a loss (a double is not precise enough for it)
std::string formatLastModify(long long seconds, long long nanoseconds) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%lld.%09lld", seconds, nanoseconds);
  return std::string(buf);
}

// The entry of the cache as the base keeps it ('required_sync' is a number there)
file_info toBase(const std::string &path, const FileInfo &file) {
    file_info info;
    info.path = path;
    info.required_sync = file.required_sync == "UPDATE" ? required_sync_state::update
                      : file.required_sync == "DELETE" ? required_sync_state::remove
                                                       : required_sync_state::none;
    info.md5 = file.md5;
    info.size = static_cast<uint64_t>(file.size);
    info.last_modify_sec = static_cast<uint64_t>(file.lastModifySec);
    info.last_modify_ns = static_cast<uint64_t>(file.lastModifyNs);
    info.version = file.version;
    info.mode = file.mode;
    return info;
}

// the row of the base as the entry of the cache
FileInfo fromBase(const file_info &info) {
    FileInfo file;
    file.required_sync = info.required_sync == required_sync_state::update ? "UPDATE"
                         : info.required_sync == required_sync_state::remove ? "DELETE"
                                                                           : "NONE";
    file.md5 = info.md5;
    file.size = static_cast<long long>(info.size);
    file.lastModifySec = static_cast<long long>(info.last_modify_sec);
    file.lastModifyNs = static_cast<long long>(info.last_modify_ns);
    file.version = info.version;
    file.mode = info.mode;
    return file;
}

} // namespace

BoFilesCache::BoFilesCache(const std::string &cachePath) : m_cachePath(cachePath) {
}

// ---------------------------------------------------------------------
// load / save

bool BoFilesCache::load(std::string &error) {
  m_files.clear();
  error.clear();
  if (m_db == nullptr) {
    // The base is made when there is none and its tables are brought up to date by the
    // wrapper. A file that is not a base, or a base of another program, is refused
    m_db = client_database::create_by_path(m_cachePath, error);
    if (m_db == nullptr) {
      return false;
    }
  }
  std::vector<file_info> rows;
  if (!m_db->get_file_infos(rows, error)) {
    error = "The cache " + m_cachePath + " can not be read: " + error;
    return false;
  }
  for (const file_info &info : rows) {
    m_files[info.path] = fromBase(info);
  }
  return true;
}

void BoFilesCache::load() {
  std::string error;
  if (!load(error)) {
    fatal(601, error);
  }
}

bool BoFilesCache::save(std::string &error) {
  error.clear();
  if (m_db == nullptr) {
    error = "The cache is not opened";
    return false;
  }
  // everything in one transaction of the wrapper: a half of the cache is not written
  std::vector<file_info> rows;
  rows.reserve(m_files.size());
  for (const auto &item : m_files) {
    rows.push_back(toBase(item.first, item.second));
  }
  if (!m_db->set_file_infos(rows, error)) {
    error = "Could not save the cache " + m_cachePath + ": " + error;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------
// the single rows

void BoFilesCache::writeRow(const std::string &file) {
  auto it = m_files.find(file);
  if (m_db == nullptr || it == m_files.end()) {
    return;
  }
  std::string error;
  if (!m_db->add_file_info(toBase(file, it->second), error)) {
    fatal(601, "Could not write the file " + file + " into the cache " + m_cachePath + ": " + error);
  }
}

void BoFilesCache::deleteRow(const std::string &file) {
  if (m_db == nullptr) {
    return;
  }
  std::string error;
  if (!m_db->remove_file_info(file, error)) {
    fatal(601, "Could not remove the file " + file + " from the cache " + m_cachePath + ": " + error);
  }
}

// ---------------------------------------------------------------------
// rescan

int BoFilesCache::rescan(
    const std::string &workdir, const std::optional<SyncPath> &force, const BoIgnore &ignore
) {
  std::cout << "Scanning files...\n" << std::flush;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

  std::vector<std::string> current = listFilesRecursive(workdir, ignore);
  std::sort(current.begin(), current.end());
  std::set<std::string> currentSet(current.begin(), current.end());
  int changes = 0;
  for (const std::string &rel : current) {
    std::string full = (std::filesystem::u8path(workdir) / std::filesystem::u8path(rel)).u8string();
    auto it = m_files.find(rel);
    long long sec = 0;
    long long ns = 0;
    unsigned int rights = 0;
    if (!fileMtime(full, sec, ns)) {
      continue; // disappeared or not readable
    }
    // the rights of the file: -1 where there are none (windows)
    int mode = fileMode(full, rights) ? static_cast<int>(rights) : -1;
    if (it == m_files.end()) {
      FileInfo info;
      info.required_sync = "UPDATE";
      md5_of_file(full, info.md5);
      fileSize(full, info.size);
      info.lastModifySec = sec;
      info.lastModifyNs = ns;
      info.version = 0;
      info.mode = mode;
      m_files[rel] = info;
      changes++;
    } else if (sec != it->second.lastModifySec || ns != it->second.lastModifyNs) {
      it->second.required_sync = "UPDATE";
      md5_of_file(full, it->second.md5);
      fileSize(full, it->second.size);
      it->second.lastModifySec = sec;
      it->second.lastModifyNs = ns;
      it->second.mode = mode;
      it->second.version++;
      changes++;
    } else if (it->second.mode >= 0 && mode >= 0 && it->second.mode != mode) {
      // only the rights changed (chmod): the content does not, but the file goes to the server
      // again — that is how the rights reach it
      it->second.required_sync = "UPDATE";
      it->second.mode = mode;
      it->second.version++;
      changes++;
    } else {
      it->second.mode = mode;
      if (force && force->matches(rel)) {
        it->second.required_sync = "UPDATE"; // forced: the file goes to the server again
        it->second.version++;
        changes++;
      }
    }
  }
  for (auto &item : m_files) {
    if (ignore.isIgnored(item.first, false)) {
      // while the file is ignored it is neither sent nor deleted; the entry stays in the cache,
      // so the file is deleted on the server later — when it is gone here and not ignored
      item.second.required_sync = "NONE";
    } else if (currentSet.find(item.first) == currentSet.end()) {
      if (item.second.required_sync != "DELETE") {
        changes++; // a deleted (not synced yet) file is counted only once
      }
      item.second.required_sync = "DELETE";
      item.second.version++;
    }
  }

  double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::cout << "Done. Found all files: " << current.size() << ". \n"
            << "   Changes:  " << changes << " , Elapsed " << elapsed << "sec\n";
  return changes;
}

// ---------------------------------------------------------------------
// snapshot

void BoFilesCache::setSyncPath(const SyncPath &syncPath) {
  m_syncPath = syncPath;
}

std::string BoFilesCache::snapshot() const {
  YamlValue root = YamlValue::makeMap();
  for (const auto &item : m_files) {
    const FileInfo &info = item.second;
    if (info.required_sync == "NONE" || !m_syncPath.matches(item.first)) {
      continue;
    }
    YamlValue node = YamlValue::makeMap();
    YamlValue lastModify;
    lastModify.scalar = formatLastModify(info.lastModifySec, info.lastModifyNs);
    node.set("last_modify", lastModify);
    node.set("last_modify_formatted", YamlValue::makeString(formatCtime(info.lastModifySec)));
    node.set("md5", YamlValue::makeString(info.md5));
    node.set("required_sync", YamlValue::makeString(info.required_sync));
    node.set("size", YamlValue::makeNumber(info.size));
    node.set("version", YamlValue::makeNumber(info.version));
    if (info.mode >= 0) { // the rights of the file: the server sets them where file modes exist
      node.set("mode", YamlValue::makeNumber(info.mode));
    }
    root.set(item.first, node);
  }
  return yamlToString(root);
}

int BoFilesCache::numberOfFilesToUpdate() const {
  int count = 0;
  for (const auto &item : m_files) {
    if (item.second.required_sync != "NONE" && m_syncPath.matches(item.first)) {
      count++;
    }
  }
  return count;
}

void BoFilesCache::markDownloaded(
    const std::string &file, const std::string &md5, long long size, long long sec, long long ns, int mode
) {
  FileInfo &info = m_files[file];
  info.required_sync = "NONE";
  info.md5 = md5;
  info.size = size;
  info.lastModifySec = sec;
  info.lastModifyNs = ns;
  info.mode = mode;
  info.version++;
  writeRow(file);
}

void BoFilesCache::remove(const std::string &file) {
  m_files.erase(file);
  deleteRow(file);
}

void BoFilesCache::markSynced(const std::string &file) {
  auto it = m_files.find(file);
  if (it != m_files.end()) {
    it->second.required_sync = "NONE";
    it->second.version++;
    writeRow(file);
  }
}

} // namespace bo
