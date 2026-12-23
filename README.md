# bo

[![bo Verison](https://img.shields.io/badge/bo-v0.2.3-yellow.svg)](https://github.com/sea5kg/bo) [![bo ProgrammingLanguage](https://img.shields.io/badge/ProgrammingLanguage-c++-yellow.svg)](https://github.com/sea5kg/bo) [![Docker Pulls](https://img.shields.io/docker/pulls/sea5kg/bo.svg)](https://hub.docker.com/r/sea5kg/bo/)  [![Github Stars](https://img.shields.io/github/stars/sea5kg/bo.svg?label=github%20%E2%98%85)](https://github.com/sea5kg/bo/) [![Github Stars](https://img.shields.io/github/contributors/sea5kg/bo.svg)](https://github.com/sea5kg/bo/) [![Github Forks](https://img.shields.io/github/forks/sea5kg/bo.svg?label=github%20forks)](https://github.com/sea5kg/bo/)

Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

## Why bo?

Setting up remote builds usually means gluing together `rsync`, `ssh`, and shell scripts — or installing heavy IDE agents and Python/Docker stacks. **bo** replaces this setup with a single, zero-dependency native binary.

* **First-class Windows support without workarounds:** No WSL, Cygwin, or OpenSSH server configuration headaches. `bo` handles UTF-8 paths natively, runs as a proper Windows Service (`bo win-service`), and works identically across Windows, Linux, and macOS.
* **Sync & Build in one workflow:** Push local changes (`bo sync`), trigger remote builds (`bo remote run`), and pull compiled artifacts back (`bo sync back`) — or chain everything into a single pipeline (`bo build`).
* **Zero runtime bloat:** Unlike Ansible/Fabric (Python) or VS Code/CLion Remote (gigabytes of RAM on the host), `bo` is written in C++17 and only needs OpenSSL 3 at runtime.
* **Granular security out of the box:** Every connection uses mandatory mutual TLS authentication. Instead of giving a build script full SSH access to your machine, you restrict clients to specific directories (`allowed-dirs`) and permissions (`rights`) in `bo-server.yml`.

```
$ bo help
Welcome to bo (v0.2.3)!
Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

Usage:
    'bo config init' - add current directory to config
    'bo config info' - print info about current directory
    'bo config deinit' - remove current directory from config
    'bo config command' - Init command for current directory
    'bo config remove-command <cmd_name>' - remove command for current directory
    'bo config ls' - print configs
    'bo config path' - path to config file
    'bo config pubkey' - print the public key of this machine: a file in the 'clients' directory of the server, or known_hosts of a client
    'bo sync [-f] [<server>] [<file|dir>]' - synchronize the files to the remote server:
        everything, the files of one directory or one file; -f sends them even
        when they did not change. For example: bo sync, bo sync src, bo sync src/main.cpp,
        bo sync -f src
    'bo sync back [-f] [<server>] [<file|dir>]' - take from the server the files that are missing
        here or differ from those on the server; -f takes them also over the unsent changes of
        this machine. A file that is not on the server stays here
    'bo diff' - what 'bo sync' would send to the server and delete there now
    'bo ignore [ls]' - the files that 'bo sync' does not synchronize: the patterns of this directory
        ('ignore' of config.yml, the syntax of .gitignore) and what is ignored now
    'bo ignore add <pattern>' - add the pattern; 'bo ignore rm <pattern>' - remove it. For example:
        bo ignore add build/, bo ignore add '*.log', bo ignore rm build/
    'bo remote run [-b|--background] [-o <log>] <cmd> <arg1> <arg2> ... <argN>' - call command on remote host;
        -b: start it and return at once, the output goes to a log on the server (-o names the file
        there, relative to the directory of the command; without it the server names one in the
        directory 'logs' next to its settings)
    'bo remote ls [-l] [-R] [<path>]' - the files of the server (with the sizes, all levels)
    'bo remote ps [-a] [-l]' - the processes started by bo on the server; -l: with their logs;
        -a: every process of the server (the right remote-ps: all is needed for it)
    'bo remote kill-process [-9] [-y] [--all] <regexp>' - stop the processes of the server whose
        command matches <regexp> (by the right remote-kill): the list is shown first; exactly one has
        to match, or every match with --all; -9: at once (SIGKILL); -y: without the question
    'bo server' - start server: the settings are read from bo-server.yml in the current directory
    'bo server --config-dir <dir>' - the directory with bo-server.yml
    'bo server init [--config-dir <dir>]' - create bo-server.yml, the directory clients and the keys
        of the server (server.key, server.crt, server.pub) in <dir>
    'bo win-service install --user system|<name> --config-dir <dir> [--name <name>] [--startup auto|manual]' - the server as a windows service (as administrator)
    'bo win-service uninstall|start|stop|restart|status' - the windows service
    'bo win-service log [-n <lines>]' - the last lines of the log of the windows service
```


Environment:

* `BO_HOME` - for customizing home directory (by default `$HOME/.bo-by-sea5kg`)

Documentation:

* [docs/PROTOCOL.md](docs/PROTOCOL.md) - network protocol between client and server
* [docs/PROBLEM.md](docs/PROBLEM.md) - the known problems
* [docs/BACKLOG.md](docs/BACKLOG.md) - what is planned

## Docker

```
$ docker build -t sea5kg/bo:v0.2.3 .
```

Run from command line:
```
docker run --rm \
  --name bo-server \
  -p 4319:4319 \
  -v $(pwd)/docker-bo/export:/export \
  -v $(pwd)/docker-bo/config:/etc/bo-server \
  -v $(pwd)/docker-bo/projects:/var/bo-projects \
  sea5kg/bo:v0.2.3
```

docker-compose.yml:
```
services:
  bo:
    image: sea5kg/bo:v0.2.3
    restart: unless-stopped
    ports:
      - "4319:4319"
    volumes:
      - ./docker-bo/export:/export
      - ./docker-bo/config:/etc/bo-server
      - ./docker-bo/projects:/var/bo-projects
```

`/export` gets the archives of the client for every platform (`bo-<platform>-v<version>.zip`) and an
example client (`bo-client.example`) whose key is known to the server already — only while `/export`
is a mounted volume.

## Build and install

Requirements: a C++17 compiler and CMake 3.18 or newer. OpenSSL is not needed for the build:
it is loaded at run time and only for TLS (see Security).

```sh
$ ./build_simple.sh                 # configures (tmp/release), builds ./bo and runs the tests;
                                    # with the cross compiler installed it also builds bo.exe
                                    # and packs bo-win-<version>.zip (see Windows below); with
                                    # zig installed it also packs bo-mac-<arch>-<version>.zip
                                    # (see macOS below)
$ ./pm.py build --win               # only the windows part: bo.exe and bo-win-<version>.zip
$ ./pm.py build --mac               # only the macos part: the cross build with zig (on a mac
                                    # the native one) and bo-mac-<arch>-<version>.zip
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
(`ws2_32`) that `bo` links with. Nothing else is needed: OpenSSL is not linked, and CMake is
not needed for the windows build either. Other distributions ship the same toolchain under
the name mingw-w64.

The build is `./pm.py build --win` (`./build_simple.sh` calls it too; the commands are in
`libpm/command_build.py`): the compiler gets the same sources as CMakeLists.txt, with
`-static` and the manifest of `bo.exe` as a resource. Then the TLS libraries are downloaded
(a fixed version of ready-made OpenSSL 3 for windows, checked by sha256) and everything is
packed into `bo-win-<version>.zip` in the root of the repository. Without the cross compiler
the build is skipped with a hint:

```text
bo-win-v0.2.3.zip
  bo.exe                   needs only the system DLLs of windows
  libssl-3-x64.dll         OpenSSL, needed for TLS only: keep them next to bo.exe
  libcrypto-3-x64.dll
  README.txt, LICENSE.txt, LICENSE-openssl.txt
```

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
the code page of the console of that machine, see `docs/PROBLEM.md`.

The TLS libraries are always in the archive: they are downloaded once and kept in
`tmp/win-libs/`. When they can not be downloaded (no network) or their sha256 is not the
expected one, the windows build fails and the archive is not made.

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
run them yourself, see [docs/TESTS.md](docs/TESTS.md).

The build was verified with MinGW-w64 GCC 13 and run under Wine 10, see `docs/PROBLEM.md`.

### macOS (not verified yet)

`bo` for macOS is built with Zig: `zig c++` is clang with the headers of macOS, its own
libc++ and the linker for Mach-O, so the SDK of Apple is not needed and the build goes from
linux. This part is written without a mac at hand: the archives are made, but whether `bo`
starts and works on a real mac has not been checked yet.

What to install for the cross build — Zig from [ziglang.org/download](https://ziglang.org/download/)
(verified with 0.17.1):

```sh
$ sudo tar -xJf zig-x86_64-linux-<version>.tar.xz -C /opt
$ sudo mv /opt/zig-x86_64-linux-<version> /opt/zig
$ sudo ln -s /opt/zig/zig /usr/local/bin/zig     # zig is in the PATH
```

The build:

```sh
$ ./build_simple.sh             # the usual one; with zig installed the macos archives are
                                # made as well
$ ./pm.py build --mac           # only the macos part: the cross build into tmp/mac-<arch> and
                                # bo-mac-arm64-<version>.zip, bo-mac-x86_64-<version>.zip
```

On a mac `./pm.py build --mac` builds natively by CMake (into `tmp/macos`) and packs one
archive, for the processor of that mac. On another system it needs zig: without it the step
is skipped with a hint. The binaries are for macOS 11 and newer. The first build takes a few
minutes longer: zig compiles its libc++ for the target (the cache is `~/.cache/zig`).

The TLS libraries are always in the archives, as in the windows one: ready-made OpenSSL 3
from the packages of conda-forge — a fixed version, checked by sha256, downloaded once and
kept in `tmp/mac-libs/`. `bo` loads them at run time from its directory. The package is packed
with zstd: python 3.14 or newer unpacks it itself, otherwise the module `zstandard` or the
program `zstd` is needed. When the libraries can not be had, the archives are not made.

```text
  bo-mac-arm64-v0.2.3.zip         Apple silicon; bo-mac-x86_64-v0.2.3.zip is for Intel
  bo                              the program (not signed: macOS may ask before the first start)
  libssl.3.dylib                  OpenSSL, needed for TLS only: keep them next to bo
  libcrypto.3.dylib
  README.txt, LICENSE.txt, LICENSE-openssl.txt
```

What is not verified or not done yet:

* The archives have never been run on a real mac: whether `bo` starts and works there is not
  checked (the code has its branches for macOS, `__APPLE__`)
* TLS: the libraries of the archives are relocatable (`@rpath`), but that macOS loads them
  next to `bo` has not been seen on a real mac. Without them `bo` looks for the libraries of
  the system, then in `/opt/homebrew/opt/openssl@3/lib` and `/usr/local/opt/openssl@3/lib`
  (`brew install openssl@3`)
* Remote commands: the server starts them through `sh -c` on linux and macOS

## Tests

The units and the conformance test of the protocol are written in C++ (`src/tests/`);
`./build_simple.sh` runs them through ctest. How to run one test, point the tests to another
binary and check the windows build under Wine — see [docs/TESTS.md](docs/TESTS.md).

The scenarios are written in python (`libpm/tests/`: `test_scenario_*.py` run `bo` against a
server, `test_command_*.py` run `bo` alone, `test_scenario_wine.py` runs the windows build
under Wine); one command runs them all:

```sh
$ ./pm.py tests                        # everything: a minute and a half, and four minutes more when wine is here
$ ./pm.py tests pubkey                 # only the tests with 'pubkey' in the name
$ ./pm.py tests wine                   # only the tests under wine
```

Every line names what the test works on (`[cli:lin-srv:lin, openssl]`), and a test that
can not run where it is — the ones under wine without wine — is `SKIP` with the reason.

The whole suite can run over the own crypto of bo (`tls-impl: self-crypto`) instead of TLS —
`BO_TEST_TLS_IMPL=self-crypto` in the environment, for ctest and for the python tests alike:
see [docs/TESTS.md](docs/TESTS.md).

## Security

The connection between the client and the server is always TLS, from its first byte: nothing
travels in the open, not even the version of the server. And the server accepts a machine
only when it shows the certificate of one of the keys in its `clients` directories — so both
sides always
know who they talk to. Without the TLS library neither the server nor the client starts —
unless they talk the own crypto of bo (`tls-impl: self-crypto`, below), which needs no library.

Every machine gets its keys on the first use: the client an identity (`id.key`, `id.crt`,
`id.pub`) in `BO_HOME`, the server `server.key`, `server.crt`, `server.pub` in its config
directory next to `bo-server.yml` (the server does not use `BO_HOME`). The server logs the
SHA-256 fingerprint of its
certificate at start, the client prints it after every connection. To pin the server, put
the fingerprint into `config.yml` (or use `known_hosts` below):

```yaml
servers:
  base:
    host: 192.168.5.30
    tls_fingerprint: bd0e32746a5849130d9b3f4b74d25ecb19bdbf5e4e4c34b362031ccf27d8bf4b
```

`tls_impl` of a server names the implementation of the secure connection: `openssl` (the
default) or `self-crypto` — it has to be the one the server names in its `tls-impl` (the
table below): the two do not understand each other.

The server takes its settings from `bo-server.yml` in its directory (`bo server init`
creates the default one, see "Run bo server" below):

| Key | Meaning |
|---|---|
| `port` | the port to listen on |
| `clients` | the list of the directories with the public keys of the machines that may connect, see below |
| `allowed-dirs` | the directories the clients may work in: the target directory of a client has to be one of them or inside one of them; without the key any directory is allowed, see "Run bo server" |
| `server-key-private` | a private key of the server of your own instead of `server.key` next to the settings, see "Run bo server" |
| `server-key-public` | where the public key of that key goes (optional) |
| `server-key-private-x25519` | a private key of X25519 of the server of your own for the own crypto, instead of `server-x25519.key` next to the settings; the key has to exist |
| `server-key-public-x25519` | where the public key of that key goes (optional: next to the private key) |
| `rights` | what the clients may do besides the synchronization — `remote-run`, `remote-ps`, `remote-kill` for `default` and for the machines named by the file of their key; without the key everything is allowed, see "The rights of the clients" |
| `tls-impl` | the implementation of the secure connection: `openssl` (the default — TLS of the library of OpenSSL) or `self-crypto` (the own crypto of bo: no library is needed), see "The own crypto of bo" below |

A key that is not in this list is a mistake: the server does not start and names the key. TLS is always used now.

### Mutual authentication by public keys (like authorized_keys in ssh)

```sh
$ bo config pubkey
```

prints the public key of this machine (`BO_HOME/id.pub`) and its sha-256 — and the second
key of the machine, for the own crypto of bo (`BO_HOME/id-x25519.pub`, a key of X25519) with
its sha-256. Both are made when there are none.

The second key is for the servers with `tls-impl: self-crypto` (below). It is another pair,
so it has its own fingerprint (the SHA-256 of the 32 bytes of the public key). The file of the
private key is `BO_HOME/id-x25519.key` (32 bytes in base64, for the owner only), the file of
the public key is the block `-----BEGIN BO X25519 PUBLIC KEY-----` — the same block is
printed, and it is what goes to the server. The server keeps its own pair of X25519 in
`server-x25519.key` and `server-x25519.pub` next to `bo-server.yml` (`bo server init` and the
start of the server make them; `server-key-private-x25519` names a private key of your own).

### The own crypto of bo (`tls-impl: self-crypto`)

Besides TLS of OpenSSL the server and the client can talk in the own crypto of bo: the
handshake `Noise_XX_25519_ChaChaPoly_SHA256` of the [Noise protocol](https://noiseprotocol.org)
and then the channel of ChaCha20-Poly1305. No library is needed for it: the primitives are
X25519, ChaCha20 and Poly1305 of [Monocypher](https://monocypher.org) and SHA-256 of bo
(`src/bo/crypto/`). `openssl` stays the default.

- The server: `tls-impl: self-crypto` in `bo-server.yml`; the client: `tls_impl: self-crypto`
  of that server in `config.yml`. The two have to match: the implementations do not understand
  each other, and a client of the other one is told so at once.
- The trust is the same as with TLS: the server lets in the machines whose key lies in its
  `clients` directories — the block `BO X25519 PUBLIC KEY` goes into the same file as the PEM
  key (`bo config pubkey` prints both); the client checks the server by `tls_fingerprint` or
  `known_hosts`, with the fingerprint of the key of X25519 of the server.
- The handshake is made of the primitives of Monocypher on the vectors of the RFCs and of the
  Noise protocol (`test_bo_self_crypto`); it was not looked through by a cryptographer.

The details of the exchange are in [docs/PROTOCOL.md](docs/PROTOCOL.md), section 10.

- **Server**: put the public key of every allowed client as a file into a directory listed
  under `clients` in `bo-server.yml` (by default one — `clients` next to it): one file per
  machine with the PEM block of its key, `#` comments are allowed. Every client has to
  prove one of these keys; no keys at all (the directories are empty or missing) means
  "nobody"; the files are re-read on every connection, and a client whose key is not there
  is refused — the client prints its public key and where to put it.
- **Client**: the trusted servers are in `BO_HOME/known_hosts`, like in ssh. When a server
  is not known yet, the client asks:

  ```text
  The server 192.168.88.252:4319 is not in known_hosts: its public key is sha256 5777ea…
  Trust this server and add its key to known_hosts? [y/N]
  ```

  `y` adds the line `192.168.88.252:4319 <sha-256>` to the file (it is made when there is
  none) and the session goes on. `n`, an empty answer, or no answer at all (a script, cron)
  — the client refuses (code 12). A known server that shows another key is refused without
  a question. A PEM block of a public key in the file trusts that key on any server.

`bo` loads OpenSSL at run time and only in version 3: on Linux it needs `libssl.so.3`
installed; on Windows put `libssl-3-x64.dll` and `libcrypto-3-x64.dll` (or `libssl-3.dll`
and `libcrypto-3.dll`) next to `bo.exe`. OpenSSL 1.1 is not supported. Without the library
the server does not start (exit code 31) and the client does not connect (exit code 12).
A client and a server of different versions do not understand each other: a server of an
earlier version began the connection in the open. The settings of v0.1.x are not supported
any more: an unknown key in `bo-server.yml` or in `config.yml` is a mistake the program names.

## How to use

### Run bo server

1. Install bo on the target virtual machine.
2. Create the settings of the server in a directory of the server:

```sh
$ cd C:\bo-server
$ bo server init
Created C:\bo-server\bo-server.yml
Created an empty C:\bo-server\clients: put a file with the public key
of every machine that may connect there ('bo config pubkey' on a machine prints its key)
Created the keys of the server: C:\bo-server\server.key, C:\bo-server\server.crt, C:\bo-server\server.pub
```

Run in a directory that has `bo-server.yml` already, `bo server init` keeps the file (and
says so, exit code 24) and makes only what is missing — the directory `clients`, the keys
of the server.

```yaml
# bo-server.yml: the settings of 'bo server' and of the windows service

# the port to listen on
port: 4319

# the directories with the public keys of the machines that may connect: one file per
# machine ('bo config pubkey' on a machine prints its key). A relative path is relative
# to the directory of this file. The connection is always TLS with the certificate of the
# machine: a machine whose key is not there is refused. No keys: nobody may connect.
clients:
  - ./clients
  # - D:/bo/keys/team          # as many directories as you like

# The implementation of the secure connection: openssl is TLS of the library of OpenSSL,
# loaded at run time (the default); self-crypto is the own crypto of bo, no library is
# needed for it, and the clients prove a key of X25519. The two do not understand each
# other: a client names the same one in its config (tls_impl).
# tls-impl: openssl

# The keys of the server itself: by default server.key, server.crt and server.pub are made
# in the directory of this file ('bo server init' makes them too). Your own private key
# (the public key is made from it when it is missing; the certificate for TLS is made from
# it too, the same path with .crt):
# server-key-private: D:/bo/keys/server.key
# server-key-public: D:/bo/keys/server.pub

# The keys of the server for the own crypto ('tls-impl: self-crypto'): by default
# server-x25519.key and server-x25519.pub are made in the directory of this file too.
# Your own private key of X25519 (the public key is made from it when it is missing):
# server-key-private-x25519: D:/bo/keys/server-x25519.key
# server-key-public-x25519: D:/bo/keys/server-x25519.pub

# The directories the clients may work in: the target directory of a client has to be one
# of them or inside one of them: only there the files are updated and the remote commands
# run. A relative path is relative to the directory of this file. Without 'allowed-dirs' a
# client may name any directory of this server (the system directories too): better list
# the directories of your projects. An empty list lets nobody work anywhere.
# allowed-dirs:
#   - C:/develop
#   - D:/projects

# What the clients may do besides the synchronization. Without 'rights' everything is
# allowed to every client, except stopping processes: 'bo remote kill-process' needs
# 'remote-kill' in 'rights'. 'default' is for the machines that are not named in 'clients';
# a machine there is named by the file of its key (build-bot is build-bot.pub):
# rights:
#   default:
#     remote-run: true     # 'bo remote run' (also with -b)
#     remote-ps: bo        # none | bo (only what bo started) | all (every process)
#     remote-kill: none    # none | bo (only what bo started) | all ('bo remote kill-process')
#   clients:
#     build-bot:
#       remote-ps: all
```

3. Put the public key of every client machine as a file into `clients` (`bo config pubkey`
   on a machine prints its key), for example `clients\work-laptop.pub`. The keys are read
   on every connection: the server does not have to be restarted.
4. Start the server in this directory:

```sh
$ bo server                           # or from anywhere: bo server --config-dir C:\bo-server
```

The keys of the server (`server.key`, `server.crt`, `server.pub`) are made in this directory
by `bo server init` — and at the first start when they are missing: copy them together with
the directory when the server moves. To use a private key of your own instead, point
`server-key-private` in `bo-server.yml` to it: the certificate for TLS (the same path with
`.crt`) and the public key (`server-key-public`, by default taken from the certificate) are
made from the key when they are missing — and have to belong to it when they exist,
otherwise the server does not start.

The server keeps the cache of its files in `bo-server-cache-files.sqlite` in this directory:
every file of every target directory with its md5, size, the time of the last update and
the machine that sent it. The synchronizations fill it in; the files that are on the disk
in a target directory when the server sees it the first time are read into it once, aside
from the connections. The server does not start without the database (exit code 32).

The directories the clients may work in are listed in `allowed-dirs`: the target directory
of a client has to be one of them or inside one of them — only there the files are updated
and the remote commands run. A relative path is relative to the directory of the settings.
The real paths are compared, so neither `..` nor a symbolic link leads out of them: a file
that a client sends through such a link is not written, and the client gets the reason
(exit code 7). A client whose target directory is not allowed exits with code 13. Without
`allowed-dirs` any directory of the server is allowed — the system directories too — so it
is better to list the directories of the projects. An empty list lets nobody work anywhere.

`allowed-dirs` is about the files. `bo remote run` runs the commands of a client in its
target directory with the rights of the server: what a command does is not restricted.

Without `bo-server.yml` the server does not start. The default settings are the safe ones:
TLS with the certificate of the machine, and nobody may connect until the keys are added.
An open server can not be made any more (see Security).

In a console the server is stopped with Ctrl+C or `kill`: the open connections get up to
5 seconds to finish, then the server exits with the code 0.

### The rights of the clients

Without `rights` in `bo-server.yml` every client may run commands and see every process of
the server — but no process may be stopped: `bo remote kill-process` works only when `rights`
allows it. With `rights` the server refuses what is not allowed: the client shows the reason
and exits with code 15.

```yaml
rights:
  default:              # every machine that is not named in clients
    remote-run: true    # 'bo remote run' (also with -b)
    remote-ps: bo       # none | bo (only what bo started) | all (every process of the server)
    remote-kill: none   # none | bo (only what bo started) | all — 'bo remote kill-process'
  clients:
    build-bot:          # the machine whose key lies in clients/build-bot.pub
      remote-ps: all
    guest:
      remote-run: false
      remote-ps: none
```

A field that is not said for a machine is taken from `default`; a field that is not said in
`default` is: run is allowed, ps shows only the processes bo started, kill is not allowed.
A machine is named by the file of its key without the extension (`work-laptop.pub` is
`work-laptop`); the same key in a file of another name is another machine for the rights.
The rights are read together with the settings: the server has to be restarted after a
change. `remote-run` is for `bo remote run` in the stacks of commands (`bo config command`)
too. The server writes the rights into its log at the start.

### Run bo server as a windows service

On Windows the server can run as a service: it starts with the machine, has no window,
writes its log to a file and is started again by the service manager when it crashes.
Everything is done as administrator, in the directory of the server:

```sh
$ cd C:\bo-server
$ bo server init                     # bo-server.yml, clients/ and the keys of the server
$ bo win-service install --user system --config-dir C:\bo-server
The service 'bo-server' is registered (startup auto)
  Account:  LocalSystem
  Settings: C:\bo-server\bo-server.yml
  Keys:     C:\bo-server\server.key (the certificate: C:\bo-server\server.crt)
  Log:      C:\bo-server\bo-server.log
Start it: bo win-service start --name bo-server   (or: net start bo-server)
$ bo win-service start
$ bo win-service status
$ bo win-service log -n 50
$ bo win-service stop
$ bo win-service uninstall
```

- `--user system|<name>` is mandatory: the account the service runs under.
  - `system` is LocalSystem: the service has no user environment (mapped network drives,
    the user's profile and `BO_HOME` of a user are not there).
  - An account — `.\name`, `DOMAIN\name` (also `name@domain`, or just `name`) — makes the
    service run with the environment and the profile of that user; to register the current
    user give their own account. It has to be a local or a domain account: Windows does not
    let a service run under a Microsoft account. The password of the account is asked for in
    the console when the service is installed (shown as `*`). The account and the password
    are checked before the service is registered, and the account gets the right
    "Log on as a service".
    The service manager keeps the password, `bo` does not; when the password changes,
    register the service again (`uninstall`, then `install`).
- `--config-dir <dir>` is mandatory: the directory with `bo-server.yml`; the settings are
  checked before anything is registered.
- `--name` (default `bo-server`), `--startup auto|manual` (default `auto`).
- The paths in `bo-server.yml` have to be absolute (the working directory of a service is
  `C:\Windows\System32`), and the account of the service has to be able to read the config
  directory — with the keys and the clients directories — and to write its log there.
- Everything the server prints goes to `bo-server.log` in the config directory, every line
  with its time.
- On other systems `bo win-service` answers that it is for windows only (exit code 80).

### Configure project sync on current machine

On host machine init new target for directory:
```
$ cd your-project.git
$ bo config init
Welcome to bo (v0.2.3)!
Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

Server: 192.168.5.30
Target dir: C:\develop\your_project111
Done.
```

The cache of the client — what `bo sync` knows about the files of the project — is the
SQLite base `<BO_HOME>/<md5>.sqlite` (`cache_path` in `config.yml`), one per project and
server. `bo sync` makes it itself: the first synchronization sends the whole project.

Without `cache_path` in `config.yml` the cache gets this place and the path is written into
the config. Is the file not a base, or broken — `bo sync` asks whether to remove it and make
a new one (`y`: the whole project is sent once; without an answer — in a script — it is `no`
and the program stops with error 601).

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
$ bo sync                     # everything that changed
$ bo sync src                 # the files of one directory
$ bo sync src/main.cpp        # one file
$ bo sync .                   # from a subdirectory: the files of it
$ bo sync -f                  # every file, also the ones that did not change
$ bo sync -f src              # the files of the directory, also the unchanged ones
$ bo sync back                # from the server: the files made there (a build) and the ones
                              # changed there — the other way around
$ bo sync back -f src/main.cpp
```

Without a path everything that changed goes to the server. With a path — only the files
under it (the path is relative to the current directory); the other changes stay marked in
the cache and go with the next sync. `-f` is for the files that were changed or lost on the
server: a plain `bo sync` sends only what changed locally. A path
that is not a file or a directory of the project: exit code 14.

`bo sync back` works the other way around: it takes from the server the files that are
missing here and those that differ from the ones on the server — the results of a build,
for example — with the same paths and `-f`. The server compares its cache with its disk
before the answer, so what was made on the server itself is seen — only under the path that
was asked for; the whole target directory when there is no path. Three things it does
not do by default: it does not delete a file that is not on the server any more, it does
not overwrite a file that is changed here and not sent yet (such files are listed as "Not
taken"), and it does not take a file that is the same. `-f` removes the second and the
third limit: the version of the server wins. What was taken is written into the cache of
the client, so the next `bo sync` does not send it back. A path that is neither here nor
on the server: exit code 8.

The rights of a file go to the server with the file — where the server has file modes
(linux): an executable script stays executable, a file for the owner only stays so. A
change of the rights alone (`chmod`) is noticed by the next `bo sync` and sends the file.
`bo sync back` does not bring the rights back: what it takes gets the usual rights of a
new file.

### Run a command on remote machine

```
$ cd your-project.git
$ bo remote run make build
$ bo remote run "ls -la"
$ bo remote run -b make build               # start it and return at once
$ bo remote run -b -o build.log make build  # the output goes to that file on the server
$ bo remote ps                              # the processes started by bo (with -l: their logs)
$ bo remote ps -a                           # every process of the server
```

The exit code of `bo remote run` is the exit code of the remote command.

`-b` (`--background`) starts the command and returns at once — for a long build: the command
goes on when the connection is over and when the server is stopped. Its output goes to a log
on the server: `-o <log>` names the file (a relative path is relative to the directory of the
command; the file is made or emptied), without `-o` the server names it itself in the
directory `logs` next to `bo-server.yml` and prints the path. The exit code of the command is
not reported: it is in nobody's hands, the log shows what the command printed.

`bo remote ps` shows what bo started on the server — the pid, the state (`running` or
`exited`), the time, the machine and the command; `-l` adds the log of every one. The list is
in the memory of the server: a restart empties it, the processes go on. `bo remote ps -a`
shows every process of the server as the system tells them — the right `remote-ps: all` is
needed for it.

### Stop processes on the server

```sh
$ bo remote kill-process 'make build'           # what matches is listed, then the question
$ bo remote kill-process -y 'make build'        # without the question
$ bo remote kill-process --all -y 'gcc'         # every match, not only one
$ bo remote kill-process -9 -y 'ping 8.8.8.8'   # at once: SIGKILL instead of SIGTERM
```

The regular expression is looked for in the command line of the processes, not in their
numbers. What may be stopped is set by the right `remote-kill` of `bo-server.yml`: `bo` — the
processes bo started with `bo remote run -b`, together with everything they started; `all` —
the processes of the whole system, one by one. Without the right the client is refused with
exit code 15.

Nothing is stopped at once: first the server answers with the list of what matches and the
client asks `Kill N process(es)? [y/N]` (`-y` answers yes). Exactly one process has to match;
when several do, the list is shown and nothing is stopped — make the expression more precise
or name `--all`. The server itself is never stopped. By default the processes are asked to
end (SIGTERM) and get two seconds; `-9` is the hard stop. On Windows there are no signals
and no process groups: the process itself is ended at once.

The exit code is 0 when everything is stopped, 1 when nothing matched, the question was
answered with no, or a process goes on (then `-9` is named), 15 when the server refused and
3 for a wrong usage.

When the client runs on the server itself, its own command line contains the expression too
and it gets into the list: anchor it, like `'^sleep 60$'`.

### See what would be synchronized

```
$ cd your-project.git
$ bo diff
What 'bo sync' would do now:
removed:     src/old_file.cpp
modified:    src/main.cpp
        new: src/new_file.cpp
2 file(s) to send (15320 bytes), 1 to delete on the server
```

`bo diff` does not connect to the server: it shows the changes of the local files since the
last sync (`new`, `modified`, `removed`: deleted locally, to be deleted on the server).
The exit code is 0 when there is nothing to do and 1 otherwise.

### What is not synchronized: `bo ignore`

The patterns of what `bo sync` must not touch are kept in `config.yml` — `ignore` of the
directory, the same for all its servers. The syntax is the one of `.gitignore`:

```
$ cd your-project.git
$ bo ignore add build/            # a directory with that name at any level
$ bo ignore add '*.log'           # the files with that extension
$ bo ignore add /local_notes.txt  # one file of the root of the project
$ bo ignore                       # the patterns and what is ignored now (the same as 'bo ignore ls')
$ bo ignore rm build/             # remove a pattern
```

A pattern without a `/` matches the name at any level (`*.log`; `build/` with the `/` at
the end — directories only); with a `/` it matches the path from the root of the project
(`/notes.txt`, `doc/generated`). `!` in front of a pattern includes the files back, a
pattern may have spaces (`bo ignore add "my dir"`). The separator of the paths in the
patterns is `/`, on windows too.

What is ignored is neither sent nor deleted on the server, `bo diff` does not count it,
and `bo sync back` does not take it — a local `build/` is not overwritten by the one on
the server. A file that was synchronized before it got ignored stays on the server until
it is deleted locally and the pattern is gone. `bo sync <path>` of an ignored file or
directory says so and does nothing.

The client sends the patterns to the server with every synchronization (`IGNORE` of the
protocol): the server keeps them with the target directory and does not read what matches
them into its cache of the files, nor offers it to `bo sync back`. A `Win32/` with the
results of a build is not read at all then — not one md5 of it. Several clients of one
directory: the patterns of the last one that connected count.

The list can be edited by hand as well:

```yaml
workdirs:
  "/home/user/your-project.git":
    ignore:
      - "build/"
      - "*.log"
    servers:
      base:
        host: "192.168.5.30"
```

### The files on the server

```
$ cd your-project.git
$ bo remote ls               # the files and the directories of the project on the server
$ bo remote ls -l -R src     # everything inside src, with the sizes
```

In a subdirectory of the project `bo diff` and `bo remote ls` work for that directory only.


## Authors and credits

- **Evgenii Sopov (sea5kg)** — author, maintainer — [github.com/sea5kg](https://github.com/sea5kg)
- **zai (AI assistant, GLM)** — pair programming: binary protocol implementation, client code generator, smoke tests

### Special Thanks

- **https://github.com/kondorbrn**

### Third-party

- [SQLITE](https://www.sqlite.org/download.html) (v3.53.1) - SQLite is in the Public Domain
- [HowardHinnant/date](https://github.com/HowardHinnant/date) (v3.0.4) - Parser for datetime
- [nlohmann/json](https://github.com/nlohmann/json) (v3.12.0) - Reader/Writer for json format
- [monocypher](https://monocypher.org/) (v4.0.3) - Reader/Writer for json format (BSD-2-Clause, or CC-0)

