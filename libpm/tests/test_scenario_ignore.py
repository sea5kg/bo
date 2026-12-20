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

""" The scenarios of 'bo ignore': add / show / remove, and that 'bo sync', 'bo sync back' and
'bo diff' do not touch what is ignored — the server keeps the patterns of the client and does not
even read what matches them. What was the 'bo ignore' of test_bo_remote in C++. The patterns
themselves (the syntax of .gitignore, the matcher) are tried without the server in test_bo_ignore"""

import sys
from contextlib import closing

from ..utils_bo_scenario import Scenario, ScenarioConfig, run_all, said, server_cache
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()


def test_ignore_command():
    """'bo ignore' without init is error 6; without patterns nothing is ignored; 'add' without a
    pattern and an unknown subcommand are the usage (exit code 3); 'add <pattern>' writes the
    pattern into config.yml, and again it is 'already' (exit code 3); 'ls' shows the patterns as
    they are written, in their order — a pattern with a space included"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("ignore-command")
    with Scenario(sc_cfg) as s:
        config = s.home / "config.yml"
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        empty = s.dir / "not_initialized"
        empty.mkdir()
        not_initialized = s.bo("ignore", cwd=empty, ok=False)
        assert not_initialized.returncode == 6 and "ERROR (6)" in said(not_initialized), said(not_initialized)
        shown = said(s.bo("ignore"))
        assert "The patterns of" in shown and str(config) in shown and "(0)" in shown, shown
        assert "nothing is ignored" in shown and "Ignored now nothing" in shown, shown
        no_pattern = s.bo("ignore", "add", ok=False)
        assert no_pattern.returncode == 3 and "Expected a pattern" in said(no_pattern), said(no_pattern)
        unknown = s.bo("ignore", "list", ok=False)  # an unknown subcommand is not a pattern
        assert unknown.returncode == 3 and "Usage: bo ignore ls|add|rm" in said(unknown), said(unknown)
        added = s.bo("ignore", "add", "*.log")
        assert "Added '*.log'" in said(added) and '"*.log"' in config.read_text(encoding="utf-8"), said(added)
        again = s.bo("ignore", "add", "*.log", ok=False)
        assert again.returncode == 3 and "already" in said(again), said(again)
        s.bo("ignore", "add", "build/")
        s.bo("ignore", "add", "my dir/")
        listed = s.bo("ignore", "ls").stdout
        assert "(3)" in listed and "  1  *.log" in listed, listed
        assert "  2  build/" in listed and "  3  my dir/" in listed, listed


def test_ignore_in_sync():
    """'bo sync' does not send what is ignored and 'bo ignore' shows what is ignored now (a
    directory as a whole, with '/'); 'bo diff' does not count it; 'bo sync <file|dir>' of an
    ignored path says so (with -f too); 'bo ignore rm' removes the pattern and the other
    settings stay, a pattern that is not there is exit code 3; without the patterns the files
    are synchronized; a file that was synchronized before stays on the server when it gets
    ignored, and is not sent when it changes here"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("ignore-sync")
    with Scenario(sc_cfg) as s:
        config = s.home / "config.yml"
        target = s.server.path
        for pattern in ("*.log", "build/", "my dir/"):
            s.bo("ignore", "add", pattern)
        s.project.write({
            "hello.txt": "hello\n",
            "ignored/app.log": "log\n",
            "ignored/deep.log": "log\n",
            "ignored/keep.txt": "keep\n",
            "build/x.o": "o\n",
            "my dir/only.txt": "only\n",
        })
        s.bo("sync")
        assert (target / "ignored/keep.txt").is_file()  # what is ignored is not sent
        assert not (target / "ignored/app.log").exists() and not (target / "ignored/deep.log").exists()
        assert not (target / "build").exists() and not (target / "my dir").exists()
        shown = said(s.bo("ignore"))
        assert "Ignored now (4)" in shown and "app.log" in shown and "deep.log" in shown, shown
        assert "build/" in shown and "my dir/" in shown, shown
        assert "Nothing to synchronize" in s.bo("diff").stdout  # the ignored files are not counted
        forced = s.bo("sync", "-f", "ignored/app.log")
        assert "'ignored/app.log' is ignored" in said(forced), said(forced)
        assert not (target / "ignored/app.log").exists()
        assert "'build' is ignored" in said(s.bo("sync", "build"))
        removed = s.bo("ignore", "rm", "build/")
        text = config.read_text(encoding="utf-8")
        assert "Removed 'build/'" in said(removed), said(removed)
        assert '"build/"' not in text and '"my dir/"' in text, text  # the other settings stay
        missing = s.bo("ignore", "rm", "nothing", ok=False)
        assert missing.returncode == 3 and "There is no pattern" in said(missing), said(missing)
        s.bo("ignore", "rm", "*.log")
        s.bo("sync")  # without the patterns the files are synchronized
        assert (target / "build/x.o").is_file() and (target / "ignored/app.log").is_file()
        assert (target / "ignored/deep.log").is_file()
        s.bo("ignore", "add", "*.log")
        s.bo("sync")  # a file that was synchronized before stays on the server when it gets ignored
        assert (target / "ignored/app.log").is_file() and (target / "ignored/deep.log").is_file()
        s.project.write({"ignored/app.log": "changed here\n"})
        s.bo("sync")
        assert (target / "ignored/app.log").read_text(encoding="utf-8") == "log\n"  # not sent when it changed here
        assert "Nothing to synchronize" in s.bo("diff").stdout  # and not something to delete on the server


