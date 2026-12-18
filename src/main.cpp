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

#include <algorithm>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#endif

#include "bo/client/bo_client.h"
#include "bo/client/bo_client_config.h"
#include "bo/client/bo_client_diff.h"
#include "bo/crypto/bo_keys.h"
#include "bo/bo_ignore.h"
#include "bo/bo_server.h"
#include "bo/server/bo_server_config.h"
#include "bo/bo_win_service.h"
#include "bo/bo_tls.h"
#include "bo/utils/bo_utils.h"
#include "bo_global.h"

namespace fs = std::filesystem;

namespace {

const std::vector<std::string> RESERVED_SUBCOMMANDS = {"config", "sync", "server", "remote", "diff", "ignore"};

// the arguments of the program without its name, as utf-8 strings. On windows argv comes in the
// code page of the system, so the arguments are taken from the wide command line there
std::vector<std::string> programArguments(int argc, char **argv) {
  std::vector<std::string> args;
#ifdef _WIN32
  (void)argc;
  (void)argv;
  int count = 0;
  LPWSTR *wide = CommandLineToArgvW(GetCommandLineW(), &count);
  if (wide != nullptr) {
    for (int i = 1; i < count; i++) {
      args.push_back(bo::wideToUtf8(wide[i]));
    }
    LocalFree(wide);
  }
#else
  for (int i = 1; i < argc; i++) {
    args.push_back(argv[i]);
  }
#endif
  return args;
}

class ArgsParser {
public:
  explicit ArgsParser(std::vector<std::string> args) : m_args(std::move(args)) {
  }

  bool empty() const {
    return m_args.empty();
  }

  std::string getArg(size_t idx) const {
    return idx < m_args.size() ? m_args[idx] : "";
  }

  bool hasArg(const std::vector<std::string> &names) const {
    for (const std::string &arg : m_args) {
      for (const std::string &name : names) {
        if (arg == name) {
          return true;
        }
      }
    }
    return false;
  }

  std::vector<std::string> after(size_t idx) const {
    std::vector<std::string> result;
    for (size_t i = idx; i < m_args.size(); i++) {
      result.push_back(m_args[i]);
    }
    return result;
  }

