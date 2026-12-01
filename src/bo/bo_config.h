#pragma once

#include <string>
#include <utility>
#include <vector>

#include "bo_global.h"
#include "bo_yaml.h"

namespace bo {

struct ServerConfig {
  std::string host = "127.0.0.1";
  int port = DEFAULT_PORT;
  std::string target_dir;
  std::string cache_path;
  std::string tls = "auto";    // "off": never switch to TLS (if the server offers it)
  std::string tls_fingerprint; // the expected SHA-256 of the server certificate (pinning)
  std::string auth_token;      // the token of BO_AUTH_TOKEN of the server
};

typedef std::vector<std::pair<std::string, std::vector<std::string>>> CommandsConfig;

// The config of bo (BO_HOME/config.yml): a YAML file, the keys of workdirs are quoted
class BoConfig {
public:
  // Uses BO_HOME (or $HOME/.bo-by-sea5kg), creates the directory and loads config.yml.
  // Calls fatal() if the directory can not be created or the file can not be parsed
  void init();

  const std::string &homeDir() const {
    return m_homeDir;
  }
  const std::string &filePath() const {
    return m_filePath;
  }

  // The registered directories in the order of the file
  std::vector<std::string> workdirs() const;
  bool hasWorkdir(const std::string &workdir) const;

  // The registered directory of a project: dir itself or the nearest parent that is registered
  bool findWorkdir(const std::string &dir, std::string &workdir) const;

  std::vector<std::string> serverNames(const std::string &workdir) const;
  bool getServer(const std::string &workdir, const std::string &name, ServerConfig &server) const;

  void addWorkdir(const std::string &workdir, const ServerConfig &server);
  void removeWorkdir(const std::string &workdir);

  CommandsConfig commands(const std::string &workdir) const;
  void setCommands(const std::string &workdir, const CommandsConfig &commands);

  bool save(std::string &error);

private:
  YamlValue *workdirsNode();
  YamlValue *workdirNode(const std::string &workdir);
  const YamlValue *workdirNode(const std::string &workdir) const;

  std::string m_homeDir;
  std::string m_filePath;
  YamlValue m_root;
};

} // namespace bo
