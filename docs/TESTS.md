# Tests

The tests of bo are in two places. In C++ (`src/tests/`, the binaries in `tmp/release/tests/`
after the build): the units and the conformance test of the protocol — the label of a test in
ctest is `unit` (no server is started) or `conformance` (the protocol through a raw socket). In
python (`libpm/tests/`): every scenario, `bo` running against `bo server` (below), and the
commands of `bo` alone.

```text
test_bo_units_cache_server
                   [unit] the cache of the files of the server (BoServerCacheFiles): the files
                   received, deleted, read from the disk by the scan and by the refresh, kept in
                   the file, a base of an earlier version, written from several threads: 42 checks
test_bo_units_base_server
                   [unit] the base of the server on the wrapper of sea5kg (bo_server_database):
                   the files, the disk in one transaction, the patterns, the updates of the base,
                   a base of another program: 16 checks
test_bo_units_cache_client
                   [unit] the cache of the client (BoFilesCache, an SQLite base): made by load(),
                   kept in the file, the single rows written at once, a base of another program:
                   13 checks
test_bo_units_base_client
                   [unit] the base of the client on the wrapper of sea5kg (bo_client_database):
                   the files written, read back, replaced and removed; the updates of the base;
                   a foreign base: 13 checks
test_bo_units_ignore
                   [unit] the patterns of 'bo ignore': the syntax of .gitignore, the matcher:
                   6 checks
test_bo_units_rights
                   [unit] 'rights' of bo-server.yml as the settings read them: 7 checks
test_bo_units_processes
                   [unit] the list of the background processes of the server, and the start time
                   of a process: 4 checks
test_bo_self_crypto
                   [unit] the own crypto of bo ('tls-impl: self-crypto'): SHA-256, HMAC and HKDF
                   on the vectors of the RFCs, the randomness of the system, X25519 (RFC 7748),
                   the handshake Noise_XX_25519_ChaChaPoly_SHA256 and its channel on the official
                   vectors of the Noise protocol (noise-c and Cacophony) and on fresh keys; base64
                   and the files of the keys of X25519 (the private key in base64, the block of
                   the public key, the fingerprint, what is made and what is refused): 67 checks,
                   a fraction of a second
test_bo_protocol   [conformance] the conformance test of the protocol (docs/PROTOCOL.md) through
                   a raw socket: the sessions of synchronization, the snapshots the server
                   refuses, a corrupted upload (a server of the test answers WRONG_MD5 to the real
                   client), the files and their rights, the remote commands and the processes,
                   the clients and their keys, the cache of the files of the server; and the
                   settings of the server as the protocol sees them (every scenario of that part
                   starts a server of its own, on another port): who may connect — the clients
                   directories with their keys and the keys of the server itself —, allowed-dirs
                   with '..' and a symbolic link out of the list, 'rights', the stop on SIGTERM,
                   the answers to KILL_PROCESS / KILL_APPLY: 292 checks
```

A test of the server's settings through the raw socket goes into `test_bo_protocol_server.cpp`.
The units are an executable for a group — a file `test_bo_units_<group>.cpp` with its own
`main()` — so that ctest shows every group apart; what they all are made of is compiled once
(an object library in `src/tests/CMakeLists.txt`). A new group is a new file, added to
`BO_TEST_UNITS` there.

```sh
$ ctest --test-dir tmp/release -L unit -j4      # only the tests that start no server, in parallel
```

The units open their bases without the fsync of every commit (`setFsyncOfCommits(false)` of
`server_database` and `client_database`, a switch for the tests): they try what the bases keep,
not whether they survive a power loss — and thousands of small transactions of SQLite, each
with a fsync, took half a minute on a slow disk. The servers and the clients of the other tests
keep the default.

## The tests in python

The tests of the commands are written in python; they are not in ctest (they start servers
and take longer). One command runs them all:

```sh
$ ./pm.py tests                      # everything: a minute and a half, and four minutes more under wine
$ ./pm.py tests pubkey               # only the tests with 'pubkey' in the name
$ ./pm.py tests wine                 # only the tests under wine
```

