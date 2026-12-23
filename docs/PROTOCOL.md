# The bo protocol

Specification of the network exchange between the client `bo` and the server `bo server`
(version v0.2.3).

The protocol is not versioned; this document describes it as implemented in C++ (`src/`).
All message sequences were captured from real "client ↔ server" sessions through a TCP proxy.

Conformance is checked by the test `test_bo_protocol` (`src/tests/`, a raw socket, no client
code involved): `tmp/release/tests/test_bo_protocol` after the build, or
`BO_TEST_SERVER="wine ./bo.exe" tmp/release/tests/test_bo_protocol` for the windows binary.

## 1. Overview

| Parameter | Value |
|---|---|
| Transport | TCP, IPv4 |
| Port | `4319`, all interfaces are listened on |
| Session | one TCP connection — one task: a file synchronization **or** one remote command **or** one list of the files |
| Closing the connection | initiated by the client; the server closes it by itself only on an error |
| Timeouts | client: 60 s during synchronization, none for a command; server: 600 s of connection inactivity |
| Authentication and encryption | always: the connection is TLS from its first byte and the client has to show the certificate of its key — section 10 |

The server handles every connection in its own thread. Everything the client has sent
during a session — `TARGET_DIR`, `SUB_DIR`, the receive settings, the cache snapshot — is
kept inside that connection only and does not survive the session.

The exchange follows a strict request–response scheme: a side sends one message and waits
for the answer. The only data that is not a text line is the content of files (section 5).

## 2. Framing

Everything below travels inside TLS (section 10): the connection starts with the TLS
handshake, the first message is the welcome message of the server.

A **command** (client → server) is one line in UTF-8 terminated by `\n`:

```
<NAME> <value>\n
```

- `NAME` is a sequence of `\w` characters: letters, digits, `_`.
- `<value>` is everything else up to the end of the line, surrounding whitespace is dropped.
  It may be absent: then the command is just `NAME\n`.
- The server reads the command up to `\n` with an internal buffer, the limit is **1 MB**.
  A longer command gets the answer `FAILED` and the connection is closed.

An **answer** (server → client) is a line in UTF-8 without a trailing `\n`. The `\n`
character occurs only inside the content: in the welcome message, in the headers and in
the lines of a command's output.

**Message boundaries.** The protocol has no field lengths, end-of-message terminators or
escaping. The boundary of a message is what a single `recv` returns: both sides rely on
one message arriving in one read. This holds thanks to the strict request–response scheme —
neither side sends two messages in a row without waiting for the answer. The exceptions are
described where they occur: sections 4.3, 5 and 8.

The client reads an answer in one call: up to 1024 bytes for commands and actions, up to
1 MB for the output of a command. An answer longer than 8192 bytes arrives in several parts
(TLS records or TCP segments), so the client keeps reading while the data keeps coming
(a 2 ms window): the server never sends the next message without a request.

## 3. Messages

`C` is the client, `S` is the server.

| Direction | Message | Meaning |
|---|---|---|
| S→C | `Welcome to bo server (v0.2.3)\nTARGET_DIR?` | the welcome message, the first message after the TLS handshake (only when the key of the client is in the keys of the server — section 10); a trailing space at the end |
| C→S | `TARGET_DIR <path>\n` | the root on the server where the files are copied; it has to be inside one of `allowed-dirs` of the settings (section 10) |
| C→S | `CACHE_MD5 <md5>\n` | md5 of the cache snapshot |
| C→S | `CACHE_SIZE <n>\n` | the size of the cache snapshot in bytes |
| C→S | `SEND_BUFFER_SIZE <n>\n` | the maximum size of a portion when receiving files, at least 1 |
| C→S | `CACHE_SEND 1\n` | followed by `CACHE_SIZE` bytes of the cache snapshot |
| C→S | `ACTION_REQUEST\n` | a request for the next action |
| C→S | `SUB_DIR <path>\n` | a subdirectory of `TARGET_DIR` where the command is executed; without a value or not sent — `TARGET_DIR` itself |
| C→S | `IGNORE <json>\n` | the patterns of `bo ignore` of the client for `TARGET_DIR`: a JSON array of strings. The server keeps them with the directory — section 4.5 |
| C→S | `RUN_COMMAND <json>\n` | a JSON array of strings: the command and its arguments |
| C→S | `OUTPUT_REQUEST\n` | a request for the next portion of the output |
| C→S | `NOWAIT_OUTPUT <path>\n` | the file the output of `RUN_COMMAND_NOWAIT` goes to — section 6; without it the server names the file itself |
| C→S | `RUN_COMMAND_NOWAIT <json>\n` | the command to start in the background: the same array as for `RUN_COMMAND` — section 6 |
| C→S | `LIST_PROCESSES <scope>\n` | the processes of the server: `bo` (the ones bo started), `bo-long` (with their logs) or `all` (of the whole system); without a value — `bo` — section 6 |
| C→S | `PROCESS_REQUEST\n` | a request for the next line of the list of the processes |
| C→S | `KILL_PROCESS <regexp>\n` | the processes whose command line matches the regular expression are listed, nothing is stopped yet; the server wants exactly one match (`KILL_PROCESSES`: every match) — section 6 |
| C→S | `KILL_APPLY\n` or `KILL_APPLY hard\n` | stop what `KILL_PROCESS` listed in this connection (`hard`: SIGKILL instead of SIGTERM) — section 6 |
| C→S | `LIST_FILES <path>` | the files and the directories of the directory of `TARGET_DIR`, without md5 — section 7 |
| C→S | `LIST_FILES_MD5 <path>` | the same with the md5 of every file — section 7 |
| C→S | `LIST_CACHED_FILES <path>` | the files the server knows in the cache of its files, with their md5 — section 7 |
| C→S | `GET_FILE <path>\n` | the client takes the file from the server — section 7 |
| C→S | `FILE_REQUEST\n` | a request for the next entry of the list |
| S→C | `FILE <size> <md5> <path>` | one file of the list: its size, its md5 or `-`, its path relative to the listed directory |
| S→C | `DIR <path>` | one directory of the list |
| S→C | `FILES_COMPLETED` | the list is over |
| S→C | `ACCEPTED <size> <md5>\n` | (`GET_FILE`) the header of the file that follows at once; the only answer that ends with a newline |
| S→C | `SKIPPED <reason>\n` | (`GET_FILE`) the file can not be sent; the session goes on |
| S→C | `ACCEPTED` or `ACCEPTED <echo>` | an acknowledgement |
| S→C | `ACTION_SEND_ME_FILE <path>` | the server is waiting for the file |
| S→C | `ACTION_DELETED <path>` | the file is deleted on the server |
| S→C | `ACTIONS_COMPLETED` | no more actions |
| S→C | `WRONG_MD5` | the md5 of the received bytes does not match the expected one |
| S→C | `SKIPPED <reason>` | the file could not be written on the server: its directory or the temporary file could not be created, or the file could not be moved into place (tried again while the target is busy, section 5); the file is skipped, the session goes on |
| S→C | `FAILED` | an error on the server, the connection is closed |
| S→C | `OUTPUT <text>` | a header or a line of the command output |
| S→C | `OUTPUT_FINISHED <code>` | the command has finished with the exit code |
| S→C | `OUTPUT_FAILED <text>` | the command could not be started |
| S→C | `ACCEPTED <pid> <path>` | (`RUN_COMMAND_NOWAIT`) the command is started: the number of its process and the file of its output |
| S→C | `FAILED <reason>` | (`RUN_COMMAND_NOWAIT`) the command could not be started in the background; (`LIST_PROCESSES`) the processes could not be listed; (`KILL_PROCESS`) the expression is not a regular expression, nothing matches it, or more than one process does |
| S→C | `PROCESS <line>` | one line of the list of the processes, ready to print — the answer to `PROCESS_REQUEST` |
| S→C | `PROCESSES_COMPLETED` | the list of the processes is over |
| S→C | `ACCEPTED KILL <n>` | (`KILL_PROCESS`) how many processes match; the list follows on `PROCESS_REQUEST` |
| S→C | `KILL_READY` | the list is over: `KILL_APPLY` may come |
| S→C | `KILLED <n> <m> <way>` | (`KILL_APPLY`) `n` processes are stopped, `m` go on; `way` is how they were stopped: SIGTERM, SIGKILL or TerminateProcess |
| S→C | `FAILED <what> by the rights of the server` | the client has not the right for the command (`rights` of the settings) — section 6 |
| S→C | `\n '<name>' unknown command\n\n` | an unknown command, the connection is closed |

