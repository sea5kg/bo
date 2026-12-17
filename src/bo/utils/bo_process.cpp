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

#include "bo_process.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>

#ifndef _WIN32
#ifdef __APPLE__
#include <sys/types.h>
#include <sys/sysctl.h>
#endif
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "bo/utils/bo_utils.h"


#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#else
#include <sys/types.h>
#endif

namespace bo {

// A child process with its stdout and stderr merged into one pipe, read line by line
class Process : public process {
public:
  Process();
  ~Process();
  Process(const Process &) = delete;
  Process &operator=(const Process &) = delete;

  // Returns false and fills the error if the process could not be started
  virtual bool start(const std::vector<std::string> &args, const std::string &workDir, std::string &error) override;

  // The same, but the process gets stdinText as its standard input (the end of the input
  // comes right after it). The text has to be small: it is written into the pipe at once
  virtual bool start_with_stdin(
      const std::vector<std::string> &args, const std::string &workDir, const std::string &stdinText,
      std::string &error
  ) override;

  // Reads one line (with '\n' at the end if it was there). Returns false on EOF or error.
  virtual bool read_line(std::string &line) override;

  virtual bool is_running() override;

  // Asks the process to end (SIGTERM): a server stops its work properly. kill() is the
  // hard stop for when it does not
  virtual void terminate() override;

  virtual void kill() override;

  // Waits for the process and returns its exit code
  // (128 + the signal number if the process was killed by a signal, -1 on error)
  virtual int wait() override;

private:
  bool startImpl(
      const std::vector<std::string> &args, const std::string &workDir, const std::string *stdinText, std::string &error
  );
  void closePipe();
  bool readChunk(std::string &chunk);

#ifdef _WIN32
  PROCESS_INFORMATION m_proc;
  HANDLE m_pipe;
#else
  pid_t m_pid;
  int m_fd;
#endif
  bool m_started;
  bool m_exited;
  int m_status;
  std::string m_buffer;
};

} // namespace bo

