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

#include "bo_process.h"

#include <cerrno>
#include <csignal>
#include <cstring>

#ifndef _WIN32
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

#endif

} // namespace bo
