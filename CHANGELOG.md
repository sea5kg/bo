# Changelog

## [v0.1.2] - (2026 ?? ??)

- The conformance test of the protocol is written in C++ now (`src/tests/`, the binary
  `tmp/release/tests/test_bo_protocol`): the same 127 checks and no python needed for it.
  `test_bo_sync`, `test_bo_remote` and `test_bo_tls` remain python scripts for now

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

