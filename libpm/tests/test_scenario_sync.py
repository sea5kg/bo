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

""" The scenarios of 'bo sync': the first synchronization, the changes, one directory, a cache
that is not a base """

from ..utils_tests import PLATFORM
from ..utils_bo_scenario import Scenario, run_all


KIND = "client:" + PLATFORM + "-server:" + PLATFORM  # the client and the server: bo of this machine


def test_sync():
    """The first synchronization sends everything; then a changed and a new file go, a deleted

        one is deleted on the server"""
    with Scenario("sync") as s:
        s.project.write({"hello.txt": "hello\n", "src/main.cpp": "int main() {}\n"})

        sent = s.bo("sync")
        assert "SEND FILE hello.txt" in sent.stdout
        assert s.server.read() == {"hello.txt": "hello\n", "src/main.cpp": "int main() {}\n"}

        s.project.write({"hello.txt": "hello again\n", "readme.md": "# bo\n"})
        s.project.remove("src/main.cpp")

        synced = s.bo("sync")
        assert "DELETED src/main.cpp" in synced.stdout
        assert s.server.read() == {"hello.txt": "hello again\n", "readme.md": "# bo\n"}


def test_sync_of_one_directory():
    """'bo sync <dir>' sends that directory only; the next 'bo sync' sends the rest"""
    with Scenario("sync-dir") as s:
        s.project.write({"src/main.cpp": "one\n", "docs/readme.md": "one\n"})

        s.bo("sync", "src")
        assert s.server.read() == {"src/main.cpp": "one\n"}

        s.bo("sync")
        assert s.server.read() == {"src/main.cpp": "one\n", "docs/readme.md": "one\n"}


def test_broken_cache():
    """The cache of the client that is not a base: 'n' stops with error 601, 'y' makes it anew and sends everything"""
    with Scenario("broken-cache") as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")

        (s.home / "cache.sqlite").write_text("this is not a database")

        refused = s.bo("sync", answer="n\n", ok=False)
        assert "ERROR (601)" in refused.stderr
        assert "SEND FILE hello.txt" in s.bo("sync", answer="y\n").stdout


if __name__ == "__main__":
    run_all(globals())
