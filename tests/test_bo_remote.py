#!/usr/bin/env python3
"""
End-to-end tests for bo: remote commands, error handling and CLI.

The client talks to the server through a small TCP proxy (it can corrupt an uploaded
file, so TLS is switched off for this client: the proxy must see the protocol). Covered:
  - remote run: arguments, quoted arguments, long command, long output line, exit code
  - sync: corrupted upload (WRONG_MD5) keeps the old file on the server, next sync retries
  - sync: empty directories are removed on the server, 'Changes' counter
  - server answers FAILED and closes the connection on: invalid cache entry,
    path with '..', non-YAML cache
  - a command stack runs all its commands (remote-run + local)
  - CLI from a subdirectory and without an initialized directory
  - the server does not leave a 'test' file in its working directory

Run:
    python3 test_bo_remote.py
"""

import os
import sys
import hashlib
import shutil
import socket
import subprocess
import threading
import time

import yaml

from bo_test_utils import SERVER_PORT, bo_server, check, finish, prepare_tmp_dir, read_bytes
from test_bo_sync import BO_CMD, write_file, write_test_config

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
TMP_TEST = os.path.join(SCRIPT_DIR, "tmp_test_bo_remote")

TAP_PORT = 4320  # the clients connect here (proxy to SERVER_PORT)


def run_bo(args, cwd, env, stdin_text=None):
    """ run bo, return (exit code, stdout + stderr decoded); exit code -1 on a timeout """
    stdin_bytes = stdin_text.encode("utf-8") if stdin_text is not None else None
    try:
        proc = subprocess.run(
            BO_CMD + args,
            cwd=cwd,
            env=env,
            input=stdin_bytes,
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=60,
        )
    except subprocess.TimeoutExpired:
        return -1, "<timeout: bo did not finish in 60 seconds>"
    return proc.returncode, proc.stdout.decode("utf-8", errors="replace")


def load_config(env):
    """ load config.yml from the isolated BO_HOME """
    return yaml.safe_load(read_bytes(os.path.join(env["BO_HOME"], "config.yml")).decode("utf-8"))


class BoTap:
    """ TCP proxy: client -> server. Can corrupt the first byte of an uploaded file """

    def __init__(self, listen_port, target_port):
        self.__target_port = target_port
        self.__corrupt_file = None
        self.__armed = False
        self.__lock = threading.Lock()
        self.__srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.__srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.__srv.bind(("127.0.0.1", listen_port))
        self.__srv.listen(8)
        threading.Thread(target=self.__accept_loop, daemon=True).start()

    def set_corrupt_file(self, name):
        """ name of the file whose upload must be corrupted (None disables it) """
        with self.__lock:
            self.__corrupt_file = name
            self.__armed = False

    def stop(self):
        """ stop listening """
        self.__srv.close()

    def __accept_loop(self):
        while True:
            try:
                cli_sock, _ = self.__srv.accept()
            except OSError:
                break
            srv_sock = socket.create_connection(("127.0.0.1", self.__target_port), timeout=10)
            threading.Thread(
                target=self.__forward, args=(cli_sock, srv_sock, True), daemon=True
            ).start()
            threading.Thread(
                target=self.__forward, args=(srv_sock, cli_sock, False), daemon=True
            ).start()

    def __forward(self, src, dst, from_client):
        try:
            while True:
                data = src.recv(65536)
                if not data:
                    break
                with self.__lock:
                    if not from_client and self.__corrupt_file:
                        marker = ("ACTION_SEND_ME_FILE " + self.__corrupt_file).encode("utf-8")
                        if marker in data:
                            self.__armed = True
                    if from_client and self.__armed:
                        self.__armed = False
                        data = bytes([data[0] ^ 0xFF]) + data[1:]
                dst.sendall(data)
        except OSError:
            pass
        finally:
            try:
                dst.shutdown(socket.SHUT_WR)
            except OSError:
                pass


def raw_sync_session(target_dir, snapshot, cache_md5=None):
    """ act as a raw client: send the snapshot and one ACTION_REQUEST.
        Return (all bytes received after the welcome, did the server close the connection) """
    sock = socket.create_connection(("127.0.0.1", TAP_PORT), timeout=10)
    received = b""
    try:
        sock.recv(1024)  # welcome
        params = [
            ("TARGET_DIR", target_dir),
            ("CACHE_MD5", cache_md5 or hashlib.md5(snapshot).hexdigest()),
            ("CACHE_SIZE", str(len(snapshot))),
            ("SEND_BUFFER_SIZE", "512"),
            ("CACHE_SEND", "1"),
        ]
        for name, value in params:
            sock.sendall((name + " " + value + "\n").encode("utf-8"))
            received += sock.recv(1024)
        sock.sendall(snapshot)
        received += sock.recv(1024)
        sock.sendall(b"ACTION_REQUEST\n")
        while True:
            data = sock.recv(1024)
            if not data:
                return received, True
            received += data
    except socket.timeout:
        return received, False
    finally:
        sock.close()


