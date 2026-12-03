#!/usr/bin/env python3
"""
Conformance tests for 'bo server' against docs/PROTOCOL.md.

The server is started in a subprocess and is tested by a minimal raw-socket client
(the client code of bo is not involved). Covered:
  - welcome message, echo of the parameters, unknown command
  - snapshot: empty, wrong md5, not YAML, invalid entries, path with '..'
  - actions: UPDATE (new and existing file, file mode), DELETE, zero-size file
  - file upload with a wrong md5 or cut short: nothing is left on the server
  - remote command: full exchange, exit code, wrong next command, invalid arguments,
    missing directory, '..' in SUB_DIR
  - errors: wrong order of commands, garbage in numeric parameters, command > 1 MB
  - two clients at the same time; the server keeps working after all the error cases
  - TLS: the fingerprint announced in the welcome, STARTTLS, the session inside TLS
  - MTLS: with authorized_keys every connection has to show a certificate of one of its keys

The tests detect whether the server runs on windows (for example a windows binary under
wine): there the launch command is 'cmd /c', the output has CRLF line endings and
file modes do not exist.

Run:
    python3 test_bo_protocol.py
"""

import hashlib
import os
import re
import shutil
import socket
import ssl
import stat
import subprocess
import sys
import time

import yaml

from bo_test_utils import (
    SERVER_HOST, SERVER_PORT, bo_server, check, finish, prepare_tmp_dir, read_bytes,
)
from test_bo_sync import BO_CMD, write_file

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
BO_VERSION_HEADER = os.path.join(SCRIPT_DIR, "..", "src", "include", "bo_global.h")
TMP_TEST = os.path.join(SCRIPT_DIR, "tmp_test_bo_protocol")

ACTION_REQUEST = b"ACTION_REQUEST\n"
TLS_LINE = re.compile(r"TLS [0-9a-f]{64}|MTLS")
SERVER_FINGERPRINT = ""  # set by test_welcome_and_params
SERVER_IS_WINDOWS = False  # set by detect_windows_server


def launch_repr(cmds):
    """ the launch command of the server as the python list repr printed in its headers """
    if SERVER_IS_WINDOWS:
        return repr(["cmd", "/c"] + list(cmds))
    return repr(["sh", "-c", cmds[0]])  # one element: the command line as is


def check_output(reply, expected, msg):
    """ check with the line endings of a windows server normalized """
    check(reply.replace(b"\r\n", b"\n") == expected, f"{msg} (got {reply!r})")


def read_version():
    """ WSJCPP_APP_VERSION from the source of bo """
    with open(BO_VERSION_HEADER, encoding="utf-8") as header:
        return re.search(r'#define WSJCPP_APP_VERSION "(.*)"', header.read()).group(1)


VERSION = read_version()
IS_LINUX = sys.platform.startswith("linux")


def file_mode(path):
    """ file mode bits (without the file type) """
    return stat.S_IMODE(os.stat(path).st_mode)


class RawClient:
    """ minimal protocol client over a raw socket """

    def __init__(self):
        self.sock = socket.create_connection((SERVER_HOST, SERVER_PORT), timeout=10)
        self.welcome = self.sock.recv(1024)

    def __enter__(self):
        return self

    def __exit__(self, _type, _value, _traceback):
        self.sock.close()

    def cmd(self, name, value=""):
        """ send one command line, return the reply (one recv) as bytes """
        line = name if value == "" else name + " " + str(value)
        self.sock.sendall(line.encode("utf-8") + b"\n")
        return self.sock.recv(1024)

    def send(self, data):
        """ send raw bytes """
        self.sock.sendall(data)

    def recv(self):
        """ return one recv as bytes """
        return self.sock.recv(1024)

    def recv_until(self, suffix):
        """ read until the accumulated data ends with the suffix (or EOF) """
        data = b""
        while not data.endswith(suffix):
            chunk = self.sock.recv(4096)
            if not chunk:
                break
            data += chunk
        return data

    def read_all(self):
        """ read until the server closes the connection.
            Return everything received, or None if the server did not close it """
        data = b""
        try:
            while True:
                chunk = self.sock.recv(4096)
                if not chunk:
                    return data
                data += chunk
        except socket.timeout:
            return None
        except OSError:
            return data

    def read_output(self, max_lines=50):
        """ send OUTPUT_REQUEST until OUTPUT_FINISHED / OUTPUT_FAILED; return the replies """
        replies = []
        for _ in range(max_lines):
            reply = self.cmd("OUTPUT_REQUEST")
            replies.append(reply)
            if not reply.startswith(b"OUTPUT "):
                break
        return replies


