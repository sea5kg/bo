// The units of bo without the server — the patterns of 'bo ignore'. The syntax of .gitignore, the matcher, 'ignore' of
// the config as the rules. An executable of its own, test_bo_units_ignore; the others are the files
// test_bo_units_*.cpp next to it. The exit code is 0 when every check passed.

#include <iostream>

#include "bo/bo_ignore.h"
#include "bo_test_utils.h"

namespace bo {
namespace test {
// ---------------------------------------------------------------------
// the patterns of 'bo ignore' (the syntax of .gitignore)

void testIgnorePatterns() {
  struct Case {
    std::string pattern;
    std::string text;
    bool expected;
  };
  const std::vector<Case> cases = {
      {"*.o", "a.o", true},
      {"*.o", "dir/a.o", false},
      {"*.o", "a.c", false},
      {"**/a.o", "a.o", true},
      {"**/a.o", "x/y/a.o", true},
      {"a/**/b", "a/b", true},
      {"a/**/b", "a/x/y/b", true},
      {"a/**/b", "a/x/b/c", false},
      {"a/**", "a/x/y", true},
      {"a/**", "a", false},
      {"?.txt", "a.txt", true},
      {"?.txt", "ab.txt", false},
      {"?.txt", "/.txt", false},
      {"[abc].txt", "b.txt", true},
      {"[a-c].txt", "c.txt", true},
      {"[!abc].txt", "b.txt", false},
      {"[!abc].txt", "d.txt", true},
      {"src/*.cpp", "src/a.cpp", true},
      {"src/*.cpp", "src/x/a.cpp", false},
      {"a\\*b", "a*b", true},
      {"a\\*b", "axb", false},
  };
  int passed = 0;
  for (const Case &item : cases) {
    passed += globMatch(item.pattern, item.text) == item.expected;
  }
  check(passed == static_cast<int>(cases.size()),
        "the patterns of 'bo ignore': " + std::to_string(passed) + "/" + std::to_string(cases.size()) + " cases");

  BoIgnore ignore;
  ignore.setPatterns({"*.log", "build/", "/top.txt", "!keep.log", "doc/**/*.md"});
  check(ignore.rules().size() == 5, "'ignore' of the config as the rules: 5 patterns");
  struct RuleCase {
    std::string path;
    bool isDir;
    bool expected;
  };
  const std::vector<RuleCase> ruleCases = {
      {"x/y/a.log", false, true},     // the name at any level
      {"keep.log", false, false},     // '!' includes it back
      {"sub/keep.log", false, false},
      {"build", true, true},          // 'build/': directories only
      {"build", false, false},        // ... a file with that name is not ignored
      {"sub/build", true, true},
      {"sub/build/x.o", false, true}, // a file of an ignored directory
      {"sub/build/keep.log", false, true}, // '!' does not help inside an ignored directory
      {"top.txt", false, true},       // '/top.txt': the root of the project only
      {"sub/top.txt", false, false},
      {"doc/a/b/c.md", false, true},  // 'doc/**/*.md'
      {"doc/x.md", false, true},
      {"other/x.md", false, false},
      {"src/main.cpp", false, false},
  };
  int ok = 0;
  for (const RuleCase &item : ruleCases) {
    ok += ignore.isIgnored(item.path, item.isDir) == item.expected;
  }
  check(ok == static_cast<int>(ruleCases.size()),
        "the rules of the patterns: " + std::to_string(ok) + "/" + std::to_string(ruleCases.size()) + " cases");
  BoIgnore none;
  check(none.empty() && !none.isIgnored("anything", false) && !none.isIgnored("a/b/c", true),
        "without patterns nothing is ignored");
  BoIgnore nothing;
  nothing.setPatterns({"", "   ", "!", "/"});
  check(nothing.rules().empty(), "a pattern that is nothing is passed over");
  BoIgnore spaced;
  spaced.setPatterns({"my dir"}); // a pattern with a space
  check(spaced.isIgnored("a/my dir/x.txt", false) && spaced.isIgnored("top/my dir", true) &&
            !spaced.isIgnored("a/other/x.txt", false) && !spaced.isIgnored("top/my directory", true),
        "a pattern may have a space: the name at any level");
}
} // namespace test
} // namespace bo

int main() {
  using namespace bo::test;
  initTests();
  std::cout << "=== bo units: the patterns of 'bo ignore' ===" << std::endl;

  testIgnorePatterns();

  TestServer noServer; // there is no server here: only the summary is needed of it
  return finish(noServer);
}
