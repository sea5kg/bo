# Known problems

The known defects. An item is removed once it is fixed (see `AGENTS.md`).

"Section N" is a reference to `docs/PROTOCOL.md`.

## Protocol and server

- [ ] **There is no message framing.** Every message is read with one `recv`
  (`BoClientSocketProtocol::sendParam` / `actionRequest` / `outputRequest` / `sendFile` in
  `bo_client_socket_protocol.cpp`) — the common cause of the two items below. It needs a
  change of the protocol. Section 2.
- [ ] **A file of zero size is a potential race.** The server sends `ACTION_SEND_ME_FILE` and
  `ACCEPTED` one after the other, without a request in between
  (`BoServerSocketHandler::onActionRequest` and `receiveFile` in `bo_server.cpp`). When they
  arrive at the client in one read, the client gets the file name wrong. Not reproduced.
  Sections 5, 9.
- [ ] **A long output line can be cut.** The client keeps reading the answer while the data
  keeps coming (a 2 ms window); when there is a pause inside one line, the rest is lost.
  Section 9.
- [ ] **The scan of a target directory blocks the cache of the files for every connection.**
  `TARGET_DIR` makes the server read the md5 of every file of the directory into the cache in the
  background (`onTargetDir` in `bo_server.cpp`), and `BoServerCacheFiles::refresh` holds the lock
  of the cache while the files are read inside the transaction (`apply_disk_files` in
  `bo_server_database.cpp`): a synchronization of another connection — to any directory — waits
  in `updated`/`deleted` until the whole directory is read. With a big directory that is longer
  than a client waits for its answer. Seen in the conformance test, which named `/tmp` of the
  machine as the target directory: the checks that came right after waited for that.
- [ ] **The private keys are not protected with a password** (`id.key` of the client,
- [ ] **The own crypto of bo (`tls-impl: self-crypto`) was not looked through by a
  cryptographer.** It is the handshake Noise_XX_25519_ChaChaPoly_SHA256 made of the primitives of
  Monocypher and SHA-256 of bo, checked on the vectors of the RFCs and of the Noise protocol
  (`test_bo_self_crypto`). `openssl` stays the default until it is.
  `server.key` of the server — only the rights 0600), like an ssh key without a passphrase.

## C++ (src/)

- [ ] **On real windows the server is verified, the client is not.** The windows branches
  (`bo_socket.cpp`, `bo_process.cpp`, `bo_utils.cpp`, `bo_tls.cpp`, `bo_client_config.cpp`) are built
  with MinGW-w64 GCC 13 and run under Wine 10 (`./pm.py tests wine`): all the tests with the
  windows server, the windows client with the windows server on non-ASCII paths (UTF-8), TLS
  and mTLS, and the own crypto of bo. Verified on real windows (the maintainer, 2026 Dec 03; the service under a
  regular account — 2026 Dec 05): `bo server` in a console and as a service (`bo win-service`,
  the whole cycle; under LocalSystem and under a regular account — `--user system|<name>`),
  TLS and mTLS with a linux client (refused without a key, accepted after the key is added).
  Not verified on real windows: the client `bo` (sync and remote run from a windows machine),
  non-ASCII paths (`Müllerberg, Bergland`), the retries when a file is busy (a file held by another
  program can not be made on linux: the case is not tried under wine), the output of remote
  commands.
- [ ] **The output of remote commands on windows comes in the code page of the console**
  (CP866 or CP1251), not in UTF-8: `cmd.exe` and the programs print the way they print, and
  the server passes the bytes as they are — on a linux client the Cyrillic letters in the
  output of a build read as garbage. The output has to be recoded into UTF-8 on the server
  (by the code page of the console), with a check whether it is UTF-8 already.
- [ ] **The watchdog of a connection thread is verified under Wine only.** Under Wine, in
- [ ] **`bo remote kill-process` on windows sees less and stops less** (`bo_process.cpp`): with
  `remote-kill: all` only the name of the exe is there to match, not the arguments of the
  process; a process is stopped without what it started (there are no process groups on
  windows) and without a request to end (no signals: `TerminateProcess` at once).