The echo in `ACCEPTED` is informational: the client checks only the first 8 bytes of the answer.

| Command | Echo |
|---|---|
| `TARGET_DIR`, `SUB_DIR`, `CACHE_MD5`, `CACHE_SIZE`, `SEND_BUFFER_SIZE`, `NOWAIT_OUTPUT` | the received value |
| `IGNORE` | the number of the patterns |
| `CACHE_SEND` | none |
| `RUN_COMMAND` | the parsed array in Python notation, cut to 200 characters: `ACCEPTED ['echo hello']` |
| `LIST_PROCESSES` | the scope, `bo` when it was not given |
| `KILL_PROCESS`, `KILL_PROCESSES` | `KILL <how many processes match>` |
| `LIST_FILES`, `LIST_FILES_MD5`, `LIST_CACHED_FILES` | the received value |

The version in the welcome message is informational: the client checks only the beginning
of the line `Welcome to bo server` and logs a warning when it differs.

The server does not check the order of commands.
Access to a value that has not been sent yet is answered with `FAILED` and the connection
is closed (section 8).

## 4. Synchronization session

The client transfers the changed files of the project directory to the server and deletes
on the server the files that were deleted in the project. Implementation:
`BoClientSocketHandler::runSync` (`src/bo/client/bo_client.cpp`) on the client, `BoServerSocketHandler`
(`src/bo/bo_server.cpp`) on the server.

### 4.1 Order of the exchange

```
S->C  Welcome to bo server (v0.2.3)\nTARGET_DIR?
C->S  TARGET_DIR <path>\n
S->C  ACCEPTED <path>
C->S  IGNORE <json>\n                the patterns of 'bo ignore' of the client — section 4.5
S->C  ACCEPTED <n>
C->S  CACHE_MD5 <md5>\n
S->C  ACCEPTED <md5>
C->S  CACHE_SIZE <n>\n
S->C  ACCEPTED <n>
C->S  SEND_BUFFER_SIZE <n>\n
S->C  ACCEPTED <n>
C->S  CACHE_SEND 1\n
S->C  ACCEPTED
C->S  <n bytes — the cache snapshot>
S->C  ACCEPTED

   for every entry of the snapshot:
C->S  ACTION_REQUEST\n
S->C  ACTION_DELETED <path>          entry required_sync: DELETE
   or
S->C  ACTION_SEND_ME_FILE <path>     entry required_sync: UPDATE
C->S  <size bytes — the file content>
S->C  ACCEPTED  or  WRONG_MD5

C->S  ACTION_REQUEST\n
S->C  ACTIONS_COMPLETED
```

1. The server sends the welcome message right after connecting. The client reads it first —
   otherwise it would be read instead of the `ACCEPTED` answer.
2. `TARGET_DIR` is the directory on the server where the file tree of the project is copied.
   The paths in the cache snapshot are relative to it. `IGNORE` goes right after it (section 4.5).
3. The cache snapshot is transferred as a file of `CACHE_SIZE` bytes (section 5); the server
   receives it into a temporary file and deletes it after parsing. The `ACCEPTED` answer
   confirms the reception of the bytes only.
4. Every `ACTION_REQUEST` gets exactly one answer — the action for the next entry of the
   snapshot. When the entries are exhausted, the answer is `ACTIONS_COMPLETED`.
5. Having received `ACTIONS_COMPLETED`, the client closes the connection. If the server
   closes the connection earlier, the client exits `bo sync` with an error.

### 4.2 The cache snapshot

A YAML document — a mapping "relative path → entry". Only the files that have to be
transferred or deleted are included. An example of a real snapshot:

```yaml
hello.txt:
  last_modify: 1796055481.3642232
  last_modify_formatted: Mon Nov 30 16:18:01 2026
  md5: 58ca74460a36e0cdfe3ff75305b1e5ab
  required_sync: UPDATE
  size: 15
  version: 6
new.txt:
  last_modify: 1796055366.2626271
  last_modify_formatted: Mon Nov 30 16:16:06 2026
  md5: 68be89147b787be33b6edd740b97d74d
  required_sync: DELETE
  size: 10
  version: 2
```