namespace bo {

// impl create
std::shared_ptr<process> process::create() {
  return std::make_shared<Process>();
};

namespace {
constexpr size_t READ_CHUNK = 65536;
} // namespace

// ---------------------------------------------------------------------
// POSIX

#ifndef _WIN32

Process::Process() : m_pid(-1), m_fd(-1), m_started(false), m_exited(false), m_status(-1) {
}

Process::~Process() {
  if (m_started) {
    kill();
    wait();
  }
}

void Process::closePipe() {
  if (m_fd >= 0) {
    ::close(m_fd);
    m_fd = -1;
  }
}

bool Process::start(const std::vector<std::string> &args, const std::string &workDir, std::string &error) {
  return startImpl(args, workDir, nullptr, error);
}

bool Process::start_with_stdin(
    const std::vector<std::string> &args, const std::string &workDir, const std::string &stdinText, std::string &error
) {
  return startImpl(args, workDir, &stdinText, error);
}

bool Process::startImpl(
    const std::vector<std::string> &args, const std::string &workDir, const std::string *stdinText, std::string &error
) {
  if (args.empty()) {
    error = "Empty command";
    return false;
  }
  int fds[2];
  if (pipe(fds) != 0) {
    error = std::string("pipe() failed: ") + std::strerror(errno);
    return false;
  }
  int in[2] = {-1, -1};
  if (stdinText != nullptr && pipe(in) != 0) {
    ::close(fds[0]);
    ::close(fds[1]);
    error = std::string("pipe() failed: ") + std::strerror(errno);
    return false;
  }
  std::vector<char *> argv;
  for (const std::string &arg : args) {
    argv.push_back(const_cast<char *>(arg.c_str()));
  }
  argv.push_back(nullptr);
  pid_t pid = fork();
  if (pid < 0) {
    ::close(fds[0]);
    ::close(fds[1]);
    if (in[0] >= 0) {
      ::close(in[0]);
      ::close(in[1]);
    }
    error = std::string("fork() failed: ") + std::strerror(errno);
    return false;
  }
  if (pid == 0) {
    ::close(fds[0]);
    if (stdinText != nullptr) {
      dup2(in[0], STDIN_FILENO);
      ::close(in[1]);
      if (in[0] != STDIN_FILENO) {
        ::close(in[0]);
      }
    }
    dup2(fds[1], STDOUT_FILENO);
    dup2(fds[1], STDERR_FILENO);
    if (fds[1] != STDOUT_FILENO && fds[1] != STDERR_FILENO) {
      ::close(fds[1]);
    }
    if (!workDir.empty() && chdir(workDir.c_str()) != 0) {
      _exit(127);
    }
    execvp(argv[0], argv.data());
    _exit(127);
  }
  ::close(fds[1]);
  if (stdinText != nullptr) {
    // the text is small: it fits into the pipe, the end of the input comes after it
    ::close(in[0]);
    ssize_t ignored = ::write(in[1], stdinText->data(), stdinText->size());
    (void)ignored;
    ::close(in[1]);
  }
  m_pid = pid;
  m_fd = fds[0];
  m_started = true;
  m_exited = false;
  m_status = -1;
  m_buffer.clear();
  return true;
}

bool Process::readChunk(std::string &chunk) {
  char buf[READ_CHUNK];
  ssize_t n = ::read(m_fd, buf, sizeof(buf));
  if (n <= 0) {
    return false;
  }
  chunk.assign(buf, static_cast<size_t>(n));
  return true;
}

bool Process::read_line(std::string &line) {
  for (;;) {
    size_t pos = m_buffer.find('\n');
    if (pos != std::string::npos) {
      line = m_buffer.substr(0, pos + 1);
      m_buffer.erase(0, pos + 1);
      return true;
    }
    std::string chunk;
    if (!readChunk(chunk)) {
      if (m_buffer.empty()) {
        return false;
      }
      line = m_buffer; // the last line without a newline
      m_buffer.clear();
      return true;
    }
    m_buffer += chunk;
  }
}

bool Process::is_running() {
  if (!m_started) {
    return false;
  }
  if (m_exited) {
    return false;
  }
  int status = 0;
  pid_t r = waitpid(m_pid, &status, WNOHANG);
  if (r == 0) {
    return true;
  }
  m_exited = true;
  m_status = (r == m_pid) ? status : -1;
  return false;
}

void Process::terminate() {
  if (m_started && !m_exited) {
    ::kill(m_pid, SIGTERM);
  }
}

void Process::kill() {
  if (m_started && !m_exited) {
    ::kill(m_pid, SIGKILL);
  }
}

int Process::wait() {
  if (!m_started) {
    return -1;
  }
  if (!m_exited) {
    int status = 0;
    if (waitpid(m_pid, &status, 0) == m_pid) {
      m_status = status;
    } else {
      m_status = -1;
    }
    m_exited = true;
  }
  m_started = false;
  closePipe();
  m_buffer.clear();
  if (m_status < 0) {
    return -1;
  }
  if (WIFEXITED(m_status)) {
    return WEXITSTATUS(m_status);
  }
  if (WIFSIGNALED(m_status)) {
    return 128 + WTERMSIG(m_status);
  }
  return -1;
}

bool startDetached(
    const std::vector<std::string> &args, const std::string &workDir, const std::string &logPath, long long &pid,
    std::string &error
) {
  pid = 0;
  if (args.empty()) {
    error = "Empty command";
    return false;
  }
  int log = ::open(logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (log < 0) {
    error = "Could not open the log " + logPath + ": " + std::strerror(errno);
    return false;
  }
  int channel[2];
  if (::pipe(channel) != 0) {
    ::close(log);
    error = std::string("pipe() failed: ") + std::strerror(errno);
    return false;
  }
  std::vector<char *> argv;
  for (const std::string &arg : args) {
    argv.push_back(const_cast<char *>(arg.c_str()));
  }
  argv.push_back(nullptr);
  pid_t middle = ::fork();
  if (middle == 0) {
    // The middle one is the parent of the command for a moment, then it leaves: the command
    // is not a child of the server (it would stay as a zombie, and a signal to the group of
    // the server would reach it)
    ::close(channel[0]);
    pid_t command = ::fork();
    if (command == 0) {
      // a new process: only the async-signal-safe calls are allowed here
      ::setsid(); // a session of its own: the command is the leader of its group
      ::dup2(log, STDOUT_FILENO);
      ::dup2(log, STDERR_FILENO);
      if (log != STDOUT_FILENO && log != STDERR_FILENO) {
        ::close(log);
      }
      int closed = ::open("/dev/null", O_RDONLY);
      if (closed >= 0) {
        ::dup2(closed, STDIN_FILENO);
        ::close(closed);
      }
      if (!workDir.empty() && ::chdir(workDir.c_str()) != 0) {
        static const char message[] = "[bo] could not change to the directory of the command\n";
        ssize_t ignored = ::write(STDERR_FILENO, message, sizeof(message) - 1);
        (void)ignored;
        ::_exit(127);
      }
      ::execvp(argv[0], argv.data());
      static const char message[] = "[bo] could not start the command\n";
      ssize_t ignored = ::write(STDERR_FILENO, message, sizeof(message) - 1);
      (void)ignored;
      ::_exit(127);
    }
    if (command > 0) {
      ssize_t ignored = ::write(channel[1], &command, sizeof(command));
      (void)ignored;
    }
    ::_exit(0);
  }
  ::close(log);
  ::close(channel[1]);
  pid_t started = -1;
  ssize_t got = middle > 0 ? ::read(channel[0], &started, sizeof(started)) : 0;
  ::close(channel[0]);
  if (middle < 0) {
    error = std::string("fork() failed: ") + std::strerror(errno);
    return false;
  }
  int status = 0;
  ::waitpid(middle, &status, 0);
  if (got != sizeof(started) || started <= 0) {
    error = "fork() failed: the command could not be started";
    return false;
  }
  pid = static_cast<long long>(started);
  return true;
}

bool processIsRunning(long long pid) {
  return ::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
}

long long currentProcessId() {
  return static_cast<long long>(::getpid());
}

long long processStartTime(long long pid) {
#ifdef __linux__
  // /proc/<pid>/stat: "pid (comm) state … starttime" — when the process started, in clock
  // ticks since the boot of the system
  std::string stat;
  if (!readFile("/proc/" + std::to_string(pid) + "/stat", stat)) {
    return 0;
  }
  size_t commEnd = stat.rfind(')');
  if (commEnd == std::string::npos) {
    return 0;
  }
  std::vector<std::string> fields = split(stat.substr(commEnd + 2), ' '); // the first is the state
  if (fields.size() < 20) {
    return 0;
  }
  return std::atoll(fields[19].c_str());
#elif defined(__APPLE__)
  // sysctl KERN_PROC_PID: kinfo_proc.kp_proc.p_starttime — when the process started (microseconds)
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(pid)};
  struct kinfo_proc info;
  size_t size = sizeof(info);
  std::memset(&info, 0, sizeof(info));
  if (::sysctl(mib, 4, &info, &size, nullptr, 0) != 0 || size == 0 || info.kp_proc.p_pid != pid) {
    return 0;
  }
  return static_cast<long long>(info.kp_proc.p_un.__p_starttime.tv_sec) * 1000000LL +
         static_cast<long long>(info.kp_proc.p_un.__p_starttime.tv_usec);
#else
  return 0; // there is no way to find it out here: the number alone is trusted
#endif
}

bool stopProcess(long long pid, bool hard, bool group, std::string &error) {
  error.clear();
  if (pid <= 1) {
    error = "the process " + std::to_string(pid) + " is not one to stop";
    return false;
  }
  // a negative number is the group of the processes with that leader
  int target = group ? -static_cast<int>(pid) : static_cast<int>(pid);
  if (::kill(target, hard ? SIGKILL : SIGTERM) != 0) {
    error = std::string("could not send ") + (hard ? "SIGKILL" : "SIGTERM") + " to the process " +
            std::to_string(pid) + ": " + std::strerror(errno);
    return false;
  }
  return true;
}

bool systemProcessOf(const std::string &line, long long &pid, std::string &command) {
  // what 'ps -eo pid,user,etime,args' prints: "  PID  USER  ELAPSED  COMMAND WITH ARGUMENTS"
  pid = 0;
  command.clear();
  size_t pos = line.find_first_not_of(' ');
  size_t number = pos;
  while (number < line.size() && line[number] >= '0' && line[number] <= '9') {
    number++;
  }
  if (number == std::string::npos || number - pos > 18 || number >= line.size() || line[number] != ' ') {
    return false; // the header of the list, or not a number
  }
  pid = std::stoll(line.substr(pos, number - pos));
  // the user and the time are one word each: the command is the rest of the line
  for (int word = 0; word < 2; word++) {
    pos = line.find_first_not_of(' ', number);
    number = pos == std::string::npos ? std::string::npos : line.find(' ', pos);
    if (number == std::string::npos) {
      return false;
    }
  }
  pos = line.find_first_not_of(' ', number);
  command = pos == std::string::npos ? "" : line.substr(pos);
  return !command.empty();
}

bool systemProcesses(std::vector<std::string> &lines, std::string &error) {
  lines.clear();
  auto ps = process::create();
  if (!ps->start({"ps", "-eo", "pid,user,etime,args"}, "", error)) {
    error = "the processes of the system can not be listed (ps): " + error;
    return false;
  }
  std::string line;
  while (ps->read_line(line)) {
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
      line.pop_back();
    }
    lines.push_back(line);
  }
  ps->wait();
  return true;
}

