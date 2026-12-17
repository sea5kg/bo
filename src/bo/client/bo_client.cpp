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

#include "bo_client.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>

#include "bo_client_socket_protocol.h"
#include "bo_global.h"
#include "bo/utils/bo_utils.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

const std::string ACTION_DELETED = "ACTION_DELETED ";
const std::string ACTION_SEND_ME_FILE = "ACTION_SEND_ME_FILE ";

// what is done so far: "<what> <done>/<total> at ... sec. Remaining: ... sec"
void printStatistics(
    std::chrono::steady_clock::time_point startTime, int filesDone, int filesTotal, const char *what
) {
  double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
  double remaining = (filesDone > 0 && filesTotal > filesDone) ? (filesTotal - filesDone) / (filesDone / sec) : 0.0;
  std::cout << what << " " << filesDone << "/" << filesTotal << " at " << sec << " sec. Remaining: " << remaining
            << " sec\n";
}

} // namespace

BoClientSocketHandler::BoClientSocketHandler(const ServerConfig &server, const std::string &homeDir)
    : m_server(server), m_homeDir(homeDir) {
}

// ---------------------------------------------------------------------
// sync

bool BoClientSocketHandler::runSync(BoFilesCache &cache, const BoIgnore &ignore, std::vector<SkippedFile> &skipped) {
  skipped.clear();
  // The snapshot goes to the server from the memory: no file is made for it — one inside
  // the project would be synchronized itself
  std::string snapshot = cache.snapshot();
  std::string md5 = md5_by_string(snapshot);
  long long size = static_cast<long long>(snapshot.size());

  BoClientSocketProtocol proto(m_server, m_homeDir, 60);
  proto.sendParam("TARGET_DIR", m_server.target_dir);
  proto.sendParam("IGNORE", jsonArray(ignore.patterns()));
  proto.sendParam("CACHE_MD5", md5);
  proto.sendParam("CACHE_SIZE", size);
  proto.sendParam("SEND_BUFFER_SIZE", static_cast<long long>(SEND_BUFFER));
  proto.sendParam("CACHE_SEND", static_cast<long long>(1));
  if (proto.sendData(snapshot, "the cache snapshot") == FileReply::Skipped) {
    fatal(8, "The server could not save the cache snapshot: " + proto.lastSkipReason());
  }

  int synced = 0;
  int total = cache.numberOfFilesToUpdate();
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  std::string action = proto.actionRequest();
  bool completed = false;
  for (;;) {
    if (action == "ACTIONS_COMPLETED") {
      completed = true;
      break;
    }
    // the name of the file goes to the output before it is sent: a big one takes a while
    if (startsWith(action, ACTION_DELETED)) {
      std::string file = action.substr(ACTION_DELETED.size());
      std::cout << "DELETED " << file << std::endl;
      if (cache.has(file)) {
        cache.remove(file);
      }
      synced++;
      printStatistics(start, synced, total, "Updated");
    } else if (startsWith(action, ACTION_SEND_ME_FILE)) {
      std::string file = action.substr(ACTION_SEND_ME_FILE.size());
      std::cout << "SEND FILE " << file << std::endl;
      if (proto.sendFile((fs::u8path(m_workdir) / fs::u8path(file)).u8string()) == FileReply::Accepted) {
        cache.markSynced(file);
      } else {
        // the file stays marked for update: it will be sent again by the next sync
        skipped.emplace_back(file, proto.lastSkipReason());
      }
      synced++;
      printStatistics(start, synced, total, "Updated");
    } else {
      std::cout << "ERROR UNKNOWN ACTION -> " << action << "\n";
      break;
    }
    // remove() and markSynced() write their row of the cache at once: nothing is lost when
    // the connection breaks in the middle
    action = proto.actionRequest();
  }
  printStatistics(start, synced, total, "Updated");
  return completed && skipped.empty();
}

// ---------------------------------------------------------------------
// 'bo sync back'

