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

  // Asks the process to end (SIGTERM): a server stops its work properly. kill() is the
  // hard stop for when it does not
  void terminate();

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