// ---------------------------------------------------------------------
// Windows

#else

namespace {

std::string windowsCommandLine(const std::vector<std::string> &args) {
  std::string out;
  for (size_t i = 0; i < args.size(); i++) {
    if (i > 0) {
      out += ' ';
    }
    const std::string &arg = args[i];
    bool needQuotes = arg.find_first_of(" \t\"") != std::string::npos || arg.empty();
    if (!needQuotes) {
      out += arg;
      continue;
    }
    out += '"';
    size_t backslashes = 0;
    for (char c : arg) {
      if (c == '\\') {
        backslashes++;
        continue;
      }
      if (c == '"') {
        out.append(backslashes * 2 + 1, '\\');
        out += '"';
      } else {
        out.append(backslashes, '\\');
        out += c;
      }
      backslashes = 0;
    }
    out.append(backslashes * 2, '\\');
    out += '"';
  }
  return out;
}

} // namespace

Process::Process() : m_pipe(INVALID_HANDLE_VALUE), m_started(false), m_exited(false), m_status(-1) {
  std::memset(&m_proc, 0, sizeof(m_proc));
}

Process::~Process() {
  if (m_started) {
    kill();
    wait();
  }
}

void Process::closePipe() {
  if (m_pipe != INVALID_HANDLE_VALUE) {
    CloseHandle(m_pipe);
    m_pipe = INVALID_HANDLE_VALUE;
  }
}