  // the value of an option given as '--name <value>' ("" when the option is not there)
  std::string optionValue(const std::string &name) const {
    for (size_t i = 0; i + 1 < m_args.size(); i++) {
      if (m_args[i] == name) {
        return m_args[i + 1];
      }
    }
    return "";
  }

private:
  std::vector<std::string> m_args;
};

void printHelp() {
  std::cout << "Usage:\n"
               "    'bo config init' - add current directory to config\n"
               "    'bo config info' - print info about current directory\n"
               "    'bo config deinit' - remove current directory from config\n"
               "    'bo config command' - Init command for current directory\n"
               "    'bo config remove-command <cmd_name>' - remove command for current directory\n"
               "    'bo config ls' - print configs\n"
               "    'bo config path' - path to config file\n"
               "    'bo config pubkey' - print the public key of this machine: a file in the 'clients' directory of "
               "the server, or known_hosts of a client\n"
               "    'bo sync [-f] [<server>] [<file|dir>]' - synchronize the files to the remote server:\n"
               "        everything, the files of one directory or one file; -f sends them even\n"
               "        when they did not change. For example: bo sync, bo sync src, bo sync src/main.cpp,\n"
               "        bo sync -f src\n"
               "    'bo sync back [-f] [<server>] [<file|dir>]' - take from the server the files that are missing\n"
               "        here or differ from those on the server; -f takes them also over the unsent changes of\n"
               "        this machine. A file that is not on the server stays here\n"
               "    'bo diff' - what 'bo sync' would send to the server and delete there now\n"
               "    'bo ignore [ls]' - the files that 'bo sync' does not synchronize: the patterns of this "
               "directory\n"
               "        ('ignore' of config.yml, the syntax of .gitignore) and what is ignored now\n"
               "    'bo ignore add <pattern>' - add the pattern; 'bo ignore rm <pattern>' - remove it. For example:\n"
               "        bo ignore add build/, bo ignore add '*.log', bo ignore rm build/\n"
               "    'bo remote run [-b|--background] [-o <log>] <cmd> <arg1> <arg2> ... <argN>' - call command on "
               "remote host;\n"
               "        -b: start it and return at once, the output goes to a log on the server (-o names the file\n"
               "        there, relative to the directory of the command; without it the server names one in the\n"
               "        directory 'logs' next to its settings)\n"
               "    'bo remote ls [-l] [-R] [<path>]' - the files of the server (with the sizes, all levels)\n"
               "    'bo remote ps [-a] [-l]' - the processes started by bo on the server; -l: with their logs;\n"
               "        -a: every process of the server (the right remote-ps: all is needed for it)\n"
               "    'bo remote kill-process [-9] [-y] [--all] <regexp>' - stop the processes of the server whose\n"
               "        command matches <regexp> (by the right remote-kill): the list is shown first; exactly one has\n"
               "        to match, or every match with --all; -9: at once (SIGKILL); -y: without the question\n"
               "    'bo server' - start server: the settings are read from bo-server.yml in the current directory\n"
               "    'bo server --config-dir <dir>' - the directory with bo-server.yml\n"
               "    'bo server init [--config-dir <dir>]' - create bo-server.yml, the directory clients and the keys\n"
               "        of the server (server.key, server.crt, server.pub) in <dir>\n"
               "    'bo win-service install --user system|<name> --config-dir <dir> [--name <name>] [--startup "
               "auto|manual]' - the server as a windows service (as administrator)\n"
               "    'bo win-service uninstall|start|stop|restart|status' - the windows service\n"
               "    'bo win-service log [-n <lines>]' - the last lines of the log of the windows service\n\n";
}

// the last lines of a text file
std::string lastLines(const std::string &path, int count) {
  std::string content;
  if (!bo::readFile(path, content)) {
    return "";
  }
  std::vector<std::string> lines = bo::split(content, '\n');
  if (!lines.empty() && lines.back().empty()) {
    lines.pop_back(); // the end of the last line
  }
  size_t from = lines.size() > static_cast<size_t>(count) ? lines.size() - static_cast<size_t>(count) : 0;
  std::string out;
  for (size_t i = from; i < lines.size(); i++) {
    out += lines[i] + "\n";
  }
  return out;
}

// 'bo win-service': the server as a windows service
int runWinServiceCommand(const ArgsParser &args) {
  std::string action = args.getArg(1);
  bo::WinServiceOptions options;
  options.name = args.optionValue("--name");
  if (options.name.empty()) {
    options.name = "bo-server";
  }
  options.configDir = args.optionValue("--config-dir");
  options.startup = args.optionValue("--startup");
  if (options.startup.empty()) {
    options.startup = "auto";
  }
  options.user = args.optionValue("--user");
  std::string error;
  if (action == "install") {
    if (options.configDir.empty()) {
      bo::fatal(
        80,
        "'bo win-service install' needs --config-dir <dir>: the directory with bo-server.yml (made by 'bo server init')"
      );
    }
    if (bo::trim(options.user).empty()) {
      std::string currentUser = bo::trim(bo::envVar("USERDOMAIN") + "\\" + bo::envVar("USERNAME"));
      bo::fatal(
        80,
        "'bo win-service install' needs --user system|<name>: the account the service runs under. 'system' is "
        "LocalSystem; or an account like .\\name, DOMAIN\\name — then the service gets the environment "
        "of that user" +
            (currentUser.empty() ? std::string() : " (the current user is " + currentUser + ")")
      );
    }
    if (options.startup != "auto" && options.startup != "manual") {
      bo::fatal(80, "--startup must be auto or manual");
    }
    // the settings are checked on any system: a broken bo-server.yml must not get into the registry
    bo::BoServerConfig config(options.configDir);
    if (!config.load(error)) {
      bo::fatal(80, "The settings of the server can not be read: " + error);
    }
    if (!bo::winServiceSupported()) {
      bo::fatal(80, "'bo win-service' is for windows only");
    }
    if (!bo::winServiceInstall(options, error)) {
      bo::fatal(80, error);
    }
    // the account as the service manager has it now (DOMAIN\name, LocalSystem, ...)
    bo::WinServiceStatus status;
    std::string account = bo::toLower(bo::trim(options.user)) == "system" ? "LocalSystem" : bo::trim(options.user);
    if (bo::winServiceQuery(options.name, status, error)) {
      account = status.account;
    }
    std::cout << "The service '" << options.name << "' is registered (startup " << options.startup << ")\n"
              << "  Account:  " << account << "\n"
              << "  Settings: " << config.configPath() << "\n"
              << "  Keys:     " << config.keys().keyPath << " (the certificate: " << config.keys().certPath
              << ")\n"
              << "  Log:      " << config.configDir() << "\\bo-server.log\n"
              << "Start it: bo win-service start --name " << options.name << "   (or: net start " << options.name
              << ")\n";
    return 0;
  }
  if (action == "log") {
    std::string configDir = options.configDir;
    if (configDir.empty()) {
      // on windows the directory is taken from the registered service
      if (!bo::winServiceSupported()) {
        bo::fatal(80, "'bo win-service log' needs --config-dir <dir> here");
      }
      bo::WinServiceStatus status;
      if (!bo::winServiceQuery(options.name, status, error)) {
        bo::fatal(80, error);
      }
      configDir = bo::configDirOfCommandLine(status.commandLine);
      if (configDir.empty()) {
        bo::fatal(
          80, "The command line of the service has no --config-dir: use 'bo win-service log --config-dir <dir>'"
        );
      }
    }
    int count = 50;
    std::string countText = args.optionValue("-n");
    if (!countText.empty()) {
      count = std::max(1, std::atoi(countText.c_str()));
    }
    std::string logPath = (fs::u8path(configDir) / "bo-server.log").u8string();
    std::string tail = lastLines(logPath, count);
    if (tail.empty()) {
      std::cout << "The log is empty or there is no " << logPath << " yet\n";
    } else {
      std::cout << tail;
    }
    return 0;
  }
  if (action == "run") {
    if (options.configDir.empty()) {
      bo::fatal(80, "'bo win-service run' needs --config-dir <dir>");
    }
    return bo::winServiceRun(options);
  }
  if (action == "uninstall" || action == "start" || action == "stop" || action == "restart" || action == "status") {
    if (!bo::winServiceSupported()) {
      bo::fatal(80, "'bo win-service' is for windows only");
    }
    if (action == "uninstall") {
      if (!bo::winServiceUninstall(options.name, error)) {
        bo::fatal(80, error);
      }
      std::cout << "The service '" << options.name << "' is removed\n";
    } else if (action == "start" || action == "restart") {
      if (action == "restart" && !bo::winServiceStop(options.name, error)) {
        bo::fatal(80, error);
      }
      if (!bo::winServiceStart(options.name, error)) {
        bo::fatal(80, error);
      }
      std::cout << "The service '" << options.name << "' is started\n";
    } else if (action == "stop") {
      if (!bo::winServiceStop(options.name, error)) {
        bo::fatal(80, error);
      }
      std::cout << "The service '" << options.name << "' is stopped\n";
    } else {
      bo::WinServiceStatus status;
      if (!bo::winServiceQuery(options.name, status, error)) {
        bo::fatal(80, error);
      }
      std::cout << "Service: " << options.name << "\n"
                << "State:   " << status.state << (status.pid != 0 ? " (pid " + std::to_string(status.pid) + ")" : "")
                << "\n"
                << "Account:  " << status.account << "\n"
                << "Startup: " << status.startup << "\n"
                << "Command: " << status.commandLine << "\n";
      std::string configDir = bo::configDirOfCommandLine(status.commandLine);
      if (!configDir.empty()) {
        std::cout << "Config:  " << configDir << "\n"
                  << "Log:     " << (fs::u8path(configDir) / "bo-server.log").u8string() << "\n";
      }
    }
    return 0;
  }
  std::cout << "Usage:\n"
               "    'bo win-service install --user system|<name> --config-dir <dir> [--name <name>] [--startup "
               "auto|manual]'\n"
               "    'bo win-service uninstall|start|stop|restart|status'\n"
               "    'bo win-service log [-n <lines>]'\n";
  return action.empty() ? 1 : 3;
}

// 'bo server': init (the default settings) and the start of the server
int runServerCommand(const ArgsParser &args) {
  std::string configDir = args.optionValue("--config-dir");
  bo::BoServerConfig config(configDir);
  std::string error;
  if (args.hasArg({"init"})) {
    bo::ServerInitResult init;
    if (!config.init(init, error)) {
      bo::fatal(24, error);
    }
    const std::string &configPath = config.configPath();
    std::string clientsDir = (fs::u8path(config.configDir()) / "clients").u8string();
    std::cout << (init.settingsCreated ? "Created " + configPath : configPath + " already exists and is not changed")
              << "\n";
    if (init.clientsDirCreated) {
      std::cout << "Created an empty directory " << clientsDir << ": put a file with the public key\n"
                   "of every machine that may connect there ('bo config pubkey' on a machine prints its key)\n";
    }
    if (!init.keysMade.empty()) {
      std::cout << "Created the keys of the server: ";
      for (size_t i = 0; i < init.keysMade.size(); i++) {
        std::cout << (i == 0 ? "" : ", ") << init.keysMade[i];
      }
      std::cout << "\n";
    }
    return init.settingsCreated ? 0 : 24; // an existing bo-server.yml: kept, told above
  }
  std::string where = configDir.empty() ? "the current directory" : configDir;
  if (!bo::isFile(config.configPath())) {
    bo::fatal(
      22,
      "bo-server.yml is not found in " + where + ": create it with 'bo server init' or point to the directory with "
      "'bo server --config-dir <dir>'"
    );
  }
  if (!config.load(error)) {
    bo::fatal(23, error);
  }
  bo::BoServer server("0.0.0.0", config);
  // Ctrl+C and 'kill' stop the server: the connections get time to finish
  std::signal(SIGTERM, bo::BoServer::requestStop);
  std::signal(SIGINT, bo::BoServer::requestStop);
  server.start();
  return 0;
}

std::string prompt(const std::string &text) {
  std::cout << text << std::flush;
  std::string line;
  if (!std::getline(std::cin, line)) {
    return "";
  }
  return line;
}

void saveConfig(bo::BoConfig &config) {
  std::string error;
  if (!config.save(error)) {
    bo::fatal(1, error);
  }
}

// The cache of the client for a server of the workdir: <BO_HOME>/<md5 of the workdir, the
// target directory and the host>.sqlite — 'bo config init' writes this path into the config
std::string defaultCachePath(const std::string &home, const std::string &workdir, const bo::ServerConfig &server) {
  return home + "/" + bo::md5_by_string(workdir + "|" + server.target_dir + "|" + server.host) + ".sqlite";
}

// The path of the cache of the client for this server. 'cache_path' missing from the config
// (written by hand, or of an earlier version): the cache gets its usual place, and the path
// is written into the config — without a question to the user
std::string cachePathOf(
    bo::BoConfig &config, const std::string &workdir, const std::string &serverName, bo::ServerConfig &server
) {
  if (!server.cache_path.empty()) {
    return server.cache_path;
  }
  server.cache_path = defaultCachePath(config.homeDir(), workdir, server);
  config.setCachePath(workdir, serverName, server.cache_path);
  saveConfig(config);
  std::cout << "The config has no cache_path for this server: the cache is " << server.cache_path
            << " (the path is written into the config)\n";
  return server.cache_path;
}

std::string subdirOf(const std::string &cur, const std::string &workdir) {
  return cur == workdir ? "" : cur.substr(workdir.size() + 1);
}

void selectServer(
  const bo::BoConfig &config,
  const std::string &workdir,
  const ArgsParser &args,
  size_t argIdx,
  const std::string &defaultName,
  bo::ServerConfig &server,
  std::string &serverName
) {
  serverName = defaultName;
  std::vector<std::string> names = config.serverNames(workdir);
  if (std::find(names.begin(), names.end(), args.getArg(argIdx)) != names.end()) {
    serverName = args.getArg(argIdx);
  }
  server.port = bo::DEFAULT_PORT;
  if (!config.getServer(workdir, serverName, server)) {
    bo::fatal(6, "Not found server '" + serverName + "' for directory '" + workdir + "'");
  }
}

// The path given to 'bo sync' and 'bo sync back' — a file, a directory ('.' — the current
// one) — as it is seen from the root of the project (a path relative to the current
// directory, which may be inside the project). "" — everything. Calls fatal() when there is
// no such file or directory (mayBeMissing: for 'bo sync back' it may be the path of a file
// that is on the server only)
bo::SyncPath syncPathOf(const std::string &workdir, const std::string &arg, bool mayBeMissing) {
  if (arg.empty()) {
    return bo::SyncPath();
  }
  std::error_code ec;
  fs::path full = fs::absolute(fs::u8path(arg), ec);
  fs::path rel = ec ? fs::path() : fs::relative(full, fs::u8path(workdir), ec);
  if (!ec) {
    std::string path = rel.lexically_normal().generic_u8string();
    if (path == ".") {
      return bo::SyncPath(); // the root of the project: everything
    }
    bool outside = path == ".." || bo::startsWith(path, "../");
    std::string inProject = (fs::u8path(workdir) / fs::u8path(path)).u8string();
    if (!outside && bo::isFile(inProject)) {
      return bo::SyncPath{path, false};
    }
    if (!outside && bo::isDir(inProject)) {
      return bo::SyncPath{path, true};
    }
    if (!outside && mayBeMissing) {
      return bo::SyncPath{path, true}; // the path of a file or a directory that is to come
    }
  }
  bo::fatal(14, "'" + arg + "' is not a file or a directory of the project " + workdir);
}

// The directory on the server a 'bo remote' command is for: the directory of the project the
// client is in, and the path given after the command
std::string remotePath(const std::string &subdir, std::string path) {
  while (!path.empty() && (path.back() == '/' || path.back() == '\\')) {
    path.pop_back();
  }
  while (!path.empty() && (path[0] == '/' || path[0] == '\\')) {
    path = path.substr(1);
  }
  if (path.empty()) {
    return subdir;
  }
  return subdir.empty() ? path : subdir + "/" + path;
}

int runConfigCommand(
  bo::BoConfig &config, const ArgsParser &args, const std::string &cur, const std::string &workdir, bool hasWorkdir
) {
  std::string sub = args.getArg(1);
  if (sub == "init") {
    if (hasWorkdir) {
      bo::fatal(4, "Already initialized directory: " + cur);
    }
    std::string host = bo::trim(prompt("Server: "));
    bo::ServerConfig server;
    server.host = host;
    server.target_dir = bo::trim(prompt("Target dir: "));
    server.cache_path = defaultCachePath(config.homeDir(), cur, server);
    config.addWorkdir(cur, server);
    saveConfig(config);
    std::cout << "Done.\n";
  } else if (sub == "deinit") {
    if (!hasWorkdir) {
      bo::fatal(5, "Not found initialized directory: " + cur);
    }
    std::cout << "Removing " << workdir << " from config\n\n";
    config.removeWorkdir(workdir);
    saveConfig(config);
    std::cout << "Done.\n";
  } else if (sub == "command") {
    if (!hasWorkdir) {
      bo::fatal(4, "Not initialized current directory: " + cur);
    }
    bo::CommandsConfig commands = config.commands(workdir);
    std::string name = args.getArg(2);
    if (name.empty()) {
      name = bo::trim(prompt("Command Name: "));
    } else {
      std::cout << "Command Name: " << name << "\n";
    }
    if (name.empty()) {
      bo::fatal(103, "Command '" + name + "' could not be empty");
    }
    bool exists = false;
    for (const auto &item : commands) {
      exists = exists || item.first == name;
    }
    if (exists) {
      bo::fatal(
        104,
        "Command '" + name +
          "' - alredy defined, please try another command or remove: "
          "'bo config remove-command " +
          name + "'"
      );
    }
    if (std::find(RESERVED_SUBCOMMANDS.begin(), RESERVED_SUBCOMMANDS.end(), name) != RESERVED_SUBCOMMANDS.end()) {
      bo::fatal(105, "Command '" + name + "' is reserved command name, please try again with another name");
    }
    std::vector<std::string> lines;
    for (;;) {
      std::string line = bo::trim(prompt("Command (empty string will be finish entry): "));
      if (line.empty()) {
        break;
      }
      lines.push_back(line);
    }
    commands.push_back(std::make_pair(name, lines));
    config.setCommands(workdir, commands);
    saveConfig(config);
    std::cout << "Done.\n";
  } else if (sub == "remove-command") {
    std::string name = args.getArg(2);
    if (name.empty()) {
      bo::fatal(
        110,
        "Expected name of command for remove, like "
        "'bo config remove-command cmd_name' replace cmd_name to your existing command"
      );
    }
    if (!hasWorkdir) {
      bo::fatal(111, "Not initialized current directory: " + cur);
    }
    bo::CommandsConfig commands = config.commands(workdir);
    bool found = false;
    for (size_t i = 0; i < commands.size(); i++) {
      if (commands[i].first == name) {
        commands.erase(commands.begin() + static_cast<long>(i));
        found = true;
        break;
      }
    }
    if (!found) {
      bo::fatal(112, "Not found registered command " + name);
    }
    config.setCommands(workdir, commands);
    saveConfig(config);
    std::cout << "Done.\n";
  } else if (sub == "ls") {
    for (const std::string &dir : config.workdirs()) {
      std::cout << "Dir: " << dir << "\n";
      for (const std::string &name : config.serverNames(dir)) {
        bo::ServerConfig server;
        config.getServer(dir, name, server);
        std::cout << "  -> Server '" << name << "'\n"
                  << "     - Host: " << server.host << "\n"
                  << "     - Target Directory: " << server.target_dir << "\n"
                  << "     - Cache: " << server.cache_path << "\n";
      }
    }
    std::cout << "\n";
  } else if (sub == "path") {
    std::cout << "BO_CONFIG_FILEPATH: " << config.filePath() << "\n";
  } else if (sub == "pubkey") {
    std::string report;
    std::string error;
    if (!bo::Tls::publicKeyReport(config.homeDir(), report, error)) {
      bo::fatal(12, "Could not create the identity: " + error);
    }
    // The second key of this machine: for the servers with 'tls-impl: self-crypto' (the own
    // crypto of bo). It is another pair, so it has its own fingerprint
    std::string own;
    if (!bo::crypto::ownKeyReport(config.homeDir(), own, error)) {
      bo::fatal(12, "Could not create the key for the own crypto: " + error);
    }
    std::cout << report << "\n" << own
              << "\nSave these public keys as files in a directory listed under 'clients' in bo-server.yml of\n"
                 "the server that must accept this machine (by default ./clients), or to 'known_hosts' in\n"
                 "BO_HOME of a client that must trust this machine as a server.\n";
  } else if (sub == "info") {
    if (!hasWorkdir) {
      bo::fatal(4, "Not initialized current directory: " + cur);
    }
    bo::ServerConfig server;
    if (!config.getServer(workdir, "base", server)) {
      bo::fatal(4, "Not found server 'base' for directory '" + workdir + "'");
    }
    std::cout << "\nWorkdir: " << workdir << "\n"
              << "Target host: " << server.host << ":" << server.port << "\n"
              << "Target directory: " << server.target_dir << "\n"
              << "Cache Files Info: " << server.cache_path << "\n\n";
  } else {
    printHelp();
    bo::fatal(3, "Unknown sub command '" + sub + "'");
  }
  return 0;
}

int runCommandStack(
  const std::string &name,
  const std::vector<std::string> &lines,
  const bo::BoConfig &config,
  const std::string &workdir,
  const std::string &cur
) {
  bo::ServerConfig server;
  std::string serverName;
  ArgsParser noArgs({});
  selectServer(config, workdir, noArgs, 0, "base", server, serverName);
  std::cout << "Found command " << name << "\n";
  for (const std::string &cmd : lines) {
    size_t pos = cmd.find(':');
    if (pos == std::string::npos) {
      bo::fatal(701, "Expected in command from config '<cmd-target>: ...'");
    }
    std::string target = bo::trim(cmd.substr(0, pos));
    std::string value = bo::trim(cmd.substr(pos + 1));
    if (target == "local") {
      std::cout << "local> " << value << "\n" << std::flush;
      if (std::system(value.c_str()) != 0) {
        bo::fatal(702, "Local command '" + value + "' ");
      }
    } else if (target == "remote-run") {
      std::cout << "remote-run (" << server.host << ":" << server.port << ")> " << value << "\n";
      bo::BoClientSocketHandler client(server, config.homeDir());
      int status = -1;
      client.runCommand(subdirOf(cur, workdir), {value}, status);
      if (status != 0) {
        bo::fatal(703, "Remote command failed (exit status " + std::to_string(status) + "): " + value);
      }
    } else {
      bo::fatal(701, "Unexpected '" + target + "' in command '" + cmd + "'");
    }
  }
  return 0;
}

} // namespace

