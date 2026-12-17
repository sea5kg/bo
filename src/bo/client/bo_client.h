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

#include <string>
#include <utility>
#include <vector>

#include "bo_client_socket_protocol.h"
#include "bo_client_config.h"
#include "bo_client_files_cache.h"

#include <string>
#include <vector>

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

  // ignore: the patterns of 'bo ignore' — they go to the server first (IGNORE), so that it
  // does not read nor list what matches them in the target directory
  // Returns true if the server completed all the actions and no file was skipped.
  // skipped: the files the server could not write, with the reasons (they stay in the cache
  // and are sent again by the next sync)
  bool runSync(BoFilesCache &cache, const BoIgnore &ignore, std::vector<SkippedFile> &skipped);

  // 'bo sync back': takes from the server the files that are missing here or differ from
  // those on the server. The server names the files it knows under the path; a file that is
  // changed here and not sent yet is left alone unless force — then the version of the
  // server wins. What is taken goes into the cache of the client as in step with the server.
  // skipped: the files the server could not send, with the reasons. leftAlone: the files
  // with changes of this machine that were not sent yet (and were not taken).
  // ignore: the patterns of 'bo ignore' — a file of the server under them is not taken, and
  // what is here under that name is not touched; ignored: how many of them the server has
  // Returns false if the connection was lost
  bool runPullBack(
      BoFilesCache &cache, const SyncPath &syncPath, bool force, std::vector<SkippedFile> &skipped,
      std::vector<std::string> &leftAlone, const BoIgnore &ignore, int &ignored
  );

  // Runs the command in the subdir of the target directory.
  // Returns false if the connection was lost; exitStatus is the exit code of the command (-1 if unknown)
  bool runCommand(const std::string &subdir, const std::vector<std::string> &commands, int &exitStatus);

  // 'bo remote ps': the processes of the server — started by bo (scope "bo", or "bo-long"
  // with their logs) or of the whole system ("all"). lines: ready to print
  bool listProcesses(const std::string &scope, std::vector<std::string> &lines, std::string &error);

  // 'bo remote kill-process': the processes of the server whose command matches the
  // expression are listed and shown (nothing is stopped yet), then — when confirm says so —
  // they are stopped; hard: at once. several: every match, otherwise the server wants exactly
  // one. Returns false with the reason when the server refused; result tells the rest
  bool killProcesses(
      const std::string &expression, bool several, bool hard, const ShowProcessLines &show, const ConfirmKill &confirm,
      KillResult &result, std::string &error
  );

  // 'bo remote run -b': starts the command in the subdir of the target directory in the
  // background and returns at once. output: the file on the server the output goes to (""
  // — the server names one in its directory of logs). pid: the number of the process there,
  // logPath: the file. Returns false with the reason when the server did not start it
  bool runCommandBackground(
      const std::string &subdir, const std::vector<std::string> &commands, const std::string &output, long long &pid,
      std::string &logPath, std::string &error
  );

  // The files and the directories of a directory of the server (path: relative to
  // target_dir, "" is target_dir itself). Returns false with the error when the server refused
  bool listFiles(const std::string &path, bool withMd5, std::vector<RemoteFile> &files, std::string &error);

private:
  ServerConfig m_server;
  std::string m_homeDir;
  std::string m_workdir;
};

} // namespace bo
