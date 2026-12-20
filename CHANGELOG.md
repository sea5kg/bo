# Changelog

## [v0.2.2] - (2026 ?? ??)

### Improvements

- **Own crypto, the primitives and the handshake (not wired in yet):** Monocypher 4.0.3 is vendored like sqlite3 (X25519, ChaCha20, Poly1305); own SHA-256, HMAC-SHA256, HKDF and the randomness of the system; the handshake `Noise_XX_25519_ChaChaPoly_SHA256` with its channel (`src/bo/crypto/`). The new unit test `test_bo_self_crypto` (55 checks, no server) runs them on the vectors of the RFCs and on the official vectors of the Noise protocol. `tls-impl: self-crypto` still says 'not made yet' until the handshake is connected to the server and the client.
- **The keys for the own crypto:** every machine gets a second key pair, of X25519, besides the one of openssl: the client `id-x25519.key` / `id-x25519.pub` in `BO_HOME`, the server `server-x25519.key` / `server-x25519.pub` next to `bo-server.yml`. `bo config pubkey` makes both keys of the client and prints both; `bo server init` and the start of the server make both keys of the server. New settings of the server: `server-key-private-x25519` and `server-key-public-x25519`. The tests of the commands in python are run by one command now: `./pm.py tests` (the package `libpm/tests`: `test_scenario_*` with a server, `test_command_*` without it).
- **The whole test suite over the own crypto:** `BO_TEST_TLS_IMPL=self-crypto` in the environment makes ctest and the python tests run over the own crypto of bo instead of TLS — the server of the tests, the raw client of the protocol and the client `bo` speak it, with the same counts (protocol 292, units 101 in 7 executables, self_crypto 67; python 76, and 3 more under wine). The tests under Wine run both too. Running the suite this way showed a fault: the server logged an error at the end of every session of the own crypto. The connection closed between two frames is the usual end of the data now (the server logs `Disconnected`, as with TLS); closed in the middle of a frame it is a failure.
- **`./pm.py tests` names what every test works on:** `[client:lin-server:win, openssl]` — the client and the server by their platform (`lin`, `win`, `mac`) and the implementation of the secure connection; `bo:lin` is a test without the server. A test that can not run where it is raises `unittest.SkipTest` with the reason and is `SKIP` in the output. All of libpm is clean for pylint (10.00/10).
- **The tests of C++ are of three kinds, and ctest labels them:** `unit` (no server is started), `conformance` (the protocol through a raw socket) and `scenario` (bo against a server started as a subprocess) — `ctest -L unit` runs the first. The new `test_bo_units` (100 checks) is what was without a server inside `test_bo_remote` and `test_bo_server`: the cache of the files of the server and its base, the cache of the client and its base, the patterns of 'bo ignore', 'rights' of the settings, the list of the background processes. `test_bo_remote` has 145 checks left (180), `test_bo_server` 163 (228).
- **`test_bo_sync` is a scenario of python now:** `test_sync_whole_tree` in `libpm/tests/test_scenario_sync.py` — the names that need quoting in the snapshot, an empty file, a path longer than 128 characters, a deep directory, and the changes after it; the whole tree has to match after every sync. It runs with the windows server under Wine like the suite did: the server of a scenario can be another command (the environment `BO_SERVER`), and every scenario that was a suite of C++ goes into `SCENARIOS` of `libpm/utils_bo_wine.py` when it moves. ctest has 6 tests left: the scenario suites of C++ go to python one by one.
- **`test_bo_tls` moves to python:** `libpm/tests/test_scenario_trust.py` — whom the client trusts and whom the server lets in: the question about the key of the server and known_hosts, `tls_fingerprint`, `tls_impl` of the config, the keys of the machines in the clients directory, with TLS and with the own crypto alike; and four command tests more in `test_command_keys.py`: `bo config pubkey` with a lost PEM key, the hash of the key as the sha-256 of its DER form, the files and the modes of the keys of a machine and of a server, `bo server init` that makes the settings again and keeps the keys. ctest has 5 tests left.
- **`test_bo_remote` moves to python:** the scenarios of `bo sync` (one path and -f, the files the server can not write, the rights of the files, the nested and the empty directories, the non-ascii names), `bo sync back`, the cache of the client, `bo diff`, `bo ignore`, the remote commands (`run`, `run -b`, `ps`, `ls`), the command line (a command of the config, a subdirectory, a directory that is not initialized) and the cache of the files of the server read from its SQLite base — in `libpm/tests/test_scenario_*.py` (`client_cache`, `cli`, `diff`, `ignore`, `remote`, `server_cache`, `sync`, `sync_back`). What needs a raw socket or a server of the test went to the conformance suite: the snapshots the server refuses, and a corrupted upload (a server of the test answers WRONG_MD5 to the real client) — `test_bo_protocol` has 207 checks. ctest has 4 tests left, one of them a scenario suite (`test_bo_server`). Under Wine the scenario files run with the windows server too, and the tests cmd.exe can not do are named in `SCENARIOS_KNOWN_UNDER_WINE`.
- **`test_bo_server` moves to python and to the conformance suite — the last scenario suite of C++:** the commands of the server without a running server are in `test_command_server.py` (`bo server` that does not start: no settings, a broken bo-server.yml, keys of the settings that do not pass; `bo server init` and its keys; `bo win-service` without the service manager), the settings as the client sees them in `test_scenario_server.py` (the keys of 'bo server init', the default settings, 'port', --config-dir, several clients directories, the keys of the server itself, allowed-dirs with 'bo sync', what the log tells), and 'bo remote kill-process' is complete in `test_scenario_remote.py`. What needs a raw socket went to `test_bo_protocol` (`test_bo_protocol_server.cpp`: who may connect, allowed-dirs with '..' and a symbolic link, 'rights', the stop on SIGTERM, KILL_PROCESS — every scenario starts a server of its own on another port) — 292 checks. ctest has 9 tests: the units — an executable for a group, `test_bo_units_cache_server`, `_base_server`, `_cache_client`, `_base_client`, `_ignore`, `_rights`, `_processes`, 101 checks, made of one object library —, `test_bo_self_crypto` and the conformance test. A scenario can name its own clients directories, allowed-dirs, target directory and another working directory for the server (`--config-dir`), and read the log of the server since its last start.
- **The units of C++ are seven executables and take a second:** a file `test_bo_units_<group>.cpp` with its own `main()` for every group (the cache of the files of the server, its base, the cache of the client, its base, the patterns of 'bo ignore', the rights, the processes), made of one object library; and the bases are opened in them without the fsync of every commit (`setFsyncOfCommits(false)`, a switch for the tests): the cache of the files of the server alone took 25 seconds on a slow disk — 6500 fsyncs of thousands of small transactions of SQLite. ctest has 9 tests; `ctest -L unit -j4` runs the ones without a server in a second.
- **The server tries to move a received file into place again only while the target is busy:** on Windows the target is often locked for a moment (an antivirus, an indexer, an editor) — that is what the 5 attempts with the growing pauses are for. Everything else is said at once now: the code of the system is told apart, and a directory in the place of the file, a read-only file or a directory without the right to write do not make the synchronization wait for 7.5 seconds (the conformance test and the scenario are quicker by that). The client moves a file taken by `sync back` into place the same way.
- **The output of `./pm.py tests` is aligned and shorter:** the lines are aligned by the longest name of a test, the platforms are named shortly (`[cli:lin-srv:lin, openssl]`, `[bo:lin` for the commands without the server), and under wine the scenarios are printed test by test like on linux — a test known to fail under wine is `KNOWN`, a skipped one `SKIP`. A scenario is configured through `ScenarioConfig` (`libpm/utils_bo_scenario.py`): every option is a method of the same name, `client` included (`sc_cfg.client("key")`, None by default: without it the key of the machine does not go into clients), and every test says which key file is its own.
- **The tests under Wine are python tests now:** `tests/wine_check.sh` became `libpm/tests/test_scenario_wine.py`: the suites with the windows server, and the windows client with the windows server on non-ASCII paths, over TLS and over the own crypto of bo. They are a part of `./pm.py tests` (`./pm.py tests wine` runs only them, about eleven minutes) and are SKIP, with the reason in the line of the runner, when wine or the windows archive is missing.
- **The own crypto of bo works end to end (`tls-impl: self-crypto` of the server, `tls_impl` of the client):** the handshake `Noise_XX_25519_ChaChaPoly_SHA256` and the channel of ChaCha20-Poly1305 instead of TLS, no library is loaded for it. The trust is the same: the server lets in the machines whose key of X25519 lies in `clients`, the client checks the server by `tls_fingerprint` or `known_hosts`. A side of TLS and a side of the own crypto do not understand each other: the client is told so at once. `openssl` stays the default.