| Field | Type | Meaning |
|---|---|---|
| key | string | the path to the file relative to the root of the project directory, `/` as the separator on any OS |
| `required_sync` | `UPDATE` or `DELETE` | the action on the server: receive the file or delete it |
| `md5` | string | md5 of the file content, 32 hex characters. Required for `UPDATE` |
| `size` | integer | the size of the file in bytes; this many bytes the client sends after `ACTION_SEND_ME_FILE`. Required for `UPDATE` |
| `last_modify` | float | the modification time of the file on the client (Unix time). Not used by the server |
| `last_modify_formatted` | string | the same time as text. Not used by the server |
| `version` | integer | the counter of changes of the entry in the client's cache. Not used by the server |
| `mode` | integer | the rights of the file: the permission bits as a decimal number (493 is 0755). Optional. For `UPDATE`: the server sets these rights where file modes exist (linux); without the field the rights of the existing file are kept and a new file gets `0644`. A client on a system without file modes (windows) does not send it |

- The snapshot is generated with `yaml.dump(..., indent=2)`: the keys are sorted, non-ASCII
  characters are escaped — `"sub/\u043F\u0440\u043E\u0431\u0435\u043B.txt"`.
- Nothing to transfer — the snapshot is empty: `{}\n`, that is `CACHE_SIZE` is 3.
- The files under the patterns of `bo ignore` are never in the snapshot: they are neither
  sent nor deleted (the server does not know about the patterns).
- The entries are processed in the order they appear in the document, so `UPDATE` and `DELETE`
  alternate in the order of the paths.
- Only `required_sync: UPDATE` and `DELETE` are allowed; for `UPDATE` the fields `md5` and
  `size` are mandatory, and `mode` — when it is there — has to be a number from 0 to 511.
  A snapshot that is not a mapping of such entries gets the answer `FAILED` and the
  connection is closed (section 8).
- The path in the key must be relative and must not contain `..`: otherwise on the first
  `ACTION_REQUEST` the server answers `FAILED` and closes the connection.

### 4.3 Actions

**Entry `required_sync: DELETE`**

```
C->S  ACTION_REQUEST\n
S->C  ACTION_DELETED <path>
```

The server deletes the file `<TARGET_DIR>/<path>` if it exists. The answer is the same
whether the file was deleted or did not exist. Then the server removes the directories that
became empty up the path; `TARGET_DIR` itself is not removed.

**Entry `required_sync: UPDATE`**

```
C->S  ACTION_REQUEST\n
S->C  ACTION_SEND_ME_FILE <path>
C->S  <size bytes — the file content>
S->C  ACCEPTED  or  WRONG_MD5  or  SKIPPED <reason>
```

The server creates the missing directories, receives the file (section 5) and compares the
md5 with the `md5` field of the entry. After `ACCEPTED` the client marks the entry as
synchronized and sends the next `ACTION_REQUEST`. On `WRONG_MD5` the server closes the
connection without sending `ACTIONS_COMPLETED`. On `SKIPPED <reason>` the file on the server
is not changed, the entry stays `UPDATE` in the cache of the client, the client prints the
reason and goes on with the next `ACTION_REQUEST` — the file will be sent again by the next
`bo sync`, which exits with code 7 when at least one file was skipped.

The server remembers the file in the cache of its files (`bo-server-cache-files.sqlite` next to
its settings, see README.md) before it answers `ACCEPTED` — having got `ACCEPTED`, the client
knows that the file is known to the server. A file deleted by an entry `DELETE` is forgotten
from the cache.

### 4.4 Example of a session

The second synchronization session: one file is deleted, two are changed or added. The
messages are shown as they travel inside TLS (the handshake is not shown).

```
S->C  Welcome to bo server (v0.2.3)\nTARGET_DIR?
C->S  TARGET_DIR /tmp/opencode/doc/target\n
S->C  ACCEPTED /tmp/opencode/doc/target
C->S  CACHE_MD5 80a863ad3bcc0cabefcf8a89d96b5b18\n
S->C  ACCEPTED 80a863ad3bcc0cabefcf8a89d96b5b18
C->S  CACHE_SIZE 736\n
S->C  ACCEPTED 736
C->S  SEND_BUFFER_SIZE 512\n
S->C  ACCEPTED 512
C->S  CACHE_SEND 1\n
S->C  ACCEPTED
C->S  <736 bytes — the cache snapshot>
S->C  ACCEPTED
C->S  ACTION_REQUEST\n
S->C  ACTION_DELETED empty.txt
C->S  ACTION_REQUEST\n
S->C  ACTION_SEND_ME_FILE hello.txt
C->S  <15 bytes — the file content>
S->C  ACCEPTED
C->S  ACTION_REQUEST\n
S->C  ACTION_SEND_ME_FILE new.txt
C->S  <10 bytes — the file content>
S->C  ACCEPTED
C->S  ACTION_REQUEST\n
S->C  ACTION_DELETED sub/deep/deep.txt
C->S  ACTION_REQUEST\n
S->C  ACTIONS_COMPLETED
```

### 4.5 The patterns of the client

What the client does not synchronize (`bo ignore`, README) is not the business of the server
either: the client sends its patterns with every synchronization, right after `TARGET_DIR`.
Implementation: `BoClientSocketHandler::runSync` and `runPullBack` on the client,
`BoServerSocketHandler::onIgnore` and `BoServerCacheFiles::setIgnorePatterns` on the server.

```
C->S  IGNORE ["tmp/","Win32/"]\n
S->C  ACCEPTED 2
```

- The value is a JSON array of strings, the patterns in the order of the client; `[]` — the
  client has none (what was kept for the directory is cleared).
- The server keeps the patterns with the target directory in its cache of the files (the
  table `targets`) and applies them there with the same matcher as the client: what matches
  them on the disk of the server is not read into the cache (the md5 of thousands of files
  of a build is not computed) and is not answered by `LIST_CACHED_FILES`. The rows of the
  files that match new patterns are forgotten — the files themselves on the disk stay.
- `bo sync` does not send the files of the patterns anyway: the server learns the patterns
  before them, so a file that is under them is never asked for.
- Several clients of one target directory: the patterns of the last one that connected
  count. The patterns survive a restart of the server (they are in the database); a client
  of a version without `IGNORE` leaves them as they are.
- Without `TARGET_DIR` before, or not a JSON array of strings: `FAILED`, the connection is
  closed. A server that does not know the command answers `'IGNORE' unknown command` — the
  client stops and says that the server has to be updated.

## 5. File transfer

