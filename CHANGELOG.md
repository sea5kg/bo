# Changelog

## [v0.2.0] - (2026 ?? ??)

- `STARTTLS` is removed from the protocol: the connection is TLS from its first byte, nothing
  is sent in the open (not even the welcome message). Not compatible with v0.1.2 — the client
  and the server have to be updated together
- The server only accepts a machine whose public key is in one of its keys: `clients` of
  `bo-server.yml` is the list of directories with one file per machine (by default `./clients`
  next to the settings; `bo server init` creates it empty; an entry that is a file is read as
  one keys file with all its keys): the certificate of the machine is asked for in the
  handshake, no keys at all lets nobody in. A refused machine gets `FAILED ...` with the
  reason and the client prints its public key and where to put it. `require_tls`,
  `BO_REQUIRE_TLS` and `tls: off` of the client are gone (the first two are ignored with a
  warning)
- The keys of the server are `server.key`, `server.crt` and `server.pub` in its config
  directory. `bo server init` makes them together with `bo-server.yml` and the directory
  `clients`; run again in a directory with the settings already, it keeps the file (exit
  code 24, as before) and makes only what is missing — the directory and the keys. The
  server makes the keys at its start too when they are missing
- `server-key-private` of `bo-server.yml` is a private key of your own instead of
  `server.key`: the certificate for TLS (the same path with `.crt`) and the public key
  (`server-key-public`) are made from it when they are missing and have to belong to it when
  they exist, otherwise the server does not start (exit code 31)
- Without the TLS library neither the server (exit code 31) nor the client (exit code 12) starts
- The test of the corrupted upload uses a scripted server of the test: inside TLS an upload can
  not be corrupted on the way
- The server does not use BO_HOME any more: its keys live in the config directory next to
  `bo-server.yml`; `--bo-home` of `bo win-service` is gone. When a server is updated from
  v0.1.2, copy `id.key`, `id.crt` and `id.pub` from its BO_HOME into the config directory
  as `server.key`, `server.crt` and `server.pub`, so that the clients keep trusting its key.
  A config directory of the first v0.2.0 builds (the keys were `id.*` there) is not enough:
  the server does not use them, warns about it and makes a new key — rename the files
- `bo win-service install --user system|<name>` is mandatory: `system` is LocalSystem, an
  account (`DOMAIN\name`, `.\name`, `name@domain`) makes the service run with the environment
  of that user; the password of the account is asked for in the console when the service is
  installed (not echoed), the service manager keeps it. `status` shows the account
- The server starts the thread of a connection again when it has not started in 5 seconds:
  under Wine about once in 50 process starts the first created thread never ran, and the
  client waited for the handshake until its timeout. On Linux and Windows threads start at
  once, so it never comes to that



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

