#!/usr/bin/env python3
##################################################################################
#
# bo v0.2.2
#
# ______
# ___  /_______    ____________  _______________
# __  __ \  __ \   __  ___/_  / / /_  __ \  ___/
# _  /_/ / /_/ /   _(__  )_  /_/ /_  / / / /__
# /_.___/\____/    /____/ _\__, / /_/ /_/\___/
#                         /____/
#
# MIT License
#
# Copyright (c) 2025-2026 Evgenii Sopov
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#
# Original repository: https://github.com/sea5kg/bo
#
##################################################################################

""" The scenario of the cache of the files of the server: what the server keeps about the files
it has, in its SQLite base (bo-server-cache-files.sqlite next to its settings). What was the
'cache of the files of the server' of test_bo_remote in C++ """

import hashlib
import sys
import time
from contextlib import closing

from ..utils_bo_commands import hash_of_key
from ..utils_bo_scenario import Scenario, ScenarioConfig, fingerprint, run_all, said, server_cache
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()
SCANNED = "made/on/the/server.txt"  # a file that was on the disk before the first connection


def md5(data):
    """md5 of the bytes, as the cache keeps it"""
    return hashlib.md5(data).hexdigest()


def rows_of(s, cache):
    """(path, md5, size, client, updated_at) of every file of the target directory in the cache"""
    query = "SELECT path, md5, size, client, updated_at FROM files WHERE target_dir = ?"
    return cache.execute(query, (s.server_dir(),)).fetchall()


def client_in_cache(s):
    """ How the machine of the client is named in the cache: the hash of its public key — of the
    key of X25519 with the own crypto, of the certificate with TLS """
    if s.tls_impl == "self-crypto":
        return fingerprint(s.home / "id-x25519.pub")
    return hash_of_key((s.home / "id.pub").read_text(encoding="utf-8"))


def rows_after_the_scan(s, cache):
    """ The rows of the target directory once the scan of the disk has read the file that was
    there before the first connection (the scan goes aside from the connection: a moment) """
    for _ in range(50):
        rows = rows_of(s, cache)
        if any(row[0] == SCANNED for row in rows):
            return rows
        time.sleep(0.1)
    return rows


def check_synchronized(s, rows, client):
    """ Every file of the project is in the cache with its md5, its size, the time and the
    machine that sent it; the file of the disk is there without a client; nothing else is """
    by_path = {row[0]: row for row in rows}
    files = [path for path in s.project.path.rglob("*") if path.is_file()]
    for path in files:
        data = path.read_bytes()
        row = by_path.get(path.relative_to(s.project.path).as_posix())
        assert row is not None, (path, rows)
        assert row[1] == md5(data) and row[2] == len(data), (path, row)
        assert row[3] == client and len(row[4]) == 19, (path, row)
    scanned = by_path.get(SCANNED)
    assert scanned is not None and scanned[1] == md5(b"not from bo\n") and scanned[3] == "", scanned
    assert len(rows) == len(files) + 1, rows


def test_server_cache_of_the_files():
    """The cache of the files of the server knows one target directory — the one that was given;
    every synchronized file is in it with its md5, its size, the time and the machine that sent
    it; a file that was on the disk before the first connection is read by the scan, without a
    client, and nothing else is in the cache; a changed file gets its new md5 and a later time,
    a deleted one is gone"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-cache")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello world\n", "src/main.cpp": "int main() {}\n"})
        s.server.write({SCANNED: "not from bo\n"})
        s.bo("sync")
        client = client_in_cache(s)
        with closing(server_cache(s)) as cache:
            targets = [row[0] for row in cache.execute("SELECT target_dir FROM targets")]
            assert targets == [s.server_dir()], targets
            rows = rows_after_the_scan(s, cache)
            check_synchronized(s, rows, client)
            before = {row[0]: row[4] for row in rows}["hello.txt"]
            time.sleep(1.1)
            s.project.write({"hello.txt": "hello v5\n"})
            s.project.remove("src/main.cpp")
            synced = s.bo("sync")
            assert synced.returncode == 0, said(synced)
            changed = {row[0]: row for row in rows_of(s, cache)}
            hello = changed.get("hello.txt")
            assert hello is not None and hello[1] == md5(b"hello v5\n") and hello[4] > before, hello
            assert hello[3] == client and "src/main.cpp" not in changed, hello


if __name__ == "__main__":
    sys.exit(run_all(globals()))