This is how the cache snapshot and the project files are transferred — always from the
client to the server.

```
C->S  exactly <size> bytes
S->C  ACCEPTED  or  WRONG_MD5  or  SKIPPED <reason>
```

- The size is known in advance: `CACHE_SIZE` for the snapshot, the `size` field of the entry
  for a file. There is no header, no terminator and no acknowledgements of portions.
- The client sends the data in portions of 512 bytes — the `SEND_BUFFER_SIZE` value it
  reports to the server.
- The server receives the data in portions not larger than `SEND_BUFFER_SIZE` until it has
  collected `<size>` bytes.
- The data is written to a temporary file `.bo-*.tmp` next to the destination. When the md5
  matches, the temporary file is moved to the place of the target one; the mode of an
  existing file is kept, a new file gets `0644`. When it does not match — the temporary
  file is deleted, the target file stays as it was.
- Moving the temporary file into place is tried again while the target file is busy: up to 5
  times, with pauses of 0.5, 1, 2 and 4 seconds between the attempts — on Windows the target is
  often locked for a moment by an antivirus, an indexer or an editor. What waiting can not mend
  is said at once: a directory in the place of the file, a read-only file, a directory without
  the right to write. When the move fails, the server deletes the temporary file and answers
  `SKIPPED <reason>` with the text of the system error; the target file stays as it was. For a
  project file the session goes on (section 4.3); for the cache snapshot such an answer is
  followed by closing the connection. The client moves a file taken by `sync back` into place
  the same way.
- When the directory of the file can not be created, or the temporary file can not be created
  or opened, the server answers `SKIPPED <reason>` as well: it reads the `<size>` bytes that
  the client is sending anyway and discards them, so that the answer comes at the same point
  of the session as `ACCEPTED`.
- The md5 is calculated over the written bytes and compared with the expected one —
  `CACHE_MD5` for the snapshot, the `md5` field of the entry for a file.
- A file of zero size: the client does not send a single byte, the server answers at once.
  `ACTION_SEND_ME_FILE` and the `ACCEPTED` that follows it go one after another, without a
  request in between, and may arrive at the client in one read.
- If the connection breaks before all the bytes are received, the server stops receiving
  and answers `WRONG_MD5`.

## 6. Remote command session

The client runs a command on the server in the synchronized directory and prints its output.
Implementation: `BoClientSocketHandler::runCommand` (`src/bo/client/bo_client.cpp`) on the client,
`BoServerSocketHandler::onRunCommand` (`src/bo/bo_server.cpp`) on the server.

```
S->C  Welcome to bo server (v0.2.3)\nTARGET_DIR?
C->S  TARGET_DIR <path>\n
S->C  ACCEPTED <path>
C->S  SUB_DIR <subdirectory>\n
S->C  ACCEPTED <subdirectory>
C->S  RUN_COMMAND <json>\n
S->C  ACCEPTED <array>
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT >>>> Directory: <directory>\n
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT >>>> Command: <launch command>\n
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT >>>> Output: <launch command>\n
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT <output line>          repeated for every line of the output
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT_FINISHED <code>
```

1. The welcome message and `TARGET_DIR` — as in the synchronization session.
2. `SUB_DIR` is a subdirectory inside `TARGET_DIR` where the command is executed: the path
   from the root of the project directory to the current directory of the client. In the
   root of the project the client sends the command without a value. The path must be
   relative and without `..`, otherwise the server answers `OUTPUT_FAILED <reason>` and
   closes the connection.
3. `RUN_COMMAND` is a JSON array of strings. The client `bo` puts one element per word of
   the command: `bo remote run echo ARG1` gives `["echo", "ARG1"]`, and a quoted string is
   one element as a whole. The array must be a non-empty list of strings, otherwise the
   server answers `OUTPUT_FAILED` and closes the connection.
4. Having received `RUN_COMMAND`, the server starts nothing until the client sends
   `OUTPUT_REQUEST`. Any other command at this point gets the answer `FAILED` and the
   connection is closed.
5. If the directory `<TARGET_DIR>/<SUB_DIR>` does not exist, the server answers
   `OUTPUT_FAILED <path> - not found directory`, and the session is over.
6. Otherwise the server sends three headers, each one on a separate `OUTPUT_REQUEST`:
   `>>>> Directory:` with the working directory, `>>>> Command:` and `>>>> Output:` with
   the launch command in Python notation, for example `['sh', '-c', 'echo hello']`.
7. The process is started in that directory; the standard output and the error output are
   merged, bytes that are not valid UTF-8 are replaced with �. Every line of the output is
   the answer to an `OUTPUT_REQUEST` with the content `OUTPUT <line>`.
8. When the output is over, the server answers `OUTPUT_FINISHED <code>`. The session is
   over, the client closes the connection. If the connection is lost, the server terminates
   the process.

How the process is started:

| OS | Launch command |
|---|---|
| Linux | `sh -c` and one line: the first element of the array as is, the rest are appended after a space, escaped with `shlex.quote` |
| Windows | `cmd /c` and the elements of the array |
| other | the array as is, without a shell |

On Linux the first element is a shell command line, the rest are its arguments. That is why
`["echo hello"]` and `["echo", "hello"]` give the same result, and an argument with a space
arrives as a whole: `["echo", "a b"]` runs `echo 'a b'`.

An example of a session — `bo remote run "echo hello"` from the root of the project
(inside TLS; see 4.4):

```
S->C  Welcome to bo server (v0.2.3)\nTARGET_DIR?
C->S  TARGET_DIR /tmp/opencode/doc/target\n
S->C  ACCEPTED /tmp/opencode/doc/target
C->S  SUB_DIR\n
S->C  ACCEPTED
C->S  RUN_COMMAND ["echo hello"]\n
S->C  ACCEPTED ['echo hello']
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT >>>> Directory: /tmp/opencode/doc/target\n
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT >>>> Command: ['sh', '-c', 'echo hello']\n
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT >>>> Output: ['sh', '-c', 'echo hello']\n
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT hello\n
C->S  OUTPUT_REQUEST\n
S->C  OUTPUT_FINISHED 0
```

### A command in the background

`bo remote run -b` starts the command and returns at once: the command goes on when the
connection is over, and when the server is stopped. Implementation:
`BoClientSocketHandler::runCommandBackground` (`src/bo/client/bo_client.cpp`) on the client,
`BoServerSocketHandler::onRunCommandNowait` (`src/bo/bo_server.cpp`) on the server,
`startDetached` (`src/bo/utils/bo_process.cpp`).

