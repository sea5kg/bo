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

#include "bo_client_diff.h"

#include <algorithm>
#include <iostream>

#include "bo/utils/bo_utils.h"

namespace bo {

namespace {

// is the path of the project inside the directory ('' is the root of the project)
bool inSubdir(const std::string &subdir, const std::string &path) {
  return subdir.empty() || startsWith(path, subdir + "/");
}

// the path of the project as it is seen from the directory
std::string relativeTo(const std::string &subdir, const std::string &path) {
  return subdir.empty() ? path : path.substr(subdir.size() + 1);
}

// the statuses in the order they are shown: removed, modified, new
int statusRank(char status) {
  return status == '-' ? 0 : status == '~' ? 1 : 2;
}

// The word of the status with the spaces after it: 13 characters, so the paths are in one
// column. A long word starts the line, a short one is shifted to the path
std::string labelOf(char status) {
  switch (status) {
    case '+':
      return "        new: ";
    case '-':
      return "removed:     ";
    case '~':
      return "modified:    ";
    default:
      return "             ";
  }
}

} // namespace

std::vector<DiffEntry> localDiff(const BoFilesCache &cache, const std::string &subdir) {
  std::vector<DiffEntry> result;
  for (const auto &item : cache.files()) {
    if (!inSubdir(subdir, item.first)) {
      continue;
    }
    DiffEntry entry;
    entry.path = relativeTo(subdir, item.first);
    entry.size = item.second.size;
    if (item.second.required_sync == "UPDATE") {
      entry.status = item.second.version == 0 ? '+' : '~'; // never synchronized yet: new
    } else if (item.second.required_sync == "DELETE") {
      entry.status = '-';
    } else {
      continue;
    }
    result.push_back(entry);
  }
  return result;
}

std::string localDiffSummary(const std::vector<DiffEntry> &entries) {
  int toSend = 0;
  long long bytes = 0;
  int toDelete = 0;
  for (const DiffEntry &entry : entries) {
    if (entry.status == '+' || entry.status == '~') {
      toSend++;
      bytes += entry.size;
    } else if (entry.status == '-') {
      toDelete++;
    }
  }
  if (toSend == 0 && toDelete == 0) {
    return "Nothing to synchronize";
  }
  return std::to_string(toSend) + " file(s) to send (" + std::to_string(bytes) + " bytes), " +
         std::to_string(toDelete) + " to delete on the server";
}

int printDiff(const std::vector<DiffEntry> &entries, const std::string &title) {
  std::vector<DiffEntry> shown = entries;
  std::sort(shown.begin(), shown.end(), [](const DiffEntry &a, const DiffEntry &b) {
    return a.status != b.status ? statusRank(a.status) < statusRank(b.status) : a.path < b.path;
  });
  std::cout << title << ":\n";
  for (const DiffEntry &entry : shown) {
    std::cout << labelOf(entry.status) << entry.path << "\n";
  }
  return static_cast<int>(shown.size());
}

} // namespace bo
