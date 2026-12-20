# AGENTS.md

Guidance for AI coding agents working in this repository.

## Workflow

- Before every commit: `./pm.py check` has to pass (CI runs it too) — the license header at
  the top of the sources and scripts, and the version of `VERSION` everywhere a version is
  named (`README.md`, `src/`, `libpm/`, `docs/`, `build_simple.sh`): no other version there,
  not even in a comment. For python also `./pm.py py-check` (pep8 and pylint of `libpm`, with
  the tests; CI runs it too): a new file of python starts with the same license header as its
  neighbours too.
- After a task is completed: commit and push to `origin dev` (explicitly allowed by the maintainer).
- Before starting a new task and before pushing: `git fetch origin`; if the remote moved,
  `git rebase origin/dev`. Never force-push.
- The maintainer pushes commits from another checkout while you work, so expect the
  remote to be ahead and re-check files before editing them.
- Keep `docs/PROBLEM.md` in sync: remove an item once it is fixed.
- Database: Not change already committed updates create a new one `CLASS_DATABASE_UPDATE_BEGIN`, `CLASS_DATABASE_UPDATE_NEXT`, `CLASS_DATABASE_UPDATE_END`

## Language

- Everything inside the program is in English: the messages, the questions to the user, the
  logs, the comments in the code. The documentation too: `README.md`, `docs/`, `CHANGELOG.md`,
  the commit messages.

## The private repository

- The work is done in a private repository and ported into the public one by hand. Its own rules
  are in `private/AGENTS.md` there — the directory is ignored in the public repository and may
  be absent here (`.opencode/opencode.jsonc` names the file to the agent; a missing one is
  skipped).

## Build and test

- `./build_simple.sh` - configure (`tmp/release`), build, the optional windows cross build
  (`./pm.py build --win`: `bo.exe`, skipped with a hint when `x86_64-w64-mingw32-g++` is not
  installed; it also downloads the OpenSSL 3 libraries for windows and packs
  `bo-win-<version>.zip`), the macos build (`./pm.py build --mac`: the cross build with zig,
  skipped with a hint without zig) and run ctest.
- `./pm.py build --win` - only the windows build (`libpm/command_build.py`).
- `./pm.py build --mac` - only the macos build (`libpm/command_build.py`): not on a mac it is
  the cross build with zig (`bo` for Apple silicon and Intel), on a mac the native build by
  CMake. The archives `bo-mac-<arch>-<version>.zip` always carry the TLS libraries (OpenSSL 3
  from the packages of conda-forge, checked by sha256). Not verified on a real mac yet
  (README.md, 'macOS (not verified yet)').
- Incremental build: `cmake --build tmp/release -j$(nproc)`, then `cd tmp/release && ctest --output-on-failure`.
- The tests of the commands in python are run by `./pm.py tests` (with words in the
  arguments: only the tests with one of them in the name): the package `libpm/tests/`, a file
  `test_*.py` there is a module of tests. They are not in ctest. A new test with the server goes
  into a file `test_scenario_<what>.py` (the helpers: `libpm/utils_bo_scenario.py`), a new one
  without the server into `test_command_<what>.py` (`libpm/utils_bo_commands.py`). The scenario
  A file of scenarios runs with the windows server under wine too when it is in `SCENARIOS`
  of `libpm/utils_bo_wine.py` (the environment `BO_SERVER` names the server of a scenario; a
  test cmd.exe can not do goes into `SCENARIOS_KNOWN_UNDER_WINE`).
- The tests under wine (`libpm/tests/test_scenario_wine.py`, about eleven minutes) are a part of
  `./pm.py tests`: the suites with the windows server and the windows client with the windows
  server on non-ASCII paths, over TLS and over the own crypto. They need wine, the windows archive
  (`./pm.py build --win`) and the built tests; without wine or without the archive they are SKIP
  with the reason. `./pm.py tests wine` runs only them.
- Every line of `./pm.py tests` names what the test works on (`[client:lin-server:lin, openssl]`):
  a new file of tests says it in its `KIND` (and `CRYPTO`), a test of another kind in the same
  file is marked with `kind()` (`libpm/utils_tests.py`); a test that can not run where it is
  raises `unittest.SkipTest` with the reason.
- The tests of C++ that start no server are `test_bo_self_crypto` (the own crypto of bo:
  `src/bo/crypto/`, Monocypher in `src/third_party/monocypher/`) and the units
  `test_bo_units_<group>` — the label `unit` in ctest
  (`ctest -L unit -j4`); `test_bo_protocol` is `conformance`.
- The units are an executable for a group, a file `test_bo_units_<group>.cpp` with its own
  `main()`: `cache_server`, `base_server`, `cache_client`, `base_client`, `ignore`, `rights`,
  `processes`. A new test that needs neither the server nor bo goes into the file of its group;
  a new group is a new file, added to `BO_TEST_UNITS` in `src/tests/CMakeLists.txt`. A new test
  of the crypto goes into `test_bo_self_crypto`; a new test of the server's settings through the
  raw socket goes into `test_bo_protocol_server.cpp` (a server of its own on ACCESS_PORT); a
  scenario with `bo` against the server goes to python.
- `BO_TEST_TLS_IMPL=self-crypto` in the environment runs ctest and `./pm.py tests`
  over the own crypto of bo (`tls-impl: self-crypto`) instead of TLS, with the same counts: run it
  after a change in `src/bo/crypto/`, `src/bo/bo_self_crypto.*` or in `src/tests/`.
- `./pm.py check` - the license headers and the version in the files (a new file in `src/`,
  a script or a `CMakeLists.txt` starts with the same license header as its neighbours).
- CI (`.github/workflows/ci.yml`): `./pm.py check`, `./pm.py py-check`, then a fresh `cmake`
  build in `build/` and ctest, once over TLS and once with `BO_TEST_TLS_IMPL=self-crypto`, and
  `./pm.py tests` (the tests under wine are skipped there: no wine, no windows archive).