## [v0.2.1] - (2026 Dec 17)

### Breaking Changes

- **Legacy config removed:** v0.1.x keys (`require_tls`, `clients: <file>` in `bo-server.yml`, and `tls` in client `config.yml`) now throw an error and stop execution.
- **SQLite client cache:** Replaced the YAML cache with an SQLite database (`<BO_HOME>/<md5>.sqlite` via `sea5kg-sqlite3-wrapper`). Legacy caches are ignored or backed up as `.old`, triggering a one-time full sync. Broken DBs prompt for recreation (exit code `601` on decline/non-interactive).

### New Features

- **Reverse & partial sync:** Added `bo sync back [-f] [<server>] [<file|dir>]` to pull missing or modified files (e.g., build artifacts) from the server. `bo sync` and `bo sync back` now also accept a specific `<file|dir>` path (exit code `14` if outside project).
- **Ignore rules:** Added `bo ignore [ls]|add|rm <pattern>` (`.gitignore` syntax). Patterns are synced to the server and respected by `bo diff`, `bo sync`, and `bo sync back`.
- **Background execution & monitoring:** Added `bo remote run -b <cmd> [-o <log>]` to run commands in the background, and `bo remote ps [-a] [-l]` to list processes and view logs.
- **Server access controls:** Added `allowed-dirs` (exit code `13` if out of bounds) and granular client `rights` (`remote-run`, `remote-ps`, `remote-kill`; exit code `15` on refusal) to `bo-server.yml`.
- **macOS builds:** Added `./pm.py build --mac` supporting native builds and Zig cross-compilation (`arm64` and `x86_64` with bundled OpenSSL 3; unverified on real hardware).
- **Choice of the TLS implementation (preparation):** `tls-impl` in `bo-server.yml` and `tls_impl` of a server in the client's `config.yml` select `openssl` (the default — everything as before) or `self-crypto` (the own crypto of bo, to come: the server does not start with it yet, exit code `31`; the client exits with `12`). The two do not understand each other — switch both sides together.
- **Stop processes remotely:** Added `bo remote kill-process [-9] [-y] [--all] <regexp>` — lists the matching processes first and asks before stopping them (exactly one match unless `--all`; the server itself is never touched). Governed by the right `remote-kill` (`bo` | `all`): not allowed without it, even when `rights` is absent.