def snapshot_bytes(entries):
    """ YAML snapshot (path -> entry) as bytes """
    return yaml.dump(entries, indent=2).encode("utf-8")


def update_entry(content):
    """ cache entry for a file with the given content that must be updated """
    return {
        "required_sync": "UPDATE",
        "md5": hashlib.md5(content).hexdigest(),
        "size": len(content),
        "last_modify": 1.0,
        "last_modify_formatted": "x",
        "version": 0,
    }


def send_snapshot(client, target_dir, snapshot, md5=None):
    """ send TARGET_DIR, the cache parameters, CACHE_SEND and the snapshot itself.
        Return the replies to the five commands (the reply to the data is not read) """
    replies = [
        client.cmd("TARGET_DIR", target_dir),
        client.cmd("CACHE_MD5", md5 or hashlib.md5(snapshot).hexdigest()),
        client.cmd("CACHE_SIZE", str(len(snapshot))),
        client.cmd("SEND_BUFFER_SIZE", "512"),
        client.cmd("CACHE_SEND", "1"),
    ]
    client.send(snapshot)
    return replies


def test_welcome_and_params(target_dir):
    """ welcome message (with the TLS and AUTH announcements) and echo of the parameters """
    global SERVER_FINGERPRINT  # pylint: disable=global-statement
    with RawClient() as client:
        lines = client.welcome.decode("utf-8", errors="replace").split("\n")
        announced = [line for line in lines[1:-1] if line.startswith("TLS ")]
        known = all(TLS_LINE.fullmatch(line) or line == "AUTH"
                    for line in lines[1:-1])
        first_ok = lines[0] == "Welcome to bo server (" + VERSION + ")"
        check(first_ok and lines[-1] == "TARGET_DIR? " and known, f"welcome message: {lines}")
        SERVER_FINGERPRINT = announced[0][4:] if announced else ""
        check(bool(SERVER_FINGERPRINT), "the server announces TLS with a sha-256 fingerprint")
        check(client.cmd("AUTH", "anything") == b"ACCEPTED",
              "AUTH without a configured token: ACCEPTED")
        expected = ("ACCEPTED " + target_dir).encode("utf-8")
        check(client.cmd("TARGET_DIR", target_dir) == expected, "TARGET_DIR echo")
        check(client.cmd("SUB_DIR", "sub") == b"ACCEPTED sub", "SUB_DIR echo")
        check(client.cmd("SUB_DIR") == b"ACCEPTED ", "SUB_DIR without value: 'ACCEPTED ' + space")
        check(client.cmd("CACHE_MD5", "abc") == b"ACCEPTED abc", "CACHE_MD5 echo")
        check(client.cmd("CACHE_SIZE", "7") == b"ACCEPTED 7", "CACHE_SIZE echo")
        check(client.cmd("SEND_BUFFER_SIZE", "512") == b"ACCEPTED 512", "SEND_BUFFER_SIZE echo")
        check(client.cmd("SEND_BUFFER_SIZE", "0") == b"ACCEPTED 1", "SEND_BUFFER_SIZE min is 1")


def test_starttls(target_dir):
    """ STARTTLS switches the raw connection to TLS; the session continues inside it """
    if not SERVER_FINGERPRINT:
        print("SKIP: the server does not offer TLS")
        return
    with RawClient() as client:
        accepted = client.cmd("TARGET_DIR", target_dir).startswith(b"ACCEPTED")
        check(accepted, "TLS: a plain command before STARTTLS")
        check(client.cmd("STARTTLS") == b"OK", "TLS: STARTTLS answered with OK")
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE  # the fingerprint is checked instead
        try:
            client.sock = context.wrap_socket(client.sock)
        except ssl.SSLError as err:
            check(False, f"TLS: the handshake failed: {err}")
            return
        got = hashlib.sha256(client.sock.getpeercert(True)).hexdigest()
        check(got == SERVER_FINGERPRINT,
              f"TLS: the certificate matches the announced fingerprint (got {got})")
        send_snapshot(client, target_dir, snapshot_bytes({"secret.txt": update_entry(b"via tls")}))
        check(client.recv() == b"ACCEPTED", "TLS: the snapshot is accepted inside TLS")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE secret.txt",
              "TLS: the file is requested inside TLS")
        client.send(b"via tls")
        check(client.recv() == b"ACCEPTED", "TLS: the file is accepted inside TLS")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTIONS_COMPLETED", "TLS: the sync completes inside TLS")
        secret_file = os.path.join(target_dir, "secret.txt")
        check(read_bytes(secret_file) == b"via tls", "TLS: the file content is intact")
        check(client.cmd("STARTTLS") == b"FAILED" and client.read_all() == b"",
              "TLS: a second STARTTLS is rejected and the connection is closed")


