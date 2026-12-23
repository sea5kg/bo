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

""" The helpers of the command tests of bo: 'bo' alone, without the server (libpm/tests).

The binary is bo of the repository (bo.exe on windows) or the one named in the environment BO
"""

from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from .utils_bo_scenario import BO, body_of_block

X25519_BEGIN = "-----BEGIN BO X25519 PUBLIC KEY-----"
X25519_END = "-----END BO X25519 PUBLIC KEY-----"
PEM_BEGIN = "-----BEGIN PUBLIC KEY-----"
PEM_END = "-----END PUBLIC KEY-----"


@contextmanager
def place(prefix):
    """A directory of its own in the temporary directory of the system: a BO_HOME, or the
    directory of the settings of the server"""
    directory = Path(tempfile.mkdtemp(prefix="bo-command-" + prefix + "-"))
    try:
        yield directory
    finally:
        shutil.rmtree(directory, ignore_errors=True)


def run_bo(home, *args, cwd=None):
    """'bo <args>' with BO_HOME = home (and in it, unless cwd is given)"""
    return subprocess.run(
        [BO, *args], cwd=str(cwd or home), env={**os.environ, "BO_HOME": str(home)},
        input="", capture_output=True, text=True, encoding="utf-8", check=False, timeout=120,
    )


def x25519_block(text):
    """The block of the public key of X25519 in the output of bo (the match, or None)"""
    return re.search(re.escape(X25519_BEGIN) + r"\n(.*?)\n" + re.escape(X25519_END), text, re.S)


def pem_block(text):
    """The block of the public key of openssl in the output of bo (the match, or None)"""
    return re.search(re.escape(PEM_BEGIN) + r"\n(.*?)\n" + re.escape(PEM_END), text, re.S)


def hash_of_key(public_key):
    """The hash of a public key as bo prints it: the sha-256 of the DER form of the key (the
    bytes its PEM block holds) — the way openssl computes it"""
    return hashlib.sha256(body_of_block(public_key)).hexdigest()


def fingerprints(text):
    """Every 'Public key sha256: ...' of the output, in their order"""
    return re.findall(r"Public key sha256: ([0-9a-f]{64})", text)


def reason(result):
    """The ERROR lines of bo (what it says on a failure)"""
    return "\n".join(line for line in (result.stdout + result.stderr).splitlines() if "ERROR" in line)