### Improvements

- **File permissions:** Unix permission bits (`mode`) are now synced and applied on Linux servers; `chmod`-only changes trigger a file upload (skipped on Windows clients).
- **Cleaner sync & logging:** Removed temporary `<cache>.to_update.yaml` files (snapshots are sent from memory). `bo sync` and `bo sync back` now log every transferred or deleted file (`SEND FILE`, `DELETED`, `GET FILE`). Missing `cache_path` in `config.yml` is now auto-populated silently.
- **Server cache on the wrapper:** The cache of the files of the server (`bo-server-cache-files.sqlite`) goes through `server_database` on `sea5kg-sqlite3-wrapper`, like the cache of the client (`bo_client_database`): a base of an earlier version gets the columns it lacks by the updates of the wrapper, a base of another program is refused, and the own helpers of SQLite (`bo_sqlite`) are gone.

### Bug Fixes

- **`rights` with comments and empty sections:** A comment right after `key:` (as in the example of README.md) and an empty `default:` / `clients:` are read now. Before, the server refused such a file with `'default' of 'rights' ... must be the mapping with remote-run, remote-ps and remote-kill`.
- **`bo-server.yml` in ASCII only:** the comments of the file `bo server init` makes do not use the dash of Unicode any more.

## [v0.2.0] - (2026 Dec 06)

- TLS from the first byte: `STARTTLS` is removed, nothing goes in the open any more. Not
  compatible with v0.1.2 — update the client and the server together
- Only the machines whose public keys are in the `clients` directories of `bo-server.yml` may
  connect (one file per machine, by default `./clients`); the client proves its key with a
  certificate. A refused client is told why and prints its key
- The keys of the server are `server.key`, `server.crt`, `server.pub` in the directory of
  `bo-server.yml`; `bo server init` makes them together with the settings and `clients/`.
  A key of your own: `server-key-private`, `server-key-public` in `bo-server.yml`
- The server does not use BO_HOME any more. Update from v0.1.2: copy `id.key`, `id.crt`,
  `id.pub` from the BO_HOME of the server into its config directory as `server.key`,
  `server.crt`, `server.pub` — then the clients keep trusting it
- `require_tls`, `BO_REQUIRE_TLS` and `tls: off` are gone, TLS is always on. Without the TLS
  library the server (exit code 31) and the client (exit code 12) do not start
- The configuration of the server — `bo-server.yml`, the keys of the server and the keys of
  the machines — is the class `BoServerConfig` in `src/bo/server/`
- The known problems is `docs/PROBLEM.md`; the backlog is in `docs/BACKLOG.md`
- The windows build is `./pm.py build --win` (`libpm/command_build.py`): `bo.exe`, the TLS
  libraries and `bo-win-<version>.zip` — the libraries are always in the archive, without
  them the build fails; `./build_simple.sh` calls it after the tests
- The server keeps the cache of its files — `bo-server-cache-files.sqlite` next to
  `bo-server.yml` (SQLite): every file of every target directory with its md5, size, the
  time of the last update and the machine that sent it