bool Process::start(const std::vector<std::string> &args, const std::string &workDir, std::string &error) {
  return startImpl(args, workDir, nullptr, error);
}

bool Process::start_with_stdin(
    const std::vector<std::string> &args, const std::string &workDir, const std::string &stdinText, std::string &error
) {
  return startImpl(args, workDir, &stdinText, error);
}

bool Process::startImpl(
    const std::vector<std::string> &args, const std::string &workDir, const std::string *stdinText, std::string &error
) {
  if (args.empty()) {
    error = "Empty command";
    return false;
  }
  SECURITY_ATTRIBUTES sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE readEnd = INVALID_HANDLE_VALUE;
  HANDLE writeEnd = INVALID_HANDLE_VALUE;
  if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) {
    error = "CreatePipe failed: " + std::to_string(GetLastError());
    return false;
  }
  SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
  HANDLE inRead = INVALID_HANDLE_VALUE;
  HANDLE inWrite = INVALID_HANDLE_VALUE;
  if (stdinText != nullptr) {
    if (!CreatePipe(&inRead, &inWrite, &sa, 0)) {
      CloseHandle(readEnd);
      CloseHandle(writeEnd);
      error = "CreatePipe failed: " + std::to_string(GetLastError());
      return false;
    }
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
  }
  STARTUPINFOW si;
  std::memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = writeEnd;
  si.hStdError = writeEnd;
  si.hStdInput = stdinText != nullptr ? inRead : GetStdHandle(STD_INPUT_HANDLE);
  // the wide api: the command line and the working directory are utf-8 strings with non-ascii letters possible
  std::wstring cmdline = utf8ToWide(windowsCommandLine(args));
  std::vector<wchar_t> cmd(cmdline.begin(), cmdline.end());
  cmd.push_back(L'\0');
  std::wstring workingDirectory = utf8ToWide(workDir);
  std::memset(&m_proc, 0, sizeof(m_proc));
  BOOL ok = CreateProcessW(
    nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr,
    workDir.empty() ? nullptr : workingDirectory.c_str(), &si, &m_proc
  );
  CloseHandle(writeEnd);
  if (stdinText != nullptr) {
    DWORD written = 0;
    WriteFile(inWrite, stdinText->data(), static_cast<DWORD>(stdinText->size()), &written, nullptr);
    CloseHandle(inWrite);
    CloseHandle(inRead);
  }
  if (!ok) {
    CloseHandle(readEnd);
    error = "CreateProcess failed: " + std::to_string(GetLastError());
    return false;
  }
  CloseHandle(m_proc.hThread);
  m_pipe = readEnd;
  m_started = true;
  m_exited = false;
  m_status = -1;
  m_buffer.clear();
  return true;
}

