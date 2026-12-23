/**********************************************************************************
 *
 * bo v0.2.3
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

#include <mutex>
#include <string>
#include <vector>

namespace bo {

// A process the server started in the background ('bo remote run -b')
struct StartedProcess {
  long long pid = 0;
  std::string name;      // the command as the client gave it
  std::string directory; // where it runs
  std::string logPath;   // the file its output goes to
  std::string startedAt;   // UTC, "YYYY-MM-DD HH:MM:SS"
  long long startedToken = 0; // what processStartTime() said when it was started: tells the
                              // process from another one that gets its number later
  std::string client;    // the public key of the machine that started it (sha256)
  bool running = false;  // at the moment of the listing
};

// The processes the server started in the background — what 'bo remote ps' is built on.
// The list is in the memory of the server: a restart empties it (the processes go on)
class BoServerProcesses {
public:
  void add(const StartedProcess &process);

  // The processes started, the last first; 'running' is found out at the moment of the call
  std::vector<StartedProcess> list() const;

  int count() const;

private:
  mutable std::mutex m_mutex;
  std::vector<StartedProcess> m_processes; // the last started is the last
};

} // namespace bo