Every line of the output names what the test works on, in brackets: `bo` alone on linux, or
the client and the server by their platform (`cli:lin-srv:win` — `lin`, `win`, `mac`) and, after
the comma, the implementation of the secure connection — for the scenarios it is the one
`BO_TEST_TLS_IMPL` names. The lines are aligned by the longest name of a test. A test that can
not run where it is is `SKIP` with the reason; under wine a test that is known to fail there
(`SCENARIOS_KNOWN_UNDER_WINE` in `libpm/utils_bo_wine.py`) is `KNOWN`:

```text
OK    test_pubkey_prints_both_keys                                 (0.1 sec)  [bo:lin]
OK    test_server_init_makes_the_settings_again_and_keeps_the_keys (0.3 sec)  [bo:lin]
OK    test_sync                                                    (0.3 sec)  [cli:lin-srv:lin, openssl]
SKIP  test_wine_suites_tls                                          [cli:lin-srv:win, openssl]  wine is not installed (...)
KNOWN test_remote_run_in_background                                (0.5 sec)  [cli:lin-srv:win, openssl]  known to fail under wine
```

A file of tests where every test is of one kind says it in `KIND` (and `CRYPTO`); a test of
another kind in the same file is marked with `kind()` — both in `libpm/utils_tests.py`. A test
raises `unittest.SkipTest` with the reason when it can not run.

They are the package `libpm/tests/`: a file `test_*.py` there, a function `test_*` of it is
one test. Three kinds of them: `test_scenario_*.py` — a server, the project of the client and
`bo` run in it (`libpm/utils_bo_scenario.py`); `test_command_*.py` — `bo` without the server
(`libpm/utils_bo_commands.py`); and `test_scenario_wine.py` — the windows build under Wine
(below). The commands of `bo` alone: `test_command_keys.py` (the keys of a machine and of the
server, `bo config pubkey`, `bo server init`) and `test_command_server.py` (`bo server` that
does not start — no settings, a broken bo-server.yml, keys of the settings that do not pass —
and `bo win-service` without the service manager). The scenarios of `bo` against the server, by
the command:

```text
test_scenario_sync.py          'bo sync': the first sync and what it names, the changes, one
                               directory, the names that need quoting, the whole tree, one path
                               ('bo sync <file|dir>' and -f), the files the server can not write,
                               the non-ascii names, the rights of the files
test_scenario_sync_back.py     'bo sync back': what a build made on the server, the conflicts, -f,
                               the paths
test_scenario_client_cache.py  the cache of the client: its usual place when config.yml names
                               none, a base that is not one
test_scenario_diff.py          'bo diff': what 'bo sync' would do, without the server
test_scenario_ignore.py        'bo ignore': add / show / remove, and that sync, sync back and diff
                               do not touch what is ignored
test_scenario_remote.py        'bo remote run' (the arguments, a long command, a long output
                               line), 'bo remote run -b', 'bo remote ps', 'bo remote ls', the
                               rights, 'bo remote kill-process'
test_scenario_cli.py           a command of the config and its steps, the commands from a
                               subdirectory, a directory that is not initialized
test_scenario_server.py       the settings of the server as the client sees them: the keys of
                               'bo server init', the default settings (nobody may connect until
                               a key lies in clients), 'port', --config-dir, several clients
                               directories, the keys of the server itself, allowed-dirs with
                               'bo sync', what the log tells
test_scenario_server_cache.py  the cache of the files of the server (its SQLite base)
test_scenario_trust.py         whom the client trusts and whom the server lets in
test_scenario_self_crypto.py   the own crypto of bo on both sides
```

`test_scenario_self_crypto.py` is the own crypto of bo on both sides: the sync, the question
about the key of the server, a client without its key of X25519, the pinning by
`tls_fingerprint`, a changed key of the server, and a side of TLS against a side of the own
crypto. `test_scenario_trust.py` does the same for the trust with TLS and with the own crypto
alike, as `BO_TEST_TLS_IMPL` says. A file can be started itself too
(`python3 -m libpm.tests.test_scenario_sync`). The runner is `libpm/utils_tests.py`, the
subcommand `libpm/command_tests.py`.

