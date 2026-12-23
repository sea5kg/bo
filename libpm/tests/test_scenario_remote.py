#!/usr/bin/env python3
##################################################################################
#
# bo v0.2.3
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


""" The scenarios of the remote commands: 'bo remote run' (the arguments, the quoting, a long
command, a long output line, the exit code), 'bo remote run -b' (the command goes on in the
background, its output goes to a log), 'bo remote ps', 'bo remote ls', the rights, 'bo remote
kill-process'. What was the remote commands of test_bo_remote and the 'bo remote kill-process'
of test_bo_server in C++ """

import os
import re
import subprocess
import sys
import threading
import time
from unittest import SkipTest

from ..utils_bo_scenario import WINDOWS_SERVER, Scenario, ScenarioConfig, file_has, run_all, said
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()


def test_remote_run_arguments_and_output():
    """'bo remote run': several arguments are passed, ones with spaces are quoted, the exit code
    is the one of the remote command, a command longer than 1024 bytes works, so does an output
    line longer than 4096 bytes, and an output that is not utf-8 is no traceback"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-run-args")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        assert "ARG1 ARG2\n" in s.bo("remote", "run", "echo", "ARG1", "ARG2").stdout
        assert "a b c\n" in s.bo("remote", "run", "echo", "a b", "c").stdout
        code = s.bo("remote", "run", "exit 3", ok=False)
        assert code.returncode == 3, said(code)
        long_word = "a" * 1500
        long_command = s.bo("remote", "run", "echo " + long_word)
        assert long_word + "\n" in long_command.stdout, long_command.stdout[-200:]
        long_line = s.bo("remote", "run", "head -c 20000 /dev/zero | tr '\\0' a")
        out = long_line.stdout
        assert long_line.returncode == 0 and "a" * 20000 in out and "a" * 20001 not in out, len(out)
        binary = s.bo("remote", "run", "printf '\\xff\\xfe'", ok=False)
        assert binary.returncode == 0 and "Traceback" not in said(binary), said(binary)


def test_remote_run_in_background_usage():
    """'bo remote run -b' without a command, and '-o' without the file: the usage, exit code 3"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-background-usage")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        no_command = s.bo("remote", "run", "-b", ok=False)
        assert no_command.returncode == 3 and "Usage" in said(no_command), said(no_command)
        no_file = s.bo("remote", "run", "-b", "-o", ok=False)
        assert no_file.returncode == 3 and "Expected the file after -o" in said(no_file), said(no_file)


def test_remote_run_in_background():
    """'bo remote run -b' returns at once with the pid, the command and the log; without -o the
    log is named by the server, in 'logs' next to its settings, with a header; the command was
    still running when bo was over, its output came into the log"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-background")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        started = time.time()
        result = s.bo("remote", "run", "-b", "sleep 2; echo finished")  # the command needs 2 seconds
        elapsed = time.time() - started
        out = said(result)
        assert result.returncode == 0 and elapsed < 1.5, (result.returncode, elapsed, out)
        assert "Started on the server: pid " in out and "    sleep 2; echo finished\n" in out, out
        assert "The output goes to " + str(s.settings / "logs") + "/" in out, out
        logs = sorted((s.settings / "logs").iterdir())
        assert len(logs) == 1 and logs[0].name.endswith(".log"), logs
        content = logs[0].read_text(encoding="utf-8", errors="replace")
        assert "[bo] command: sleep 2; echo finished\n" in content, content
        assert "[bo] directory: " + str(s.server.path) in content, content
        assert "\nfinished\n" not in content, content  # still running when bo was over
        assert file_has(logs[0], "\nfinished\n", 8), logs[0].read_text(encoding="utf-8")


def test_remote_run_in_background_output_file():
    """'bo remote run -b -o <file>': the output goes to the file the client named, nothing else
    is written into it; of an existing file the command is started anew (the old output is
    gone)"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-background-output")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        named = s.dir / "output.log"
        written = s.bo("remote", "run", "--background", "--output", str(named), "echo to the file")
        out = said(written)
        assert "The output goes to " in out and "output.log" in out, out  # the path as the server sees it
        assert file_has(named, "to the file", 8), out
        assert named.read_text(encoding="utf-8").strip() == "to the file"
        s.bo("remote", "run", "-b", "-o", str(named), "echo again")
        assert file_has(named, "again", 8) and named.read_text(encoding="utf-8").strip() == "again"


