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


""" The scenarios of the command line of the client: a command of the config runs all its steps
('bo config command'), the commands work from a subdirectory of the project, and in a directory
that is not initialized the errors are clean. What was the CLI of test_bo_remote in C++ """

import sys

from ..utils_bo_scenario import Scenario, ScenarioConfig, quoted, run_all, said
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()


def test_command_stack():
    """'bo config command <name>' makes a command of the lines typed in (remote-run: ..., local:
    ...); 'bo <name>' runs every step, the local one after the remote one; a remote step that
    fails stops the stack (error 703)"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("command-stack")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        stack = "remote-run: echo remote-one\nlocal: touch local_marker.txt\n\n"
        created = s.bo("config", "command", "build", answer=stack)
        assert "Done." in said(created), said(created)
        marker = s.project.path / "local_marker.txt"
        run = s.bo("build")
        assert "remote-one\n" in run.stdout and marker.is_file(), said(run)
        marker.unlink()
        never = s.project.path / "never.txt"
        s.bo("config", "command", "failbuild", answer="remote-run: exit 5\nlocal: touch never.txt\n\n")
        failed = s.bo("failbuild", ok=False)
        assert failed.returncode != 0 and "ERROR (703)" in said(failed), said(failed)
        assert not never.exists()


def test_command_from_a_subdirectory():
    """'bo config command' and 'bo config remove-command' work from a subdirectory of the project;
    the command is saved under the root of the project, not under the subdirectory"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("command-subdir")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        subdir = s.project.path / "sub"
        subdir.mkdir()
        created = s.bo("config", "command", "subcmd", answer="local: echo from-sub\n\n", cwd=subdir)
        assert created.returncode == 0 and "Traceback" not in said(created), said(created)
        text = (s.home / "config.yml").read_text(encoding="utf-8")
        assert quoted(str(s.project.path)) + ":" in text and "subcmd" in text, text  # the root of the project
        assert quoted(str(subdir)) + ":" not in text, text
        removed = s.bo("config", "remove-command", "subcmd", cwd=subdir)
        assert removed.returncode == 0, said(removed)
        assert "subcmd" not in (s.home / "config.yml").read_text(encoding="utf-8")


def test_without_init():
    """In a directory that is not initialized the errors are clean (no traceback): 'bo config
    deinit' is error 5, 'bo remote run' is error 6"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("not-initialized")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        empty = s.dir / "not_initialized"
        empty.mkdir()
        deinit = s.bo("config", "deinit", cwd=empty, ok=False)
        assert deinit.returncode == 5 and "ERROR (5)" in said(deinit), said(deinit)
        assert "Traceback" not in said(deinit), said(deinit)
        run = s.bo("remote", "run", "echo", "hi", cwd=empty, ok=False)
        assert run.returncode == 6 and "ERROR (6)" in said(run), said(run)
        assert "Traceback" not in said(run), said(run)


if __name__ == "__main__":
    sys.exit(run_all(globals()))
