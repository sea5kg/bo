# Changelog

## [v0.2.2] - (2026 Dec 22)

### Packaging & Distribution

- Pre-built Docker images & Linux binaries: Ready-to-use Docker images and pre-compiled Linux binaries are now provided with the release, eliminating the need to compile from source.

### Cryptography & Security

- Native crypto stack (self-crypto): Vendored Monocypher 4.0.3 (X25519, ChaCha20-Poly1305) and implemented the Noise_XX_25519_ChaChaPoly_SHA256 handshake. Works end-to-end via tls-impl: self-crypto on the server and tls_impl on the client (openssl remains the default).
- X25519 key management: Client (bo config pubkey) and server (bo server init / server startup) now generate X25519 key pairs (id-x25519.* and server-x25519.*). Added server-key-private-x25519 and server-key-public-x25519 server settings.
- Clean session termination: Fixed an issue where the server logged an error upon clean closure of a self-crypto session between frames.

### Performance & Fixes

- Smart file-move retries: Retry logic (5 attempts with backoff) on the server and during client sync back now triggers only when the target file is actively locked/busy. Permission errors or directory conflicts now fail immediately instead of stalling for 7.5 seconds.

### Testing & Infrastructure

- Scenario tests migrated to Python: Moved all C++ scenario suites (sync, tls, remote, server) and Wine checks into Python, unified under ./pm.py tests (supports running over BO_TEST_TLS_IMPL=self-crypto).
- Faster C++ unit tests: Split unit tests into 7 standalone executables with fsync disabled on SQLite test commits—running ctest -L unit now takes ~1 second instead of 25+ seconds.
- Cleaner test runner output: Aligned ./pm.py tests output with concise platform/crypto tags (e.g., [cli:lin-srv:lin, openssl]) and brought libpm to a 10.00/10 pylint score.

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

