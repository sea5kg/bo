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

""" The scenarios of 'bo ignore' and of its patterns in the synchronization """

from ..utils_tests import PLATFORM
from ..utils_bo_scenario import Scenario, run_all


KIND = "client:" + PLATFORM + "-server:" + PLATFORM  # the client and the server: bo of this machine


def test_ignore():
    """The patterns of 'bo ignore': the files are not sent and are not offered by the server;

        without a pattern they are synchronized again"""
    with Scenario("ignore") as s:
        s.bo("ignore", "add", "*.log")
        s.bo("ignore", "add", "build/")
        s.project.write({"main.cpp": "int main() {}\n", "debug.log": "log\n", "build/a.o": "o\n"})

        s.bo("sync")
        assert s.server.read() == {"main.cpp": "int main() {}\n"}

        s.server.write({"debug.log": "made on the server\n", "result.txt": "ok\n"})
        s.bo("sync", "back")

        files = s.project.read()
        assert files["debug.log"] == "log\n"  # the server knows the patterns: the file is not offered
        assert files["result.txt"] == "ok\n"

        s.bo("ignore", "rm", "*.log")
        s.bo("sync")
        assert s.server.read()["debug.log"] == "log\n"  # without the pattern the file goes to the server


def test_ignore_command():
    """'bo ignore ls' lists the patterns; 'add' without a pattern and 'rm' of a missing one exit with the code 3"""
    with Scenario("ignore-command") as s:
        s.bo("ignore", "add", "build/")
        assert "  1  build/" in s.bo("ignore", "ls").stdout

        assert s.bo("ignore", "add", ok=False).returncode == 3
        assert s.bo("ignore", "rm", "nothing", ok=False).returncode == 3


if __name__ == "__main__":
    run_all(globals())
