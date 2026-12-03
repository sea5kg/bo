# The bo protocol

Specification of the network exchange between the client `bo` and the server `bo server`
(version v0.1.2).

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
| Session | one TCP connection — one task: a file synchronization **or** one remote command |
| Closing the connection | initiated by the client; the server closes it by itself only on an error |
| Timeouts | client: 60 s during synchronization, none for a command; server: 600 s of connection inactivity |
| Authentication and encryption | none by default; the server may offer TLS (`STARTTLS`) and require a token (`AUTH`) — section 9 |

The server handles every connection in its own thread. Everything the client has sent
during a session — `TARGET_DIR`, `SUB_DIR`, the receive settings, the cache snapshot — is
kept inside that connection only and does not survive the session.

The exchange follows a strict request–response scheme: a side sends one message and waits
for the answer. The only data that is not a text line is the content of files (section 5).

## 2. Framing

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
described where they occur: sections 4.3, 5 and 7.

The client reads an answer in one call: up to 1024 bytes for commands and actions, up to
1 MB for the output of a command. An answer longer than 8192 bytes arrives in several parts
(TLS records or TCP segments), so the client keeps reading while the data keeps coming
(a 2 ms window): the server never sends the next message without a request.

## 3. Messages

`C` is the client, `S` is the server.

| Direction | Message | Meaning |
|---|---|---|
| S→C | `Welcome to bo server (vX.Y.Z)\n`[`TLS <fingerprint>\n`][`MTLS\n`][`AUTH\n`]`TARGET_DIR?` | the welcome message right after connecting; the `TLS` line — the server supports TLS (the SHA-256 fingerprint of its certificate), `MTLS` — the server requires a client certificate (it has `authorized_keys`), `AUTH` — the server requires a token; a trailing space at the end |
| C→S | `STARTTLS\n` | switch to TLS; the answer is `OK`, then the TLS handshake (started by the client) |
| C→S | `AUTH <token>\n` | the token of the server (`BO_AUTH_TOKEN`); the answer is `ACCEPTED`, or `FAILED` and the connection is closed |
| C→S | `TARGET_DIR <path>\n` | the root on the server where the files are copied |
| C→S | `CACHE_MD5 <md5>\n` | md5 of the cache snapshot |
| C→S | `CACHE_SIZE <n>\n` | the size of the cache snapshot in bytes |
| C→S | `SEND_BUFFER_SIZE <n>\n` | the maximum size of a portion when receiving files, at least 1 |
| C→S | `CACHE_SEND 1\n` | followed by `CACHE_SIZE` bytes of the cache snapshot |
| C→S | `ACTION_REQUEST\n` | a request for the next action |
| C→S | `SUB_DIR <path>\n` | a subdirectory of `TARGET_DIR` where the command is executed; without a value or not sent — `TARGET_DIR` itself |
| C→S | `RUN_COMMAND <json>\n` | a JSON array of strings: the command and its arguments |
| C→S | `OUTPUT_REQUEST\n` | a request for the next portion of the output |
| S→C | `ACCEPTED` or `ACCEPTED <echo>` | an acknowledgement |
| S→C | `ACTION_SEND_ME_FILE <path>` | the server is waiting for the file |
| S→C | `ACTION_DELETED <path>` | the file is deleted on the server |
| S→C | `ACTIONS_COMPLETED` | no more actions |
| S→C | `WRONG_MD5` | the md5 of the received bytes does not match the expected one |
| S→C | `SKIPPED <reason>` | the file could not be written on the server: its directory or the temporary file could not be created, or the file could not be moved into place even after 5 attempts; the file is skipped, the session goes on |
| S→C | `FAILED` | an error on the server, the connection is closed |
| S→C | `OUTPUT <text>` | a header or a line of the command output |
| S→C | `OUTPUT_FINISHED <code>` | the command has finished with the exit code |
| S→C | `OUTPUT_FAILED <text>` | the command could not be started |
| S→C | `\n '<name>' unknown command\n\n` | an unknown command, the connection is closed |

The echo in `ACCEPTED` is informational: the client checks only the first 8 bytes of the answer.

| Command | Echo |
|---|---|
| `TARGET_DIR`, `SUB_DIR`, `CACHE_MD5`, `CACHE_SIZE`, `SEND_BUFFER_SIZE` | the received value |
| `CACHE_SEND` | none |
| `RUN_COMMAND` | the parsed array in Python notation, cut to 200 characters: `ACCEPTED ['echo hello']` |

The version in the welcome message is informational: the client checks only the beginning
of the line `Welcome to bo server` and logs a warning when it differs.

The server does not check the order of commands (except for `STARTTLS` and `AUTH` — section 9).
Access to a value that has not been sent yet is answered with `FAILED` and the connection
is closed (section 7).

## 4. Synchronization session

The client transfers the changed files of the project directory to the server and deletes
on the server the files that were deleted in the project. Implementation:
`BoClientSocketHandler::runSync` (`src/bo/bo_client.cpp`) on the client, `BoServerSocketHandler`
(`src/bo/bo_server.cpp`) on the server.

