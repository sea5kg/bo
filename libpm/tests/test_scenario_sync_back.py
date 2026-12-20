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

""" The scenarios of 'bo sync back': from the server to here — what a build made there (a binary
file too), a file changed on the server, one deleted; a change of this machine that was not sent
yet; -f; the paths; the mistakes. What was the 'sync back' of test_bo_remote in C++ """

import sys
import time

from ..utils_bo_scenario import Scenario, ScenarioConfig, run_all, said
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()


def test_sync_back():
    """'bo sync back': the files made on the server are taken (a binary one too), a file changed
    there overwrites the one here that did not change; a file changed here and not sent yet is
    left alone and named ('Not taken'); a file that is not on the server any more stays here;
    after it the cache is in step with the server; '-f' makes the version of the server win; when
    everything is taken already there is nothing to do, and what was taken is not sent back"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-back")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n", "difftest/added.txt": "added\n", "lstest/a.txt": "abc\n"})
        s.bo("sync")
        # what happened on the server: a build made files (a binary one too), a file was changed, one deleted
        s.server.write({"back/result.txt": "built on the server\n"})
        (s.server.path / "back/sub").mkdir()
        (s.server.path / "back/sub/data.bin").write_bytes(b"bin\x00\x01\x02data\n")
        hello = s.server.path / "hello.txt"
        hello.write_text("from the server\n", encoding="utf-8")
        (s.server.path / "lstest/a.txt").unlink()
        time.sleep(1.1)  # a change of this machine that was not sent yet
        s.project.write({"difftest/added.txt": "changed here\n"})
        conflict = s.project.path / "difftest/added.txt"

        taken = s.bo("sync", "back")
        out = said(taken)
        assert "Downloaded 3/3" in out and "GET FILE " in out, out
        assert (s.project.path / "back/result.txt").read_text(encoding="utf-8") == "built on the server\n"
        assert (s.project.path / "back/sub/data.bin").read_bytes() == b"bin\x00\x01\x02data\n"
        assert hello.read_text(encoding="utf-8") == "from the server\n"
        assert conflict.read_text(encoding="utf-8") == "changed here\n"  # not sent yet: left alone and named
        assert "Not taken" in out and "difftest/added.txt" in out, out
        assert (s.project.path / "lstest/a.txt").is_file()  # not on the server any more: stays here

        # after 'bo sync back' the cache is in step with the server: only the unsent change is left
        diff = s.bo("diff", ok=False)
        out = diff.stdout
        assert diff.returncode == 1 and "modified:    difftest/added.txt" in out, out
        assert "hello.txt" not in out and "result.txt" not in out, out
        forced = s.bo("sync", "back", "-f", "difftest/added.txt")
        out = said(forced)
        assert "Downloaded 1/1" in out and "Not taken" not in out, out
        assert conflict.read_text(encoding="utf-8") == "added\n"  # the version of the server wins
        nothing = s.bo("sync", "back")
        out = said(nothing)
        assert "Downloaded" not in out and "Not taken" not in out, out
        assert "Nothing to synchronize" in s.bo("diff").stdout  # what was taken is not sent back


def test_sync_back_paths():
    """The path of 'bo sync back': '.' in a subdirectory takes only the files under it; a
    directory its files; the path may be one of a file that is not here yet; the first word may
    be the server; a path that is neither here nor on the server is exit code 8 with the reason,
    one outside the project 14, too many words: the usage, exit code 3"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-back-path")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        s.server.write({"back/result.txt": "built on the server\n", "back/sub/data.bin": "data\n"})
        s.bo("sync", "back")  # the directory and its subdirectory exist here from now on
        s.server.write({"back/sub/another.txt": "another\n", "back/later.txt": "later\n",
                        "back/only-there.txt": "only there\n"})
        here = s.project.path / "back"

        dot = s.bo("sync", "back", ".", cwd=here / "sub")
        out = said(dot)
        assert ">only: back/sub/" in out, out
        assert (here / "sub/another.txt").read_text(encoding="utf-8") == "another\n"
        assert not (here / "later.txt").exists()
        directory = s.bo("sync", "back", "back")
        assert ">only: back/ (the directory)" in said(directory), said(directory)
        assert (here / "later.txt").read_text(encoding="utf-8") == "later\n"
        s.bo("sync", "back", "back/only-there.txt")  # the path may be one of a file that is not here yet
        assert (here / "only-there.txt").read_text(encoding="utf-8") == "only there\n"
        named = s.bo("sync", "back", "base", "back")  # the first word may be the server
        assert ">only: back/ (the directory)" in said(named), said(named)

        no_path = s.bo("sync", "back", "no-such-thing", ok=False)
        out = said(no_path)
        assert no_path.returncode == 8 and "did not list its files" in out and "not found" in out, out
        outside = s.bo("sync", "back", "../../../elsewhere", cwd=here / "sub", ok=False)
        assert outside.returncode == 14, said(outside)
        many = s.bo("sync", "back", "a", "b", "c", ok=False)
        assert many.returncode == 3 and "Usage: bo sync back" in said(many), said(many)


if __name__ == "__main__":
    sys.exit(run_all(globals()))
