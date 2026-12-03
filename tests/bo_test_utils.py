#!/usr/bin/env python3
"""
Shared helpers for the end-to-end tests of bo (test_bo_remote.py, test_bo_tls.py).
Not a test itself. The conformance test of the protocol is written in C++ (src/tests/).
"""

import contextlib
import os
import shutil
import subprocess

from test_bo_sync import SERVER_CMD, drain_output, stop_server, wait_port

SERVER_HOST = "127.0.0.1"
SERVER_PORT = 4319  # 'bo server' always listens here

FAILS = []
SERVER_OUTPUT = []  # lines printed by the server (shown when a test fails)


def check(cond, msg):
    """ print OK/FAIL and remember failures """
    print(("OK: " if cond else "FAIL: ") + msg)
    if not cond:
        FAILS.append(msg)
    return cond


def read_bytes(path):
    """ return content of a file as bytes """
    with open(path, "rb") as file_obj:
        return file_obj.read()


def prepare_tmp_dir(path, *subdirs):
    """ recreate the temporary directory with the given subdirectories,
        return the tuple of their paths (in the same order) """
    if os.path.isdir(path):
        shutil.rmtree(path, ignore_errors=True)
    os.makedirs(path)
    result = tuple(os.path.join(path, name) for name in subdirs)
    for subdir in result:
        os.makedirs(subdir, exist_ok=True)
    return result


@contextlib.contextmanager
def bo_server(server_cwd, env):
    """ start 'bo server' in a subprocess, wait until it accepts connections and stop it on exit.
        If the server did not start, a failure is recorded and None is yielded """
    proc = subprocess.Popen(  # pylint: disable=consider-using-with
        SERVER_CMD + ["server"],
        cwd=server_cwd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    drain_output(proc, SERVER_OUTPUT)
    started = wait_port(SERVER_HOST, SERVER_PORT, timeout=5.0)
    try:
        if started and proc.poll() is not None:
            # the port was answered, but by somebody else: our server exited (bind failed?)
            started = False
            print("ERROR: the server exited at once - is another server listening on the port?")
        if not started:
            if proc.poll() is None:
                print("ERROR: server did not start")
            print("".join(SERVER_OUTPUT[-20:]))
            FAILS.append("server did not start")
            yield None
        else:
            yield proc
    finally:
        if started:
            stop_server(proc)
        else:
            proc.kill()
            proc.stdout.close()
            proc.wait()


def finish(tmp_dir):
    """ remove the temporary directory, print the summary, return the exit code """
    shutil.rmtree(tmp_dir, ignore_errors=True)
    print()
    if FAILS:
        if SERVER_OUTPUT:
            print("--- server output (last lines) ---")
            print("".join(SERVER_OUTPUT[-30:]), end="")
        print(f"=== FAILED: {len(FAILS)} check(s) ===")
        for msg in FAILS:
            print("  - " + msg)
        return 1
    print("=== ALL TESTS PASSED ===")
    return 0