```
C->S  TARGET_DIR <path>\n
S->C  ACCEPTED <path>
C->S  SUB_DIR <subdirectory>\n
S->C  ACCEPTED <subdirectory>
C->S  NOWAIT_OUTPUT <path>\n          optional
S->C  ACCEPTED <path>
C->S  RUN_COMMAND_NOWAIT <json>\n
S->C  ACCEPTED <pid> <log>
```

- The command is the same array as for `RUN_COMMAND` and it is started the same way, in
  `<TARGET_DIR>/<SUB_DIR>` — but apart from the server, as the leader of a group of processes
  of its own (so that it can be stopped as a whole): its standard input is closed, the
  standard output and the error output go to the end of the log. The exit code is not
  reported anywhere.
- The log is the file of `NOWAIT_OUTPUT` — an absolute path, or one relative to the directory
  of the command; its place has to be inside `allowed-dirs`; it is made or emptied before the
  start. Without `NOWAIT_OUTPUT` the server names the file itself:
  `<the directory of the settings>/logs/bo-<date>-<time>-<n>.log`, with three lines of a
  header (`[bo] started ...`, `[bo] command: ...`, `[bo] directory: ...`) in it.
- The server remembers every process it started this way — the number, the command, the log,
  the time and the client — in its memory: what the commands `ps` and `kill-process` (not
  made yet) are built on. The list does not survive a restart of the server, the processes do.
- Not started: `FAILED <reason>`, the connection is closed — the value is not a non-empty
  array of strings, the directory does not exist, the log can not be made or lies outside
  `allowed-dirs`, the process could not be started. Without `TARGET_DIR` before: `FAILED`,
  the connection is closed. A server that does not know the command answers
  `'RUN_COMMAND_NOWAIT' unknown command`.
- After `ACCEPTED` the connection stays open: the client may start another command.

### The processes of the server

`bo remote ps` lists the processes on the server. Implementation: `listProcesses`
(`src/bo/client/bo_client_socket_protocol.cpp`) on the client, `onListProcesses`
(`src/bo/bo_server.cpp`) on the server.

```
C->S  LIST_PROCESSES <scope>\n          scope: bo | bo-long | all (without a value: bo)
S->C  ACCEPTED <scope>
C->S  PROCESS_REQUEST\n
S->C  PROCESS <line>                    one per request, for every line of the list
C->S  PROCESS_REQUEST\n
S->C  PROCESSES_COMPLETED
```

- The lines are ready to print: the client prints them as they are.
- `bo`: the processes the server started with `RUN_COMMAND_NOWAIT`, the last first — the line
  `  PID  STATE    STARTED              CLIENT      COMMAND` and a line per process with its
  number, `running` or `exited` (found out at the moment of the listing), the time in UTC, the
  first 10 characters of the sha-256 of the key of the client and the command. `bo-long`: after
  every process a line `        log: <the file of its output>`.
- `all`: the output of `ps -eo pid,user,etime,args` on posix; on windows the number and the
  name of every process.
- The list of `bo` is in the memory of the server: a restart empties it (the processes go on).
- The processes could not be listed: `FAILED <reason>` after `ACCEPTED`, the connection is
  closed. After `ACCEPTED` anything but `PROCESS_REQUEST` gets `FAILED` and the connection is
  closed.

### Stopping the processes of the server

`bo remote kill-process <regexp>` lists the processes whose command line matches the regular
expression (ECMAScript; the number of the process is not looked through) and stops them.
Implementation: `killProcesses` (`src/bo/client/bo_client_socket_protocol.cpp`) on the
client, `onKillProcess` and `onKillApply` (`src/bo/bo_server.cpp`) on the server.

```
C->S  KILL_PROCESS <regexp>\n           KILL_PROCESSES: every match, not only one
S->C  ACCEPTED KILL <n>                 n: how many processes match
C->S  PROCESS_REQUEST\n
S->C  PROCESS <line>                    one per request: the header of the list, a line per
                                       process, and `        (the server itself is left out)`
C->S  PROCESS_REQUEST\n
S->C  KILL_READY                        or FAILED (below)
C->S  KILL_APPLY\n                      KILL_APPLY hard: SIGKILL instead of SIGTERM
S->C  KILLED <n> <m> <way>              n are stopped, m go on; way: SIGTERM, SIGKILL or TerminateProcess
```

- What may be stopped is set by the right `remote-kill`: `bo` — the processes started with
  `RUN_COMMAND_NOWAIT` that go on, together with everything they started (their group of
  processes; on windows only the process itself) — a process is told from a new one that gets
  its number later by its time of start; `all` — the processes of the whole system,
  one by one, as `LIST_PROCESSES all` lists them (on windows there is only the name of the
  exe to match).
- The expression is the rest of the line without the spaces at its ends (the client takes
  them out before sending too).
- The server itself is never a candidate.
- `FAILED <reason>` comes after the list, then the connection is closed: `KILL_PROCESS needs
  a regular expression`, `KILL_PROCESS is not a regular expression: <why>`, `nothing matches
  '<regexp>'`, or — for `KILL_PROCESS`, not `KILL_PROCESSES` — `<n> processes match
  '<regexp>': make the expression more precise, or use --all`.
- `KILL_APPLY` without a list in this connection: `FAILED KILL_APPLY without KILL_PROCESS
  before`; with another word than `hard`: `FAILED KILL_APPLY must be empty or 'hard'`. One
  `KILL_APPLY` goes with one `KILL_PROCESS`.
- A process that was asked to end gets two seconds; then it is one of those that go on.

### The rights of the clients

What a client may do besides the synchronization is `rights` in `bo-server.yml` (see README).
The server knows the client by the name of the file its key lies in.

| The command | The right |
|---|---|
| `RUN_COMMAND`, `RUN_COMMAND_NOWAIT` | `remote-run: true` |
| `LIST_PROCESSES bo`, `LIST_PROCESSES bo-long` | `remote-ps`: `bo` or `all` |
| `LIST_PROCESSES all` | `remote-ps: all` |
| `KILL_PROCESS`, `KILL_PROCESSES`, `KILL_APPLY` | `remote-kill`: `bo` or `all` |

Without the right the server answers `FAILED <what> by the rights of the server` and closes
the connection; the client stops with exit code 15 and shows the reason. Without `rights` in
the settings everything is allowed to every client, but nothing may be stopped: `remote-kill`
has to be set for `bo remote kill-process`.

