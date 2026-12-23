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

#include "bo_server_processes.h"

#include "bo_process.h"

namespace bo {

namespace {

constexpr size_t MAX_REMEMBERED = 1000;

} // namespace

void BoServerProcesses::add(const StartedProcess &process) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_processes.push_back(process);
  if (m_processes.size() <= MAX_REMEMBERED) {
    return;
  }
  // too many: the ones that are over are forgotten, the last MAX_REMEMBERED / 2 stay at least
  std::vector<StartedProcess> kept;
  for (const StartedProcess &item : m_processes) {
    if (processIsRunning(item.pid)) {
      kept.push_back(item);
    }
  }
  if (kept.size() <= MAX_REMEMBERED / 2) {
    kept.assign(m_processes.end() - static_cast<long>(MAX_REMEMBERED / 2), m_processes.end());
  }
  m_processes.swap(kept);
}

std::vector<StartedProcess> BoServerProcesses::list() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<StartedProcess> result(m_processes.rbegin(), m_processes.rend());
  for (StartedProcess &item : result) {
    // the number alone is not enough: a process that ended can have its number given to a
    // new one — then the new one is not the process bo started
    item.running = processIsRunning(item.pid) &&
                   (item.startedToken == 0 || processStartTime(item.pid) == item.startedToken);
  }
  return result;
}

int BoServerProcesses::count() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return static_cast<int>(m_processes.size());
}

} // namespace bo
