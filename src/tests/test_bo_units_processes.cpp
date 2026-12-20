// The units of bo without the server — the processes of the server. The list of the processes the server started in
// the background (what 'bo remote ps' shows), and the start time of a process. An executable of its own,
// test_bo_units_processes; the others are the files test_bo_units_*.cpp next to it. The exit code is 0 when every
// check passed.

#include <iostream>

#include "bo/server/bo_server_processes.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {
// the list of the processes the server started in the background (what 'bo remote ps' will show)
void testServerProcesses() {
  BoServerProcesses processes;
  check(processes.list().empty() && processes.count() == 0, "the list of the background processes is empty at first");
  StartedProcess system;
  system.pid = 1; // the system itself: it is there as long as the machine is
  system.name = "make build";
  processes.add(system);
  StartedProcess gone;
  gone.pid = 2147483646LL; // more than any number of a process has
  gone.name = "sleep 1";
  processes.add(gone);
  std::vector<StartedProcess> list = processes.list();
  check(processes.count() == 2 && list.size() == 2 && list[0].name == "sleep 1" && list[0].pid == gone.pid &&
            !list[0].running,
        "the last started is the first in the list; a process that is not there any more is not running");
  check(list[1].name == "make build" && list[1].running,
        "... and one that is there is running (found out at the moment of the listing)");
}

// ---------------------------------------------------------------------
// the start time of a process: what tells a process of bo from a new one with the same number
// ('bo remote kill-process')

void testProcessStartTime() {
  long long myself = processStartTime(currentProcessId());
  check(myself != 0 && myself == processStartTime(currentProcessId()) && processStartTime(99999999) == 0,
        "processStartTime(): the same for the same process, 0 for a number without a process");
}
} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo units: the processes of the server ===" << std::endl;

  testServerProcesses();
  testProcessStartTime();

  TestServer noServer; // there is no server here: only the summary is needed of it
  return finish(noServer);
}