def test_remote_run(workdir, env):
    """ remote run: arguments, quoting, long command, long output line, exit code """
    code, out = run_bo(["remote", "run", "echo", "ARG1", "ARG2"], workdir, env)
    check(code == 0 and "ARG1 ARG2\n" in out, "remote run passes several arguments")
    code, out = run_bo(["remote", "run", "echo", "a b", "c"], workdir, env)
    check(code == 0 and "a b c\n" in out, "remote run quotes arguments with spaces")
    code, out = run_bo(["remote", "run", "exit 3"], workdir, env)
    check(code == 3, f"remote run returns the exit code of the remote command (got {code})")
    long_word = "a" * 1500
    code, out = run_bo(["remote", "run", "echo " + long_word], workdir, env)
    check(code == 0 and (long_word + "\n") in out,
          "remote run with a command longer than 1024 bytes")
    code, out = run_bo(
        ["remote", "run", "head -c 20000 /dev/zero | tr '\\0' a"], workdir, env)
    long_line = "a" * 20000
    check(code == 0 and long_line in out and (long_line + "a") not in out,
          "remote run with an output line longer than 4096 bytes")
    code, out = run_bo(["remote", "run", "printf '\\xff\\xfe'"], workdir, env)
    check(code == 0 and "Traceback" not in out, "remote run with a non-utf8 output")


def test_sync_corrupted_upload(workdir, target_dir, env, tap):
    """ a corrupted upload must not damage the file on the server """
    target_file = os.path.join(target_dir, "hello.txt")
    time.sleep(1.1)
    write_file(os.path.join(workdir, "hello.txt"), "corrupted attempt\n")
    tap.set_corrupt_file("hello.txt")
    code, out = run_bo(["sync"], workdir, env)
    tap.set_corrupt_file(None)
    check(code != 0 and "WRONG_MD5" in out, "sync reports WRONG_MD5 on a corrupted upload")
    check(read_bytes(target_file) == b"hello world\n",
          "the old file is kept on the server after WRONG_MD5")
    leftovers = [name for name in os.listdir(target_dir) if name.startswith(".bo-")]
    check(not leftovers, "no temporary files are left in the target dir")
    code, out = run_bo(["sync"], workdir, env)
    check(code == 0 and read_bytes(target_file) == b"corrupted attempt\n",
          "the next sync retries the file")


def test_sync_dirs_and_counter(workdir, target_dir, env):
    """ empty directories are removed on the server; 'Changes' counts modified files """
    write_file(os.path.join(workdir, "sub", "deep", "deep.txt"), "deep\n")
    code, out = run_bo(["sync"], workdir, env)
    deep_file = os.path.join(target_dir, "sub", "deep", "deep.txt")
    check(code == 0 and os.path.isfile(deep_file), "sync creates nested directories")
    time.sleep(1.1)
    shutil.rmtree(os.path.join(workdir, "sub", "deep"))
    code, out = run_bo(["sync"], workdir, env)
    check(code == 0 and not os.path.exists(os.path.join(target_dir, "sub")),
          "empty directories are removed on the server after delete")
    time.sleep(1.1)
    write_file(os.path.join(workdir, "hello.txt"), "hello v2\n")
    code, out = run_bo(["sync"], workdir, env)
    check(code == 0 and "Changes:  1 ," in out, "Changes counts a modified file")