## 7. Session of the list of the files

The client asks for the files and the directories of `TARGET_DIR` (or of one of its
subdirectories): what `bo remote ls` is built on. Implementation:
`BoServerSocketHandler::onListFiles` (`src/bo/bo_server.cpp`), the client side is
`BoClientSocketProtocol::listFiles` (`src/bo/client/bo_client_socket_protocol.cpp`).

```
S->C  Welcome to bo server (v0.2.3)\nTARGET_DIR?
C->S  TARGET_DIR <path>\n
S->C  ACCEPTED <path>
C->S  LIST_FILES <subdir>\n
S->C  ACCEPTED <subdir>
C->S  FILE_REQUEST\n
S->C  FILE <size> - <relpath>       or  DIR <relpath>
    ... one answer per FILE_REQUEST ...
C->S  FILE_REQUEST\n
S->C  FILES_COMPLETED
```

1. The value of `LIST_FILES` is a directory relative to `TARGET_DIR`; without a value it is
   `TARGET_DIR` itself. `LIST_FILES_MD5` gives the same list with the md5 of every file
   instead of `-` (the server reads all its files then).
2. A directory that does not exist, or a path outside `TARGET_DIR` (`..`, an absolute path):
   the answer to `LIST_FILES` is `FAILED <reason>` and the connection is closed.
3. Every `FILE_REQUEST` gets exactly one entry, sorted by the path, until `FILES_COMPLETED`.
   The paths are relative to the listed directory, `/` as the separator on any OS. The list
   has everything inside, at all levels; the directories are the `DIR` entries, the empty
   ones too. `.git` is not listed: the client never sends it.
4. After `LIST_FILES` anything but `FILE_REQUEST` gets `FAILED` and the connection is closed.
5. Having received `FILES_COMPLETED`, the client closes the connection.

### The list from the cache of the server

`LIST_CACHED_FILES <path>` answers the same way (`FILE_REQUEST`, `FILE <size> <md5>
<path>`, `FILES_COMPLETED`), but from the cache of the files of the server
(`bo-server-cache-files.sqlite`, see README) — and only files, no `DIR` entries. Before the
answer the server brings the cache in line with its disk — only under the path that was
asked for, the whole target directory when there is none: a file made or changed on the
server itself (a build) is read, so the list is what is really there. A row whose file is
gone from the disk is forgotten and not answered; the files under the patterns of the client
(section 4.5) are not read and not answered. Implementation:
`BoServerSocketHandler::onListCachedFiles`, the client side is `BoClientSocketProtocol::listCachedFiles`.

1. The value is a path relative to `TARGET_DIR`; without it — every file. A path that is a
   file on the server: that file only; another path — that file and everything inside the
   directory of that path.
2. A path that is neither a file nor a directory on the server, or one outside `TARGET_DIR`:
   `FAILED <reason>`, the connection is closed.

### Taking a file from the server

`bo sync back` asks for the list and then takes the files it needs one by one.
Implementation: `BoServerSocketHandler::onGetFile`, the client side is
`BoClientSocketProtocol::getFile` (`src/bo/client/bo_client_socket_protocol.cpp`).

```
C->S  GET_FILE <path>\n
S->C  ACCEPTED <size> <md5>\n
C->S  <nothing: the server sends at once>
S->C  <size bytes — the content of the file>
C->S  GET_FILE <path>\n            the next file, or the client closes the connection
```

1. The answers of this command end with `\n` — the only ones that do: the client reads the
   line first, the bytes of the file may come in the same read.
2. Exactly `size` bytes follow the header. The client checks the md5 and does not keep what
   came when it differs.
3. `SKIPPED <reason>\n` — the file is not there, it can not be read, or the path leads
   outside the allowed directories: nothing follows, the session goes on.
4. The file has to be inside the allowed directories (`allowed-dirs`), like for writing.

## 8. Errors and closing of the connection

A normal end: the client receives `ACTIONS_COMPLETED`, `OUTPUT_FINISHED`, `OUTPUT_FAILED`
or `FILES_COMPLETED` and closes the connection. The server sees the closing as an empty read and
terminates the handler thread.

Reaction of the server to errors:

| Situation | Reaction of the server |
|---|---|
| An unknown command | `\n '<name>' unknown command\n\n`, closes the connection |
| Snapshot: md5 does not match | `WRONG_MD5`, closes the connection |
| Snapshot: YAML not parsed, not a mapping, an entry without a mandatory field, with a different `required_sync` or with a wrong `mode` | sends `FAILED` after `ACCEPTED` and closes the connection |
| The path of a snapshot entry leads outside `TARGET_DIR`: `..`, an absolute path | answers `FAILED` to `ACTION_REQUEST` and closes the connection |
| `TARGET_DIR` is not inside one of `allowed-dirs` of the settings (section 10) | `FAILED the target directory is not in allowed-dirs of the server`, closes the connection |
| A file of the snapshot leads outside `allowed-dirs`: a symbolic link inside `TARGET_DIR` | not written: `SKIPPED <reason>`; a deletion: `FAILED`, closes the connection |
| File: md5 does not match | `WRONG_MD5`, closes the connection; the file on the server is not changed |
| File: the directory or the temporary file could not be created, or the file could not be moved into place (section 5) | `SKIPPED <reason>`, the connection stays open; the file on the server is not changed |
| After `RUN_COMMAND` something other than `OUTPUT_REQUEST` was received | `FAILED`, closes the connection |
| `RUN_COMMAND_NOWAIT` is not a non-empty array of strings, the log can not be made or lies outside `allowed-dirs`, the process could not be started | `FAILED <reason>`, closes the connection |
| `IGNORE` without `TARGET_DIR` before, or not a JSON array of strings | `FAILED`, closes the connection |
| `RUN_COMMAND` or `RUN_COMMAND_NOWAIT` without the right `remote-run` | `FAILED remote run is not allowed for this client by the rights of the server`, closes the connection |
| `LIST_PROCESSES` without the right `remote-ps`, with the scope `all` and `remote-ps` less than `all`, or with a scope that is not `bo`, `bo-long`, `all` | `FAILED <reason>`, closes the connection |
| After `LIST_PROCESSES` something other than `PROCESS_REQUEST` was received | `FAILED`, closes the connection |
| `LIST_FILES` of a directory that does not exist, or of a path outside `TARGET_DIR` | `FAILED <reason>`, closes the connection |
| After `LIST_FILES` something other than `FILE_REQUEST` was received | `FAILED`, closes the connection |
| `LIST_CACHED_FILES` of a path that is not there, or outside `TARGET_DIR` | `FAILED <reason>`, closes the connection |
| `GET_FILE` of a file that is not there, can not be read, or lies outside `allowed-dirs` | `SKIPPED <reason>` (with a newline), the session goes on |
| The connection is not TLS, or the client shows no certificate | the handshake fails, the connection is closed (nothing is answered) |
| The key of the client is in none of the files of `clients` (or there are no keys) | `FAILED the public key of this client is not in the keys file of the server` instead of the welcome message, then the connection is closed |
| A command longer than 1 MB, invalid JSON, any exception in the handler | `FAILED`, closes the connection |
| The client is idle for more than 600 s | `FAILED`, closes the connection |

