#include "bo_client.h"

#include <chrono>
#include <filesystem>
#include <iostream>

#include "bo_client_socket_protocol.h"
#include "bo_global.h"
#include "bo_utils.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

const std::string ACTION_DELETED = "ACTION_DELETED ";
const std::string ACTION_SEND_ME_FILE = "ACTION_SEND_ME_FILE ";

void printStatistics(std::chrono::steady_clock::time_point startTime, int filesSynced, int filesToUpdate) {
  double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
  double remaining =
    (filesSynced > 0 && filesToUpdate > filesSynced) ? (filesToUpdate - filesSynced) / (filesSynced / sec) : 0.0;
  std::cout << "Updated " << filesSynced << "/" << filesToUpdate << " at " << sec << " sec. Remaining: " << remaining
            << " sec\n";
}

} // namespace

BoClientSocketHandler::BoClientSocketHandler(const ServerConfig &server, const std::string &homeDir)
    : m_server(server), m_homeDir(homeDir) {
}

// ---------------------------------------------------------------------
// sync

bool BoClientSocketHandler::runSync(BoFilesCache &cache, int &skipped) {
  skipped = 0;
  std::string snapshotPath = cache.snapshotPath();
  if (!writeFile(snapshotPath, cache.snapshot())) {
    fatal(601, "Could not write the cache snapshot " + snapshotPath);
  }
  std::string md5;
  long long size = 0;
  if (!md5_of_file(snapshotPath, md5) || !fileSize(snapshotPath, size)) {
    fatal(601, "Could not read the cache snapshot " + snapshotPath);
  }

  BoClientSocketProtocol proto(m_server, m_homeDir, 60);
  proto.sendParam("TARGET_DIR", m_server.target_dir);
  proto.sendParam("CACHE_MD5", md5);
  proto.sendParam("CACHE_SIZE", size);
  proto.sendParam("SEND_BUFFER_SIZE", static_cast<long long>(SEND_BUFFER));
  proto.sendParam("CACHE_SEND", static_cast<long long>(1));
  if (proto.sendFile(snapshotPath) == FileReply::Skipped) {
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
    if (startsWith(action, ACTION_DELETED)) {
      std::string file = action.substr(ACTION_DELETED.size());
      if (cache.has(file)) {
        cache.remove(file);
      }
      synced++;
      printStatistics(start, synced, total);
    } else if (startsWith(action, ACTION_SEND_ME_FILE)) {
      std::string file = action.substr(ACTION_SEND_ME_FILE.size());
      if (proto.sendFile((fs::path(m_workdir) / file).string()) == FileReply::Accepted) {
        cache.markSynced(file);
      } else {
        // the file stays marked for update: it will be sent again by the next sync
        skipped++;
        std::cout << "SKIPPED on the server: " << file << " (" << proto.lastSkipReason() << ")\n";
      }
      synced++;
      printStatistics(start, synced, total);
    } else {
      std::cout << "ERROR UNKNOWN ACTION -> " << action << "\n";
      break;
    }
    if (synced % 100 == 0) {
      cache.save();
    }
    action = proto.actionRequest();
  }
  printStatistics(start, synced, total);
  if (!cache.save()) {
    fatal(601, "Could not save the cache file " + cache.cachePath());
  }
  return completed && skipped == 0;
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

} // namespace bo
