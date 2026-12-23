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


""" The runner of the tests of bo written in python: the modules test_* of the package libpm.tests,
and the functions test_* of them. The subcommand is 'pm.py tests' (command_tests). Every line of
the output names what the test works on: '[cli:lin-srv:win, openssl]' — the client and the
server by their platform (lin, win, mac), and the implementation of the secure connection. The
lines are aligned by the longest name of a test, the same when a file of tests is started itself
(the tests under wine do it). A test that can not run where it is (no wine, no windows archive)
raises unittest.SkipTest with the reason and is SKIP in the output """

import importlib
import os
import pkgutil
import re
import shlex
import sys
import time
import traceback
from functools import lru_cache
from pathlib import Path
from unittest import SkipTest

from . import tests as tests_package

PLATFORM = {"linux": "lin", "win32": "win", "darwin": "mac"}.get(sys.platform, sys.platform)
STATUS_WIDTH = 6  # the column of the status in the output: OK, FAIL, SKIP, KNOWN
# The command the server of a scenario is started with ('server' is appended): BO, unless the
# environment BO_SERVER names another one — the windows build under wine (the tests of
# test_scenario_wine.py start the files of scenarios that way)
SERVER_COMMAND = shlex.split(os.environ["BO_SERVER"]) if os.environ.get("BO_SERVER") else []
# A server under wine is a windows program: it sees the files through Z:, so a path the client
# names to it is written the windows way
WINDOWS_SERVER = bool(SERVER_COMMAND) and os.path.basename(SERVER_COMMAND[0]).startswith("wine")


def server_platform():
    """ 'lin', 'win' or 'mac': where the server of the scenarios runs — the windows build under
    wine when WINDOWS_SERVER says so, else this machine """
    return "win" if WINDOWS_SERVER else PLATFORM


@lru_cache(maxsize=1)
def name_width():
    """ The longest name of a test: the column of the names in the output is as wide as it, in
    every line and in every run. The files are read, not imported: a module of tests needs the
    built bo """
    width = 1
    for path in sorted(Path(tests_package.__file__).parent.glob("test_*.py")):
        for name in re.findall(r"^def (test_\w+)\(", path.read_text(encoding="utf-8"), re.M):
            width = max(width, len(name))
    return width


def test_line(status, name, tag="", seconds=None, note=""):
    """ One line of the output: the status, the name in its column, the time the test took, what
    it works on (in brackets), a note. The same for the runner and for a file of tests started
    itself — the tests under wine repeat these lines """
    line = f"{status:<{STATUS_WIDTH}}{name:<{name_width()}}"
    if seconds is not None:
        line += f" ({seconds:.1f} sec)"
    if tag:
        line += "  " + tag
    if note:
        line += "  " + note
    return line


def kind(what, crypto=None):
    """ Marks a test with what it works on, for the line of the runner. what: for example
    'cli:lin-srv:win', or 'bo:lin' for a test without the server (lin, win, mac are the
    platforms; PLATFORM is the one of this machine, server_platform() the one of the server).
    crypto: the implementation of the secure
    connection the test runs with; None: the one the environment BO_TEST_TLS_IMPL names, openssl
    when it says nothing. A file where every test is of one kind names it in KIND and CRYPTO
    instead of marking every test """
    def mark(test):
        test.kind = what
        test.crypto = crypto
        return test
    return mark


def tag_of(test):
    """ What the test works on, in brackets: said by the test (kind()) or by its file (KIND,
    CRYPTO); "" when neither says it """
    module = sys.modules[test.__module__]
    what = getattr(test, "kind", None) or getattr(module, "KIND", "")
    if not what:
        return ""
    crypto = getattr(test, "crypto", None) or getattr(module, "CRYPTO", None)
    if "srv:" in what and crypto is None:
        crypto = os.environ.get("BO_TEST_TLS_IMPL", "").strip() or "openssl"
    return "[" + what + (", " + crypto if crypto else "") + "]"


class UtilsTests:
    """ UtilsTests """

    @staticmethod
    def functions_of(module):
        """ the functions test_* of a module: (the name, the function), sorted by the name """
        return sorted(
            (name, value) for name, value in vars(module).items() if name.startswith("test_") and callable(value)
        )

    @staticmethod
    def all_tests():
        """ (the name, the function) of every test: the modules test_* of libpm.tests in the order
        of the names, the functions of a module in the order of theirs """
        modules = sorted(pkgutil.iter_modules(tests_package.__path__), key=lambda info: info.name)
        for module_info in modules:
            if module_info.name.startswith("test_"):
                module = importlib.import_module(tests_package.__name__ + "." + module_info.name)
                yield from UtilsTests.functions_of(module)

    @staticmethod
    def run(words):
        """ Runs the tests with a word of 'words' in the name (all of them when there is none).
        Returns the exit code: 0 when every test passed (a skipped one is not a failure). Every
        line is printed at once: the output may go to a file, and the tests under wine take
        minutes """
        implementation = os.environ.get("BO_TEST_TLS_IMPL", "").strip()
        if implementation not in ("", "openssl", "self-crypto"):
            print(f"BO_TEST_TLS_IMPL must be openssl or self-crypto, got '{implementation}'", flush=True)
            return 1
        try:
            tests = [
                (name, test) for name, test in UtilsTests.all_tests()
                if not words or any(word in name for word in words)
            ]
        except FileNotFoundError as error:  # bo is not built
            print(error, flush=True)
            return 1
        if not tests:
            print("=== no test with a word of '" + " ".join(words) + "' in the name ===", flush=True)
            return 1
        failed = []
        skipped = []
        started = time.time()
        for name, test in tests:
            before = time.time()
            tag = tag_of(test)
            try:
                test()
            except SkipTest as reason:  # the test can not run here: no wine, no windows archive
                skipped.append(name)
                print(test_line("SKIP", name, tag, note=str(reason)), flush=True)
                continue
            # a test fails by any exception: the others go on
            except Exception:  # pylint: disable=broad-except
                failed.append(name)
                print(test_line("FAIL", name, tag), flush=True)
                traceback.print_exc(file=sys.stdout)
                continue
            print(test_line("OK", name, tag, time.time() - before), flush=True)
        print(flush=True)
        passed = len(tests) - len(failed) - len(skipped)
        seconds = time.time() - started
        print(f"=== {passed} passed, {len(failed)} failed, {len(skipped)} skipped ({seconds:.0f} sec) ===", flush=True)
        return 1 if failed else 0
