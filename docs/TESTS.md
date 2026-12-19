# Tests

The tests of bo are written in C++ (`src/tests/`); after the build the binaries are in
`tmp/release/tests/`. Most of them start `bo server` in a subprocess and run the client, or a
raw socket, against it; one is a unit test of the own crypto without the server:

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
                   'tls_impl' of the client (the own crypto against a server of TLS does not
                   understand it): 62 checks. With BO_TEST_TLS_IMPL=self-crypto the same
                   checks over the own crypto of bo (the keys of X25519, the fingerprints)
test_bo_server     the settings of the server (bo-server.yml, 'bo server init', --config-dir), the
                   clients directories and the keys of the server (server.key, server-key-private),
                   the cache of the files (the scan, the refresh, a base of an earlier version), the
                   base of the server on the wrapper of sea5kg (bo_server_database: the files, the
                   disk in one transaction, the patterns, a base of another program), 'allowed-dirs',
                   the stop on SIGTERM, the rights of the clients (rights: remote-run, remote-ps),
                   'tls-impl' (the server of the own crypto lets a client of it in and not a client
                   of TLS), 'bo remote kill-process' with the right remote-kill (KILL_PROCESS /
                   KILL_APPLY: the list, the question, exactly one or --all, SIGTERM and -9),
                   'bo win-service' without the service manager: 228 checks
test_bo_self_crypto
                   the own crypto of bo ('tls-impl: self-crypto'): SHA-256, HMAC and HKDF on the
                   vectors of the RFCs, the randomness of the system, X25519 (RFC 7748), the
                   handshake Noise_XX_25519_ChaChaPoly_SHA256 and its channel on the official
                   vectors of the Noise protocol (noise-c and Cacophony) and on fresh keys; base64
                   and the files of the keys of X25519 (the private key in base64, the block of
                   the public key, the fingerprint, what is made and what is refused). No server,
                   a fraction of a second: 67 checks
```

## The tests in python

The tests of the commands are written in python; they are not in ctest (they start servers
and take longer). One command runs them all:

```sh
$ python3 tests/command_tests.py            # everything, about ten seconds
$ python3 tests/command_tests.py pubkey     # only the tests with 'pubkey' in the name
```

Two kinds of them: the scenarios of `tests/scenarios/test_*.py` — a server, the project of
the client and `bo` run in it (`tests/scenarios/bo_scenario.py`); and the command tests of
`tests/command_tests.py` — `bo` without the server (both keys of a machine by `bo config
pubkey`, `bo server init` with the keys for the own crypto); and the scenarios of
`tests/scenarios/test_self_crypto.py` — the own crypto of bo on both sides: the sync, the
question about the key of the server, a client without its key of X25519, the pinning by
`tls_fingerprint`, a changed key of the server, and a side of TLS against a side of the own
crypto. A file of a scenario can be started itself too (`python3 tests/scenarios/test_sync.py`).

## Running

```sh
$ ./build_simple.sh                 # the build, then ctest runs all the tests against ./bo
$ tmp/release/tests/test_bo_tls     # one test directly
```

## The own crypto of bo instead of TLS

`BO_TEST_TLS_IMPL=self-crypto` in the environment makes the whole suite run over the own
crypto of bo (`tls-impl: self-crypto` of the server, `tls_impl: self-crypto` of the client)
instead of TLS: the server of the tests, the raw client of the protocol, the client `bo` and
the python scenarios all speak it, and the same counts are expected:

```sh
$ BO_TEST_TLS_IMPL=self-crypto tmp/release/tests/test_bo_protocol
$ BO_TEST_TLS_IMPL=self-crypto python3 tests/command_tests.py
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
$ BO_TEST_CLIENT=/tmp/bo-asan BO_TEST_SERVER=/tmp/bo-asan tmp/release/tests/test_bo_tls
$ BO_TEST_SERVER="wine ./bo.exe" tmp/release/tests/test_bo_protocol
```

## The windows build under Wine

`tests/wine_check.sh` runs the windows archive under Wine (when it is installed): the tests
with the windows server, and the windows client with the windows server on paths with
non-ASCII letters — the part of the code that ctest can not reach. Both are run twice, over
TLS and over the own crypto of bo (it takes the random numbers from BCryptGenRandom there).
The exit code is 0 when everything expected passes. A line `NOTE:` about a wineserver that
was killed is not a failure: once in a while the wineserver of the prefix does not go away
and keeps the port of a server that was stopped.

```sh
$ tests/wine_check.sh
```