- New commands of the client: `bo diff` — what `bo sync` would send and delete now;
  `bo remote ls` — the files of the server (a new command of the protocol, `LIST_FILES`)
- `bo win-service install --user system|<name>` is mandatory: the account the service runs
  under (`.\name`, `DOMAIN\name`), its password is asked in the console (as `*`); the
  account and the password are checked first, the account gets the right to run a service
- Fixed: under Wine a connection thread sometimes never started — the server restarts it
  after 5 seconds

## [v0.1.2] - (2026 Dec 03)

- All the tests are written in C++ now (`src/tests/`, the binaries in `tmp/release/tests/`):
  `test_bo_protocol` (the conformance test of the protocol, 126 checks), `test_bo_sync`,
  `test_bo_remote` (41 checks) and `test_bo_tls` (53 checks) — the checks of the python scripts
  they replace, in the same order. The python scripts, `test_py.sh` and the python steps of the
  CI are removed: python is not needed any more
- The documentation of the tests moved from README.md to docs/TESTS.md
- The settings of the server are in `bo-server.yml` of the server directory now: `port`,
  `require_tls` and `clients` (the file with the public keys of the machines that may
  connect, instead of `BO_HOME/authorized_keys`). `bo server init` creates the default file
  with an empty keys file, `bo server --config-dir <dir>` points to another directory;
  without the file the server does not start. `BO_REQUIRE_TLS` takes precedence over
  `require_tls`; `test_bo_server` covers it together with the stop on SIGTERM and
  `bo win-service` without the service manager (47 checks)
- The token authentication is removed (`BO_AUTH_TOKEN` of the server, `auth_token` of the
  client, the `AUTH` line of the welcome and the `AUTH` command): the machines are let in by
  their public keys (`clients` of bo-server.yml, mTLS), nothing else
- The client asks about a server it does not know, like in ssh: "Trust this server and add
  its key to known_hosts? [y/N]". `y` adds the line `<host>:<port> <sha-256>` to
  `BO_HOME/known_hosts`; `n` or no answer (a script) refuses the session (code 12). A known
  server with another key is refused without a question
- `bo win-service install|uninstall|start|stop|restart|status|log`: the server as a windows
  service. `install --config-dir <dir>` (the directory with bo-server.yml, the settings are
  checked first) registers the service `bo-server` (autostart, started again a minute after a
  crash) with `--bo-home` as the identity of the server; the log of the service goes to
  `bo-server.log` in the config directory with the time of every line. Errors of the command
  exit with code 80; on other systems it says that it is for windows only
- `bo server` in a console is stopped with Ctrl+C or SIGTERM: the open connections get up to
  5 seconds to finish, the exit code is 0 (the service is stopped the same way)
- Fixed: `bo config pubkey` crashed when the identity existed already (the TLS library was
  not loaded in that path); every function of `Tls` loads it now
- When the server does not accept the key of the machine, the client prints the public key
  and the instruction to add it to the keys file of the server (the same output as
  `bo config pubkey`); the refusal of the server names the keys file, not authorized_keys
- Added copyrights to source files

## [v0.1.1] - (2026 Dec 03)

- Removed bo.cbproj (have mingw build now)
- build_simple.sh: the windows cross build (bo.exe), the OpenSSL 3 libraries are downloaded
  (not built) and everything is packed into bo-win-<version>.zip
- Only OpenSSL 3 is supported (1.1 is not maintained)
- `bo server` prints its working directory, the full path of the executable and BO_HOME at start
- When a received file can not be moved into place (it is locked on Windows) the server retries
  up to 5 times (0.5/1/2/4 s pauses), then answers `SKIPPED <reason>` and goes on with the
  other files; the client keeps the file for the next sync and `bo sync` exits with code 7
- The same for a file whose directory or temporary file can not be created on the server (it
  used to close the connection with `FAILED`); at the end `bo sync` lists all the files that
  could not be written with the reasons
- Fixed: every file looked modified on the next scan and was sent again by each sync — the
  mtime in the cache file was cut to 100 ns and read through a double; it is stored with
  nanosecond precision now
- Fixed: paths with non-ASCII letters on Windows (the server answered "Could not create a
  temporary file in ...Müllerberg, Bergland"): bo uses the wide functions of the system for files,
  directories, processes and environment variables; the files of the TLS identity are read
  from memory; the command line is taken in UTF-16; the console is switched to UTF-8
- `bo.exe` has a manifest with `activeCodePage` UTF-8 (Windows 10 1903+), embedded by
  `build_simple.sh` with `windres`
- `tests/wine_check.sh`: the windows archive under Wine, with non-ASCII paths

## [v0.1.0] - (2026 Dec 02)

- Redesign to c++ version, added support mTLS version

