# bo

IN-PROGRESS

Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

```
$ bo help
Welcome to bo (v0.1.0)!
Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

Usage:
    'bo config init' - add current directory to config
    'bo config info' - print info about current directory
    'bo config deinit' - remove current directory from config
    'bo config command' - Init command for current directory
    'bo config remove-command <cmd_name>' - remove command for current directory
    'bo config ls' - print configs
    'bo config path' - path to config file
    'bo sync' - partial sync to remote server
    'bo sync -f' - force sync all files to remote server
    'bo remote run <cmd> <arg1> <arg2> ... <argN>' - call command on remote host
    'bo server' - start server
```


Environment:

* `BO_HOME` - for customizing home directory (by default `$HOME/.bo-by-sea5kg`)

Documentation:

* [docs/PROTOCOL.md](docs/PROTOCOL.md) - network protocol between client and server


## Build and install

Requirements: a C++17 compiler and CMake 3.18 or newer. OpenSSL is not needed for the build:
it is loaded at run time and only for TLS (see Security).

```sh
$ ./build_simple.sh                 # configures (tmp/release), builds ./bo and runs the tests
$ sudo ln -s "$(pwd)/bo" /usr/local/bin/bo
```

### Windows (MinGW-w64)

Either C++Builder (`bo.cbproj`) or the MinGW-w64 compiler, also as a cross build from Linux:

```sh
$ x86_64-w64-mingw32-g++ -std=c++17 -O2 -static -pthread -I src -I src/include \
    src/main.cpp src/bo/*.cpp src/third_party/md5/md5.cpp -o bo.exe -lws2_32
```

`-static` makes `bo.exe` depend on the system DLLs only (otherwise it needs the
MinGW runtime DLLs next to it). With CMake use a toolchain file (`CMAKE_SYSTEM_NAME=Windows`).
The build was verified with MinGW-w64 GCC 13 and run under Wine 10, see `misc/PROBLEMS.md`.

## Tests

The tests are python scripts (they need `python3` with the module `pyyaml`): they start
`bo server` in a subprocess and run `bo` against it.

```sh
$ ./build_simple.sh                 # ctest runs all the tests against the built ./bo
$ ./test_py.sh                      # lints the test scripts and runs them against ./bo
```

`BO_TEST_CLIENT` and `BO_TEST_SERVER` point the tests to another command, for example a
sanitized build — or the windows binary under Wine (the conformance test needs the server only):
```sh
$ BO_TEST_CLIENT=/tmp/bo-asan BO_TEST_SERVER=/tmp/bo-asan python3 tests/test_bo_tls.py
$ BO_TEST_SERVER="wine ./bo.exe" python3 tests/test_bo_protocol.py
```

## Security

By default the connection is plain and open: on a trusted network it is fine, otherwise
switch on TLS and the token on the server.

Every machine gets an identity on the first use (`BO_HOME/id.key`, `id.crt`, `id.pub`): the
server shows the SHA-256 fingerprint of its certificate in the log and in the welcome
message. The client switches to TLS (`STARTTLS`) automatically when the server offers it.
To pin the server, put the fingerprint into `config.yml` (or use `known_hosts` below):

```yaml
servers:
  base:
    host: 192.168.5.30
    tls_fingerprint: bd0e32746a5849130d9b3f4b74d25ecb19bdbf5e4e4c34b362031ccf27d8bf4b
    auth_token: my-secret-token
```

On the server set the environment variables:

```sh
$ BO_AUTH_TOKEN=my-secret-token BO_REQUIRE_TLS=1 bo server
```

| Variable | Meaning |
|---|---|
| `BO_AUTH_TOKEN` | every client must send this token (`auth_token` in its config); without the token a session is rejected |
| `BO_REQUIRE_TLS` | plain connections are not served (the token is never sent in clear) |

### Mutual authentication by public keys (like authorized_keys in ssh)

```sh
$ bo config pubkey
```

prints the public key of this machine (`BO_HOME/id.pub`) and its sha-256.

- **Server**: put the public keys of the allowed clients into `BO_HOME/authorized_keys`
  (one PEM block per key, `#` comments are allowed). While the file exists, every client
  has to prove one of these keys; the file is re-read on every connection.
- **Client**: put the public keys of the trusted servers into `BO_HOME/known_hosts`.
  A server whose key is not there is refused.

`tls: off` in the client config keeps the plain connection. The C++ version loads OpenSSL
at run time: on Linux it needs `libssl.so.3` (or `1.1`) installed; on Windows put
`libssl-3-x64.dll` and `libcrypto-3-x64.dll` (or the 1.1 ones: `libssl-1_1-x64.dll`,
`libcrypto-1_1-x64.dll`) next to `bo.exe`. Without the library TLS
is not available, everything else keeps working.

## How to use

### Run bo server

1. Install bo on target virtual machine
2. Start `bo server`

Without settings the server has no authentication and runs any command it receives, so start it
only in a trusted network or switch on TLS and the token (see Security).

### Configure project sync on current machine

On host machine init new target for directory:
```
$ cd your-project.git
$ bo config init
Welcome to bo (v0.1.0)!
Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

Server: 192.168.5.30
Target dir: C:\develop\your_project111
Done.
```

### Configure a stack of commands for current machine

```
$ cd your-project.git
$ bo config command build
Command Name: build
Command (empty string will be finish entry): remote-run: make build
Command (empty string will be finish entry): local: echo done
Command (empty string will be finish entry):
Done.
```

Every line of the stack is `<target>: <command>`, where target is `local` or `remote-run`.
Run the stack by name, it stops on the first failed command:

```
$ cd your-project.git
$ bo build
```

### Sync files with remote machine

```
$ cd your-project.git
$ bo sync
```

### Run a command on remote machine

```
$ cd your-project.git
$ bo remote run make build
$ bo remote run "ls -la"
```

The exit code of `bo remote run` is the exit code of the remote command.