def test_unknown_command():
    """ an unknown command gets the exact reply and closes the connection """
    with RawClient() as client:
        client.cmd("TARGET_DIR", "/tmp")
        reply = client.cmd("FOO", "bar")
        check(reply == b"\n 'FOO' unknown command\n\n", f"unknown command reply: {reply!r}")
        data = client.read_all()
        check(data == b"", f"unknown command: the connection is closed (got {data!r})")


def test_snapshot_errors(target_dir):
    """ snapshots that must be rejected """
    with RawClient() as client:
        replies = send_snapshot(client, target_dir, b"{}\n")
        check(all(reply.startswith(b"ACCEPTED") for reply in replies),
              "empty snapshot: the parameters are accepted")
        check(client.recv() == b"ACCEPTED", "empty snapshot (3 bytes): ACCEPTED")
        check(client.cmd("ACTION_REQUEST") == b"ACTIONS_COMPLETED",
              "empty snapshot: ACTIONS_COMPLETED at once")
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        check(client.cmd("ACTION_REQUEST") == b"ACTIONS_COMPLETED",
              "ACTION_REQUEST without any snapshot: ACTIONS_COMPLETED")
    with RawClient() as client:
        send_snapshot(client, target_dir, b"{}\n", md5="0" * 32)
        check(client.recv() == b"WRONG_MD5", "snapshot with a wrong md5: WRONG_MD5")
        data = client.read_all()
        check(data == b"", f"wrong md5 of the snapshot: closed (got {data!r})")
    bad_snapshots = [
        ("not YAML", b"{[not yaml"),
        ("not a mapping", b"just a string\n"),
        ("entry without md5", snapshot_bytes({"a.txt": {"required_sync": "UPDATE", "size": 1}})),
        ("invalid required_sync", snapshot_bytes({"a.txt": {"required_sync": "X"}})),
    ]
    for name, snapshot in bad_snapshots:
        with RawClient() as client:
            send_snapshot(client, target_dir, snapshot)
            data = client.read_all()
            check(data == b"ACCEPTEDFAILED",
                  f"snapshot {name}: ACCEPTED, then FAILED and close (got {data!r})")
    with RawClient() as client:
        send_snapshot(client, target_dir, snapshot_bytes({"../evil.txt": update_entry(b"e")}))
        check(client.recv() == b"ACCEPTED", "path with '..': the snapshot data is accepted")
        check(client.cmd("ACTION_REQUEST") == b"FAILED", "path with '..': FAILED on ACTION_REQUEST")
        data = client.read_all()
        check(data == b"", f"path with '..': the connection is closed (got {data!r})")
        evil_file = os.path.join(os.path.dirname(target_dir), "evil.txt")
        check(not os.path.exists(evil_file), "path with '..': nothing is written outside target")


def detect_windows_server(target_dir):
    """ does the server run on windows? its launch command is 'cmd /c' there """
    global SERVER_IS_WINDOWS  # pylint: disable=global-statement
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        client.cmd("SUB_DIR")
        client.cmd("RUN_COMMAND", '["echo", "hi"]')
        client.cmd("OUTPUT_REQUEST")  # the directory
        SERVER_IS_WINDOWS = b"'cmd'" in client.cmd("OUTPUT_REQUEST")
        if SERVER_IS_WINDOWS:
            print("NOTE: the server runs on windows: cmd /c, CRLF, no file modes")
        client.read_all()