bool Process::readChunk(std::string &chunk) {
  char buf[READ_CHUNK];
  DWORD n = 0;
  if (!ReadFile(m_pipe, buf, sizeof(buf), &n, nullptr) || n == 0) {
    return false;
  }
  chunk.assign(buf, static_cast<size_t>(n));
  return true;
}

bool Process::read_line(std::string &line) {
  for (;;) {
    size_t pos = m_buffer.find('\n');
    if (pos != std::string::npos) {
      line = m_buffer.substr(0, pos + 1);
      m_buffer.erase(0, pos + 1);
      return true;
    }
    std::string chunk;
    if (!readChunk(chunk)) {
      if (m_buffer.empty()) {
        return false;
      }
      line = m_buffer; // the last line without a newline
      m_buffer.clear();
      return true;
    }
    m_buffer += chunk;
  }
}

bool Process::is_running() {
  if (!m_started) {
    return false;
  }
  if (m_exited) {
    return false;
  }
  DWORD r = WaitForSingleObject(m_proc.hProcess, 0);
  if (r == WAIT_TIMEOUT) {
    return true;
  }
  DWORD code = 0;
  GetExitCodeProcess(m_proc.hProcess, &code);
  m_exited = true;
  m_status = static_cast<int>(code);
  return false;
}

void Process::terminate() {
  kill(); // a windows process is asked to stop in no gentle way from outside
}

void Process::kill() {
  if (m_started && !m_exited) {
    TerminateProcess(m_proc.hProcess, 1);
  }
}

int Process::wait() {
  if (!m_started) {
    return -1;
  }
  if (!m_exited) {
    WaitForSingleObject(m_proc.hProcess, INFINITE);
    DWORD code = 0;
    if (GetExitCodeProcess(m_proc.hProcess, &code)) {
      m_status = static_cast<int>(code);
    } else {
      m_status = -1;
    }
    m_exited = true;
  }
  m_started = false;
  closePipe();
  m_buffer.clear();
  CloseHandle(m_proc.hProcess);
  std::memset(&m_proc, 0, sizeof(m_proc));
  return m_status;
}

bool startDetached(
    const std::vector<std::string> &args, const std::string &workDir, const std::string &logPath, long long &pid,
    std::string &error
) {
  pid = 0;
  if (args.empty()) {
    error = "Empty command";
    return false;
  }
  SECURITY_ATTRIBUTES sa;
  std::memset(&sa, 0, sizeof(sa));
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  // the append to the end: the server may have written a header into the file already
  HANDLE log = CreateFileW(
      utf8ToWide(logPath).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
  );
  if (log == INVALID_HANDLE_VALUE) {
    error = "Could not open the log " + logPath + ": " + std::to_string(GetLastError());
    return false;
  }
  HANDLE closed = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  STARTUPINFOW si;
  std::memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = log;
  si.hStdError = log;
  si.hStdInput = closed != INVALID_HANDLE_VALUE ? closed : nullptr;
  std::wstring cmdline = utf8ToWide(windowsCommandLine(args));
  std::vector<wchar_t> cmd(cmdline.begin(), cmdline.end());
  cmd.push_back(L'\0');
  std::wstring workingDirectory = utf8ToWide(workDir);
  PROCESS_INFORMATION info;
  std::memset(&info, 0, sizeof(info));
  // a group of its own (so that it can be stopped as a whole), without a window
  BOOL ok = CreateProcessW(
      nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW, nullptr,
      workDir.empty() ? nullptr : workingDirectory.c_str(), &si, &info
  );
  CloseHandle(log);
  if (closed != INVALID_HANDLE_VALUE) {
    CloseHandle(closed);
  }
  if (!ok) {
    error = "CreateProcess failed: " + std::to_string(GetLastError());
    return false;
  }
  pid = static_cast<long long>(info.dwProcessId);
  CloseHandle(info.hThread);
  CloseHandle(info.hProcess);
  return true;
}

