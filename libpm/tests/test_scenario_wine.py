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


""" The windows build of bo under wine (linux): the suites of C++ with the windows server — over
TLS and over the own crypto of bo — and the windows client with the windows server on paths
with non-ascii letters. They need wine, the windows archive (./pm.py build --win) and the built
tests (./build_simple.sh); without wine or without the archive they are skipped, and the line
of the runner says so. About eleven minutes; './pm.py tests wine' runs only them """

import atexit
from unittest import SkipTest

from ..utils_bo_wine import WineBuild
from ..utils_tests import PLATFORM, kind

KIND = "client:" + PLATFORM + "-server:win"
_STATE = {"build": None, "skip": None, "failure": None}  # made once; why it could not be made


def wine_build():
    """ The windows build under wine, made once for all the tests of this file. Raises SkipTest
    when there is no wine here or no windows archive; RuntimeError when it could not be made """
    if _STATE["build"] is None and _STATE["skip"] is None and _STATE["failure"] is None:
        try:
            _STATE["build"] = WineBuild()
        except SkipTest as reason:
            _STATE["skip"] = str(reason)
        except RuntimeError as error:
            _STATE["failure"] = str(error)
        else:
            atexit.register(_STATE["build"].close)
    if _STATE["skip"] is not None:
        raise SkipTest(_STATE["skip"])
    if _STATE["build"] is None:
        raise RuntimeError(_STATE["failure"])
    return _STATE["build"]


def checked(action):
    """ Runs action(build); the problems it returns fail the test. The files of the build are
    kept when the test fails """
    build = wine_build()
    try:
        problems = action(build)
    # the files are kept for any failure; a skip (the tests of C++ are not built) is not one
    except Exception as error:  # pylint: disable=broad-except
        build.keep = not isinstance(error, SkipTest)
        raise
    build.keep = build.keep or bool(problems)
    assert not problems, "\n".join(problems)


@kind(KIND, crypto="self-crypto")
def test_wine_suites_self_crypto():
    """ The suites of C++ with the windows server under wine, over the own crypto of bo: the
    windows build takes its random numbers for it from BCryptGenRandom. The client is bo of this
    machine """
    checked(lambda build: build.suites(own_crypto=True))


@kind(KIND, crypto="openssl")
def test_wine_suites_tls():
    """ The suites of C++ with the windows server under wine, over TLS. The client is bo of this
    machine """
    checked(lambda build: build.suites(own_crypto=False))


@kind("client:win-server:win", crypto="openssl+self-crypto")
def test_wine_windows_client_non_ascii_paths():
    """ The windows client with the windows server on paths with non-ascii letters: in the
    working directory, in the target directory, in BO_HOME and in the directory of a remote
    command — over TLS and over the own crypto of bo """
    checked(lambda build: build.non_ascii_paths())
