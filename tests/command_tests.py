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
"""The tests of the commands of bo in python, all of them by one command:

    python3 tests/command_tests.py              # everything
    python3 tests/command_tests.py pubkey       # only the tests with 'pubkey' in the name

Two kinds of them:

  - the scenarios of tests/scenarios/test_*.py: a server, the project of the client and
    'bo' run in it (tests/scenarios/bo_scenario.py);
  - the command tests of this file: 'bo' alone, without the server — the keys of a machine,
    'bo server init' and the like.

They need the built bo of the repository (or the one named in the environment BO). They are
not in ctest: the C++ tests are (docs/TESTS.md), and these take longer and start servers.
The exit code is 0 when every test passed.
"""

import base64
from contextlib import contextmanager
import hashlib
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCENARIOS = ROOT / "tests" / "scenarios"
sys.path.insert(0, str(SCENARIOS))

from bo_scenario import BO  # noqa: E402  (the path above is what makes it importable)

X25519_BEGIN = "-----BEGIN BO X25519 PUBLIC KEY-----"
X25519_END = "-----END BO X25519 PUBLIC KEY-----"


# ---------------------------------------------------------------------
# the helpers of the command tests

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
        input="", capture_output=True, text=True, encoding="utf-8",
    )


def x25519_block(text):
    """The block of the public key of X25519 in the output of bo (the match, or None)"""
    return re.search(re.escape(X25519_BEGIN) + r"\n(.*?)\n" + re.escape(X25519_END), text, re.S)


def fingerprints(text):
    """Every 'Public key sha256: ...' of the output, in their order"""
    return re.findall(r"Public key sha256: ([0-9a-f]{64})", text)


def reason(result):
    """The ERROR lines of bo (what it says on a failure)"""
    return "\n".join(line for line in (result.stdout + result.stderr).splitlines() if "ERROR" in line)


# ---------------------------------------------------------------------
# 'bo config pubkey': both keys of the machine

def test_pubkey_prints_both_keys():
    with place("pubkey") as home:
        result = run_bo(home, "config", "pubkey")
        assert result.returncode == 0, reason(result)
        block = x25519_block(result.stdout)
        assert block is not None, "the block of the public key of X25519 is not printed"
        key = base64.b64decode(block.group(1))
        assert len(key) == 32, "the public key of X25519 is not 32 bytes"
        printed = fingerprints(result.stdout)
        # the key of openssl first, the one of the own crypto second
        assert len(printed) == 2 and printed[1] == hashlib.sha256(key).hexdigest(), printed
        for name in ("id.key", "id.crt", "id.pub", "id-x25519.key", "id-x25519.pub"):
            assert (home / name).is_file(), name + " is not made"
        assert (home / "id-x25519.pub").read_text(encoding="utf-8") == block.group(0) + "\n"
        private = [
            line for line in (home / "id-x25519.key").read_text(encoding="utf-8").splitlines()
            if line and not line.startswith("#")
        ]
        assert len(private) == 1 and len(base64.b64decode(private[0])) == 32
        assert private[0] not in result.stdout, "the private key is printed"
        if os.name != "nt":
            mode = (home / "id-x25519.key").stat().st_mode & 0o777
            assert mode == 0o600, "the private key is not for the owner only: %o" % mode


def test_pubkey_keeps_the_key_and_restores_the_public_one():
    with place("pubkey") as home:
        first = run_bo(home, "config", "pubkey")
        printed = fingerprints(first.stdout)
        again = run_bo(home, "config", "pubkey")
        assert again.returncode == 0 and fingerprints(again.stdout) == printed, "the keys changed"

        # the file of the public key is lost: it is written from the private key again
        (home / "id-x25519.pub").unlink()
        restored = run_bo(home, "config", "pubkey")
        assert restored.returncode == 0 and fingerprints(restored.stdout) == printed, reason(restored)
        assert (home / "id-x25519.pub").is_file()

        # a public key of another pair there: refused, and the file is not replaced
        another = X25519_BEGIN + "\n" + base64.b64encode(bytes(32)).decode() + "\n" + X25519_END + "\n"
        (home / "id-x25519.pub").write_text(another, encoding="utf-8")
        foreign = run_bo(home, "config", "pubkey")
        assert foreign.returncode == 12 and "is not of the private key" in reason(foreign), reason(foreign)
        assert (home / "id-x25519.pub").read_text(encoding="utf-8") == another

        # no private key any more: a new pair (its file of the public key replaces the old one)
        (home / "id-x25519.key").unlink()
        anew = run_bo(home, "config", "pubkey")
        assert anew.returncode == 0 and len(fingerprints(anew.stdout)) == 2, reason(anew)
        assert (home / "id-x25519.key").is_file() and x25519_block((home / "id-x25519.pub").read_text(encoding="utf-8"))


