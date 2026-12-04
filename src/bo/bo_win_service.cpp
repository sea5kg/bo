/**********************************************************************************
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

#include "bo_win_service.h"

#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <streambuf>
#include <thread>
#include <vector>

#include "bo_server.h"
#include "bo_utils.h"

#ifdef _WIN32
#include <conio.h>
#include <windows.h>
#include <winsvc.h>
#endif

namespace fs = std::filesystem;

namespace bo {

#ifdef _WIN32

namespace {

// what 'bo win-service run' was started with
std::wstring g_serviceName;
std::string g_configDir;
std::string g_homeDir;

SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
SERVICE_STATUS g_status = {};
BoServer *g_server = nullptr;

std::string lastErrorText(DWORD code) {
  wchar_t *text = nullptr;
  DWORD size = FormatMessageW(
      FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
      reinterpret_cast<LPWSTR>(&text), 0, nullptr
  );
  std::string result = size > 0 && text != nullptr ? wideToUtf8(text) : "error " + std::to_string(code);
  if (text != nullptr) {
    LocalFree(text);
  }
  while (!result.empty() && (result.back() == '\r' || result.back() == '\n' || result.back() == ' ')) {
    result.pop_back();
  }
  return result;
}

// the message of a failed call to the service manager: without the administrator rights
// it is said so — that is the usual reason
std::string scmError(const std::string &what) {
  DWORD code = GetLastError();
  std::string text = what + " failed: " + lastErrorText(code);
  if (code == ERROR_ACCESS_DENIED) {
    text += " (start the console as administrator)";
  }
  return text;
}

void closeServiceHandles(SC_HANDLE service, SC_HANDLE scm) {
  if (service != nullptr) {
    CloseServiceHandle(service);
  }
  if (scm != nullptr) {
    CloseServiceHandle(scm);
  }
}

void reportStatus(DWORD state, DWORD exitCode, DWORD waitHintMs) {
  g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  g_status.dwCurrentState = state;
  g_status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
  g_status.dwWin32ExitCode = exitCode;
  g_status.dwServiceSpecificExitCode = 0;
  g_status.dwCheckPoint++;
  g_status.dwWaitHint = waitHintMs;
  SetServiceStatus(g_statusHandle, &g_status);
}

DWORD WINAPI controlHandler(DWORD control, DWORD eventType, LPVOID eventData, LPVOID context) {
  (void)eventType;
  (void)eventData;
  (void)context;
  switch (control) {
  case SERVICE_CONTROL_STOP:
  case SERVICE_CONTROL_SHUTDOWN:
    reportStatus(SERVICE_STOP_PENDING, NO_ERROR, 15000);
    if (g_server != nullptr) {
      g_server->stop();
    }
    return NO_ERROR;
  case SERVICE_CONTROL_INTERROGATE:
    return NO_ERROR;
  default:
    return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

// The log of the service: it has no console, so everything the server prints goes to the
// file, every line with the time
class LogStreamBuf : public std::streambuf {
public:
  explicit LogStreamBuf(const std::string &path) : m_file(std::filesystem::u8path(path), std::ios::app) {
  }

  bool isOpen() const {
    return m_file.is_open();
  }

protected:
  int_type overflow(int_type c) override {
    if (!traits_type::eq_int_type(c, traits_type::eof())) {
      m_pending.push_back(traits_type::to_char_type(c));
    }
    return traits_type::not_eof(c);
  }

  int sync() override {
    for (char c : m_pending) {
      if (m_lineStart) {
        m_file << timeText() << ' ';
        m_lineStart = false;
      }
      m_file << c;
      if (c == '\n') {
        m_lineStart = true;
      }
    }
    m_pending.clear();
    m_file.flush();
    return m_file.good() ? 0 : -1;
  }

private:
  static std::string timeText() {
    char text[32] = {0};
    std::time_t now = std::time(nullptr);
    std::tm *local = std::localtime(&now);
    if (local != nullptr) {
      std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", local);
    }
    return text;
  }

  std::ofstream m_file;
  std::string m_pending;
  bool m_lineStart = true;
};

void WINAPI serviceMain(DWORD argc, LPWSTR *argv) {
  (void)argc;
  (void)argv;
  g_statusHandle = RegisterServiceCtrlHandlerExW(g_serviceName.c_str(), controlHandler, nullptr);
  if (g_statusHandle == nullptr) {
    return;
  }
  reportStatus(SERVICE_START_PENDING, NO_ERROR, 5000);

  std::string logPath = (std::filesystem::u8path(g_configDir) / "bo-server.log").u8string();
  LogStreamBuf *logBuf = new LogStreamBuf(logPath); // lives until the process ends
  if (logBuf->isOpen()) {
    std::cout.rdbuf(logBuf);
    std::cerr.rdbuf(logBuf);
    std::cout << "The service " << wideToUtf8(g_serviceName) << " is started by the service manager\n";
  }

  ServerSettings settings;
  std::string error;
  if (!loadServerSettings(g_configDir, settings, error)) {
    std::cout << "The service can not start: " << error << std::endl;
    g_status.dwServiceSpecificExitCode = 1;
    reportStatus(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR, 0);
    return;
  }
  BoServer server("0.0.0.0", settings, g_homeDir);
  g_server = &server;
  std::thread serverThread([&server]() { server.start(); });
  reportStatus(SERVICE_RUNNING, NO_ERROR, 0);
  serverThread.join(); // ends when the service is stopped
  g_server = nullptr;
  reportStatus(SERVICE_STOPPED, NO_ERROR, 0);
}

bool endsWithText(const std::string &s, const std::string &suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Does the account need a password to be registered as a service? The system account and
// the built-in service accounts do not
bool needsPassword(const std::string &user) {
  std::string s = toLower(trim(user));
  return s != "system" && s != "localservice" && s != "networkservice" &&
         !endsWithText(s, "\\localservice") && !endsWithText(s, "\\networkservice");
}

// The password of the account for the service manager: typed in the console, not echoed.
// Returns false when it can not be asked for (the input is not a console)
bool servicePassword(const std::string &user, std::wstring &password, std::string &error) {
  password.clear();
  DWORD consoleMode = 0;
  if (GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &consoleMode) == 0) {
    error = "The password of '" + user + "' is asked for when the service is installed: run bo in a console";
    return false;
  }
  std::cout << "Password of '" << user << "' for the service manager (it keeps the password, bo does not): "
            << std::flush;
  for (;;) {
    wint_t c = _getwch();
    if (c == '\r' || c == '\n' || c == static_cast<wint_t>(WEOF)) {
      break;
    }
    if (c == 0 || c == 0xE0) { // a special key: its code follows and is ignored
      _getwch();
    } else if (c == '\b') {
      if (!password.empty()) {
        password.pop_back();
      }
    } else if (c == 0x03) { // Ctrl+C
      std::cout << "\n";
      error = "Interrupted";
      return false;
    } else if (c >= 0x20) {
      password += static_cast<wchar_t>(c);
    }
  }
  std::cout << "\n";
  return true;
}

std::string stateName(DWORD state) {
  switch (state) {
  case SERVICE_STOPPED:
    return "stopped";
  case SERVICE_START_PENDING:
    return "starting";
  case SERVICE_STOP_PENDING:
    return "stopping";
  case SERVICE_RUNNING:
    return "running";
  case SERVICE_CONTINUE_PENDING:
    return "resuming";
  case SERVICE_PAUSE_PENDING:
    return "pausing";
  case SERVICE_PAUSED:
    return "paused";
  default:
    return "unknown";
  }
}

// waits until the service is in the wanted state (false when it is not, after the timeout)
bool waitForState(SC_HANDLE service, DWORD wanted, int timeoutSec) {
  for (int i = 0; i < timeoutSec * 2; i++) {
    SERVICE_STATUS status;
    std::memset(&status, 0, sizeof(status));
    if (QueryServiceStatus(service, &status) && status.dwCurrentState == wanted) {
      return true;
    }
    Sleep(500);
  }
  return false;
}

} // namespace

bool winServiceSupported() {
  return true;
}

bool winServiceInstall(const WinServiceOptions &options, std::string &error) {
  std::string executable = executablePath();
  if (executable.empty()) {
    error = "Could not find the path of bo.exe";
    return false;
  }
  std::error_code ec;
  fs::path configDir = fs::absolute(fs::u8path(options.configDir), ec).lexically_normal();
  fs::path homeDir = fs::absolute(fs::u8path(options.homeDir), ec).lexically_normal();
  if (ec || !fs::is_directory(configDir, ec)) {
    error = "The config directory does not exist: " + options.configDir;
    return false;
  }
  std::string commandLine = "\"" + executable + "\" win-service run --name \"" + options.name + "\" --config-dir \"" +
                            configDir.u8string() + "\" --bo-home \"" + homeDir.u8string() + "\"";
  // the account of the service: LocalSystem ("system") or the given account with its password
  bool systemAccount = toLower(trim(options.user)) == "system";
  std::wstring account = systemAccount ? std::wstring() : utf8ToWide(trim(options.user));
  std::wstring password;
  if (!systemAccount && needsPassword(options.user) && !servicePassword(options.user, password, error)) {
    return false;
  }
  std::wstring name = utf8ToWide(options.name);
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
  if (scm == nullptr) {
    error = scmError("OpenSCManager");
    return false;
  }
  SC_HANDLE service = CreateServiceW(
      scm, name.c_str(), L"bo server", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
      options.startup == "manual" ? SERVICE_DEMAND_START : SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
      utf8ToWide(commandLine).c_str(), nullptr, nullptr, systemAccount ? nullptr : account.c_str(),
      password.empty() ? nullptr : password.c_str(), nullptr
  );
  if (service == nullptr) {
    DWORD code = GetLastError();
    error = code == ERROR_SERVICE_EXISTS
                ? "The service '" + options.name + "' already exists: 'bo win-service uninstall' removes it"
                : scmError("CreateService");
    if (code == ERROR_LOGON_FAILURE || code == ERROR_NO_SUCH_USER || code == ERROR_ACCOUNT_DISABLED ||
        code == ERROR_PASSWORD_EXPIRED) {
      error += " (the account '" + options.user + "' or its password)";
    }
    closeServiceHandles(nullptr, scm);
    return false;
  }
  SERVICE_DESCRIPTIONW description;
  std::wstring text = L"bo server: synchronizes files and runs commands for the machines of its keys file";
  description.lpDescription = const_cast<LPWSTR>(text.c_str());
  ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &description);
  // the service manager starts the server again when it dies: a minute later
  SC_ACTION action;
  action.Type = SC_ACTION_RESTART;
  action.Delay = 60000;
  SERVICE_FAILURE_ACTIONSW failure;
  std::memset(&failure, 0, sizeof(failure));
  failure.dwResetPeriod = 86400;
  failure.cActions = 1;
  failure.lpsaActions = &action;
  ChangeServiceConfig2W(service, SERVICE_CONFIG_FAILURE_ACTIONS, &failure);
  closeServiceHandles(service, scm);
  return true;
}

bool winServiceUninstall(const std::string &name, std::string &error) {
  std::wstring wideName = utf8ToWide(name);
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (scm == nullptr) {
    error = scmError("OpenSCManager");
    return false;
  }
  SC_HANDLE service = OpenServiceW(scm, wideName.c_str(), DELETE | SERVICE_STOP | SERVICE_QUERY_STATUS);
  if (service == nullptr) {
    error = GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? "The service '" + name + "' is not installed"
                                                            : scmError("OpenService");
    closeServiceHandles(nullptr, scm);
    return false;
  }
  SERVICE_STATUS status;
  std::memset(&status, 0, sizeof(status));
  if (QueryServiceStatus(service, &status) && status.dwCurrentState != SERVICE_STOPPED) {
    ControlService(service, SERVICE_CONTROL_STOP, &status);
    waitForState(service, SERVICE_STOPPED, 30);
  }
  bool deleted = DeleteService(service) != 0;
  if (!deleted) {
    error = scmError("DeleteService");
  }
  closeServiceHandles(service, scm);
  return deleted;
}

bool winServiceStart(const std::string &name, std::string &error) {
  std::wstring wideName = utf8ToWide(name);
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (scm == nullptr) {
    error = scmError("OpenSCManager");
    return false;
  }
  SC_HANDLE service = OpenServiceW(scm, wideName.c_str(), SERVICE_START | SERVICE_QUERY_STATUS);
  if (service == nullptr) {
    error = GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? "The service '" + name + "' is not installed"
                                                            : scmError("OpenService");
    closeServiceHandles(nullptr, scm);
    return false;
  }
  bool started = StartServiceW(service, 0, nullptr) != 0;
  if (!started) {
    error = GetLastError() == ERROR_SERVICE_ALREADY_RUNNING ? "The service '" + name + "' is running already"
                                                            : scmError("StartService");
  }
  closeServiceHandles(service, scm);
  return started;
}

bool winServiceStop(const std::string &name, std::string &error) {
  std::wstring wideName = utf8ToWide(name);
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (scm == nullptr) {
    error = scmError("OpenSCManager");
    return false;
  }
  SC_HANDLE service = OpenServiceW(scm, wideName.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS);
  if (service == nullptr) {
    error = GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? "The service '" + name + "' is not installed"
                                                            : scmError("OpenService");
    closeServiceHandles(nullptr, scm);
    return false;
  }
  SERVICE_STATUS status;
  std::memset(&status, 0, sizeof(status));
  bool stopped = QueryServiceStatus(service, &status) != 0;
  if (stopped && status.dwCurrentState != SERVICE_STOPPED) {
    stopped = ControlService(service, SERVICE_CONTROL_STOP, &status) != 0;
    if (!stopped) {
      error = scmError("ControlService");
    } else if (!waitForState(service, SERVICE_STOPPED, 30)) {
      stopped = false;
      error = "The service '" + name + "' did not stop in 30 seconds";
    }
  }
  closeServiceHandles(service, scm);
  return stopped;
}

bool winServiceQuery(const std::string &name, WinServiceStatus &status, std::string &error) {
  std::wstring wideName = utf8ToWide(name);
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (scm == nullptr) {
    error = scmError("OpenSCManager");
    return false;
  }
  SC_HANDLE service = OpenServiceW(scm, wideName.c_str(), SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG);
  if (service == nullptr) {
    error = GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST ? "The service '" + name + "' is not installed"
                                                            : scmError("OpenService");
    closeServiceHandles(nullptr, scm);
    return false;
  }
  SERVICE_STATUS_PROCESS process;
  std::memset(&process, 0, sizeof(process));
  DWORD needed = 0;
  bool ok = QueryServiceStatusEx(
                service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&process), sizeof(process), &needed
            ) != 0;
  WinServiceStatus result;
  if (ok) {
    result.state = stateName(process.dwCurrentState);
    result.pid = process.dwProcessId;
    DWORD bytes = 0;
    QueryServiceConfigW(service, nullptr, 0, &bytes);
    std::vector<unsigned char> buffer(bytes);
    auto config = reinterpret_cast<LPQUERY_SERVICE_CONFIGW>(buffer.data());
    if (QueryServiceConfigW(service, config, bytes, &bytes)) {
      result.startup = config->dwStartType == SERVICE_AUTO_START ? "auto" : "manual";
      result.account = config->lpServiceStartName != nullptr ? wideToUtf8(config->lpServiceStartName) : "LocalSystem";
      result.commandLine = config->lpBinaryPathName != nullptr ? wideToUtf8(config->lpBinaryPathName) : "";
    }
  } else {
    error = scmError("QueryServiceStatus");
  }
  closeServiceHandles(service, scm);
  status = result;
  return ok;
}

int winServiceRun(const WinServiceOptions &options) {
  g_serviceName = utf8ToWide(options.name);
  g_configDir = options.configDir;
  g_homeDir = options.homeDir;
  SERVICE_TABLE_ENTRYW table[] = {{g_serviceName.data(), serviceMain}, {nullptr, nullptr}};
  if (!StartServiceCtrlDispatcherW(table)) {
    // the process was not started by the service manager: a console, a script
    DWORD code = GetLastError();
    std::cerr << "'bo win-service run' is started by the service manager, not by hand: use 'bo win-service start' or "
                 "'net start "
              << options.name << "' (error " << code << ": " << lastErrorText(code) << ")\n";
    return 80;
  }
  return 0;
}

} // namespace bo

#else // not windows

namespace {

const char *ONLY_WINDOWS = "'bo win-service' is for windows only";

} // namespace

bool winServiceSupported() {
  return false;
}

bool winServiceInstall(const WinServiceOptions &options, std::string &error) {
  (void)options;
  error = ONLY_WINDOWS;
  return false;
}

bool winServiceUninstall(const std::string &name, std::string &error) {
  (void)name;
  error = ONLY_WINDOWS;
  return false;
}

bool winServiceStart(const std::string &name, std::string &error) {
  (void)name;
  error = ONLY_WINDOWS;
  return false;
}

bool winServiceStop(const std::string &name, std::string &error) {
  (void)name;
  error = ONLY_WINDOWS;
  return false;
}

bool winServiceQuery(const std::string &name, WinServiceStatus &status, std::string &error) {
  (void)name;
  (void)status;
  error = ONLY_WINDOWS;
  return false;
}

int winServiceRun(const WinServiceOptions &options) {
  (void)options;
  std::cerr << ONLY_WINDOWS << "\n";
  return 80;
}

} // namespace bo

#endif

namespace bo {

std::string configDirOfCommandLine(const std::string &commandLine) {
  const std::string marker = "--config-dir";
  size_t at = commandLine.find(marker);
  if (at == std::string::npos) {
    return "";
  }
  size_t from = at + marker.size();
  while (from < commandLine.size() && commandLine[from] == ' ') {
    from++;
  }
  if (from >= commandLine.size()) {
    return "";
  }
  if (commandLine[from] == '"') {
    size_t end = commandLine.find('"', from + 1);
    return end == std::string::npos ? "" : commandLine.substr(from + 1, end - from - 1);
  }
  size_t end = commandLine.find(' ', from);
  return commandLine.substr(from, end == std::string::npos ? std::string::npos : end - from);
}

} // namespace bo
