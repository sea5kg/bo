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
#include <utility>
#include <vector>

#include "bo_client_socket_protocol.h"
#include "bo_client_config.h"
#include "bo_client_files_cache.h"

namespace bo {

// a file the server could not write: its path and the reason
using SkippedFile = std::pair<std::string, std::string>;

// Runs one session: the synchronization of the files or one remote command
class BoClientSocketHandler {
public:
  BoClientSocketHandler(const ServerConfig &server, const std::string &homeDir);

  void setWorkdir(const std::string &workdir) {
    m_workdir = workdir;
  }

  // Returns true if the server completed all the actions and no file was skipped.
  // skipped: the files the server could not write, with the reasons (they stay in the cache
  // and are sent again by the next sync)
  bool runSync(BoFilesCache &cache, std::vector<SkippedFile> &skipped);

  // Runs the command in the subdir of the target directory.
  // Returns false if the connection was lost; exitStatus is the exit code of the command (-1 if unknown)
  bool runCommand(const std::string &subdir, const std::vector<std::string> &commands, int &exitStatus);

  // The files and the directories of a directory of the server (path: relative to
  // target_dir, "" is target_dir itself). Returns false with the error when the server refused
  bool listFiles(const std::string &path, bool withMd5, std::vector<RemoteFile> &files, std::string &error);

private:
  ServerConfig m_server;
  std::string m_homeDir;
  std::string m_workdir;
};

} // namespace bo
