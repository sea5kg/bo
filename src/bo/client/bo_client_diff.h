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

#include <string>
#include <vector>

#include "bo_client_files_cache.h"

namespace bo {

// One line of what 'bo diff' shows
struct DiffEntry {
  char status = ' ';  // '+': a new file, '~': a changed one, '-': deleted locally
  std::string path;   // relative to the directory the diff is made for
  long long size = 0; // of the local file
};

// What 'bo sync' would do now in the directory of the project ('' is its root): '+' is a new
// file to be sent to the server, '~' is a changed one, '-' is to be deleted on the server
// (deleted locally)
std::vector<DiffEntry> localDiff(const BoFilesCache &cache, const std::string &subdir);

// Prints the title and the lines with a word instead of the symbol, the paths in one column:
//     removed:     src/old.cpp
//     modified:    src/main.cpp
//             new: src/new.cpp
// The lines go in the order removed, modified, new, by the path inside a group. Returns the
// number of the lines
int printDiff(const std::vector<DiffEntry> &entries, const std::string &title);

// the summary of what 'bo sync' would do
std::string localDiffSummary(const std::vector<DiffEntry> &entries);

} // namespace bo
