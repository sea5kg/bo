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


""" The cache of the client (the SQLite base of BO_HOME that remembers the files of the project):
its usual place when config.yml names none, and a base that is not one. What was the cache of
test_bo_remote in C++ """

import hashlib
import sys

from ..utils_bo_scenario import Scenario, ScenarioConfig, run_all, said
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()


def test_client_cache_path():
    """The cache of the client is <BO_HOME>/<md5 of the workdir, the target dir and the
    host>.sqlite; without cache_path in the config it gets its usual place without a question,
    and the path is written into the config — and the cache is used from there"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("cache-path")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        what = f"{s.project.path}|{s.server_dir()}|127.0.0.1"
        usual = s.home / (hashlib.md5(what.encode("utf-8")).hexdigest() + ".sqlite")
        s.write_config(with_cache=False)  # no cache_path in the config
        made = s.bo("sync", ok=False)
        config = (s.home / "config.yml").read_text(encoding="utf-8")
        out = said(made)
        assert made.returncode == 0 and "cache_path" in config and str(usual) in config, out + config
        assert "The config has no cache_path" in out and usual.is_file(), out
        assert not (s.project.path / ".to_update.yaml").exists()
        again = s.bo("sync", ok=False)
        assert again.returncode == 0 and "Updated 0/0" in said(again), said(again)


def test_client_cache_broken():
    """The cache of the client that is not a base: the user is offered to make a new one — 'n' is
    error 601 and the file stays; without an answer (a script, cron) it is 'no' too; 'y' makes
    the cache anew and everything is sent once, into a new base — and then nothing is left"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("cache-broken")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n", "src/main.cpp": "int main() {}\n"})
        s.bo("sync")
        cache = s.home / "cache.sqlite"
        files = len(s.project.read())
        cache.write_text("this is not a database\n", encoding="utf-8")
        no = s.bo("sync", answer="n\n", ok=False)
        out = said(no)
        # the code 601 does not fit into the exit status of a process: the line is checked
        assert "ERROR (601)" in out and "Could not open the base" in out, out
        assert "Remove it and make a new one?" in out and "not a database" in out, out
        assert "not a database" in cache.read_text(encoding="utf-8")  # the file stays
        script = s.bo("sync", answer="", ok=False)
        assert "ERROR (601)" in said(script) and cache.is_file(), said(script)
        yes = s.bo("sync", answer="y\n", ok=False)
        out = said(yes)
        assert yes.returncode == 0 and "made anew" in out and f"Updated {files}/{files}" in out, out
        assert cache.is_file() and not (s.home / "cache.sqlite.old").exists()
        assert "Updated 0/0" in said(s.bo("sync"))


if __name__ == "__main__":
    sys.exit(run_all(globals()))
