// The units of bo without the server — the rights of the clients. 'rights' in bo-server.yml as the settings read them:
// 'default' and the named clients. An executable of its own, test_bo_units_rights; the others are the files
// test_bo_units_*.cpp next to it. The exit code is 0 when every check passed.

#include <iostream>

#include "bo/server/bo_server_config.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {
// ---------------------------------------------------------------------
// the rights of the clients: 'rights' in bo-server.yml

void testRights() {
  std::string dir = unitsDir("rights");
  makeDirs(dir);
  std::string configPath = pathJoin(dir, "bo-server.yml");
  std::string header = "port: " + std::to_string(SERVER_PORT) + "\n";
  std::string error;
  writeFile(configPath, header);
  BoServerConfig plain(dir);
  RemoteRights everything;
  bool noRights = plain.load(error) && !plain.rightsListed();
  everything = plain.rightsOf("anybody");
  check(noRights && everything.run && everything.ps == RemoteScope::All && everything.kill == RemoteScope::None,
        "without 'rights' everything is allowed to every client — but no process may be stopped");
  writeFile(configPath, header + "rights:\n"
                              "  default:\n"
                              "    remote-run: false\n"
                              "  clients:\n"
                              "    build-bot:\n"
                              "      remote-ps: ALL\n"
                              "    guest:\n"
                              "      remote-ps: none\n"
                              "      remote-kill: bo\n");
  BoServerConfig config(dir);
  bool loaded = config.load(error) && config.rightsListed();
  RemoteRights unnamed = config.rightsOf("");
  RemoteRights bot = config.rightsOf("build-bot");
  RemoteRights guest = config.rightsOf("guest");
  check(loaded && !unnamed.run && unnamed.ps == RemoteScope::Bo && unnamed.kill == RemoteScope::None,
        "'default' is for the clients that are not named; what is not said there keeps its value (ps: bo, kill: none)");
  check(!bot.run && bot.ps == RemoteScope::All && bot.kill == RemoteScope::None,
        "a named client takes from 'default' what is not said for it; the values are read in any letters");
  check(!guest.run && guest.ps == RemoteScope::None && guest.kill == RemoteScope::Bo,
        "'none' and 'bo' are read for every right, remote-kill included");
  check(config.clientRights().size() == 2 && config.defaultRights().run == false,
        "the rights of 'default' and of the named clients are kept apart");

  // the example of README.md: a comment right after 'key:' and after a value
  writeFile(configPath, header + "rights:\n"
                              "  default:              # every machine that is not named in clients\n"
                              "    remote-run: false   # 'bo remote run' (also with -b)\n"
                              "    remote-ps: all\n"
                              "    remote-kill: bo\n"
                              "  clients:\n"
                              "    build-bot:          # the machine whose key lies in clients/build-bot.pub\n"
                              "      remote-ps: none\n"
                              "    guest:\n"
                              "      remote-run: false\n"
                              "      remote-ps: none\n");
  BoServerConfig commented(dir);
  bool withComments = commented.load(error) && commented.rightsListed() &&
                      !commented.defaultRights().run && commented.defaultRights().ps == RemoteScope::All &&
                      commented.defaultRights().kill == RemoteScope::Bo &&
                      commented.rightsOf("build-bot").ps == RemoteScope::None &&
                      commented.rightsOf("build-bot").kill == RemoteScope::Bo &&
                      commented.rightsOf("guest").ps == RemoteScope::None && commented.clientRights().size() == 2;
  check(withComments, withGot("a comment after 'key:' and after a value is allowed (the example of README.md)", error));

  // nothing is said: 'default:' and 'clients:' without fields are the values that are not said
  std::vector<std::string> nothings = {"", " # a comment", " null", " ~"};
  bool nothing = true;
  for (const std::string &empty : nothings) {
    writeFile(configPath, header + "rights:\n  default:" + empty + "\n  clients:\n");
    BoServerConfig cfg(dir);
    nothing = cfg.load(error) && cfg.rightsListed();
    RemoteRights said = cfg.rightsOf("anybody");
    nothing = nothing && said.run && said.ps == RemoteScope::Bo && said.kill == RemoteScope::None &&
              cfg.clientRights().empty();
    if (!nothing) {
      break;
    }
  }
  check(nothing, withGot("'default:' with nothing in it, a comment, null or ~: the values that are not said", error));
}
} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo units: 'rights' of the settings ===" << std::endl;

  testRights();

  TestServer noServer; // there is no server here: only the summary is needed of it
  return finish(noServer);
}
