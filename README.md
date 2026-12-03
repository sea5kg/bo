# bo

IN-PROGRESS

Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

```
$ bo help
Welcome to bo (v0.1.2)!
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
$ ./build_simple.sh                 # configures (tmp/release), builds ./bo and runs the tests;
                                    # with the cross compiler installed it also builds bo.exe
                                    # and packs bo-win-<version>.zip (see Windows below)
$ sudo ln -s "$(pwd)/bo" /usr/local/bin/bo
```

### Windows (MinGW-w64)

The MinGW-w64 compiler — on Windows, or as a cross build from Linux.

What to install for the cross build (Ubuntu/Debian, verified):

```sh
$ sudo apt-get install g++-mingw-w64-x86-64
```

This one package brings the compiler (`x86_64-w64-mingw32-g++` and its `-posix` variant),
binutils, the headers and the runtime of mingw-w64, and the import library of winsock
(`ws2_32`) that `bo` links with. Nothing else is needed: OpenSSL is not linked, and for the
direct build CMake is not needed either. Other distributions ship the same toolchain under
the name mingw-w64.

Build:

```sh
$ (cd src && x86_64-w64-mingw32-windres -i bo-win.rc -O coff -o ../bo-manifest.res)
$ x86_64-w64-mingw32-g++ -std=c++17 -O2 -static -pthread -I src -I src/include \
    src/main.cpp src/bo/*.cpp src/third_party/md5/md5.cpp bo-manifest.res -o bo.exe -lws2_32
```

`windres` is run from `src/`: the resource script names the manifest without a directory,
and older versions of `windres` look it up in the current directory only.

`-static` makes `bo.exe` depend on the system DLLs only (otherwise it needs the
MinGW runtime DLLs next to it).

The manifest (`src/bo-win.manifest`, the resource of `bo.exe`) switches the code page of the
process to UTF-8 on Windows 10 1903 and newer: the narrow functions of the system take UTF-8
then, like everything in `bo`. Without `windres` the manifest can be left out, `bo` works as
well.

**Paths with non-ASCII letters.** `bo` keeps every path as UTF-8 on every platform. On Windows
it works with files, directories, processes and environment variables through the wide
functions of the system, so a project with a directory like `Müllerberg, Bergland` or files with
Cyrillic names is synced as is, and `%USERPROFILE%` with non-ASCII letters is fine for
`BO_HOME`. The output of `bo` is UTF-8 too: `bo` switches the console to UTF-8. One thing is
left as Windows makes it: the output of remote commands (a build run by `cmd.exe`) comes in
the code page of the console of that machine, see `misc/PROBLEMS.md`.

`./build_simple.sh` does this build when the cross compiler is installed, then downloads
the TLS libraries (a fixed version of ready-made OpenSSL 3 for windows, checked by sha256)
and packs everything into `bo-win-<version>.zip` in the root of the repository:

```text
bo-win-vX.Y.Z.zip
  bo.exe                   needs only the system DLLs of windows
  libssl-3-x64.dll         OpenSSL, needed for TLS only: keep them next to bo.exe
  libcrypto-3-x64.dll
  README.txt, LICENSE.txt, LICENSE-openssl.txt
```

Without a network the libraries are not downloaded (a message is printed) and the archive
is created without them: TLS is not available in that `bo.exe`, everything else works.

With CMake, use a toolchain file:

```cmake
# mingw.cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc-posix)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++-posix)
```

```sh
$ cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=mingw.cmake && cmake --build build -j$(nproc)
```

The tests are not registered by CMake for a cross build (the binary can not be run there);
run them yourself, see Tests below.

The build was verified with MinGW-w64 GCC 13 and run under Wine 10, see `misc/PROBLEMS.md`.

## Tests

The conformance test of the protocol is written in C++ (`src/tests/`, the binary
`tmp/release/tests/test_bo_protocol` after the build): it starts `bo server` in a subprocess and
talks to it over a raw socket. The end-to-end tests are python scripts in `tests/` (they need
`python3` with the module `pyyaml`): they start `bo server` too and run `bo` against it.

```sh
$ ./build_simple.sh                 # ctest runs all the tests against the built ./bo
$ ./test_py.sh                      # lints the python tests and runs them against ./bo
```

`BO_TEST_CLIENT` and `BO_TEST_SERVER` point the tests to another command, for example a
sanitized build — or the windows binary under Wine (the conformance test needs the server only):
```sh
$ BO_TEST_CLIENT=/tmp/bo-asan BO_TEST_SERVER=/tmp/bo-asan python3 tests/test_bo_tls.py
$ BO_TEST_SERVER="wine ./bo.exe" tmp/release/tests/test_bo_protocol
```

`tests/wine_check.sh` runs the windows archive under Wine (when it is installed): the suites
with the windows server, and the windows client with the windows server on paths with
non-ASCII letters — the part of the code that ctest can not reach. The exit code is 0 when
everything expected passes:

```sh
$ tests/wine_check.sh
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
at run time and only in version 3: on Linux it needs `libssl.so.3` installed; on Windows put
`libssl-3-x64.dll` and `libcrypto-3-x64.dll` (or `libssl-3.dll` and `libcrypto-3.dll`) next
to `bo.exe`. OpenSSL 1.1 is not supported. Without the library TLS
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
Welcome to bo (vX.Y.Z)!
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


## Authors and credits

- **Evgenii Sopov (sea5kg)** — author, maintainer — [github.com/sea5kg](https://github.com/sea5kg)
- **zai (AI assistant, GLM)** — pair programming: binary protocol implementation, client code generator, smoke tests

### Third-party

- [SQLITE](https://www.sqlite.org/download.html) (v3.53.1) - SQLite is in the Public Domain
- [HowardHinnant/date](https://github.com/HowardHinnant/date) (v3.0.4) - Parser for datetime
- [nlohmann/json](https://github.com/nlohmann/json) (v3.12.0) - Reader/Writer for json format