### 4.1 Order of the exchange

```
S->C  Welcome to bo server (vX.Y.Z)\nTARGET_DIR?
C->S  TARGET_DIR <path>\n
S->C  ACCEPTED <path>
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
   The paths in the cache snapshot are relative to it.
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

- The snapshot is generated with `yaml.dump(..., indent=2)`: the keys are sorted, non-ASCII
  characters are escaped — `"sub/\u043F\u0440\u043E\u0431\u0435\u043B.txt"`.
- Nothing to transfer — the snapshot is empty: `{}\n`, that is `CACHE_SIZE` is 3.
- The entries are processed in the order they appear in the document, so `UPDATE` and `DELETE`
  alternate in the order of the paths.
- Only `required_sync: UPDATE` and `DELETE` are allowed; for `UPDATE` the fields `md5` and
  `size` are mandatory. A snapshot that is not a mapping of such entries gets the answer
  `FAILED` and the connection is closed (section 7).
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

### 4.4 Example of a session

The second synchronization session: one file is deleted, two are changed or added. The
example was recorded without TLS (`tls: off` on the client); with a TLS-capable server the
welcome message contains one more line, `TLS <fingerprint>`.

```
S->C  Welcome to bo server (vX.Y.Z)\nTARGET_DIR?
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
- Moving the temporary file into place is tried up to 5 times — with pauses of 0.5, 1, 2 and
  4 seconds between the attempts: on Windows the target file is often locked for a moment by
  an antivirus, an indexer or an editor. When all the attempts fail, the server deletes the
  temporary file and answers `SKIPPED <reason>` with the text of the system error; the target
  file stays as it was. For a project file the session goes on (section 4.3); for the cache
  snapshot such an answer is followed by closing the connection.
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
Implementation: `BoClientSocketHandler::runCommand` (`src/bo/bo_client.cpp`) on the client,
`BoServerSocketHandler::onRunCommand` (`src/bo/bo_server.cpp`) on the server.

```
S->C  Welcome to bo server (vX.Y.Z)\nTARGET_DIR?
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
(without TLS; see 4.4):

```
S->C  Welcome to bo server (vX.Y.Z)\nTARGET_DIR?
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

## 7. Errors and closing of the connection

A normal end: the client receives `ACTIONS_COMPLETED`, `OUTPUT_FINISHED` or
`OUTPUT_FAILED` and closes the connection. The server sees the closing as an empty read and
terminates the handler thread.

Reaction of the server to errors:

| Situation | Reaction of the server |
|---|---|
| An unknown command | `\n '<name>' unknown command\n\n`, closes the connection |
| Snapshot: md5 does not match | `WRONG_MD5`, closes the connection |
| Snapshot: YAML not parsed, not a mapping, an entry without a mandatory field or with a different `required_sync` | sends `FAILED` after `ACCEPTED` and closes the connection |
| The path of a snapshot entry leads outside `TARGET_DIR`: `..`, an absolute path | answers `FAILED` to `ACTION_REQUEST` and closes the connection |
| File: md5 does not match | `WRONG_MD5`, closes the connection; the file on the server is not changed |
| File: the directory or the temporary file could not be created, or the file could not be moved into place after 5 attempts (section 5) | `SKIPPED <reason>`, the connection stays open; the file on the server is not changed |
| After `RUN_COMMAND` something other than `OUTPUT_REQUEST` was received | `FAILED`, closes the connection |
| `STARTTLS` when TLS is not available or is already on | `FAILED`, closes the connection |
| `AUTH` with a wrong token | `FAILED`, closes the connection |
| A command other than `STARTTLS`/`AUTH` before `AUTH` (the server has `BO_AUTH_TOKEN`) | `FAILED`, closes the connection |
| A command other than `STARTTLS` before the switch to TLS (`require_tls` / `BO_REQUIRE_TLS`) | `FAILED`, closes the connection |
| A command longer than 1 MB, invalid JSON, any exception in the handler | `FAILED`, closes the connection |
| The client is idle for more than 600 s | `FAILED`, closes the connection |

In one case the server sends a second message without waiting for a request: `FAILED`
after `ACCEPTED`, when the snapshot was received but did not pass the check.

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
- `bo remote run` exits with the exit code of the remote command, or with code 1 when the
  command could not be started.
- TLS errors (the server refused `STARTTLS`, the handshake failed, the fingerprint does not
  match `tls_fingerprint`) — code 12; `AUTH` errors (the token is not set or not accepted) —
  code 13.
- Every client error exits with the code equal to the error number in the message
  `ERROR (<number>)` (on Linux — modulo 256).

## 8. Limitations

- **Security by default.** The settings `bo server init` creates are the safe ones: TLS only,
  and nobody may connect until the public keys of the clients are added. An open server is
  made on purpose — `require_tls: false` without a keys file: then anyone who connects to the
  port can run an arbitrary command on the server (the token is optional — section 9). Writing
  and deleting of files is limited to `TARGET_DIR`: the paths are checked, `..` and absolute
  paths are rejected.