- [ ] **The client on the server itself gets into the list of `bo remote kill-process`.** The
  command line of `bo remote kill-process <regexp>` has the expression in it, so it matches
  itself. The list is shown before anything is stopped; an anchored expression
  (`'^sleep 60$'`) avoids it.
  about 2 % of the process starts the first created thread (`std::thread` after `accept`)
  never starts running — the client waits for the handshake up to its timeout. The server
  notices it after 5 s and starts the connection again (the client waits 5 s instead of a
  refusal); verified under Wine: 400 starts, 8 cases, 0 failures. On linux and on real
  windows the threads start at once and the watchdog sleeps; in production the line
  `has not started` must not appear in the log.
- [ ] **The rights of `id.key` are not restricted on windows** (`chmod` is not supported):
  the key is protected by the rights of the directory `%USERPROFILE%` only.
- [ ] **`wsjcpp-yaml` is compiled but not used.** For `config.yml` and the snapshots there is
  an own parser (`bo_yaml.cpp`): `wsjcpp-yaml` does not decode `\uXXXX` in double quotes and
  drops the backslash of an unknown escape sequence.
- [ ] **A file whose time can not be read is skipped silently.** `BoFilesCache::rescan`
  (`bo_client_files_cache.cpp`): when `fileMtime` fails (`stat` — a broken symbolic link, a
  file that disappeared between the listing and the call, a file without the right to read
  its attributes) the file is passed over with `continue`, without a line in the output: it is
  neither in the cache nor sent, and "Changes" is less than "Found all files" with nothing
  said. Seen on a real project (the maintainer, 2026 Dec 09): 18352 files found, 18349
  changes; which 3 files they were is not found out. What is needed: the skipped files are
  named with the reason (or their number in the line with the changes), and how the symbolic
  links have to be treated is decided.
- [ ] **The exit codes above 255 do not reach the shell on linux and macOS.** `fatal()`
  exits with the code as it is (`bo_utils.cpp`), and the status of a process is a byte there:
  601 (the cache of the client) comes as 89, 551 / 557 / 558 (the socket) as 39 / 45 / 46.
  The line `ERROR (<code>)` in the output is the only reliable way; on windows the codes are
  kept.
- [ ] **Small things:** `.clang-format` is empty; the binary is built into the root of the
  repository.

## wsjcpp-yaml (a separate project)

`wsjcpp-yaml` is a project of its own and is maintained separately; only what keeps `bo`
from switching to it is registered here (now `bo` reads and writes YAML with its own parser
`bo_yaml.cpp`). Every item was reproduced on the copy of wsjcpp-yaml 0.1.10 from
`src.wsjcpp/wsjcpp_yaml`; the input files were generated by PyYAML (`yaml.dump`) — these are
exactly the files the client `bo` has to read, because the existing `config.yml` files are
written by it.

- [ ] **The escape sequences in double quotes are not decoded.**
  `WsjcppYamlParsebleLine::removeStringDoubleQuotes` (`wsjcpp_yaml.cpp:1018`) understands
  `\n` and `\r` only, for the rest it drops the backslash. The input
  `a \"quoted\" value, a tab\there, a back\\slash` was read as
  `a "quoted\" value, a tab\thee, a back\\slash` (it must be
  `a "quoted" value, a tab<TAB>here, a back\slash`); the key
  `"sub/\u043F\u0440\u043E\u0431\u0435\u043B.txt"` was read as
  `sub/u041F\u0440\u043E\u0431\u0435\u043B.txt` — beyond repair. It has to be the way the
  YAML specification says: `\\`, `\"`, `\t`, `\n`, `\r`, `\xXX`, `\uXXXX` (PyYAML with
  `allow_unicode=False` writes non-ASCII characters exactly through `\uXXXX`).
- [ ] **The values are not escaped when they are written.** `WsjcppYamlNode::escapingString`
  (`wsjcpp_yaml.cpp:745`) escapes `\n` only. A value with a quote is written as
  `"a "quoted\" value..."` — invalid YAML, PyYAML does not read such a file. `\\`, `"` and the
  control characters have to be escaped.
- [ ] **The explicit syntax of a key is not read:** `? key` / `: value` (`wsjcpp_yaml.cpp:984`,
  "Value of name can be empty only for array-item"). PyYAML writes every key longer than 128
  characters this way — and these are ordinary file paths in the cache snapshot.
- [ ] **A scalar continued on the next line is not read** ("Line has wrong format"). PyYAML
  wraps the values longer than 80 columns.
- [ ] **Single quotes with the doubled `''` are not read** ("Line has wrong format"). PyYAML
  writes strings with apostrophes this way: `'it''''s a ''quoted'' value'`.