// The patterns of 'bo ignore' of the workdir ('ignore' of config.yml): what 'bo sync' does
// not synchronize
bo::BoIgnore loadIgnore(const bo::BoConfig &config, const std::string &workdir) {
  bo::BoIgnore ignore;
  ignore.setPatterns(config.ignores(workdir));
  return ignore;
}

// Opens the cache of the client. The file is not a base, or is broken, or is of another
// format: the user is offered to remove it and to make a new one — then everything is sent
// to the server once. Without 'y' (and without an answer: a script) the program stops
void loadCache(bo::BoFilesCache &cache) {
  std::string error;
  if (cache.load(error)) {
    return;
  }
  if (!bo::isFile(cache.cachePath())) { // nothing to remove: the reason is elsewhere
    bo::fatal(601, error);
  }
  std::cout << error << "\n";
  bool answered = false;
  if (!bo::askYesNo("Remove it and make a new one? Everything will be sent to the server again [y/N] ", answered)) {
    bo::fatal(601, error);
  }
  if (!bo::removeFile(cache.cachePath())) {
    bo::fatal(601, "Could not remove the cache " + cache.cachePath());
  }
  if (!cache.load(error)) {
    bo::fatal(601, error);
  }
  std::cout << "The cache is made anew\n";
}

// 'bo ignore [ls]|add|rm [<pattern>]': the patterns of the workdir — 'ignore' of config.yml.
// Without a subcommand, or with 'ls': the patterns and what is ignored now
int runIgnoreCommand(
    bo::BoConfig &config, const ArgsParser &args, const std::string &cur, const std::string &workdir, bool hasWorkdir
) {
  if (!hasWorkdir) {
    bo::fatal(6, "Not found config for directory '" + cur + "'");
  }
  std::string sub = args.getArg(1);
  if (sub == "add" || sub == "rm") {
    std::string pattern; // a pattern may have spaces: all the arguments together
    for (const std::string &part : args.after(2)) {
      pattern += (pattern.empty() ? "" : " ") + part;
    }
    pattern = bo::trim(pattern);
    if (pattern.size() > 1 && pattern.back() == '\\') {
      pattern.back() = '/'; // typed the windows way: 'build\\' is the directory 'build/'
    }
    if (pattern.empty()) {
      bo::fatal(3, "Expected a pattern: 'bo ignore " + sub + " <pattern>'");
    }
    std::string error;
    bool done = sub == "add" ? config.addIgnore(workdir, pattern, error) : config.removeIgnore(workdir, pattern, error);
    if (!done) {
      bo::fatal(3, error);
    }
    saveConfig(config);
    if (sub == "add") {
      std::cout << "Added '" << pattern << "' to " << config.filePath()
                << ": 'bo sync' does not synchronize what matches it\n"
                   "    (what was synchronized before stays on the server)\n";
    } else {
      std::cout << "Removed '" << pattern << "' from " << config.filePath() << "\n";
    }
    return 0;
  }
  if (!sub.empty() && sub != "ls") {
    bo::fatal(3, "Usage: bo ignore ls|add|rm [<pattern>]");
  }
  std::vector<std::string> patterns = config.ignores(workdir);
  std::cout << "The patterns of " << config.filePath() << " for " << workdir << " (" << patterns.size() << "):\n";
  int number = 0;
  for (const std::string &pattern : patterns) {
    number++;
    std::cout << "  " << number << "  " << pattern << "\n";
  }
  if (patterns.empty()) {
    std::cout << "  (nothing is ignored; 'bo ignore add <pattern>' adds the first pattern)\n";
  }
  std::vector<std::string> ignored = bo::listIgnored(workdir, loadIgnore(config, workdir));
  std::cout << "Ignored now " << (ignored.empty() ? "nothing" : "(" + std::to_string(ignored.size()) + "):") << "\n";
  for (const std::string &path : ignored) {
    std::cout << "  " << path << "\n";
  }
  return 0;
}