## Running

```sh
$ ./build_simple.sh                 # the build, then ctest runs all the tests against ./bo
$ tmp/release/tests/test_bo_protocol  # one test directly
```

## The own crypto of bo instead of TLS

`BO_TEST_TLS_IMPL=self-crypto` in the environment makes the whole suite run over the own
crypto of bo (`tls-impl: self-crypto` of the server, `tls_impl: self-crypto` of the client)
instead of TLS: the server of the tests, the raw client of the protocol, the client `bo` and
the python scenarios all speak it, and the same counts are expected:

```sh
$ BO_TEST_TLS_IMPL=self-crypto tmp/release/tests/test_bo_protocol
$ BO_TEST_TLS_IMPL=self-crypto ./pm.py tests
$ cd tmp/release && BO_TEST_TLS_IMPL=self-crypto ctest
```

A server whose settings a test writes itself keeps the implementation named in them — TLS
when nothing is named — and the clients of that test speak the same one; so the tests of the
certificates and of `tls-impl` itself go on over TLS. Without the variable, or with
`BO_TEST_TLS_IMPL=openssl`, everything is as before.

## Another binary

`BO_TEST_CLIENT` and `BO_TEST_SERVER` point the tests to another command, for example a
sanitized build — or the windows binary under Wine (the conformance test needs the server only):
```sh
$ BO_TEST_CLIENT=/tmp/bo-asan BO_TEST_SERVER=/tmp/bo-asan tmp/release/tests/test_bo_protocol
$ BO_TEST_SERVER="wine ./bo.exe" tmp/release/tests/test_bo_protocol
```

## The windows build under Wine

`test_scenario_wine.py` is a part of the python tests, and `./pm.py tests wine` runs only it
(about eleven minutes). It needs wine, the windows archive — `./pm.py build --win` makes
`bo-win-<version>.zip` — and the built tests (`./build_simple.sh`); without wine or without
the archive the tests are skipped, and the line says what is missing (the suites are skipped
too when the tests of C++ are not built). Three tests, each over TLS and over the own crypto
of bo (the windows build takes the random numbers for it from BCryptGenRandom):

- `test_wine_suites_tls` and `test_wine_suites_self_crypto`: the conformance suite of C++
  with the windows server under Wine (`BO_TEST_SERVER="wine bo.exe"`), the client is `./bo` of
  this machine — and the files of scenarios of python with it (`BO_SERVER` names the server; the
  list of them is `SCENARIOS` in `libpm/utils_bo_wine.py`: every scenario that was a suite of
  C++ comes there when it moves to python, and `SCENARIOS_KNOWN_UNDER_WINE` names the tests
  of them that cmd.exe can not do: the pipes of a shell). Under Wine the windows server runs the commands through cmd.exe with CRLF line
  ends: the checks that compare the output of a remote command with a posix shell are known
  to fail there and are not counted.
- `test_wine_windows_client_non_ascii_paths`: the windows client with the windows server on
  paths with non-ASCII letters — in the working directory, in the target directory, in BO_HOME
  and in the directory of a remote command. The suites can not reach this: they give posix
  paths to the client.

The wine prefix (about 1.2 GB) and the logs live in a directory of its own in the temporary
directory of the system (`BO_WINE_CHECK_DIR` names another place). The prefix is made anew
for every run and removed when the tests are over: where the temporary directory is tmpfs it
would keep 1.2 GB of the RAM between the runs otherwise. When a test fails, the files are kept
and the place is said; `BO_WINE_CHECK_KEEP=1` keeps them always. A line `NOTE:` about a
wineserver that was killed is not a failure: once in a while the wineserver of the prefix does
not go away and keeps the port of a server that was stopped.

```sh
$ ./pm.py tests wine
```
