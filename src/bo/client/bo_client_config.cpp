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

#include "bo_client_config.h"

#include <algorithm>
#include <filesystem>

#include "bo/utils/bo_utils.h"

namespace fs = std::filesystem;

namespace bo {

namespace {

// The home directory of the user: $HOME on posix, %USERPROFILE% (or %HOMEDRIVE%%HOMEPATH%) on windows
std::string homeDirectory() {
#ifdef _WIN32
  std::string home = envVar("USERPROFILE");
  if (home.empty()) {
    home = envVar("HOMEDRIVE") + envVar("HOMEPATH");
  }
  return home.empty() ? "." : home;
#else
  return envVar("HOME");
#endif
}

std::string scalarText(const YamlValue *value, const std::string &defaultValue) {
  return value != nullptr && value->isScalar() ? value->scalar : defaultValue;
}

// writes the patterns into the node of the workdir as 'ignore' (no patterns: the key is removed)
void writeIgnores(YamlValue *node, const std::vector<std::string> &patterns) {
  if (node == nullptr) {
    return;
  }
  if (patterns.empty()) {
    node->remove("ignore");
    return;
  }
  YamlValue list = YamlValue::makeSequence();
  for (const std::string &pattern : patterns) {
    list.seq.push_back(YamlValue::makeString(pattern));
  }
  node->set("ignore", list);
}

} // namespace

// ---------------------------------------------------------------------
// load / save

void BoConfig::init() {
  std::string env = trim(envVar("BO_HOME"));
  if (!env.empty()) {
    std::string expanded = env;
    if (!expanded.empty() && expanded[0] == '~') {
      expanded = homeDirectory() + expanded.substr(1);
    }
    std::string normalized = fs::u8path(expanded).lexically_normal().u8string();
    if (isFile(normalized)) {
      // BO_HOME points to a file (e.g. the config itself): use its directory
      std::string parent = fs::u8path(normalized).parent_path().u8string();
      m_homeDir = parent.empty() ? normalized : parent;
    } else {
      m_homeDir = normalized; // a directory: existing, or created below
    }
  } else {
    m_homeDir = (fs::u8path(homeDirectory()) / ".bo-by-sea5kg").u8string();
  }
  if (!isDir(m_homeDir) && !makeDirs(m_homeDir)) {
    fatal(1, "Could not create directory: '" + m_homeDir + "'");
  }
  m_filePath = (fs::u8path(m_homeDir) / "config.yml").u8string();

  std::string content;
  bool isNew = false;
  if (readFile(m_filePath, content)) {
    std::string error;
    if (!yamlParse(content, m_root, error) || !m_root.isMap()) {
      fatal(2, "Problem with reading config, description: " + (error.empty() ? "config must be a mapping" : error));
    }
  } else {
    isNew = true;
    m_root = YamlValue::makeMap();
  }
  if (m_root.find("workdirs") == nullptr || !m_root.find("workdirs")->isMap()) {
    m_root.set("workdirs", YamlValue::makeMap());
  }
  if (isNew) {
    std::string error;
    if (!save(error)) {
      fatal(1, error);
    }
  }
}

bool BoConfig::save(std::string &error) {
  m_root.set("bo_version", YamlValue::makeString(WSJCPP_APP_VERSION));
  if (!writeFile(m_filePath, yamlToString(m_root))) {
    error = "Could not write the config file " + m_filePath;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------
// workdirs

YamlValue *BoConfig::workdirsNode() {
  return m_root.find("workdirs");
}

YamlValue *BoConfig::workdirNode(const std::string &workdir) {
  YamlValue *workdirs = workdirsNode();
  return workdirs != nullptr ? workdirs->find(workdir) : nullptr;
}

const YamlValue *BoConfig::workdirNode(const std::string &workdir) const {
  const YamlValue *workdirs = m_root.find("workdirs");
  return workdirs != nullptr ? workdirs->find(workdir) : nullptr;
}

std::vector<std::string> BoConfig::workdirs() const {
  std::vector<std::string> result;
  const YamlValue *workdirs = m_root.find("workdirs");
  if (workdirs == nullptr) {
    return result;
  }
  for (const auto &item : workdirs->map) {
    result.push_back(item.first);
  }
  return result;
}

bool BoConfig::hasWorkdir(const std::string &workdir) const {
  const YamlValue *workdirs = m_root.find("workdirs");
  return workdirs != nullptr && workdirs->find(workdir) != nullptr;
}

bool BoConfig::findWorkdir(const std::string &dir, std::string &workdir) const {
  fs::path current(dir);
  for (;;) {
    std::string candidate = current.u8string();
    if (hasWorkdir(candidate)) {
      workdir = candidate;
      return true;
    }
    if (!current.has_parent_path() || current.parent_path() == current) {
      return false;
    }
    current = current.parent_path();
  }
}

// ---------------------------------------------------------------------
// servers

std::vector<std::string> BoConfig::serverNames(const std::string &workdir) const {
  std::vector<std::string> result;
  const YamlValue *node = workdirNode(workdir);
  const YamlValue *servers = node != nullptr ? node->find("servers") : nullptr;
  if (servers == nullptr || !servers->isMap()) {
    return result;
  }
  for (const auto &item : servers->map) {
    result.push_back(item.first);
  }
  return result;
}

bool BoConfig::getServer(const std::string &workdir, const std::string &name, ServerConfig &server) const {
  const YamlValue *node = workdirNode(workdir);
  const YamlValue *servers = node != nullptr ? node->find("servers") : nullptr;
  const YamlValue *item = servers != nullptr ? servers->find(name) : nullptr;
  if (item == nullptr || !item->isMap()) {
    return false;
  }
  server.host = scalarText(item->find("host"), "127.0.0.1");
  long long port = DEFAULT_PORT;
  const YamlValue *portNode = item->find("port");
  if (portNode != nullptr && !portNode->toLongLong(port)) {
    port = DEFAULT_PORT;
  }
  server.port = static_cast<int>(port);
  server.target_dir = scalarText(item->find("target_dir"), "");
  server.cache_path = scalarText(item->find("cache_path"), "");
  server.tls_fingerprint = toLower(trim(scalarText(item->find("tls_fingerprint"), "")));
  const YamlValue *implNode = item->find("tls_impl");
  if (implNode != nullptr) {
    std::string reason;
    if (!parseTlsImpl(trim(scalarText(implNode, "")), server.tls_impl, reason)) {
      fatal(2, "Problem with reading config, description: 'tls_impl' of the server '" + name + "' in " + m_filePath +
                   " " + reason);
    }
  }
  return true;
}

void BoConfig::setCachePath(const std::string &workdir, const std::string &name, const std::string &cachePath) {
  YamlValue *node = workdirNode(workdir);
  YamlValue *servers = node != nullptr ? node->find("servers") : nullptr;
  YamlValue *item = servers != nullptr ? servers->find(name) : nullptr;
  if (item != nullptr && item->isMap()) {
    item->set("cache_path", YamlValue::makeString(cachePath));
  }
}

// ---------------------------------------------------------------------
// modifications

void BoConfig::addWorkdir(const std::string &workdir, const ServerConfig &server) {
  YamlValue serverNode = YamlValue::makeMap();
  serverNode.set("host", YamlValue::makeString(server.host));
  serverNode.set("port", YamlValue::makeNumber(server.port));
  serverNode.set("target_dir", YamlValue::makeString(server.target_dir));
  serverNode.set("cache_path", YamlValue::makeString(server.cache_path));
  YamlValue servers = YamlValue::makeMap();
  servers.set("base", serverNode);
  YamlValue node = YamlValue::makeMap();
  node.set("servers", servers);
  workdirsNode()->set(workdir, node);
}

void BoConfig::removeWorkdir(const std::string &workdir) {
  YamlValue *workdirs = workdirsNode();
  if (workdirs != nullptr) {
    workdirs->remove(workdir);
  }
}

// ---------------------------------------------------------------------
// the patterns of 'bo ignore'

std::vector<std::string> BoConfig::ignores(const std::string &workdir) const {
  std::vector<std::string> result;
  const YamlValue *node = workdirNode(workdir);
  const YamlValue *list = node != nullptr ? node->find("ignore") : nullptr;
  if (list == nullptr) {
    return result;
  }
  if (!list->isSequence()) {
    fatal(
        2,
        "Problem with config, description: 'ignore' of the workdir " + workdir +
            " must be the list of the patterns ('bo ignore add <pattern>' writes it)"
    );
  }
  for (const YamlValue &item : list->seq) {
    if (item.isScalar()) {
      result.push_back(item.scalar);
    }
  }
  return result;
}

bool BoConfig::addIgnore(const std::string &workdir, const std::string &pattern, std::string &error) {
  std::vector<std::string> patterns = ignores(workdir);
  if (std::find(patterns.begin(), patterns.end(), pattern) != patterns.end()) {
    error = "The pattern '" + pattern + "' is in " + m_filePath + " already";
    return false;
  }
  patterns.push_back(pattern);
  writeIgnores(workdirNode(workdir), patterns);
  return true;
}

bool BoConfig::removeIgnore(const std::string &workdir, const std::string &pattern, std::string &error) {
  std::vector<std::string> patterns = ignores(workdir);
  auto found = std::find(patterns.begin(), patterns.end(), pattern);
  if (found == patterns.end()) {
    error = "There is no pattern '" + pattern + "' in " + m_filePath;
    return false;
  }
  patterns.erase(found);
  writeIgnores(workdirNode(workdir), patterns);
  return true;
}

// ---------------------------------------------------------------------
// the commands

CommandsConfig BoConfig::commands(const std::string &workdir) const {
  CommandsConfig result;
  const YamlValue *node = workdirNode(workdir);
  const YamlValue *commands = node != nullptr ? node->find("commands") : nullptr;
  if (commands == nullptr || !commands->isMap()) {
    return result;
  }
  for (const auto &item : commands->map) {
    std::vector<std::string> lines;
    for (const YamlValue &line : item.second.seq) {
      if (line.isScalar()) {
        lines.push_back(line.scalar);
      }
    }
    result.push_back(std::make_pair(item.first, lines));
  }
  return result;
}

void BoConfig::setCommands(const std::string &workdir, const CommandsConfig &commands) {
  YamlValue node = YamlValue::makeMap();
  for (const auto &item : commands) {
    YamlValue lines = YamlValue::makeSequence();
    for (const std::string &line : item.second) {
      lines.seq.push_back(YamlValue::makeString(line));
    }
    node.set(item.first, lines);
  }
  workdirNode(workdir)->set("commands", node);
}

} // namespace bo