In two cases the server sends a message without waiting for a request: `FAILED` after
`ACCEPTED`, when the snapshot was received but did not pass the check — and the refusal of
the key of the client, as the first message of the connection.

Reaction of the client `bo`:

- An answer that is not `ACCEPTED` to a command or a file — `Expected [ACCEPTED] but got [<answer>]`,
  the work is over.
- An answer that is not a known action — `ERROR UNKNOWN ACTION -> <answer>`, the session
  is over, `bo sync` exits with code 7.
- `SKIPPED <reason>` to a file — the entry stays `UPDATE` in the cache, the session goes on.
  When the session is over, `bo sync` prints `Sync failed: N file(s) could not be written on
  the server:` followed by a line `<path>: <reason>` for every such file and exits with code 7.
- On an abnormal end the snapshot entries stay in the cache (`UPDATE` or `DELETE`) and will
  be sent again in the next session.
- `TARGET_DIR` is not in `allowed-dirs` of the server: code 13 with the reason.
- `bo sync back`: the server did not give its list (a path that is not there, a server that
  does not know `LIST_CACHED_FILES`): code 8. A file the server could not send, or what came
  is not what the server named: reported with the reason, code 7.
- `bo remote run`, `bo remote ps` and `bo remote kill-process`: the server refused — the
  client has not the right for it (`rights` of the settings of the server): code 15 with the
  reason.
- `bo remote kill-process`: 0 — everything is stopped; 1 — nothing matched, the question was
  answered with no, or a process goes on; 3 — the usage.
- `bo remote run` exits with the exit code of the remote command, or with code 1 when the
  command could not be started.
- `bo remote ls` exits with code 1 when the server refused the list (for example a server
  that does not know `LIST_FILES`).
- `bo diff` exits with code 1 when there is something to synchronize, with 0 when there is
  nothing.
- `bo ignore`: without a subcommand, or with `ls`, it shows the patterns; `add` and `rm`
  change `ignore` of the directory in `config.yml` — nothing goes to the server. No
  pattern, a pattern that is there already or is not there: code 3.
- TLS errors (the handshake failed, the server did not answer after it, the fingerprint does
  not match `tls_fingerprint`, the key of the server is not trusted) and the refusal of the
  key of this machine by the server — code 12.
- Every client error exits with the code equal to the error number in the message
  `ERROR (<number>)` (on Linux — modulo 256).

## 9. Limitations

- **Security by default.** The connection is always TLS with the certificate of the machine,
  and the settings `bo server init` creates let nobody in until the public keys of the
  machines are put into its `clients` directories. Without the TLS library neither the
  server nor the
  client starts. Writing and deleting of files is limited to `TARGET_DIR`: the paths are
  checked, `..` and absolute paths are rejected.
- **No message framing.** Every message is read with one `recv` — see section 2.
  Two consequences follow:
  - **A file of zero size.** Two answers in a row (`ACTION_SEND_ME_FILE`, `ACCEPTED`) may
    merge into one read — then the client gets the file name wrong.
  - **An output line may be cut.** The client keeps reading the answer while the data arrives
    (a 2 ms window); if there is a longer pause inside one output line, the rest is lost.

## 10. Protection of the connection

The connection is TLS from its first byte (TLS 1.2 or newer; the handshake starts as soon as
the TCP connection is made), and the server accepts a client only when it shows the
certificate of one of the keys in its `clients` directories. Nothing is sent in the open —
not even the
welcome message. Without the TLS library (`libssl.so.3` on Linux, the OpenSSL 3 DLLs next to
`bo.exe` on Windows) neither the server nor the client starts.
The implementation of the protection is chosen by `tls-impl` of the server and `tls_impl` of
the client: `openssl` (the default — everything said above) or `self-crypto`, the own crypto
of bo (below). The two do not understand each other: a client and a server have to name the
same one; a client of the other implementation is refused at the handshake, before anything of
the protocol is exchanged.

**Keys of a machine.** Every installation of `bo` has a key pair with a self-signed
certificate (valid for 10 years) and a public key (PEM `PUBLIC KEY`). The client keeps them
as its identity — `id.key`, `id.crt`, `id.pub` — in `BO_HOME`; the server as `server.key`,
`server.crt`, `server.pub` in its config directory next to `bo-server.yml` (the server does
not use `BO_HOME`). They are created on the first use: by `bo server init` or at the start
of the server, by the client at its first connection; `bo config pubkey` creates the
identity of the client and prints the public key. The fingerprint of the public key is SHA-256 of its DER form (SubjectPublicKeyInfo),
64 hex characters, the same as `openssl pkey -pubin -outform DER | sha256sum`.

**The second key of a machine.** For the own crypto of bo (`tls-impl: self-crypto`) every
machine has a pair of X25519 besides: the client `id-x25519.key` (the private key: 32 bytes
in base64, for the owner only) and `id-x25519.pub` in `BO_HOME`; the server
`server-x25519.key` and `server-x25519.pub` next to `bo-server.yml`. The file of a public key
is the block `-----BEGIN BO X25519 PUBLIC KEY-----` with the 32 bytes in base64; the
fingerprint of the key is the SHA-256 of these 32 bytes (64 hex characters). `bo config
pubkey` makes both keys of the client and prints them; `bo server init` and the start of the
server make both keys of the server.

