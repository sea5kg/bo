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

#include "bo/bo_tls_impl.h"
#include "bo_global.h"
#include "bo/utils/bo_yaml.h"

namespace bo {

struct ServerConfig {
  std::string host = "127.0.0.1";
  int port = DEFAULT_PORT;
  std::string target_dir;
  std::string cache_path;
  std::string tls_fingerprint; // the expected SHA-256 of the server certificate (pinning)
  TlsImpl tls_impl = TlsImpl::openssl; // 'tls_impl': the implementation of the secure connection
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

  // Writes 'cache_path' of the server into the config (the config has to be saved after it)
  void setCachePath(const std::string &workdir, const std::string &name, const std::string &cachePath);

  void addWorkdir(const std::string &workdir, const ServerConfig &server);
  void removeWorkdir(const std::string &workdir);

  // The patterns of 'bo ignore' of the workdir ('ignore' of the config): the files and the
  // directories matching them are not synchronized
  std::vector<std::string> ignores(const std::string &workdir) const;

  // Appends the pattern to 'ignore' of the workdir (false: it is there already). Removes it
  // (false: there is no such pattern). The config has to be saved after it
  bool addIgnore(const std::string &workdir, const std::string &pattern, std::string &error);
  bool removeIgnore(const std::string &workdir, const std::string &pattern, std::string &error);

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
