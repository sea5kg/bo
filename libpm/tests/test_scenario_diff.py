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


""" The scenario of 'bo diff': what 'bo sync' would do now, without touching the server. What was
the 'bo diff' of test_bo_remote in C++ """

import sys
import time

from ..utils_bo_scenario import Scenario, ScenarioConfig, run_all, said
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()


def test_diff():
    """'bo diff': after a sync nothing to do (exit code 0); the new, the modified and the removed
    files listed with the summary (exit code 1); in a subdirectory of the project that directory
    only; it does not touch the server and does not change the cache: the next sync sends
    everything"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("diff")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n", "difftest/keep.txt": "keep\n", "difftest/other.txt": "other\n"})
        s.bo("sync")
        quiet = s.bo("diff")
        assert quiet.returncode == 0 and "Nothing to synchronize" in quiet.stdout, quiet.stdout
        time.sleep(1.1)
        s.project.write({"hello.txt": "hello v3\n", "difftest/added.txt": "added\n"})
        s.project.remove("difftest/keep.txt")
        shown = s.bo("diff", ok=False)
        out = shown.stdout
        assert shown.returncode == 1, out
        assert "        new: difftest/added.txt\n" in out, out
        assert "modified:    hello.txt\n" in out and "removed:     difftest/keep.txt\n" in out, out
        assert "other.txt" not in out, out
        assert "2 file(s) to send (15 bytes), 1 to delete on the server" in out, out  # the summary
        assert (s.server.path / "difftest/keep.txt").is_file()  # the server is not touched
        assert not (s.server.path / "difftest/added.txt").exists()
        sub = s.bo("diff", cwd=s.project.path / "difftest", ok=False)
        out = sub.stdout
        assert sub.returncode == 1 and "        new: added.txt\n" in out, out
        assert "hello.txt" not in out and "sub/" not in out, out
        synced = s.bo("sync")  # the cache is not changed by 'bo diff': the next sync sends everything
        assert synced.returncode == 0 and not (s.server.path / "difftest/keep.txt").exists(), said(synced)
        assert (s.server.path / "hello.txt").read_text(encoding="utf-8") == "hello v3\n"
        assert "Nothing to synchronize" in s.bo("diff").stdout


if __name__ == "__main__":
    sys.exit(run_all(globals()))
