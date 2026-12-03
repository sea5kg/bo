#pragma once

#include <string>
#include <utility>
#include <vector>

#include "bo_config.h"
#include "bo_files_cache.h"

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

private:
  ServerConfig m_server;
  std::string m_homeDir;
  std::string m_workdir;
};

} // namespace bo