def test_actions(target_dir):
    """ UPDATE, DELETE and a zero-size file in one snapshot """
    stale_file = os.path.join(target_dir, "old", "stale.txt")
    mod_file = os.path.join(target_dir, "mod.txt")
    write_file(stale_file, "stale")
    write_file(mod_file, "old content")
    os.chmod(mod_file, 0o755)
    content = b"hello\n"
    entries = {
        "new.txt": update_entry(content),
        "mod.txt": update_entry(b"new content"),
        "empty.txt": update_entry(b""),
        "old/stale.txt": {"required_sync": "DELETE"},
        "gone.txt": {"required_sync": "DELETE"},
    }
    with RawClient() as client:
        send_snapshot(client, target_dir, snapshot_bytes(entries))
        check(client.recv() == b"ACCEPTED", "snapshot with actions: ACCEPTED")
        client.send(ACTION_REQUEST)
        data = client.recv_until(b"ACCEPTED")
        check(data == b"ACTION_SEND_ME_FILE empty.txtACCEPTED",
              f"zero-size file: request and ACCEPTED one after another (got {data!r})")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_DELETED gone.txt",
              "DELETE of a missing file: ACTION_DELETED")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE mod.txt",
              "UPDATE of an existing file: requested")
        client.send(b"new content")
        check(client.recv() == b"ACCEPTED", "UPDATE of an existing file: ACCEPTED")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE new.txt", "UPDATE of a new file: requested")
        client.send(content)
        check(client.recv() == b"ACCEPTED", "UPDATE of a new file: ACCEPTED")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_DELETED old/stale.txt", "DELETE of a file: ACTION_DELETED")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTIONS_COMPLETED", "all actions done: ACTIONS_COMPLETED")
    new_file = os.path.join(target_dir, "new.txt")
    check(os.path.isfile(new_file) and read_bytes(new_file) == content, "new file: content")
    if not SERVER_IS_WINDOWS:
        check(file_mode(new_file) == 0o644, f"new file: mode 0644 (got {file_mode(new_file):o})")
    check(read_bytes(mod_file) == b"new content", "existing file: content is replaced")
    if not SERVER_IS_WINDOWS:
        mode = file_mode(mod_file)
        check(mode == 0o755, f"existing file: mode is kept (got {mode:o})")
    empty_file = os.path.join(target_dir, "empty.txt")
    check(os.path.isfile(empty_file) and os.path.getsize(empty_file) == 0,
          "zero-size file: created")
    check(not os.path.exists(stale_file) and not os.path.exists(os.path.dirname(stale_file)),
          "deleted file: removed together with the directories that became empty")


def test_skipped_file(target_dir):
    """ files the server can not write are skipped; the session goes on """
    obstacle = os.path.join(target_dir, "skipped.txt")
    # a directory where the file must go: the move fails every time
    os.makedirs(obstacle, exist_ok=True)
    blocker = os.path.join(target_dir, "blocker")
    write_file(blocker, "a file where the directory 'blocker' must be created")
    entries = {
        "after.txt": update_entry(b"after"),
        "blocker/inner.txt": update_entry(b"inner"),
        "skipped.txt": update_entry(b"skipped"),
        "zz-last.txt": update_entry(b"last"),
    }
    with RawClient() as client:
        client.sock.settimeout(30)
        send_snapshot(client, target_dir, snapshot_bytes(entries))
        check(client.recv() == b"ACCEPTED", "skipped file: snapshot ACCEPTED")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE after.txt",
              "skipped file: the first file is requested")
        client.send(b"after")
        check(client.recv() == b"ACCEPTED", "skipped file: the first file is accepted")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE blocker/inner.txt",
              "skipped file: the file without a directory is requested")
        client.send(b"inner")
        reply = client.recv()
        check(reply.startswith(b"SKIPPED could not create the directory"),
              f"skipped file: the directory can not be created -> SKIPPED (got {reply!r})")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE skipped.txt",
              "skipped file: the data of the skipped file is discarded, the next file is requested")
        client.send(b"skipped")
        started = time.time()
        reply = client.recv()
        print(f"  (the retries of the server took {time.time() - started:.1f} sec)")
        check(reply.startswith(b"SKIPPED "),
              f"skipped file: SKIPPED with the reason (got {reply!r})")
        check(time.time() - started >= 7.0,
              "skipped file: the server retries the move (5 attempts) before skipping the file")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE zz-last.txt",
              "skipped file: the session goes on")
        client.send(b"last")
        check(client.recv() == b"ACCEPTED", "skipped file: the next file is accepted")
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTIONS_COMPLETED", "skipped file: ACTIONS_COMPLETED at the end")
    check(os.path.isdir(obstacle), "skipped file: the obstacle is not touched")
    check(read_bytes(blocker) == b"a file where the directory 'blocker' must be created",
          "skipped file: the file that blocks the directory is not touched")
    check(read_bytes(os.path.join(target_dir, "zz-last.txt")) == b"last",
          "skipped file: the next file is written")
    leftovers = [name for name in os.listdir(target_dir) if name.startswith(".bo-")]
    check(not leftovers, "skipped file: no temporary file is left")
    os.rmdir(obstacle)
    os.remove(blocker)