int main(int argc, char **argv) {
  std::cout << "Welcome to bo (" << WSJCPP_APP_VERSION << ") c++ version!\n"
            << "Utility for sync files (like rsync) and "
               "run build on remote server (or Virtual Machine in local network).\n";

  bo::init_win_sockets initSockets;
#ifndef _WIN32
  std::signal(SIGPIPE, SIG_IGN); // a connection closed by the peer must not kill the process
#endif

#ifdef _WIN32
  // the output of bo is utf-8: the console has to decode it as utf-8 as well
  SetConsoleOutputCP(CP_UTF8);
#endif
  ArgsParser args(programArguments(argc, argv));
  bo::BoConfig config;
  config.init();

  std::string cur;
  try {
    cur = fs::current_path().lexically_normal().u8string();
  } catch (const std::exception &err) {
    bo::fatal(1, std::string("Could not get the current directory: ") + err.what());
  }
  std::string workdir;
  bool hasWorkdir = config.findWorkdir(cur, workdir);
  if (hasWorkdir) {
    std::cout << "Found workdir in config: " << workdir << "\n";
  }

  if (args.hasArg({"help", "/?", "-h", "--help"})) {
    printHelp();
    return 0;
  }

  std::string command = args.getArg(0);
  if (command == "config") {
    return runConfigCommand(config, args, cur, workdir, hasWorkdir);
  }

  if (command == "ignore") {
    return runIgnoreCommand(config, args, cur, workdir, hasWorkdir);
  }

  if (command == "sync") {
    if (!hasWorkdir) {
      bo::fatal(6, "Not found config for directory '" + cur + "'");
    }
    bool back = args.getArg(1) == "back"; // 'bo sync back': from the server to here
    // 'bo sync [back] [-f] [<server>] [<file|dir>]': what is not an option is the name of a
    // server (when there is one with that name) or the path
    std::vector<std::string> positional;
    for (const std::string &arg : args.after(back ? 2 : 1)) {
      if (arg != "-f" && arg != "--force") {
        positional.push_back(arg);
      }
    }
    if (positional.size() > 2) {
      std::string usage = back ? "bo sync back [-f] [<server>] [<file|dir>]" : "bo sync [-f] [<server>] [<file|dir>]";
      bo::fatal(3, "Usage: " + usage);
    }
    bo::ServerConfig server;
    std::string serverName;
    ArgsParser positionalArgs(positional);
    selectServer(config, workdir, positionalArgs, 0, "base", server, serverName);
    std::string pathArg;
    if (positional.size() == 2) {
      pathArg = positional[1];
    } else if (positional.size() == 1 && positional[0] != serverName) {
      pathArg = positional[0]; // the only word is not a server: it is the path
    }
    bo::SyncPath syncPath = syncPathOf(workdir, pathArg, back);
    bool force = args.hasArg({"-f", "--force"});
    bo::BoIgnore ignore = loadIgnore(config, workdir);
    if (!syncPath.path.empty() && ignore.isIgnored(syncPath.path, syncPath.isDir)) {
      std::cout << "'" << syncPath.path << "' is ignored ('bo ignore ls'): nothing to "
                << (back ? "take" : "synchronize") << "\n";
      return 0;
    }
    if (back) {
      std::cout << "Start syncing back\n    >from: " << server.host << ":" << server.port << "\n"
                << "    >to:   " << workdir << " \n";
      if (!syncPath.path.empty()) {
        std::string inProject = (fs::u8path(workdir) / fs::u8path(syncPath.path)).u8string();
        std::cout << "    >only: " << syncPath.path << (bo::isDir(inProject) ? "/ (the directory)\n" : " (the file)\n");
      }
      if (force) {
        std::cout << "    >forced: the version of the server wins, also over the changes of this machine\n";
      }
      bo::BoFilesCache cache(cachePathOf(config, workdir, serverName, server));
      loadCache(cache);
      cache.rescan(workdir, std::nullopt, ignore); // what is changed here and was not sent yet
      bo::BoClientSocketHandler client(server, config.homeDir());
      client.setWorkdir(workdir);
      std::vector<bo::SkippedFile> skipped;
      std::vector<std::string> leftAlone;
      int ignored = 0;
      if (!client.runPullBack(cache, syncPath, force, skipped, leftAlone, ignore, ignored)) {
        bo::fatal(7, "Sync back failed, the connection was lost");
      }
      std::string cacheError;
      if (!cache.save(cacheError)) {
        bo::fatal(601, "Could not save the cache " + cache.cachePath() + ": " + cacheError);
      }
      if (!leftAlone.empty()) {
        std::cout << "Not taken (changed here and not sent yet; 'bo sync back -f' takes the version of the server):\n";
        for (const std::string &path : leftAlone) {
          std::cout << "    " << path << "\n";
        }
      }
      if (!skipped.empty()) {
        std::string message = "Sync back failed: " + std::to_string(skipped.size()) +
                              " file(s) could not be taken from the server:";
        for (const bo::SkippedFile &file : skipped) {
          message += "\n    " + file.first + ": " + file.second;
        }
        bo::fatal(7, message);
      }
      return 0;
    }
    std::cout << "Start syncing files\n    >from: " << workdir << " \n"
              << "    >to: " << server.host << ":" << server.port << "\n";
    if (!syncPath.path.empty()) {
      std::cout << "    >only: " << syncPath.path << (syncPath.isDir ? "/ (the directory)\n" : " (the file)\n");
    }
    if (force) {
      std::cout << "    >forced: the files go to the server even when they did not change\n";
    }
    bo::BoFilesCache cache(cachePathOf(config, workdir, serverName, server));
    loadCache(cache);
    cache.setSyncPath(syncPath);
    cache.rescan(workdir, force ? std::optional<bo::SyncPath>(syncPath) : std::nullopt, ignore);
    std::string cacheError;
    if (!cache.save(cacheError)) {
      bo::fatal(601, "Could not save the cache " + cache.cachePath() + ": " + cacheError);
    }
    bo::BoClientSocketHandler client(server, config.homeDir());
    client.setWorkdir(workdir);
    std::vector<bo::SkippedFile> skipped;
    if (!client.runSync(cache, ignore, skipped)) {
      if (!skipped.empty()) {
        // the list of the files is printed at the end: during the sync the statistics go on
        std::string message = "Sync failed: " + std::to_string(skipped.size()) +
                              " file(s) could not be written on the server:";
        for (const bo::SkippedFile &file : skipped) {
          message += "\n    " + file.first + ": " + file.second;
        }
        message += "\n    the files stay in the cache, run 'bo sync' again when the problem is gone";
        bo::fatal(7, message);
      }
      bo::fatal(7, "Sync failed, not all actions completed");
    }
    return 0;
  }

  if (command == "diff") {
    if (!hasWorkdir) {
      bo::fatal(6, "Not found config for directory '" + cur + "'");
    }
    bo::ServerConfig server;
    std::string serverName;
    selectServer(config, workdir, args, 1, "base", server, serverName);
    bo::BoFilesCache cache(cachePathOf(config, workdir, serverName, server));
    loadCache(cache);
    cache.rescan(workdir, std::nullopt, loadIgnore(config, workdir)); // the cache is not saved: it only shows
    std::vector<bo::DiffEntry> entries = bo::localDiff(cache, subdirOf(cur, workdir));
    int changes = bo::printDiff(entries, "What 'bo sync' would do now");
    std::cout << bo::localDiffSummary(entries) << "\n";
    return changes == 0 ? 0 : 1;
  }

  if (command == "server") {
    return runServerCommand(args);
  }

  if (command == "win-service") {
    return runWinServiceCommand(args);
  }

  if (command == "remote") {
    if (!hasWorkdir) {
      bo::fatal(6, "Not found config for directory '" + cur + "'");
    }
    bo::ServerConfig server;
    std::string serverName;
    selectServer(config, workdir, args, 2, "base", server, serverName);
    if (args.getArg(1) == "run") {
      // the options are before the command: what follows it is the command with its arguments
      bool background = false;
      std::string output;
      std::vector<std::string> rest = args.after(2);
      size_t first = 0;
      for (; first < rest.size(); first++) {
        const std::string &arg = rest[first];
        if (arg == "-b" || arg == "--background") {
          background = true;
        } else if (arg == "-o" || arg == "--output") {
          if (first + 1 >= rest.size()) {
            bo::fatal(3, "Expected the file after " + arg + ": bo remote run [-b] [-o <log>] <cmd> <arg1> ...");
          }
          output = rest[++first];
        } else {
          break;
        }
      }
      std::vector<std::string> command(rest.begin() + static_cast<long>(first), rest.end());
      bo::BoClientSocketHandler client(server, config.homeDir());
      if (background) {
        std::cout << "Run command on remote host " << server.host << ":" << server.port << " in the background\n";
        if (command.empty()) {
          bo::fatal(3, "Usage: bo remote run [-b|--background] [-o <log>] <cmd> <arg1> <arg2> ... <argN>");
        }
        long long pid = 0;
        std::string logPath;
        std::string error;
        if (!client.runCommandBackground(subdirOf(cur, workdir), command, output, pid, logPath, error)) {
          bo::fatal(1, error);
        }
        std::string name;
        for (const std::string &part : command) {
          name += (name.empty() ? "" : " ") + part;
        }
        std::cout << "Started on the server: pid " << pid << "\n"
                     "    " << name << "\n"
                     "The output goes to " << logPath << " (on the server)\n";
        return 0; // the exit code of the command is not known: it goes on
      }
      std::cout << "Run command on remote host " << server.host << ":" << server.port << "\n";
      int status = -1;
      client.runCommand(subdirOf(cur, workdir), command, status);
      return status >= 0 ? status : 1; // the exit code of bo is the exit code of the remote command
    }
    if (args.getArg(1) == "ps") {
      bool all = false;
      bool withLogs = false;
      for (const std::string &arg : args.after(2)) {
        if (arg == "-a" || arg == "--all") {
          all = true;
        } else if (arg == "-l" || arg == "--logs") {
          withLogs = true;
        } else {
          bo::fatal(3, "Usage: bo remote ps [-a] [-l]");
        }
      }
      std::vector<std::string> lines;
      std::string error;
      bo::BoClientSocketHandler client(server, config.homeDir());
      if (!client.listProcesses(all ? "all" : withLogs ? "bo-long" : "bo", lines, error)) {
        bo::fatal(1, error);
      }
      std::cout << (all ? "The processes of the server:\n" : "The processes bo started on the server:\n");
      for (const std::string &line : lines) {
        std::cout << line << "\n";
      }
      return 0;
    }
    if (args.getArg(1) == "kill-process") {
      bool hard = false;
      bool yes = false;
      bool several = false;
      std::string expression;
      const std::string usage = "Usage: bo remote kill-process [-9|--kill] [-y|--yes] [--all] <regexp>";
      for (const std::string &arg : args.after(2)) {
        if (arg == "-9" || arg == "--kill") {
          hard = true;
        } else if (arg == "-y" || arg == "--yes") {
          yes = true;
        } else if (arg == "--all") {
          several = true;
        } else if (expression.empty() && !bo::startsWith(arg, "-")) {
          // one word: a regexp with spaces goes in quotes. The server takes the line without
          // the spaces at its ends, so they are taken out here too
          expression = bo::trim(arg);
        } else {
          bo::fatal(3, usage);
        }
      }
      if (expression.empty()) {
        bo::fatal(3, usage);
      }
      bo::KillResult result;
      std::string error;
      bo::BoClientSocketHandler client(server, config.homeDir());
      bool done = client.killProcesses(
          expression, several, hard,
          [&expression](const std::vector<std::string> &lines) {
            std::cout << "The processes of the server that match '" << expression << "':\n";
            for (const std::string &line : lines) {
              std::cout << line << "\n";
            }
          },
          [yes](size_t count) {
            bool answered = false;
            std::string question =
                "Kill " + std::to_string(count) + (count == 1 ? " process? [y/N] " : " processes? [y/N] ");
            return yes || bo::askYesNo(question, answered);
          },
          result, error
      );
      if (!done) {
        bo::fatal(1, error);
      }
      if (!result.confirmed) {
        std::cout << "Nothing is killed\n";
        return 1;
      }
      // how they were stopped is what the server says (it depends on its system)
      std::string how = result.way.empty() ? "the request of the client" : result.way;
      if (result.survived == 0) {
        std::cout << "Killed " << result.killed << (result.killed == 1 ? " process" : " processes") << " (" << how
                  << ")\n";
        return 0;
      }
      std::cout << "Killed " << result.killed << " of " << result.killed + result.survived << " processes; "
                << result.survived << (result.survived == 1 ? " goes" : " go") << " on (" << how;
      if (!hard) {
        std::cout << " does not end " << (result.survived == 1 ? "it" : "them") << ": try -9";
      }
      std::cout << ")\n";
      return 1;
    }
    if (args.getArg(1) == "ls") {
      bool withSizes = false;
      bool recursive = false;
      std::string path;
      for (const std::string &arg : args.after(2)) {
        if (arg == "-l") {
          withSizes = true;
        } else if (arg == "-R" || arg == "-r") {
          recursive = true;
        } else {
          path = arg;
        }
      }
      std::string listed = remotePath(subdirOf(cur, workdir), path);
      std::vector<bo::RemoteFile> entries;
      std::string error;
      bo::BoClientSocketHandler client(server, config.homeDir());
      if (!client.listFiles(listed, false, entries, error)) {
        bo::fatal(1, error);
      }
      std::vector<std::string> shown; // a directory of the first level is shown once
      for (const bo::RemoteFile &entry : entries) {
        std::string name = entry.path;
        bool isDir = entry.isDir;
        size_t slash = entry.path.find('/');
        if (slash != std::string::npos && !recursive) {
          name = entry.path.substr(0, slash);
          isDir = true;
        }
        bool already = false;
        for (const std::string &previous : shown) {
          already = already || previous == name;
        }
        if (already) {
          continue;
        }
        shown.push_back(name);
        std::cout << (isDir || !withSizes ? "" : std::to_string(entry.size) + " ") << name << (isDir ? "/" : "")
                  << "\n";
      }
      return 0;
    }
    std::cerr << "Unknown subcommand for remote '" << args.getArg(1) << "'\n";
    return 1;
  }

  if (hasWorkdir) {
    for (const auto &item : config.commands(workdir)) {
      if (item.first == command) {
        return runCommandStack(item.first, item.second, config, workdir, cur);
      }
    }
  }

  printHelp();
  bo::fatal(104, "Could not understand please call 'bo help'");
}