def test_sync_skipped_file(workdir, target_dir, env):
    """ files the server can not write are skipped and listed with the reasons at the end
        (exit code 7); the next sync sends them again """
    write_file(os.path.join(workdir, "skipped.txt"), "to be synced\n")
    obstacle = os.path.join(target_dir, "skipped.txt")
    os.makedirs(obstacle)  # a directory where the file must go: the move fails every time
    write_file(os.path.join(workdir, "blocker", "inner.txt"), "inner\n")
    blocker = os.path.join(target_dir, "blocker")
    write_file(blocker, "a file where the directory must be\n")
    write_file(os.path.join(workdir, "zz-last.txt"), "last\n")
    started = time.time()
    code, out = run_bo(["sync"], workdir, env)
    print(f"  (the retries of the server took {time.time() - started:.1f} sec)")
    tail = out[-500:]
    summary = out[out.find("ERROR (7)"):] if "ERROR (7)" in out else ""
    header = "ERROR (7) Sync failed: 2 file(s) could not be written on the server:"
    check(code == 7 and summary.startswith(header),
          f"sync exits with 7 and lists the skipped files at the end (got {code}: {tail!r})")
    listed = ("skipped.txt: could not replace the file:" in summary
              and "blocker/inner.txt: could not create the directory" in summary)
    check(listed, "every skipped file is listed with its reason")
    check(time.time() - started >= 7.0, "the server retries the move before skipping the file")
    check(os.path.isdir(obstacle) and os.path.isfile(blocker), "the obstacles are not touched")
    check(read_bytes(os.path.join(target_dir, "zz-last.txt")) == b"last\n",
          "the files after the skipped ones are synced")
    leftovers = [name for name in os.listdir(target_dir) if name.startswith(".bo-")]
    check(not leftovers, "no temporary files are left in the target dir")
    code, out = run_bo(["sync"], workdir, env)
    check(code == 7 and "2 file(s) could not be written" in out,
          "the skipped files are sent again by the next sync")
    os.rmdir(obstacle)
    os.remove(blocker)
    code, out = run_bo(["sync"], workdir, env)
    synced = (read_bytes(obstacle) == b"to be synced\n"
              and read_bytes(os.path.join(target_dir, "blocker", "inner.txt")) == b"inner\n")
    check(code == 0 and synced, "the files are synced once the obstacles are gone")
    if not sys.platform.startswith("win") and os.geteuid() != 0:
        readonly = os.path.join(target_dir, "readonly")
        os.makedirs(readonly)
        write_file(os.path.join(workdir, "readonly", "file.txt"), "read only\n")
        os.chmod(readonly, 0o555)
        try:
            code, out = run_bo(["sync"], workdir, env)
        finally:
            os.chmod(readonly, 0o755)
        check(code == 7 and "readonly/file.txt: Could not create a temporary file in" in out,
              "a directory where nothing can be created: the file is skipped with the reason")


def test_sync_unicode_paths(workdir, target_dir, env):
    """ directories and files with non-ascii letters in their names are synced like any others """
    relative = os.path.join("MyApplication", "Müllerberg, Bergland", "настройки.txt")
    write_file(os.path.join(workdir, relative), "привет\n")
    write_file(os.path.join(workdir, "Grüße.txt"), "hello\n")
    target_file = os.path.join(target_dir, relative)
    code, out = run_bo(["sync"], workdir, env)
    synced = (read_bytes(target_file) == "привет\n".encode("utf-8")
              and read_bytes(os.path.join(target_dir, "Grüße.txt")) == b"hello\n")
    check(code == 0 and synced, f"files with non-ascii names are synced (exit {code})")
    code, out = run_bo(["sync"], workdir, env)
    check(code == 0 and "Changes:  0 ," in out, "the mtimes of such files survive the cache file")
    time.sleep(1.1)
    write_file(os.path.join(workdir, relative), "привет v2\n")
    code, out = run_bo(["sync"], workdir, env)
    changed = read_bytes(target_file) == "привет v2\n".encode("utf-8")
    check(code == 0 and "Changes:  1 ," in out and changed,
          "a change of such a file is noticed and synced")


def test_server_rejects_bad_cache(target_dir):
    """ the server answers FAILED and closes the connection on a bad snapshot """
    bad_entry = yaml.dump({"hello.txt": {"required_sync": "UPDATE", "size": 5}}).encode("utf-8")
    received, closed = raw_sync_session(target_dir, bad_entry)
    check(b"FAILED" in received and closed, "cache entry without md5 -> FAILED + close")
    evil = yaml.dump({
        "../evil.txt": {"required_sync": "UPDATE", "md5": "0" * 32, "size": 5,
                        "last_modify": 1.0, "last_modify_formatted": "x", "version": 0}
    }).encode("utf-8")
    received, closed = raw_sync_session(target_dir, evil)
    evil_file = os.path.join(os.path.dirname(target_dir), "evil.txt")
    check(b"FAILED" in received and closed and not os.path.exists(evil_file),
          "path with '..' -> FAILED + close, nothing written outside target dir")
    received, closed = raw_sync_session(target_dir, b"{[not yaml")
    check(b"FAILED" in received and closed, "non-YAML cache -> FAILED + close")


