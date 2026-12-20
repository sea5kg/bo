# Backlog

## [v0.2.2]

- Linux static build binaries (like for download and run)
- Prepare switcher for implement binary protocol (for example: PROTO_BIN and then send binary command and receive binary answer).
- Add optional bo-config.yml to root of repository (need design of 'bo config init .').
- Add new command to client 'bo remote diff' (to be done another way)
- The local commands of the stacks ('local: ...' of 'bo config command') start through
  `std::system` (src/main.cpp) — a narrow call: on windows a command with non-ASCII letters
  works only thanks to the manifest of bo.exe. Start them the way the remote commands are
  started (CreateProcessW) — then the manifest is not needed and goes away together with
  windres: src/bo-win.manifest, src/bo-win.rc, the step in libpm/command_build.py and the
  text in README.md
- Added subcommand license/about and etc
- Add new optimization if hash match send to check ok.
- The patterns of 'bo ignore' in the repository of the project too — optional: a file
  `.bo-ignore` in its root, the way `.gitignore` works (the patterns travel with the
  project). It is used only when it is named in `config.yml` (`ignore_file`); without the key
  nothing changes. Its patterns work together with `ignore` of the config
- Redesign from bo_yaml to wsjcpp-yaml (need fix)
- `bo remote run -b App` and after `bo remote run kill-process App` - kill process not working

## The own crypto of bo (tls-impl: self-crypto): the steps

`tls-impl` of the server and `tls_impl` of the client choose `openssl` (the default —
everything as before) or `self-crypto`, the own crypto of bo. The two do not understand each
other: a client and a server are switched together. What is left:

1. ~~The primitives: Monocypher 4.0.3 (X25519, ChaCha20-Poly1305) vendored like sqlite3 and
   md5; own SHA-256, HMAC and HKDF; the randomness of the system. Unit tests on the vectors
   of the RFCs~~ (done: `src/bo/crypto/`, `src/third_party/monocypher/`; the test is
   `test_bo_self_crypto`, 55 checks without the server)
2. ~~The handshake Noise_XX_25519_ChaChaPoly_SHA256, the transport and the frames: both sides
   come to the same keys; a foreign key, a changed or a repeated message is a refusal; the
   check against the official vectors of Noise~~ (done: on the official vectors of noise-c
   and Cacophony)
3. ~~The keys and the files for self-crypto: raw keys of 32 bytes, `bo config pubkey`,
   `server-key-private` / `server-key-public`, the fingerprints~~ (done: the keys of X25519
   are `id-x25519.key` / `id-x25519.pub` of the client and `server-x25519.key` /
   `server-x25519.pub` of the server, or the files of `server-key-private-x25519` /
   `server-key-public-x25519`; `src/bo/crypto/bo_keys.{h,cpp}`)
4. ~~The integration: self-crypto behind `Tls`, `TlsContext` and `Socket::startTls`; the
   server and the client follow `tls-impl` / `tls_impl`; the keys in `clients`, the pinning
   and known_hosts work as with openssl~~ (done: `TlsSession` is the interface, `Tls` and
   `SelfCryptoSession` (`src/bo/bo_self_crypto.{h,cpp}`) are the two behind it; the python
   scenarios of `libpm/tests/test_scenario_self_crypto.py` run it on both sides)
5. ~~The tests on the new handshake (the raw client of test_bo_protocol, test_bo_tls, the
   scenarios) and the switch of the whole suite: `BO_TEST_TLS_IMPL` and the parameter
   `tls_impl` of a python scenario~~ (done: `BO_TEST_TLS_IMPL=self-crypto` runs ctest and the
   python tests over the own crypto of bo, with the same counts; the parameter `tls_impl` of
   a scenario and the variable are honoured by `libpm/utils_bo_scenario.py`;
   `./pm.py tests` runs both variants under Wine too)

When the steps are done, the items of v0.3.0 about the own mTLS and about removing OpenSSL
are taken up.

## [v0.3.0]

