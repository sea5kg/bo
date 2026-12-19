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

""" The scenarios of 'bo diff' and of the remote commands: ls, run, ps, run in the background,
kill-process, the rights """

import time

from ..utils_tests import PLATFORM
from ..utils_bo_scenario import Scenario, run_all


KIND = "client:" + PLATFORM + "-server:" + PLATFORM  # the client and the server: bo of this machine


def test_remote_ls():
    """'bo remote ls' and 'bo remote ls -R' list the files of the server"""
    with Scenario("remote-ls") as s:
        s.project.write({"src/main.cpp": "int main() {}\n"})
        s.bo("sync")

        assert "src/" in s.bo("remote", "ls").stdout
        assert "main.cpp" in s.bo("remote", "ls", "-R").stdout


def test_remote_run():
    """'bo remote run' runs a command on the server and shows its output"""
    with Scenario("remote-run") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        assert "hello.txt" in s.bo("remote", "run", "ls").stdout


def test_remote_run_in_background():
    """'bo remote run -b' starts a command in the background; '-o' names the file its output goes to"""
    with Scenario("remote-background") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        started = s.bo("remote", "run", "-b", "sleep 1; echo done > result.txt")
        assert "Started on the server: pid" in started.stdout
        assert not (s.server.path / "result.txt").exists()

        s.bo("remote", "run", "-b", "-o", "build.log", "echo built")
        time.sleep(3)
        assert (s.server.path / "result.txt").read_text() == "done\n"
        assert (s.server.path / "build.log").read_text() == "built\n"


def test_remote_ps():
    """'bo remote ps' lists the processes started in the background; '-l' with their log files, '-a' every process"""
    with Scenario("remote-ps") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        s.bo("remote", "run", "-b", "sleep 2")

        listed = s.bo("remote", "ps").stdout
        assert "running" in listed
        assert "sleep 2" in listed
        assert "log:" in s.bo("remote", "ps", "-l").stdout
        assert "bo server" in s.bo("remote", "ps", "-a").stdout


def test_remote_rights():
    """The rights remote-run and remote-ps: a client without them is refused (exit code 15), a client with them works"""
    rights = {
        "default": {"remote-run": False, "remote-ps": "none"},
        "clients": {"bot": {"remote-run": True, "remote-ps": "all"}},
    }
    with Scenario("remote-rights", rights=rights) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        assert s.bo("remote", "run", "echo", "hi", ok=False).returncode == 15
        assert s.bo("remote", "ps", ok=False).returncode == 15

    with Scenario("remote-rights-bot", rights=rights, client="bot") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        assert "hi" in s.bo("remote", "run", "echo", "hi").stdout
        assert "bo server" in s.bo("remote", "ps", "-a").stdout


def test_remote_kill_process():
    """'bo remote kill-process': only what bo started is a candidate, and only with the right

        remote-kill; two matches need --all"""
    # the right remote-kill: only the processes bo started may be stopped
    with Scenario("remote-kill", rights={"default": {"remote-kill": "bo"}}) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        s.bo("remote", "run", "-b", "sleep 60")

        # the list and the question; 'n' — nothing is killed
        shown = s.bo("remote", "kill-process", "^sleep 60$", answer="n\n", ok=False)
        assert shown.returncode == 1
        assert "sleep 60" in shown.stdout and "Kill 1 process? [y/N]" in shown.stdout
        assert "  running  " in s.bo("remote", "ps").stdout

        killed = s.bo("remote", "kill-process", "-y", "^sleep 60$")
        assert "Killed 1 process" in killed.stdout
        assert "  exited  " in s.bo("remote", "ps").stdout

    # two processes match: exactly one is wanted — nothing is killed without --all
    with Scenario("remote-kill-two", rights={"default": {"remote-kill": "bo"}}) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        s.bo("remote", "run", "-b", "sleep 61")
        s.bo("remote", "run", "-b", "sleep 62")

        refused = s.bo("remote", "kill-process", "^sleep 6[12]$", ok=False)
        assert refused.returncode == 1
        assert "2 processes match" in refused.stderr and "--all" in refused.stderr
        assert "Killed" in s.bo("remote", "kill-process", "--all", "-y", "^sleep 6[12]$").stdout

    # without the right (there is no 'rights' at all): refused
    with Scenario("remote-kill-denied") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        denied = s.bo("remote", "kill-process", "-y", "nothing", ok=False)
        assert denied.returncode == 15


def test_diff():
    """'bo diff' shows what would be synchronized: the new files before the first sync, nothing after it"""
    with Scenario("diff") as s:
        s.project.write({"hello.txt": "hello\n"})

        assert "new:" in s.bo("diff", ok=False).stdout

        s.bo("sync")
        assert "Nothing to synchronize" in s.bo("diff").stdout


if __name__ == "__main__":
    run_all(globals())