- **No message framing.** Every message is read with one `recv` — see section 2.
  Two consequences follow:
  - **A file of zero size.** Two answers in a row (`ACTION_SEND_ME_FILE`, `ACCEPTED`) may
    merge into one read — then the client gets the file name wrong.
  - **An output line may be cut.** The client keeps reading the answer while the data arrives
    (a 2 ms window); if there is a longer pause inside one output line, the rest is lost.

## 9. Protection of the connection

TLS, public key verification and the token are optional extensions of the protocol: each one
is switched on by its own setting on the server, the client adapts to what the server has
announced in the welcome message.

**Identity of a machine.** Every installation of `bo` has an identity in `BO_HOME`: `id.key`
(the private key), `id.crt` (a self-signed certificate, valid for 10 years) and `id.pub`
(the public key, PEM `PUBLIC KEY`). It is created on the first use — by the server at start,
by the client at the first TLS connection; `bo config pubkey` creates it and prints the
public key. The fingerprint of the public key is SHA-256 of its DER form
(SubjectPublicKeyInfo), 64 hex characters, the same as
`openssl pkey -pubin -outform DER | sha256sum`.

**Server.** The settings are in `bo-server.yml` in the directory of the server (the current
directory, or the one given by `bo server --config-dir <dir>`); without the file the server
does not start, `bo server init` creates the default one:

| Key | Meaning |
|---|---|
| `port` | the port to listen on (the default 4319) |
| `require_tls` | connections without TLS are not served |
| `clients` | the file with the public keys of the machines that may connect — see below; a relative path is relative to the directory of the settings |

The environment variables of the server still work and take precedence over the file:

| Variable | Meaning |
|---|---|
| `BO_AUTH_TOKEN` | a token: every session must start with `AUTH`, otherwise `FAILED` and the connection is closed |
| `BO_REQUIRE_TLS` | anything other than `0`/`false`/`no`: the same as `require_tls: true` |

The certificate of the server comes from its identity (`id.crt`). The fingerprint of the
certificate — SHA-256 of the certificate in DER — is shown by the server in the welcome
message and in the log at start.

**The clients of the server — the keys file** (`clients` of `bo-server.yml`, by default
`auth_keys` next to it; like `authorized_keys` in ssh): the public keys of the clients that
are allowed to connect. The format is PEM blocks
`PUBLIC KEY` (or `CERTIFICATE` — the key is taken from the certificate), one per client;
the lines outside the blocks are ignored, `#` comments are allowed. While the file exists,
the server requires a certificate from the client and accepts only those whose public key is
in the file; an empty file means "nobody is authorized". The file is read on every
connection — keys can be added without restarting the server. Without the file the client
certificate is not requested.

**Client.** The servers it trusts are in `BO_HOME/known_hosts` (the same format). If the
file exists, a server whose key is not in the file is rejected (code 12). Without the file
the client connects to any server and prints its key — it can be put into the file.
Additionally, in `config.yml`, in the section of the server:

| Field | Meaning |
|---|---|
| `tls_fingerprint` | the expected fingerprint of the server certificate; on a mismatch the client refuses the session (code 12) |
| `tls` | `off` — do not switch to TLS; otherwise the client switches when the server offers it |
| `auth_token` | the token for `AUTH`; sent only when the server has announced `AUTH` |

**The order of a protected session:**

```
S->C  Welcome to bo server (vX.Y.Z)
      TLS <certificate fingerprint>
      MTLS
      AUTH
      TARGET_DIR? 
C->S  STARTTLS
S->C  OK
      <TLS 1.2+ handshake: started by the client; the server requests the certificate of
       the client, the client shows id.crt, the server compares its public key with
       the keys file; on a mismatch the server answers FAILED <reason> and closes the
       connection; from here on everything is inside TLS>
C->S  AUTH <token>
S->C  ACCEPTED
C->S  TARGET_DIR <path>          then a normal session (sections 4 and 6)
S->C  ACCEPTED <path>
```

- The server announces only what it has: the `TLS` line — when the TLS library is available
  and the identity is loaded, `MTLS` — when the keys file exists, `AUTH` — when a token
  is set.
- `STARTTLS` is possible once per session and only before other commands. After `OK` the
  client sends `ClientHello`; the data sent before the handshake stayed in the open (the
  welcome message and the `STARTTLS` itself).
- Certificate chains are not validated: the server checks the key of the client against
  the keys file, the client checks the key of the server against `known_hosts`, like
  `known_hosts` in ssh: without a certificate authority, trust is distributed by hand.
- The client does not know in advance whether the server needs its certificate: it always
  shows `id.crt` when the server requests it. Without an identity, a server with
  a keys file refuses the handshake.
- `AUTH` is sent as the first message inside TLS, when the server has announced `AUTH`.
  The token must not contain spaces or line breaks.
- `require_tls` (or `BO_REQUIRE_TLS`) makes sense together with the token or the keys file:
  then neither the token nor the certificate of the client is sent in the open. Without the
  TLS library on the server and with TLS required the server does not start.