- Redesign protocol to binary.
- A lightweight implementation of mTLS of our own, a simple one: own stream cryptography and
  own keys, where following the standard formats (of the keys and of the rest) is optional —
  so that it is harder for an outsider to look into the protocol
- Remove OpenSSL when the own crypto (`tls-impl: self-crypto` of the server, `tls_impl` of
  the client) is made and checked: the library loaded at run time, the TLS libraries in the
  windows and macos archives, and `openssl` as the default of the setting
- The caches in the SQLite bases are written a row at a time: every file a client sends costs
  the server a commit of the cache of the files, and every change of a file costs the client a
  commit of its cache. A commit makes the disk flush it twice (about 6 ms on a virtual disk:
  a synchronization of 3000 files is about 18 seconds of pure waiting). Keep the updates of one
  synchronization and give them to the base in one transaction — the way `apply_disk_files`
  does it for the scan of the disk

## [v0.4.0]

- Look into `bo remote run` and `bo remote run -b` on windows when the server runs as a
  service (session 0, without a gui): a program with a window can not be started for the
  user from there now — find the way, or say for certain that there is none; what the
  command gets from the account of the service (PATH, network drives) and the code page of
  its output; `run -b` as a service is not verified on a real windows yet
- Add some backup mechanism (simple versions see like in restic or borgbackup).
- Add optional web interface on server (?).
- Add multiuser workarounds (need verify some scenarios)
- Improve in command line "|" ">" "&&" - need parser of command line
- Added keeping running processes between restarts (or just statistics for bo remote run ps)

## Next Releases

- Prepare for ppa (?)
- Docker image (?)
- prepare linux binaries zip
- Upload to several threads
- Add new commands ls, rm, sync
- Redesign work with database on https://github.com/sea5kg/sea5kg-sqlite3-wrapper
- The waits of the server, candidates to make shorter or configurable: the timeout of the TLS
  handshake (10 seconds — a client that speaks in the open holds a connection that long), the
  stop on SIGTERM with an idle connection (about 5 seconds before the server closes it), and the
  pauses between the attempts to move a busy file into place (7.5 seconds in total)


## Planned Features (auto-sync - testcase images + version control on server side git+lfs)

### 1. Server-side Hooks (`bo-server.yml`)
Run commands on the server after sync (e.g., `git commit` + `git lfs` and `git push`).
- **Config:**
  - `post-sync-immediately`: runs synchronously before sending response to client (fast actions like `git commit`).
  - `post-sync`: runs asynchronously in a background queue (long actions like `git push`).
- **Environment variables passed to hooks:**
  - `BO_CLIENT_NAME` — client's public key filename (for `--author`).
  - `BO_TARGET_DIR` — target directory path.
  - `BO_CHANGES_FILE` — path to temp file with the list of changed/deleted files.
- **Queue (`hooks_queue` in `bo-server-cache-files.sqlite`):**
  - Persistent queue to survive server restarts.
  - Deduplicate pending `post-sync` tasks for the same `target_dir` (collapse multiple pushes into one).

### 2. Multi-Client Support & Locking
- **Directory locking:** Lock `target_dir` during sync and hooks (RAII). Check path prefixes (`weakly_canonical`) so `/project` blocks `/project/sub`, while unrelated dirs sync in parallel.
- **Conflict protection:** Client sends `base_md5` (last synced hash). If server's current `md5` differs, reject overwrite or save as `file (conflict).ext`.

### 3. Client Auto-Sync Service
- **CLI:** `bo win-client-service install|uninstall|start|stop|status|log` (run under a specific user account to keep `BO_HOME` and user paths accessible).
- **Watcher:** Monitor `workdirs` (`ReadDirectoryChangesW` on Windows, `inotify` on Linux) with a 1.5–2s debounce timer to avoid file lock errors while saving. Periodically pull remote changes (`sync back`).

### 4. Windows Explorer Integration
- C++ COM DLL (`IShellIconOverlayIdentifier`) to show sync status icons on files/folders by reading `<BO_HOME>/<md5>.sqlite` in read-only mode.