def test_unicode_paths(target_dir):
    """ paths with non-ascii letters: raw utf-8 (the client of bo) and \\u escapes (python) """
    cases = (("raw utf-8", "Müllerberg, Bergland/настройки.txt"), ("escaped", "Grüße/файл.txt"))
    for form, name in cases:
        content = name.encode("utf-8")
        label = f"unicode path ({form})"
        snapshot = yaml.dump({name: update_entry(content)}, indent=2,
                             allow_unicode=form == "raw utf-8")
        with RawClient() as client:
            send_snapshot(client, target_dir, snapshot.encode("utf-8"))
            check(client.recv() == b"ACCEPTED", f"{label}: snapshot ACCEPTED")
            client.send(ACTION_REQUEST)
            check(client.recv() == b"ACTION_SEND_ME_FILE " + name.encode("utf-8"),
                  f"{label}: the file is requested by its name")
            client.send(content)
            check(client.recv() == b"ACCEPTED", f"{label}: ACCEPTED")
            client.send(ACTION_REQUEST)
            check(client.recv() == b"ACTIONS_COMPLETED", f"{label}: ACTIONS_COMPLETED")
        written = os.path.join(target_dir, *name.split("/"))
        check(os.path.isfile(written) and read_bytes(written) == content,
              f"{label}: the file is written inside the directory with non-ascii letters")
    created = sorted(n for n in os.listdir(target_dir) if "denscheid" in n or n.startswith("Gr"))
    check(created == ["Grüße", "Müllerberg, Bergland"],
          f"unicode path: only the directories with the right names are created (got {created})")


def test_file_errors(target_dir):
    """ an upload with a wrong md5 or cut short must not damage anything """
    keep_file = os.path.join(target_dir, "keep.txt")
    write_file(keep_file, "keep")
    os.chmod(keep_file, 0o600)
    with RawClient() as client:
        entries = {"keep.txt": {"required_sync": "UPDATE", "md5": "0" * 32, "size": 6}}
        send_snapshot(client, target_dir, snapshot_bytes(entries))
        client.recv()
        client.send(ACTION_REQUEST)
        check(client.recv() == b"ACTION_SEND_ME_FILE keep.txt", "wrong md5: the file is requested")
        client.send(b"WRONG!")
        check(client.recv() == b"WRONG_MD5", "wrong md5 of a file: WRONG_MD5")
        data = client.read_all()
        check(data == b"", f"wrong md5 of a file: closed without ACTIONS_COMPLETED (got {data!r})")
    check(read_bytes(keep_file) == b"keep" and file_mode(keep_file) == 0o600,
          "wrong md5 of a file: the existing file is not touched")
    cut_file = os.path.join(target_dir, "cut.txt")
    with RawClient() as client:
        entries = {"cut.txt": update_entry(b"0123456789")}
        send_snapshot(client, target_dir, snapshot_bytes(entries))
        client.recv()
        client.send(ACTION_REQUEST)
        client.recv()
        client.send(b"01234")
        client.sock.shutdown(socket.SHUT_WR)
        data = client.read_all()
        check(data == b"WRONG_MD5", f"upload cut short: WRONG_MD5 (got {data!r})")
    check(not os.path.exists(cut_file), "upload cut short: no file is created")
    leftovers = [name for name in os.listdir(target_dir) if name.startswith(".bo-")]
    check(not leftovers, f"no temporary files are left in the target dir (got {leftovers})")