def test_pubkey_refuses_a_broken_private_key():
    with place("pubkey") as home:
        run_bo(home, "config", "pubkey")
        (home / "id-x25519.key").write_text("this is not a key\n", encoding="utf-8")
        broken = run_bo(home, "config", "pubkey")
        assert broken.returncode == 12 and "not a key of X25519" in reason(broken), reason(broken)


# ---------------------------------------------------------------------
# 'bo server init': the keys of the server for the own crypto

def test_server_init_makes_the_keys_for_the_own_crypto():
    with place("server") as settings:
        made = run_bo(settings, "server", "init", "--config-dir", settings)
        assert made.returncode == 0, reason(made)
        for name in ("server.key", "server.crt", "server.pub", "server-x25519.key", "server-x25519.pub"):
            assert (settings / name).is_file(), name + " is not made"
            assert name in made.stdout, name + " is not named in the output"
        block = x25519_block((settings / "server-x25519.pub").read_text(encoding="utf-8"))
        assert block is not None and len(base64.b64decode(block.group(1))) == 32

        # the settings are there already: everything is kept
        again = run_bo(settings, "server", "init", "--config-dir", settings)
        assert again.returncode == 24 and "already exists" in again.stdout, again.stdout
        assert "Created the keys" not in again.stdout, again.stdout


def test_server_init_with_an_own_key_for_the_own_crypto():
    with place("server") as settings:
        made = run_bo(settings, "server", "init", "--config-dir", settings)
        assert made.returncode == 0, reason(made)
        key = (settings / "server-x25519.key").read_bytes()
        own = settings / "own"
        own.mkdir()
        shutil.copy(settings / "server-x25519.key", own / "x25519.key")
        settings_file = settings / "bo-server.yml"

        # the public key is not named: it is made next to the private one
        settings_file.write_text(
            "port: 4319\nserver-key-private-x25519: " + str(own / "x25519.key") + "\n", encoding="utf-8"
        )
        inited = run_bo(settings, "server", "init", "--config-dir", settings)
        assert inited.returncode == 24 and "already exists" in inited.stdout, inited.stdout  # the settings are kept
        assert (own / "x25519.key").read_bytes() == key, "the private key of the settings is changed"
        assert str(own / "x25519.key.pub") in inited.stdout, inited.stdout
        block = x25519_block((own / "x25519.key.pub").read_text(encoding="utf-8"))
        assert block is not None and len(base64.b64decode(block.group(1))) == 32

        # a private key of the settings that is not there
        settings_file.write_text(
            "port: 4319\nserver-key-private-x25519: " + str(own / "lost.key") + "\n", encoding="utf-8"
        )
        lost = run_bo(settings, "server", "init", "--config-dir", settings)
        assert lost.returncode == 24 and "for the own crypto is not found" in reason(lost), reason(lost)

        # the public key without the private one is a mistake of the settings
        settings_file.write_text(
            "port: 4319\nserver-key-public-x25519: " + str(own / "x25519.key.pub") + "\n", encoding="utf-8"
        )
        apart = run_bo(settings, "server", "init", "--config-dir", settings)
        assert apart.returncode == 24 and "goes only together" in reason(apart), reason(apart)


# ---------------------------------------------------------------------
# the runner

def functions_of(module):
    """the functions test_* of a module: (the name, the function), sorted by the name"""
    return sorted((name, value) for name, value in vars(module).items() if name.startswith("test_") and callable(value))


def all_tests():
    """(the name, the function) of every test: the command tests of this file, then the scenarios"""
    yield from functions_of(sys.modules[__name__])
    for path in sorted(SCENARIOS.glob("test_*.py")):
        spec = importlib.util.spec_from_file_location(path.stem, path)
        module = importlib.util.module_from_spec(spec)
        sys.modules[path.stem] = module
        spec.loader.exec_module(module)
        yield from functions_of(module)


def run(words):
    """Runs the tests with a word of 'words' in the name (all of them when there is none).
    Returns the exit code"""
    tests = [(name, test) for name, test in all_tests() if not words or any(word in name for word in words)]
    failed = []
    started = time.time()
    for name, test in tests:
        before = time.time()
        try:
            test()
            print("OK    %s (%.1f sec)" % (name, time.time() - before))
        except Exception:  # noqa: BLE001  (a test fails by any exception: the others go on)
            failed.append(name)
            print("FAIL  %s" % name)
            traceback.print_exc(file=sys.stdout)
    print()
    print("=== %d passed, %d failed (%.0f sec) ===" % (len(tests) - len(failed), len(failed), time.time() - started))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(run(sys.argv[1:]))
