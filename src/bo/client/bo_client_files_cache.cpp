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

#include "bo_client_files_cache.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <set>

#include "bo/utils/bo_utils.h"
#include "bo/utils/bo_yaml.h"

namespace bo {

namespace {

std::string scalarText(const YamlValue *value, const std::string &defaultValue) {
  return value != nullptr && value->isScalar() ? value->scalar : defaultValue;
}

long long scalarNumber(const YamlValue *value, long long defaultValue) {
  long long result = defaultValue;
  if (value != nullptr) {
    value->toLongLong(result);
  }
  return result;
}

// "seconds.nanoseconds": all 9 digits of the fraction, so that the value survives the round
// trip through the cache file without a loss (a double is not precise enough for it: every
// file would look modified on the next scan and would be sent again)
std::string formatLastModify(long long seconds, long long nanoseconds) {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%lld.%09lld", seconds, nanoseconds);
  return std::string(buf);
}

// the reverse of formatLastModify; the fraction of an old cache file (7 digits) is padded
void parseLastModify(const std::string &text, long long &seconds, long long &nanoseconds) {
  seconds = 0;
  nanoseconds = 0;
  std::string s = trim(text);
  size_t dot = s.find('.');
  if (dot == std::string::npos) {
    seconds = std::atoll(s.c_str());
    return;
  }
  std::string fraction = s.substr(dot + 1, 9);
  fraction.append(9 - fraction.size(), '0');
  seconds = std::atoll(s.substr(0, dot).c_str());
  nanoseconds = std::atoll(fraction.c_str());
}

} // namespace

BoFilesCache::BoFilesCache(const std::string &cachePath) {
  // config.yml files written long ago point to a ".sqlite" cache (the old python
  // version): the cache of bo gets its own name unless the path is already a ".yml" file
  m_cachePath =
    cachePath.size() > 4 && cachePath.compare(cachePath.size() - 4, 4, ".yml") == 0 ? cachePath : cachePath + ".yml";
}

// ---------------------------------------------------------------------
// load / save

void BoFilesCache::load() {
  std::string content;
  if (!readFile(m_cachePath, content)) {
    return;
  }
  YamlValue root;
  std::string error;
  if (!yamlParse(content, root, error) || !root.isMap()) {
    fatal(601, "Could not read the cache file " + m_cachePath + ": " + error);
  }
  for (const auto &item : root.map) {
    const YamlValue *info = &item.second;
    FileInfo file;
    file.required_sync = scalarText(info->find("required_sync"), "NONE");
    file.md5 = scalarText(info->find("md5"), "");
    file.size = scalarNumber(info->find("size"), 0);
    const YamlValue *mtime = info->find("last_modify");
    if (mtime != nullptr && mtime->isScalar()) {
      parseLastModify(mtime->scalar, file.lastModifySec, file.lastModifyNs);
    }
    file.version = static_cast<int>(scalarNumber(info->find("version"), 0));
    file.mode = static_cast<int>(scalarNumber(info->find("mode"), -1)); // -1: a cache of an earlier version
    m_files[item.first] = file;
  }
}

bool BoFilesCache::save() const {
  YamlValue root = YamlValue::makeMap();
  for (const auto &item : m_files) {
    const FileInfo &info = item.second;
    YamlValue node = YamlValue::makeMap();
    node.set("required_sync", YamlValue::makeString(info.required_sync));
    node.set("md5", YamlValue::makeString(info.md5));
    node.set("size", YamlValue::makeNumber(info.size));
    YamlValue lastModify;
    lastModify.scalar = formatLastModify(info.lastModifySec, info.lastModifyNs);
    node.set("last_modify", lastModify);
    node.set("version", YamlValue::makeNumber(info.version));
    if (info.mode >= 0) {
      node.set("mode", YamlValue::makeNumber(info.mode));
    }
    root.set(item.first, node);
  }
  return writeFile(m_cachePath, yamlToString(root));
}

// ---------------------------------------------------------------------
// rescan

int BoFilesCache::rescan(const std::string &workdir, const std::optional<SyncPath> &force) {
  std::cout << "Scanning files...\n" << std::flush;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

  std::vector<std::string> current = listFilesRecursive(workdir);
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
    if (currentSet.find(item.first) == currentSet.end()) {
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

void BoFilesCache::remove(const std::string &file) {
  m_files.erase(file);
}

void BoFilesCache::markSynced(const std::string &file) {
  auto it = m_files.find(file);
  if (it != m_files.end()) {
    it->second.required_sync = "NONE";
    it->second.version++;
  }
}

} // namespace bo