def test_command_errors(target_dir):
    """ wrong order of commands, garbage in the parameters, errors around RUN_COMMAND """
    with RawClient() as client:
        client.send(b"CACHE_SEND 1\n")
        data = client.read_all()
        check(data == b"ACCEPTEDFAILED",
              f"CACHE_SEND without the cache parameters: ACCEPTED, FAILED (got {data!r})")
    for name, value in (("CACHE_SIZE", "abc"), ("SEND_BUFFER_SIZE", "abc")):
        with RawClient() as client:
            client.cmd("TARGET_DIR", target_dir)
            reply = client.cmd(name, value)
            data = client.read_all()
            check(reply == b"FAILED" and data == b"",
                  f"{name} with garbage: FAILED and close (got {reply!r}, {data!r})")
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        check(client.cmd("RUN_COMMAND", "not json") == b"FAILED", "invalid JSON: FAILED")
        check(client.read_all() == b"", "invalid JSON: the connection is closed")
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        client.cmd("SUB_DIR")
        check(client.cmd("RUN_COMMAND", '["echo hi"]') == b"ACCEPTED ['echo hi']",
              "RUN_COMMAND echo")
        check(client.cmd("ACTION_REQUEST") == b"FAILED",
              "not OUTPUT_REQUEST after RUN_COMMAND: FAILED")
        check(client.read_all() == b"", "not OUTPUT_REQUEST after RUN_COMMAND: closed")
    for value in ('"echo hi"', "[]", "[1]"):
        with RawClient() as client:
            client.cmd("TARGET_DIR", target_dir)
            client.cmd("RUN_COMMAND", value)
            reply = client.cmd("OUTPUT_REQUEST")
            expected = b"OUTPUT_FAILED command must be a non-empty array of strings"
            check(reply == expected, f"RUN_COMMAND {value}: OUTPUT_FAILED (got {reply!r})")
            check(client.read_all() == b"", f"RUN_COMMAND {value}: the connection is closed")
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        client.cmd("SUB_DIR", "..")
        client.cmd("RUN_COMMAND", '["echo hi"]')
        reply = client.cmd("OUTPUT_REQUEST")
        check(reply.startswith(b"OUTPUT_FAILED Path must be relative"), f"SUB_DIR '..': {reply!r}")
        check(client.read_all() == b"", "SUB_DIR with '..': the connection is closed")
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        client.cmd("SUB_DIR", "no-such-dir")
        client.cmd("RUN_COMMAND", '["echo hi"]')
        missing = os.path.join(target_dir, "no-such-dir")
        expected = ("OUTPUT_FAILED " + missing + " - not found directory").encode("utf-8")
        check(client.cmd("OUTPUT_REQUEST") == expected, "SUB_DIR with a missing dir: OUTPUT_FAILED")
        check(client.read_all() == b"", "SUB_DIR with a missing dir: the connection is closed")
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        reply = client.cmd("RUN_COMMAND", '["' + "a" * 500 + '"]')
        check(len(reply) == len("ACCEPTED ") + 200, "the echo of RUN_COMMAND is cut to 200 chars")


def test_too_long_command(target_dir):
    """ a command line longer than the limit closes the connection """
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        try:
            client.send(b"RUN_COMMAND [" + b"a" * (2 * 1024 * 1024) + b"]\n")
        except OSError:
            pass  # the server may close the connection while we are still sending
        data = client.read_all()
        check(data is not None and (data == b"" or data.endswith(b"FAILED")),
              f"command longer than 1 MB: the connection is closed (got {data!r})")


def test_remote_command(target_dir):
    """ the full exchange of a remote command and its exit code """
    if not IS_LINUX:
        print("SKIP: the launch command is linux specific")
        return
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        client.cmd("SUB_DIR")
        client.cmd("RUN_COMMAND", '["echo hi"]')
        cwd = target_dir.encode("utf-8")
        launch = launch_repr(["echo hi"]).encode("utf-8")
        expected = [
            b"OUTPUT >>>> Directory: " + cwd + b"\n",  # the lines of the server itself: always LF
            b"OUTPUT >>>> Command: " + launch + b"\n",
            b"OUTPUT >>>> Output: " + launch + b"\n",
            b"OUTPUT hi\n",  # the line of the command (CRLF on windows, normalized by check_output)
            b"OUTPUT_FINISHED 0",
        ]
        for index, message in enumerate(expected):
            reply = client.cmd("OUTPUT_REQUEST")
            check_output(reply, message, f"remote command: message {index}")
        client.sock.settimeout(1.0)
        check(client.read_all() is None, "remote command: the server waits for the client")
    with RawClient() as client:
        client.cmd("TARGET_DIR", target_dir)
        client.cmd("RUN_COMMAND", '["exit 3"]')
        replies = client.read_output()
        last = replies[-1]
        check(last == b"OUTPUT_FINISHED 3", f"exit code of the command (got {last!r})")