bool processIsRunning(long long pid) {
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
  if (process == nullptr) {
    return false;
  }
  bool running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
  CloseHandle(process);
  return running;
}

long long currentProcessId() {
  return static_cast<long long>(GetCurrentProcessId());
}

bool stopProcess(long long pid, bool hard, bool group, std::string &error) {
  // there are no signals and no groups on windows: the process itself is ended at once
  (void)hard;
  (void)group;
  error.clear();
  HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
  if (process == nullptr) {
    error = "could not open the process " + std::to_string(pid) + " (error " + std::to_string(GetLastError()) + ")";
    return false;
  }
  BOOL ended = TerminateProcess(process, 1);
  DWORD code = GetLastError();
  CloseHandle(process);
  if (!ended) {
    error = "could not end the process " + std::to_string(pid) + " (error " + std::to_string(code) + ")";
    return false;
  }
  return true;
}

long long processStartTime(long long pid) {
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
  if (process == nullptr) {
    return 0;
  }
  FILETIME creation = {0, 0};
  FILETIME exitTime = {0, 0};
  FILETIME kernel = {0, 0};
  FILETIME user = {0, 0};
  BOOL got = GetProcessTimes(process, &creation, &exitTime, &kernel, &user);
  CloseHandle(process);
  if (!got) {
    return 0;
  }
  ULARGE_INTEGER value;
  value.LowPart = creation.dwLowDateTime;
  value.HighPart = creation.dwHighDateTime;
  return static_cast<long long>(value.QuadPart);
}

bool systemProcessOf(const std::string &line, long long &pid, std::string &command) {
  // "  PID  NAME": the number of the process and the name of its exe
  pid = 0;
  command.clear();
  size_t pos = line.find_first_not_of(' ');
  size_t number = pos;
  while (number < line.size() && line[number] >= '0' && line[number] <= '9') {
    number++;
  }
  if (number == std::string::npos || number - pos > 18 || number >= line.size() || line[number] != ' ') {
    return false; // the header of the list
  }
  pid = std::stoll(line.substr(pos, number - pos));
  pos = line.find_first_not_of(' ', number);
  command = pos == std::string::npos ? "" : line.substr(pos);
  return !command.empty();
}

bool systemProcesses(std::vector<std::string> &lines, std::string &error) {
  lines.clear();
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    error = "the processes of the system can not be listed: CreateToolhelp32Snapshot failed: " +
            std::to_string(GetLastError());
    return false;
  }
  std::vector<std::pair<DWORD, std::string>> found;
  PROCESSENTRY32W entry;
  std::memset(&entry, 0, sizeof(entry));
  entry.dwSize = sizeof(entry);
  if (Process32FirstW(snapshot, &entry)) {
    do {
      found.emplace_back(entry.th32ProcessID, wideToUtf8(entry.szExeFile));
    } while (Process32NextW(snapshot, &entry));
  }
  CloseHandle(snapshot);
  std::sort(found.begin(), found.end());
  lines.push_back("  PID  NAME");
  for (const auto &item : found) {
    std::string pid = std::to_string(item.first);
    lines.push_back(std::string(pid.size() < 5 ? 5 - pid.size() : 0, ' ') + pid + "  " + item.second);
  }
  return true;
}

#endif

} // namespace bo