def test_remote_run_options_before_the_command():
    """The options are before the command: after it the words are the arguments of the command"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-background-option")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        waits = s.bo("remote", "run", "echo", "-b")
        assert "\n-b\n" in waits.stdout, waits.stdout


def test_remote_ps():
    """'bo remote ps' with an unknown option is the usage (exit code 3); the processes bo started
    before ('bo remote run -b') are listed, an ended one as 'exited'; '-l' with the log of every
    process; '-a' every process of the server, as the system tells them"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-ps")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        s.bo("remote", "run", "-b", "-o", str(s.dir / "output.log"), "echo to the file")
        unknown = s.bo("remote", "ps", "-x", ok=False)
        assert unknown.returncode == 3 and "Usage" in said(unknown), said(unknown)
        for _ in range(50):  # the process ends in a moment (a windows server under wine: later)
            listed = s.bo("remote", "ps").stdout
            if "  exited   " in listed:
                break
            time.sleep(0.2)
        assert "The processes bo started on the server:\n" in listed, listed
        assert "  PID  STATE    STARTED              CLIENT      COMMAND\n" in listed, listed
        assert "  echo to the file\n" in listed, listed
        logs = s.bo("remote", "ps", "-l").stdout
        assert "        log: " in logs and "output.log\n" in logs and "[bo] command" not in logs, logs
        every = s.bo("remote", "ps", "-a").stdout
        assert "The processes of the server:\n" in every and " PID" in every and every.count("\n") > 5, every


def test_remote_ps_running():
    """'bo remote ps': a process that goes on is 'running'"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-ps-running")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        s.bo("remote", "run", "-b", "sleep 2")
        listed = s.bo("remote", "ps").stdout
        assert "  running  " in listed and "  sleep 2\n" in listed, listed


def test_remote_ls():
    """'bo remote ls': the files and the directories of one level; '-R' all the levels; '-l
    <path>' the sizes, and the path of the project; in a subdirectory of the project that
    directory; a missing directory: exit code 1 with the reason"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-ls")
    with Scenario(sc_cfg) as s:
        s.project.write({
            "hello.txt": "hello\n",
            "lstest/a.txt": "abc\n",
            "lstest/deep/b.txt": "hello\n",
            "difftest/keep.txt": "keep\n",
        })
        s.bo("sync")
        one = s.bo("remote", "ls").stdout
        assert "\nhello.txt\n" in one and "\nlstest/\n" in one and "\ndifftest/\n" in one, one
        assert "lstest/a.txt" not in one, one
        recursive = s.bo("remote", "ls", "-R").stdout
        assert "\nlstest/a.txt\n" in recursive and "\nlstest/deep/\n" in recursive, recursive
        assert "\nlstest/deep/b.txt\n" in recursive, recursive
        long = s.bo("remote", "ls", "-l", "lstest").stdout
        assert "\n4 a.txt\n" in long and "\ndeep/\n" in long and "hello.txt" not in long, long
        sub = s.bo("remote", "ls", cwd=s.project.path / "lstest").stdout
        assert "\na.txt\n" in sub and "\ndeep/\n" in sub and "b.txt" not in sub, sub
        missing = s.bo("remote", "ls", "no-such-dir", ok=False)
        assert missing.returncode == 1 and "not found directory" in said(missing), said(missing)


def test_remote_rights():
    """The rights remote-run and remote-ps: a client without them is refused (exit code 15), a client with them works"""
    rights = {
        "default": {"remote-run": False, "remote-ps": "none"},
        "clients": {"bot": {"remote-run": True, "remote-ps": "all"}},
    }
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-rights")
    sc_cfg.rights(rights)
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        assert s.bo("remote", "run", "echo", "hi", ok=False).returncode == 15
        assert s.bo("remote", "ps", ok=False).returncode == 15

    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-rights-bot")
    sc_cfg.rights(rights)
    sc_cfg.client("bot")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        assert "hi" in s.bo("remote", "run", "echo", "hi").stdout
        assert "bo server" in s.bo("remote", "ps", "-a").stdout