def test_ignore_in_sync_back():
    """'bo sync back' does not take what is ignored — the server keeps the patterns of the client
    with the target directory and does not even read what matches them — and what is here is
    not touched; 'bo sync back <file>' of an ignored file says so; it goes on working when such a
    file is gone from the disk; after the pattern is gone the files are deleted on the server as
    usual; 'ignore' in config.yml that is not a list is a mistake of the config"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("ignore-back")
    with Scenario(sc_cfg) as s:
        config = s.home / "config.yml"
        target = s.server.path
        s.bo("ignore", "add", "my dir/")
        s.project.write({
            "hello.txt": "hello\n",
            "ignored/app.log": "log\n",
            "ignored/deep.log": "log\n",
            "ignored/keep.txt": "keep\n",
        })
        s.bo("sync")
        s.bo("ignore", "add", "*.log")
        s.bo("sync")
        s.project.write({"ignored/app.log": "changed here\n"})
        s.server.write({
            "ignored/deep.log": "changed on the server\n",
            "ignored/only_on_server.log": "from the server\n",
        })
        # 'bo sync back' of that directory only: the other files of the server are not its business here
        taken = s.bo("sync", "back", "ignored")
        out = said(taken)
        assert (s.project.path / "ignored/app.log").read_text(encoding="utf-8") == "changed here\n"
        assert (s.project.path / "ignored/deep.log").read_text(encoding="utf-8") == "log\n"
        assert not (s.project.path / "ignored/only_on_server.log").exists()
        assert "Ignored:" not in out and "Downloaded" not in out, out  # the server does not even offer it
        with closing(server_cache(s)) as cache:  # the server keeps the patterns and does not read what matches them
            rows = cache.execute("SELECT path FROM files WHERE target_dir = ?", (s.server_dir(),)).fetchall()
            kept = cache.execute(
                "SELECT ignore_patterns FROM targets WHERE target_dir = ?", (s.server_dir(),)
            ).fetchone()
        assert ("ignored/only_on_server.log",) not in rows and ("ignored/keep.txt",) in rows, rows
        assert kept is not None and [line for line in kept[0].split("\n") if line] == ["my dir/", "*.log"], kept
        refused = s.bo("sync", "back", "ignored/app.log")
        assert "'ignored/app.log' is ignored" in said(refused), said(refused)
        # the file of the server alone is gone by a hand: the server forgets it at the next listing
        (target / "ignored/only_on_server.log").unlink()
        again = s.bo("sync", "back", "ignored")
        out = said(again)
        assert "Downloaded" not in out and "Ignored:" not in out, out
        s.bo("ignore", "rm", "*.log")  # the pattern is gone and the files are gone: deleted as usual
        s.project.remove("ignored")
        s.bo("sync")
        assert not (target / "ignored").exists()
        # 'ignore' has to be the list of the patterns: bo writes the config with quoted keys
        lines = config.read_text(encoding="utf-8").splitlines()
        servers = next(i for i, line in enumerate(lines) if line.strip() in ('"servers":', "servers:"))
        lines.insert(servers, '    "ignore": "*.log"')
        config.write_text("\n".join(lines) + "\n", encoding="utf-8")
        broken = s.bo("ignore", "ls", ok=False)
        assert broken.returncode == 2 and "'ignore' of the workdir" in said(broken), said(broken)
        assert "must be the list" in said(broken), said(broken)


if __name__ == "__main__":
    sys.exit(run_all(globals()))