def test_command_stack(workdir, env):
    """ a configured command runs all its steps """
    marker = os.path.join(workdir, "local_marker.txt")
    code, out = run_bo(["config", "command", "build"], workdir, env,
                       stdin_text="remote-run: echo remote-one\nlocal: touch local_marker.txt\n\n")
    check(code == 0 and "Done." in out, "config command creates a command")
    code, out = run_bo(["build"], workdir, env)
    check(code == 0 and "remote-one\n" in out, "command stack runs remote-run")
    check(os.path.isfile(marker), "command stack runs local after remote-run")
    if os.path.isfile(marker):
        os.remove(marker)
    never = os.path.join(workdir, "never.txt")
    code, out = run_bo(["config", "command", "failbuild"], workdir, env,
                       stdin_text="remote-run: exit 5\nlocal: touch never.txt\n\n")
    check(code == 0, "config command creates a failing command")
    code, out = run_bo(["failbuild"], workdir, env)
    check(code != 0 and "ERROR (703)" in out and not os.path.exists(never),
          "command stack stops after a failed remote command")


def test_cli_subdir(workdir, env):
    """ config command / remove-command work from a subdirectory of the project """
    subdir = os.path.join(workdir, "sub")
    os.makedirs(subdir, exist_ok=True)
    code, out = run_bo(["config", "command", "subcmd"], subdir, env,
                       stdin_text="local: echo from-sub\n\n")
    check(code == 0 and "Traceback" not in out, "config command works from a subdirectory")
    cfg = load_config(env)
    cmds = cfg["workdirs"][workdir].get("commands", {})
    check("subcmd" in cmds and subdir not in cfg["workdirs"],
          "the command is saved in the project root, not in the subdirectory")
    code, out = run_bo(["config", "remove-command", "subcmd"], subdir, env)
    cfg = load_config(env)
    check(code == 0 and "subcmd" not in cfg["workdirs"][workdir].get("commands", {}),
          "config remove-command works from a subdirectory")


def test_cli_not_initialized(env):
    """ clean errors (no traceback) in a directory that is not initialized """
    empty_dir = os.path.join(TMP_TEST, "not_initialized")
    os.makedirs(empty_dir, exist_ok=True)
    code, out = run_bo(["config", "deinit"], empty_dir, env)
    check(code == 5 and "ERROR (5)" in out and "Traceback" not in out,
          "config deinit without init -> error 5")
    code, out = run_bo(["remote", "run", "echo", "hi"], empty_dir, env)
    check(code == 6 and "ERROR (6)" in out and "Traceback" not in out,
          "remote run without init -> error 6")


def main():
    """ run all tests, exit code 0 if all passed """
    print("=== bo remote/CLI end-to-end test ===")
    if not os.path.isfile(BO_CMD[-1]):
        print("ERROR: bo not found at", BO_CMD[-1], "(build it: ./build_simple.sh)")
        sys.exit(1)

    workdir, target_dir, bo_home, server_cwd = prepare_tmp_dir(
        TMP_TEST, "work", "target", "bo_home", "server_cwd")
    env = os.environ.copy()
    env["BO_HOME"] = bo_home
    write_test_config(workdir, target_dir, bo_home, port=TAP_PORT, tls="off")
    write_file(os.path.join(workdir, "hello.txt"), "hello world\n")

    tap = BoTap(TAP_PORT, SERVER_PORT)
    try:
        with bo_server(server_cwd, env):
            if check(run_bo(["sync"], workdir, env)[0] == 0, "first sync"):
                code, out = run_bo(["sync"], workdir, env)
                check(code == 0 and "Changes:  0 ," in out and "Updated 0/0" in out,
                      "a sync without changes has nothing to do (the mtimes survive the cache)")

                test_remote_run(workdir, env)
                test_sync_corrupted_upload(workdir, target_dir, env, tap)
                test_sync_dirs_and_counter(workdir, target_dir, env)
                test_sync_skipped_file(workdir, target_dir, env)
                test_sync_unicode_paths(workdir, target_dir, env)
                test_server_rejects_bad_cache(target_dir)
                test_command_stack(workdir, env)
                test_cli_subdir(workdir, env)
                test_cli_not_initialized(env)
                check(not os.path.exists(os.path.join(server_cwd, "test")),
                      "server does not leave a 'test' file in its working directory")
    finally:
        tap.stop()
    sys.exit(finish(TMP_TEST))


if __name__ == "__main__":
    main()