def started_pid(result):
    """The number of the process from the output of 'bo remote run -b' (0 when there is none)"""
    found = re.search(r"Started on the server: pid (\d+)", said(result))
    return int(found.group(1)) if found else 0


def process_running(pid):
    """Is there a process with this number still? (posix: a signal that does nothing to it)"""
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True  # of another user: it is there
    return True


def gone_in(pid, seconds=2.0):
    """Is the process gone during this time?"""
    for _ in range(int(seconds * 10)):
        if not process_running(pid):
            return True
        time.sleep(0.1)
    return not process_running(pid)


def ps_shows(s, pid, state):
    """Does 'bo remote ps' show the process bo started with this number as 'running' or 'exited'?"""
    for line in s.bo("remote", "ps", answer="").stdout.splitlines():
        text = line.lstrip(" ")
        if text.startswith(str(pid) + "  ") and "  " + state + "  " in text:
            return True
    return False


def ps_shows_gone(s, pid, seconds=2.0):
    """... and is it 'exited' during this time?"""
    for _ in range(int(seconds * 10)):
        if ps_shows(s, pid, "exited"):
            return True
        time.sleep(0.1)
    return ps_shows(s, pid, "exited")


def own_process():
    """A process the test starts itself (not by bo): 'sleep' in the background, in a session of
    its own. A thread waits for it: a process of ours that ended would stay a zombie until it is
    waited for — and the server would take the zombie for a process that goes on"""
    # the process is waited for by the thread started below
    process = subprocess.Popen(  # pylint: disable=consider-using-with
        ["sleep", "60317"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        start_new_session=True
    )
    threading.Thread(target=process.wait, daemon=True).start()
    return process


def kill_settings():
    """ What the tests of 'bo remote kill-process' depend on: the text the server says for the
    stop, a command that runs a minute and the expression that matches it """
    windows = WINDOWS_SERVER
    return (
        "TerminateProcess" if windows else "SIGTERM",
        ("ping -n 60 127.0.0.1", "^ping -n 60 127") if windows else ("sleep 60", "^sleep 60$"),
    )


def test_remote_kill_process():
    """'bo remote kill-process': without the right it is exit code 15; the list and the question
    — 'n' kills nothing (exit code 1); '-y' stops the process ('Killed 1 process'), and a
    process that is gone is not a candidate any more"""
    stop_text, (sleeper, expression) = kill_settings()
    # without the right (there is no 'rights' at all): refused
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-kill-denied")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        denied = s.bo("remote", "kill-process", "-y", "nothing", ok=False)
        out = said(denied)
        assert denied.returncode == 15 and "remote kill-process is not allowed for this client" in out, out

    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-kill")
    sc_cfg.rights({"default": {"remote-kill": "bo"}})
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        started = s.bo("remote", "run", "-b", sleeper)
        pid = started_pid(started)
        assert started.returncode == 0 and pid > 0 and ps_shows(s, pid, "running"), said(started)
        # the list and the question; 'n' — nothing is killed
        listed = s.bo("remote", "kill-process", expression, answer="n\n", ok=False)
        out = said(listed)
        assert listed.returncode == 1, out
        assert "The processes of the server that match '" + expression + "':\n" in out, out
        assert "  PID  STATE    STARTED              CLIENT      COMMAND\n" in out, out
        assert "  running  " in out and "  " + sleeper + "\n" in out, out
        assert "Kill 1 process? [y/N] " in out and "Nothing is killed" in out, out
        assert ps_shows(s, pid, "running")  # the process goes on
        killed = s.bo("remote", "kill-process", "-y", expression)
        out = said(killed)
        assert "Killed 1 process (" + stop_text + ")" in out, out
        assert ps_shows_gone(s, pid), out
        # a process that is gone is not a candidate any more
        again = s.bo("remote", "kill-process", "-y", expression, ok=False)
        out = said(again)
        assert again.returncode == 1 and "nothing matches '" + expression + "'" in out, out


def test_remote_kill_two_matches():
    """Two processes match: both are listed, the question is not asked, nothing is killed (even
    with 'y' typed); '--all' stops every match; the server names every stopped process in its
    log"""
    stop_text, _ = kill_settings()
    windows = WINDOWS_SERVER
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-kill-two")
    sc_cfg.rights({"default": {"remote-kill": "bo"}})
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        one, two = ("ping -n 61 127.0.0.1", "ping -n 62 127.0.0.1") if windows else ("sleep 61", "sleep 62")
        pair = "^ping -n 6[12] 127" if windows else "^sleep 6[12]$"
        pid1 = started_pid(s.bo("remote", "run", "-b", one))
        pid2 = started_pid(s.bo("remote", "run", "-b", two))
        both = s.bo("remote", "kill-process", pair, answer="y\n", ok=False)  # 'y' would kill them if asked
        out = said(both)
        assert both.returncode == 1 and "  " + one + "\n" in out and "  " + two + "\n" in out, out
        assert "2 processes match '" + pair + "': make the expression more precise, or use --all" in out, out
        assert "Kill 2 processes?" not in out, out
        assert ps_shows(s, pid1, "running") and ps_shows(s, pid2, "running"), out
        every = s.bo("remote", "kill-process", "--all", "-y", pair)
        out = said(every)
        assert "Killed 2 processes (" + stop_text + ")" in out, out
        assert ps_shows_gone(s, pid1) and ps_shows_gone(s, pid2), out
        log = s.server_log()
        assert "Stopped '" in log and "on the request of" in log and "KILL_APPLY from" in log, log


def test_remote_kill_not_by_bo_and_a_stubborn_one():
    """A process bo did not start is not a candidate (remote-kill: bo): nothing matches, it goes
    on; a process that ignores SIGTERM goes on until -9, which ends it with everything it
    started. The rights of posix systems"""
    if WINDOWS_SERVER or os.name != "posix":
        raise SkipTest("SIGTERM and the signals of posix are needed here")
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-kill-posix")
    sc_cfg.rights({"default": {"remote-kill": "bo"}})
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        other = own_process()
        try:
            not_bo = s.bo("remote", "kill-process", "-y", "sleep 60317", ok=False)
            out = said(not_bo)
            assert not_bo.returncode == 1 and "nothing matches 'sleep 60317'" in out, out
            assert other.poll() is None, "the process of the test was stopped"
        finally:
            other.kill()
            other.wait()
        stubborn = s.bo("remote", "run", "-b", "trap '' TERM; while true; do sleep 1; done")
        stubborn_pid = started_pid(stubborn)
        asked = s.bo("remote", "kill-process", "-y", "while true", ok=False)
        out = said(asked)
        assert asked.returncode == 1 and "1 goes on (SIGTERM does not end it: try -9)" in out, out
        assert process_running(stubborn_pid), out
        hard = s.bo("remote", "kill-process", "-9", "-y", "while true")
        out = said(hard)
        assert "Killed 1 process (SIGKILL)" in out and gone_in(stubborn_pid), out


def test_remote_kill_all():
    """remote-kill: all — a process bo did not start is stopped too (posix); the server itself
    is never a candidate: it is said so — and the server goes on answering"""
    windows = WINDOWS_SERVER
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("remote-kill-all")
    sc_cfg.rights({"default": {"remote-kill": "all"}})
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        if not windows and os.name == "posix":
            other = own_process()
            try:
                # the expression is anchored: the client itself is a process of this machine
                others = s.bo("remote", "kill-process", "-y", "^sleep 60317$")
                out = said(others)
                assert "Killed 1 process (SIGTERM)" in out and gone_in(other.pid), out
            finally:
                other.kill()
                other.wait()
        expression = "^bo\\.exe$" if windows else "^[^ ]*bo server$"
        itself = s.bo("remote", "kill-process", expression, answer="n\n", ok=False)
        out = said(itself)
        assert itself.returncode == 1 and "(the server itself is left out)" in out, out
        listed = s.bo("remote", "kill-process", "^nothing-such-60317$", ok=False)
        assert "nothing matches '^nothing-such-60317$'" in said(listed), said(listed)  # the server goes on answering


if __name__ == "__main__":
    sys.exit(run_all(globals()))
