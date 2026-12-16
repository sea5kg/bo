# Changelog

## [v0.2.1] - (2026 ?? ??)

- The settings of v0.1.x are not supported any more (the development is active, nobody
  upgrades from them): `require_tls` and `clients: <file>` of `bo-server.yml` (one file with
  all the keys) and `tls` in `config.yml` of the client are not accepted — an unknown key
  is named and the program stops
- The rights of a file go to the server with the file: `mode` of a snapshot entry (the
  permission bits); the server sets them where file modes exist (linux), and a change of the
  rights alone (`chmod`) sends the file. A client on windows does not send the rights
- `bo sync back [-f] [<server>] [<file|dir>]`: takes from the server the files that are
  missing here or differ from those on the server (the results of a build). A file that is
  not on the server stays; a file changed here and not sent yet is left alone — with `-f`
  the version of the server wins. The server answers from its cache of the files, which is
  brought in line with its disk before the answer (the time of modification of every file is
  kept in the cache now). New commands of the protocol: `LIST_CACHED_FILES`, `GET_FILE`
- `bo sync <file|dir>` and `bo sync -f <file|dir>`: only the files of the path go to
  the server (with `-f`: again, also the ones that did not change); without a path —
  everything, as before. The other changes wait in the cache for the next sync. A path that
  is not in the project: exit code 14
- `allowed-dirs` of `bo-server.yml`: the list of the directories the clients may work in —
  the target directory of a client has to be one of them or inside one of them (by the real
  path: `..` and symbolic links do not lead out of them). Without the key any directory is
  allowed; a client outside the list exits with code 13
- `bo_client_database`: the base of the client on sea5kg-sqlite3-wrapper (v0.2.0) — the cache
  of the client (`BoFilesCache`) works through it now, its own sql is gone: the files are
  written, read, replaced in one transaction and removed; `required_sync` is a number in the
  base. The changes of the tables are the updates
  of the wrapper: v001 makes the table, v002 turns `required_sync` into a number and refuses
  a base of another program. The base is created through `database_file::create`, the values
  go through the parameters of the wrapper (`query_param`), `set_file_infos` — through the
  transaction of the wrapper
- The client sends the patterns of `bo ignore` to the server with every synchronization
  (`IGNORE` of the protocol): the server keeps them with the target directory and does not
  read what matches them into its cache of the files, nor offers it to `bo sync back`
- `bo sync back <file|dir>`: the server brings only that path in line with its disk, not the
  whole target directory
- New command of the client: `bo remote ps [-a] [-l]` — the processes bo started on the
  server (with `-l`: their logs), or with `-a` every process of the server. What a client may
  do is `rights` in `bo-server.yml`: `remote-run`, `remote-ps` (`none` / `bo` / `all`) and
  `remote-kill` (for the command to come) — in `default` and per machine, named by the file of
  its key; without `rights` everything is allowed. A refusal: exit code 15. A new command of
  the protocol: `LIST_PROCESSES`
- `bo remote run -b <cmd>` (`--background`): the command is started on the server and `bo`
  returns at once; the output goes to a log on the server (`-o <log>` names it, by default
  `<config dir>/logs/bo-<date>-<time>-<n>.log`). The server remembers the processes it
  started — for `bo remote ps` and `kill-process` to come. New commands of the protocol:
  `RUN_COMMAND_NOWAIT` and `NOWAIT_OUTPUT`
- The snapshot of the client goes to the server from the memory: the file
  `<cache>.to_update.yaml` is not made any more (without `cache_path` in `config.yml` it was
  made inside the project and was synchronized itself)
- `cache_path` missing from `config.yml`: the cache gets its usual place
  (`<BO_HOME>/<md5>.sqlite`) and the path is written into the config — without a question.
  The cache is not a base, or is broken: the user is offered to remove it and make a new one
  (`y`: everything is sent once; without `y`, or without an answer — a script — error 601)
- `bo sync` names every file it sends or deletes (`SEND FILE <path>`, `DELETED <path>`),
  `bo sync back` the files it takes (`GET FILE <path>`) — as in the python version
- New command of the client: `bo ignore [ls]|add|rm <pattern>` — the patterns of what
  `bo sync` does not touch (`ignore` of the directory in `config.yml`, the syntax of
  `.gitignore`); `bo diff` and `bo sync back` follow them too
- The cache of the client is an SQLite base too — `<BO_HOME>/<md5>.sqlite`, through
  `bo_client_database` (sea5kg-sqlite3-wrapper). A YAML cache of an earlier version is not
  read, and a base of another format under that name is put aside as `.old`: the first
  `bo sync` sends the whole project once
- The macos build is `./pm.py build --mac` (`libpm/command_build.py`). From linux, or
  another system, it is the cross build with zig: `zig c++` has the headers of macOS, its own
  libc++ and the linker for Mach-O, the SDK of Apple is not needed — `bo` for Apple silicon
  and for Intel (macOS 11 and newer), the archives `bo-mac-arm64-<version>.zip` and
  `bo-mac-x86_64-<version>.zip`. On a mac the same command builds natively by CMake and packs
  one archive. The TLS libraries are always in the macos archives, as in the windows one:
  ready-made OpenSSL 3 from the packages of conda-forge (a fixed version, checked by sha256).
  Without zig on another system the step is skipped with a hint; `./build_simple.sh` calls it
  after the windows build. Not verified on a real mac yet: README.md, 'macOS (not verified
  yet)', says what has to be checked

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

