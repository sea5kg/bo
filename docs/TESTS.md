# Tests

The tests of bo are written in C++ (`src/tests/`); after the build the binaries are in
`tmp/release/tests/`. They start `bo server` in a subprocess and run the client, or a raw
socket, against it:

```text
test_bo_protocol   the conformance test of the protocol (docs/PROTOCOL.md): 200 checks
test_bo_sync       the end-to-end test of 'bo sync': the file trees have to match
test_bo_remote     remote commands, error handling and the CLI, 'bo diff', 'bo remote ls', the
                   cache of the files of the server, 'bo sync <file|dir>' with and without
                   -f, 'bo sync back', the rights of a file, the cache of the client (the
                   SQLite base of BoFilesCache: without cache_path in the config, a base that
                   is not one — the question about a new one), the patterns of 'bo ignore',
                   the names of the files in the output of 'bo sync', 'bo remote run -b',
                   the list of the processes started in the background, 'bo remote ps', the
                   patterns of the client on the server, the base of the client on the wrapper
                   of sea5kg: 180 checks
test_bo_tls        TLS, the keys of the machines, the fingerprint pinning and the trust question,
                   'tls_impl' of the client: 62 checks
test_bo_server     the settings of the server (bo-server.yml, 'bo server init', --config-dir), the
                   clients directories and the keys of the server (server.key, server-key-private),
                   the cache of the files (the scan, the refresh, a base of an earlier version), the
                   base of the server on the wrapper of sea5kg (bo_server_database: the files, the
                   disk in one transaction, the patterns, a base of another program), 'allowed-dirs',
                   the stop on SIGTERM, the rights of the clients (rights: remote-run, remote-ps),
                   'tls-impl', 'bo remote kill-process' with the right remote-kill (KILL_PROCESS /
                   KILL_APPLY: the list, the question, exactly one or --all, SIGTERM and -9),
                   'bo win-service' without the service manager: 224 checks
```

## Running

```sh
$ ./build_simple.sh                 # the build, then ctest runs all the tests against ./bo
$ tmp/release/tests/test_bo_tls     # one test directly
```

## Another binary

`BO_TEST_CLIENT` and `BO_TEST_SERVER` point the tests to another command, for example a
sanitized build — or the windows binary under Wine (the conformance test needs the server only):
```sh
$ BO_TEST_CLIENT=/tmp/bo-asan BO_TEST_SERVER=/tmp/bo-asan tmp/release/tests/test_bo_tls
$ BO_TEST_SERVER="wine ./bo.exe" tmp/release/tests/test_bo_protocol
```

## The windows build under Wine

`tests/wine_check.sh` runs the windows archive under Wine (when it is installed): the tests
with the windows server, and the windows client with the windows server on paths with
non-ASCII letters — the part of the code that ctest can not reach. The exit code is 0 when
everything expected passes:

```sh
$ tests/wine_check.sh
```
