# Backlog


## [v0.2.1]

- Add new command to client 'bo remote diff' (the local files against the server by md5)
- Add new client command 'bo remote run'
- Add new client command 'bo remote ps' - look all or only running via bo (server config).
- Add new client command 'bo remote kill-process <regexp>' (discuss and server config)
- Add optional bo-config.yml to root of repository (need design of 'bo config init .').
- Add new optimization if hash match send to check ok.
- Fix 'bo sycn back' only which files not ignored.

## [v0.2.2]

- Linux static build binaries (like for download and run)
- Add optional bo-config.yml to root of repository (need design of 'bo config init .').
- Add new command to client 'bo remote diff' (to be done another way)
- split unit-tests and smoke-tests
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

## [v0.3.0]

- Redesign protocol to binary.
- A lightweight implementation of mTLS of our own, a simple one: own stream cryptography and
  own keys, where following the standard formats (of the keys and of the rest) is optional —
  so that it is harder for an outsider to look into the protocol

## Next Releases

- Prepare for ppa
- prepare linux binaries zip
- Redesign from bo_yaml to wsjcpp-yaml (need fix)
- Upload to several threads
- Add new commands ls, rm, sync
- Redesign work with database on https://github.com/sea5kg/sea5kg-sqlite3-wrapper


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