bool BoClientSocketHandler::runPullBack(
    BoFilesCache &cache, const SyncPath &syncPath, bool force, std::vector<SkippedFile> &skipped,
    std::vector<std::string> &leftAlone, const BoIgnore &ignore, int &ignored
) {
  skipped.clear();
  leftAlone.clear();
  ignored = 0;
  BoClientSocketProtocol proto(m_server, m_homeDir, 60);
  proto.sendParam("TARGET_DIR", m_server.target_dir);
  proto.sendParam("IGNORE", jsonArray(ignore.patterns()));
  std::vector<RemoteFile> onServer;
  std::string error;
  if (!proto.listCachedFiles(syncPath.path, !syncPath.isDir, onServer, error)) {
    fatal(8, error);
  }
  // what has to be taken: what is missing here or differs; a file changed here and not sent
  // yet is left alone (it is a change of this machine) unless the server's version is forced
  std::vector<RemoteFile> toTake;
  const std::map<std::string, FileInfo> &here = cache.files();
  for (const RemoteFile &file : onServer) {
    if (ignore.isIgnored(file.path, false)) {
      ignored++; // not taken, and what is here under that name is not touched
      continue;
    }
    auto known = here.find(file.path);
    if (known != here.end()) {
      if (known->second.required_sync != "DELETE" && known->second.md5 == file.md5) {
        continue; // the same is here already
      }
      if (!force && known->second.required_sync == "UPDATE") {
        leftAlone.push_back(file.path);
        continue;
      }
    }
    toTake.push_back(file);
  }
  auto start = std::chrono::steady_clock::now();
  int done = 0;
  for (const RemoteFile &file : toTake) {
    std::cout << "GET FILE " << file.path << std::endl;
    std::string localPath = (fs::u8path(m_workdir) / fs::u8path(file.path)).u8string();
    std::string md5;
    long long size = 0;
    if (proto.getFile(file.path, localPath, md5, size) == FileReply::Accepted) {
      long long sec = 0;
      long long ns = 0;
      fileMtime(localPath, sec, ns);
      unsigned int rights = 0644;
      int mode = fileMode(localPath, rights) ? static_cast<int>(rights) : -1;
      cache.markDownloaded(file.path, md5, size, sec, ns, mode);
    } else {
      skipped.emplace_back(file.path, proto.lastSkipReason());
    }
    done++;
    printStatistics(start, done, static_cast<int>(toTake.size()), "Downloaded");
  }
  if (ignored > 0) {
    std::cout << "Ignored: " << ignored << " file(s) of the server are under the patterns of 'bo ignore' "
                 "('bo ignore ls'), they are not taken\n";
  }
  return true;
}

// ---------------------------------------------------------------------
// remote command

bool BoClientSocketHandler::runCommand(
  const std::string &subdir, const std::vector<std::string> &commands, int &exitStatus
) {
  BoClientSocketProtocol proto(m_server, m_homeDir, -1);
  proto.sendParam("TARGET_DIR", m_server.target_dir);
  proto.sendParam("SUB_DIR", subdir);
  proto.sendParam("RUN_COMMAND", jsonArray(commands));
  while (proto.outputRequest()) {
  }
  std::cout.flush();
  exitStatus = proto.lastExitStatus();
  return exitStatus >= 0;
}

bool BoClientSocketHandler::listProcesses(
    const std::string &scope, std::vector<std::string> &lines, std::string &error
) {
  BoClientSocketProtocol proto(m_server, m_homeDir, 60);
  return proto.listProcesses(scope, lines, error);
}

bool BoClientSocketHandler::killProcesses(
    const std::string &expression, bool several, bool hard, const ShowProcessLines &show, const ConfirmKill &confirm,
    KillResult &result, std::string &error
) {
  BoClientSocketProtocol proto(m_server, m_homeDir, 60);
  return proto.killProcesses(expression, several, hard, show, confirm, result, error);
}

bool BoClientSocketHandler::runCommandBackground(
    const std::string &subdir, const std::vector<std::string> &commands, const std::string &output, long long &pid,
    std::string &logPath, std::string &error
) {
  BoClientSocketProtocol proto(m_server, m_homeDir, 60);
  proto.sendParam("TARGET_DIR", m_server.target_dir);
  proto.sendParam("SUB_DIR", subdir);
  if (!output.empty()) {
    proto.sendParam("NOWAIT_OUTPUT", output);
  }
  return proto.startCommand(commands, pid, logPath, error);
}

// ---------------------------------------------------------------------
// the files of the server

bool BoClientSocketHandler::listFiles(
    const std::string &path, bool withMd5, std::vector<RemoteFile> &files, std::string &error
) {
  BoClientSocketProtocol proto(m_server, m_homeDir, 60);
  proto.sendParam("TARGET_DIR", m_server.target_dir);
  return proto.listFiles(path, withMd5, files, error);
}

} // namespace bo
