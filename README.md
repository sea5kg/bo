# bo

IN-PROGRESS

Utility for sync files (like rsync) and run build on remote server (or Virtual Machine in local network)

```
$ bo help
Welcome to bo (v0.2.0)!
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
    'bo server' - start server (the settings are read from bo-server.yml in the current directory)
    'bo server --config-dir <dir>' - the directory with bo-server.yml
    'bo server init [--config-dir <dir>]' - create the default bo-server.yml and auth_keys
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
run them yourself, see [docs/TESTS.md](docs/TESTS.md).

The build was verified with MinGW-w64 GCC 13 and run under Wine 10, see `misc/PROBLEMS.md`.

## Tests

The tests are written in C++ (`src/tests/`); `./build_simple.sh` runs them all through ctest.
How to run one test, point the tests to another binary and check the windows build under
Wine — see [docs/TESTS.md](docs/TESTS.md).

## Security

The connection between the client and the server is always TLS, from its first byte: nothing
travels in the open, not even the version of the server. And the server accepts a machine
only when it shows the certificate of one of the keys of its keys file — so both sides always
know who they talk to. Without the TLS library neither the server nor the client starts.

Every machine gets an identity on the first use (`BO_HOME/id.key`, `id.crt`, `id.pub`): the
server logs the SHA-256 fingerprint of its certificate at start, the client prints it after
every connection. To pin the server, put the fingerprint into `config.yml` (or use
`known_hosts` below):

```yaml
servers:
  base:
    host: 192.168.5.30
    tls_fingerprint: bd0e32746a5849130d9b3f4b74d25ecb19bdbf5e4e4c34b362031ccf27d8bf4b
```

The server takes its settings from `bo-server.yml` in its directory (`bo server init`
creates the default one, see "Run bo server" below):

| Key | Meaning |
|---|---|
| `port` | the port to listen on |
| `clients` | the file with the public keys of the machines that may connect, see below |

`require_tls` of the settings before v0.2.0 is ignored (the server warns about it): TLS is
always used now.

### Mutual authentication by public keys (like authorized_keys in ssh)

```sh
$ bo config pubkey
```

prints the public key of this machine (`BO_HOME/id.pub`) and its sha-256.

- **Server**: put the public keys of the allowed clients into the keys file of the server
  (`clients` in `bo-server.yml`, by default `auth_keys` next to it; one PEM block per key,
  `#` comments are allowed). Every client has to prove one of these keys; an empty or a
  missing file means "nobody"; the file is re-read on every connection, and a client whose
  key is not there is refused — the client prints its public key and where to add it.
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
`tls: off` in the client config is ignored with a warning. A client and a server of different
versions do not understand each other: before v0.2.0 the connection began in the open.

## How to use

### Run bo server

1. Install bo on the target virtual machine.
2. Create the settings of the server in a directory of the server:

```sh
$ cd C:\bo-server
$ bo server init
Created C:\bo-server\bo-server.yml
Created an empty C:\bo-server\auth_keys: add the public keys of the machines that may
connect ('bo config pubkey' on a machine prints its key)
```

```yaml
# bo-server.yml: the settings of 'bo server' and of the windows service

# the port to listen on
port: 4319

# the file with the public keys of the machines that may connect. A relative path is
# relative to the directory of this file. The connection is always TLS with the
# certificate of the machine: a machine whose key is not in this file is refused.
# An empty file: nobody may connect.
clients: ./auth_keys
```

3. Add the public keys of the client machines to `auth_keys` (`bo config pubkey` on them
   prints a key).
4. Start the server in this directory:

```sh
$ bo server                           # or from anywhere: bo server --config-dir C:\bo-server
```

Without `bo-server.yml` the server does not start. The default settings are the safe ones:
TLS with the certificate of the machine, and nobody may connect until the keys are added.
An open server can not be made any more (see Security).

In a console the server is stopped with Ctrl+C or `kill`: the open connections get up to
5 seconds to finish, then the server exits with the code 0.

### Run bo server as a windows service

On Windows the server can run as a service: it starts with the machine, has no window,
writes its log to a file and is started again by the service manager when it crashes.
Everything is done as administrator, in the directory of the server:

```sh
$ cd C:\bo-server
$ bo server init                     # bo-server.yml and an empty auth_keys
$ bo win-service install --config-dir C:\bo-server
The service 'bo-server' is registered (startup auto)
  Settings: C:\bo-server\bo-server.yml
  Identity: C:\Users\me\.bo-by-sea5kg
  Log:      C:\bo-server\bo-server.log
Start it: bo win-service start --name bo-server   (or: net start bo-server)
$ bo win-service start
$ bo win-service status
$ bo win-service log -n 50
$ bo win-service stop
$ bo win-service uninstall
```

- `--config-dir <dir>` is mandatory: the directory with `bo-server.yml`; the settings are
  checked before anything is registered.
- `--name` (default `bo-server`), `--startup auto|manual` (default `auto`), `--bo-home <dir>`:
  BO_HOME of the service, where its identity (`id.key`, `id.crt`) lives — by default BO_HOME of
  the user that installs the service, so the service has the same key as `bo server` started by
  hand on this machine.
- The service runs as LocalSystem: the paths in `bo-server.yml` have to be absolute (the
  working directory of a service is `C:\Windows\System32`) and the identity directory has to be
  readable by SYSTEM.
- Everything the server prints goes to `bo-server.log` in the config directory, every line
  with its time.
- On other systems `bo win-service` answers that it is for windows only (exit code 80).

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