def test_two_clients(target_dir):
    """ two clients at the same time do not interfere """
    with RawClient() as first, RawClient() as second:
        send_snapshot(first, target_dir, snapshot_bytes({"first.txt": update_entry(b"first")}))
        send_snapshot(second, target_dir, snapshot_bytes({"second.txt": update_entry(b"second")}))
        check(first.recv() == b"ACCEPTED" and second.recv() == b"ACCEPTED",
              "two clients: both snapshots are accepted")
        first.send(ACTION_REQUEST)
        second.send(ACTION_REQUEST)
        check(first.recv() == b"ACTION_SEND_ME_FILE first.txt",
              "two clients: the 1st gets its action")
        check(second.recv() == b"ACTION_SEND_ME_FILE second.txt",
              "two clients: the 2nd gets its action")
        first.send(b"first")
        second.send(b"second")
        check(first.recv() == b"ACCEPTED" and second.recv() == b"ACCEPTED",
              "two clients: uploads ok")
        first_content = read_bytes(os.path.join(target_dir, "first.txt"))
        second_content = read_bytes(os.path.join(target_dir, "second.txt"))
        check(first_content == b"first" and second_content == b"second",
              "two clients: both files have the right content")
    if not (IS_LINUX or SERVER_IS_WINDOWS):
        return
    if SERVER_IS_WINDOWS:
        slow_command = '["ping", "-n", "2", "127.0.0.1", ">", "NUL", "&", "echo", "slow"]'
    else:
        slow_command = '["sleep 1; echo slow"]'
    with RawClient() as slow, RawClient() as fast:
        slow.cmd("TARGET_DIR", target_dir)
        slow.cmd("RUN_COMMAND", slow_command)
        slow.read_output(max_lines=3)
        fast.cmd("TARGET_DIR", target_dir)
        fast.cmd("RUN_COMMAND", '["echo fast"]')
        fast.read_output(max_lines=3)
        check_output(fast.cmd("OUTPUT_REQUEST"), b"OUTPUT fast\n",
                     "two clients: the 2nd command runs while the 1st one is still running")
        check_output(slow.cmd("OUTPUT_REQUEST"), b"OUTPUT slow\n",
                     "two clients: the 1st command finishes")
        check(slow.read_output()[-1] == b"OUTPUT_FINISHED 0"
              and fast.read_output()[-1] == b"OUTPUT_FINISHED 0", "two clients: both are finished")


def test_server_alive(target_dir):
    """ the server still works after all the error cases """
    with RawClient() as client:
        send_snapshot(client, target_dir, snapshot_bytes({"alive.txt": update_entry(b"yes")}))
        client.recv()
        client.send(ACTION_REQUEST)
        requested = client.recv()
        client.send(b"yes")
        check(requested == b"ACTION_SEND_ME_FILE alive.txt" and client.recv() == b"ACCEPTED",
              "the server works after all the error cases")


def tls_client_context(cert=None, key=None):
    """ a TLS context of a raw client: with the given certificate (a client identity) or without """
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE  # the fingerprint / public key is checked instead
    if cert:
        context.load_cert_chain(cert, key)
    return context


def make_identity(directory, name):
    """ a key and a self-signed certificate made with the openssl command line.
        Return (cert, key) """
    cert = os.path.join(directory, name + ".crt")
    key = os.path.join(directory, name + ".key")
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", cert,
         "-days", "30", "-subj", "/CN=" + name],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
    return cert, key


def starttls(client, cert=None, key=None):
    """ STARTTLS on the raw client and the TLS handshake; return the welcome lines before it """
    lines = client.welcome.decode("utf-8", errors="replace").split("\n")
    if client.cmd("STARTTLS") != b"OK":
        return lines
    try:
        client.sock = tls_client_context(cert, key).wrap_socket(client.sock)
    except ssl.SSLError:
        pass  # the server refused the client: the caller sees it on the next command
    return lines