**The own crypto of bo (`tls-impl: self-crypto`).** Instead of TLS: the handshake
`Noise_XX_25519_ChaChaPoly_SHA256` of the Noise protocol and then the channel of
ChaCha20-Poly1305 (`src/bo/crypto/`, the primitives are of Monocypher). No library is loaded.
What is checked after the handshake is the same as with TLS: the server looks the static key
of the client (its fingerprint) up in the `clients` directories, the client checks the static
key of the server by `tls_fingerprint` or `known_hosts`; the refusals and the exit codes are
the same too.

The exchange on the wire:

- Nothing is said in the open: the first byte is the handshake already. Every message is a
  frame: 2 bytes of the length of the body (big-endian) and the body.
- The handshake is three messages with no payload, so their bodies are of fixed sizes: the
  client sends its ephemeral key (32 bytes), the server answers with its ephemeral key, its
  static key and the two tags (96), the client sends its static key and a tag (64). A frame
  of another length is the peer of another protocol (a client of TLS starts with `16 03`):
  the connection is closed at once. The prologue of the handshake is `bo self-crypto 1`.
- Then every message of the protocol (section 3) is a frame of the channel: the body is the
  text of the protocol encrypted, with its tag of 16 bytes; a frame is not longer than 65535
  bytes, a longer text goes in several frames. A frame that is not right (changed on the way,
  or given for the second time) breaks the connection.
- There is no notice of the end in this exchange: the end of the data is the connection closed
  between two frames (the socket shut down for writing, or just closed); a connection closed in
  the middle of a frame is a failure.

**Server.** The settings are in `bo-server.yml` in the directory of the server (the current
directory, or the one given by `bo server --config-dir <dir>`); without the file the server
does not start, `bo server init` creates the default one:

| Key | Meaning |
|---|---|
| `port` | the port to listen on (the default 4319) |
| `clients` | the list of the directories with the public keys of the machines that may connect — see below; a relative path is relative to the directory of the settings. Without the key one directory is used: `clients` next to the settings |
| `allowed-dirs` | the directories the clients may work in: `TARGET_DIR` has to be one of them or inside one of them — see below |
| `server-key-private` | the private key of the server (PEM) in a file of your own instead of `server.key` — see below |
| `server-key-public` | the public key of the server (PEM) — see below; goes only together with `server-key-private` |
| `server-key-private-x25519` | a private key of X25519 of the server of your own, for `tls-impl: self-crypto`, instead of `server-x25519.key` next to the settings; the key has to exist |
| `server-key-public-x25519` | where the public key of that key goes (optional: next to the private key); goes only together with `server-key-private-x25519` |
| `tls-impl` | `openssl` (the default) or `self-crypto` — see above |

Any other key is a mistake: the server does not start and names the key.
The settings of v0.1.x are not supported.

**The allowed directories** (`allowed-dirs`, a list; a relative path is relative to the
directory of the settings): `TARGET_DIR` of a client has to be one of them or inside one of
them, by the real path of the directory — otherwise the answer to `TARGET_DIR` is `FAILED the
target directory is not in allowed-dirs of the server` and the connection is closed. The same
holds for every file of a synchronization: a path that leads out of them (through a symbolic
link inside `TARGET_DIR`) is not written — the file is `SKIPPED` with the reason — and not
deleted (`FAILED`, the connection is closed). Without the key any directory is allowed; an
empty list lets nobody work anywhere.

**The keys of the server** are `server.key` (the private key), `server.crt` (the
certificate) and `server.pub` (the public key) in the config directory, made by
`bo server init` and by the server at its start when they are missing. With
`server-key-private` the server uses the private key of that file instead (it has to
exist): the certificate for TLS is
the same path with the extension `.crt` — when there is none, a self-signed one is made
from the key; when there is one, it has to belong to the key, otherwise the server does not
start (exit code 31). `server-key-public` is where the public key of the server goes: the
file is made from the private key when it is missing and has to belong to the key when it
exists; without the key the public key is taken from the certificate. The fingerprint of
the certificate — SHA-256 of the certificate in DER — is printed by the client after every
handshake and can be pinned with `tls_fingerprint`.

**The keys of the machines** (`clients` of `bo-server.yml`, a list of directories; without
the key one directory — `clients` next to the settings): the public keys of the machines
that are allowed to connect, like `authorized_keys` in ssh — but one file per machine, with
any file name. The content of a file is PEM blocks `PUBLIC KEY` (or `CERTIFICATE` — the key
is taken from the certificate); the lines outside the blocks are ignored, `#` comments are
allowed. A machine whose key is in none of the files is not allowed;
empty and missing directories contribute nothing — when there are no keys at all, nobody is
allowed. The files are read on every connection — keys can be added without restarting the
server.

**Client.** The servers it trusts are in `BO_HOME/known_hosts`:
- `<host>:<port> <sha-256 of the public key>` — a server the user has trusted. When a server
  is not known, the client asks `Trust this server and add its key to known_hosts? [y/N]`:
  `y` adds the line (the file is made when there is none), anything else — no answer
  included, like under a script — refuses the session (code 12).
- a PEM block of a public key (the same format as the files of `clients` of the server) —
  this key is
  trusted on any server.

A known server that shows another key is rejected without a question (code 12). A server
pinned by `tls_fingerprint` in the config is not asked. Additionally, in `config.yml`, in the
section of the server:

| Field | Meaning |
|---|---|
| `tls_fingerprint` | the expected fingerprint of the server certificate; on a mismatch the client refuses the session (code 12) |

**The order of a session:**

```
C->S  <TCP connection>
C->S  <TLS handshake: started by the client, which shows the certificate of its identity;
       the server asks every client for its certificate>
S->C  Welcome to bo server (v0.2.3)
      TARGET_DIR?                     when the key of the client is in 'clients'
      FAILED the public key of this client is not in the keys file of the server
                                      otherwise; then the connection is closed
C->S  TARGET_DIR <path>          then a normal session (sections 4, 6 and 7)
S->C  ACCEPTED <path>
```

- A client that shows no certificate, or whose handshake fails for another reason, gets no
  answer: the handshake fails and the server closes the connection. The handshake has to be
  finished within 30 seconds after the connection was made.
- The refusal of a key is polite on purpose: the client prints its public key and where to
  add it (the same key that `bo config pubkey` shows) and exits with code 12.
- Certificate chains are not validated: the server checks the key of the client against
  the files of its `clients`, the client checks the key of the server against `known_hosts`,
  like
  `known_hosts` in ssh: without a certificate authority, trust is distributed by hand.
- Without the TLS library the server does not start (exit code 31) and the client does not
  connect (exit code 12).
