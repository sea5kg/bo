#pragma once

#include <map>
#include <string>

namespace bo {

struct FileInfo {
  std::string required_sync = "NONE"; // NONE / UPDATE / DELETE
  std::string md5;
  long long size = 0;
  long long lastModifySec = 0;
  long long lastModifyNs = 0;
  int version = 0;
};

// The client's cache of the project files (a YAML file) with the snapshot
// of the files that need syncing (the format of the protocol, see docs/PROTOCOL.md)
class BoFilesCache {
public:
  explicit BoFilesCache(const std::string &cachePath);

  const std::string &cachePath() const {
    return m_cachePath;
  }
  std::string snapshotPath() const {
    return m_cachePath + ".to_update.yaml";
  }

  // Loads the cache file (nothing is loaded if there is no file)
  void load();
  bool save() const;

  // Rescans the workdir: new, modified and deleted files are marked.
  // Returns the number of the changes found in this scan.
  int rescan(const std::string &workdir, bool forceUpdate);

  // The YAML snapshot (sent to the server) of the entries that need syncing
  std::string snapshot() const;
  int numberOfFilesToUpdate() const;

  bool has(const std::string &file) const {
    return m_files.find(file) != m_files.end();
  }
  void remove(const std::string &file);
  void markSynced(const std::string &file);

private:
  std::string m_cachePath;
  std::map<std::string, FileInfo> m_files;
};

} // namespace bo
