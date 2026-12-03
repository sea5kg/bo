#pragma once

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
class Process {
public:
  Process();
  ~Process();
  Process(const Process &) = delete;
  Process &operator=(const Process &) = delete;

  // Returns false and fills the error if the process could not be started
  bool start(const std::vector<std::string> &args, const std::string &workDir, std::string &error);

  // The same, but the process gets stdinText as its standard input (the end of the input
  // comes right after it). The text has to be small: it is written into the pipe at once
  bool startWithStdin(
      const std::vector<std::string> &args, const std::string &workDir, const std::string &stdinText,
      std::string &error
  );

  // Reads one line (with '\n' at the end if it was there). Returns false on EOF or error.
  bool readLine(std::string &line);

  bool isRunning();

  void kill();

  // Waits for the process and returns its exit code
  // (128 + the signal number if the process was killed by a signal, -1 on error)
  int wait();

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
