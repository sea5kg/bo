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
#include <memory>
#include <vector>

namespace bo {

// A child process with its stdout and stderr merged into one pipe, read line by line
class process {
public:
  static std::shared_ptr<process> create();
  // Returns false and fills the error if the process could not be started
  virtual bool start(const std::vector<std::string> &args, const std::string &workDir, std::string &error) = 0;
  // The same, but the process gets stdinText as its standard input (the end of the input
  // comes right after it). The text has to be small: it is written into the pipe at once
  virtual bool start_with_stdin(
      const std::vector<std::string> &args, const std::string &workDir, const std::string &stdinText,
      std::string &error
  ) = 0;
  // Reads one line (with '\n' at the end if it was there). Returns false on EOF or error.
  virtual bool read_line(std::string &line) = 0;
  virtual bool is_running() = 0;
  // Asks the process to end (SIGTERM): a server stops its work properly. kill() is the
  // hard stop for when it does not
  virtual void terminate() = 0;
  virtual void kill() = 0;
  // Waits for the process and returns its exit code
  // (128 + the signal number if the process was killed by a signal, -1 on error)
  virtual int wait() = 0;
};

// Starts the command in the background, apart from this process: it goes on when this one
// ends; its standard input is closed, stdout and stderr go to the end of the file logPath
// (it is made when there is none). pid: the number of the process — the leader of its group,
// so that the command and everything it starts can be stopped together later
bool startDetached(
    const std::vector<std::string> &args, const std::string &workDir, const std::string &logPath, long long &pid,
    std::string &error
);

// Is there a process with this number still?
bool processIsRunning(long long pid);

// The processes of the whole system, one line each, as the system tells them (posix: the
// output of ps; windows: the number and the name of every process). Returns false with the
// reason when they can not be listed
bool systemProcesses(std::vector<std::string> &lines, std::string &error);

} // namespace bo