def prepare_mtls(server_bo_home):
    """ authorized_keys of the server with the public key of a fresh client identity.
        Return ((known cert, key), (unknown cert, key)) or None without the 'openssl' command """
    openssl = shutil.which("openssl")
    if not openssl:
        return None
    identities = os.path.join(TMP_TEST, "mtls")
    os.makedirs(identities, exist_ok=True)
    known = make_identity(identities, "known-client")
    unknown = make_identity(identities, "unknown-client")
    public_key = subprocess.run([openssl, "x509", "-in", known[0], "-pubkey", "-noout"],
                                check=True, stdout=subprocess.PIPE, timeout=30).stdout.decode()
    authorized_keys = os.path.join(server_bo_home, "authorized_keys")
    write_file(authorized_keys, "# a raw client of the test\n" + public_key)
    return known, unknown


def test_mtls_without_certificate(target_dir):
    """ a client without a certificate is refused """
    with RawClient() as client:
        lines = starttls(client)
        check("MTLS" in lines, "MTLS is announced in the welcome when authorized_keys exists")
        refused = False
        try:
            refused = not client.cmd("TARGET_DIR", target_dir).startswith(b"ACCEPTED")
        except (ssl.SSLError, OSError):
            refused = True  # the server refused already during the handshake
        check(refused, "MTLS: a client without a certificate is refused")


def test_mtls_with_certificate(identity, target_dir, authorized):
    """ a client with an authorized key works inside TLS; with another key it is refused """
    with RawClient() as client:
        starttls(client, identity[0], identity[1])
        first = client.cmd("TARGET_DIR", target_dir)
        if not authorized:
            refused = first.startswith(b"FAILED") and client.read_all() == b""
            check(refused, f"MTLS: a client whose key is not in authorized_keys is refused "
                           f"(got {first!r})")
            return
        accepted = first.startswith(b"ACCEPTED")
        check(accepted, f"MTLS: a client with an authorized key works inside TLS (got {first!r})")
        snapshot = snapshot_bytes({"secret.txt": update_entry(b"mtls")})
        send_snapshot(client, target_dir, snapshot)
        accepted = client.recv() == b"ACCEPTED"
        check(accepted, "MTLS: the snapshot is accepted inside TLS")
        client.send(ACTION_REQUEST)
        client.recv()
        client.send(b"mtls")
        accepted = client.recv() == b"ACCEPTED"
        check(accepted, "MTLS: the file is accepted inside TLS")
        client.send(ACTION_REQUEST)
        completed = client.recv() == b"ACTIONS_COMPLETED"
        check(completed, "MTLS: the sync completes inside TLS")


def test_mtls(server_bo_home, target_dir):
    """ with authorized_keys every connection has to show the certificate of one of its keys.
        Must be the last test: it switches the server to client certificates """
    identities = prepare_mtls(server_bo_home)
    if identities is None:
        print("SKIP: the 'openssl' command is needed for client identities")
        return
    known, unknown = identities
    try:
        test_mtls_without_certificate(target_dir)
        test_mtls_with_certificate(known, target_dir, True)
        test_mtls_with_certificate(unknown, target_dir, False)
    finally:
        os.remove(os.path.join(server_bo_home, "authorized_keys"))


def main():
    """ run all tests, exit code 0 if all passed """
    print("=== bo server protocol conformance test ===")
    if not os.path.isfile(BO_CMD[-1]):
        print("ERROR: bo not found at", BO_CMD[-1], "(build it: ./build_simple.sh)")
        sys.exit(1)

    target_dir, server_cwd = prepare_tmp_dir(TMP_TEST, "target", "server_cwd")
    env = os.environ.copy()
    env["BO_HOME"] = os.path.join(TMP_TEST, "bo_home")

    with bo_server(server_cwd, env):
        test_welcome_and_params(target_dir)
        detect_windows_server(target_dir)
        test_starttls(target_dir)
        test_unknown_command()
        test_snapshot_errors(target_dir)
        test_actions(target_dir)
        test_skipped_file(target_dir)
        test_unicode_paths(target_dir)
        test_file_errors(target_dir)
        test_command_errors(target_dir)
        test_too_long_command(target_dir)
        test_remote_command(target_dir)
        test_two_clients(target_dir)
        test_server_alive(target_dir)
        test_mtls(os.path.join(TMP_TEST, "bo_home"), target_dir)
        check(not os.path.exists(os.path.join(server_cwd, "test")),
              "the server does not leave a 'test' file in its working directory")
    sys.exit(finish(TMP_TEST))


if __name__ == "__main__":
    main()
