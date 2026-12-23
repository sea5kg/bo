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

"""The command tests of bo in python: 'bo' alone, without the server — both keys of a machine
by 'bo config pubkey', and 'bo server init' with the keys for the own crypto.

Run by 'pm.py tests' (every python test by one command), or itself:
    python3 -m libpm.tests.test_command_keys
"""

import base64
import hashlib
import os
import shutil
import sys

from ..utils_bo_commands import (
    X25519_BEGIN,
    X25519_END,
    fingerprints,
    hash_of_key,
    pem_block,
    place,
    reason,
    run_bo,
    x25519_block,
)
from ..utils_bo_scenario import run_all
from ..utils_tests import PLATFORM

KIND = "bo:" + PLATFORM  # bo alone: there is no server


# ---------------------------------------------------------------------
# 'bo config pubkey': both keys of the machine


def test_pubkey_prints_both_keys():
    """'bo config pubkey' makes both pairs of keys of the machine and prints both public keys

        with their fingerprints"""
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
            assert mode == 0o600, f"the private key is not for the owner only: {mode:o}"


def test_pubkey_keeps_the_key_and_restores_the_public_one():
    """A lost public key of X25519 is written from the private one again; a foreign one is

        refused; without the private key a new pair is made"""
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
    """A private key of X25519 that is not a key: refused with the reason"""
    with place("pubkey") as home:
        run_bo(home, "config", "pubkey")
        (home / "id-x25519.key").write_text("this is not a key\n", encoding="utf-8")
        broken = run_bo(home, "config", "pubkey")
        assert broken.returncode == 12 and "not a key of X25519" in reason(broken), reason(broken)


# ---------------------------------------------------------------------
# 'bo server init': the keys of the server for the own crypto


def test_server_init_makes_the_keys_for_the_own_crypto():
    """'bo server init' makes the keys of the server, the pair of X25519 included; run again, it keeps everything"""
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
    """server-key-private-x25519 names a private key: its public one is made next to it; one of
    the two without the other is a mistake of the settings"""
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


if __name__ == "__main__":
    sys.exit(run_all(globals()))


# ---------------------------------------------------------------------
# the PEM key of openssl: what 'bo config pubkey' does with it


def test_pubkey_makes_a_lost_pem_key_again():
    """A lost id.pub is written from the private key again; 'bo config pubkey' works when the
    identity exists already (it crashed once: the TLS library was not loaded in that path)"""
    with place("pubkey") as home:
        first = run_bo(home, "config", "pubkey")
        block = pem_block(first.stdout)
        assert first.returncode == 0 and block, first.stdout + first.stderr
        again = run_bo(home, "config", "pubkey")
        assert again.returncode == 0 and block.group(0) in again.stdout, again.stdout + again.stderr
        (home / "id.pub").unlink()
        restored = run_bo(home, "config", "pubkey")
        assert restored.returncode == 0 and block.group(0) in restored.stdout, restored.stdout + restored.stderr
        assert (home / "id.pub").is_file()


def test_the_hash_of_the_key_is_sha256_of_its_der():
    """'Public key sha256:' of the PEM key is the sha-256 of the DER form of the key — what
    openssl computes for it"""
    with place("pubkey") as home:
        result = run_bo(home, "config", "pubkey")
        printed = fingerprints(result.stdout)
        reference = hash_of_key((home / "id.pub").read_text(encoding="utf-8"))
        assert printed and printed[0] == reference, printed  # the key of openssl is the first one


def test_the_files_of_the_keys_and_their_modes():
    """A machine has id.key, id.crt, id.pub and the pair of X25519; a server has server.key,
    server.crt, server.pub and its pair; the private keys are for the owner only"""
    with place("keys") as home, place("keys") as settings:
        run_bo(home, "config", "pubkey")
        run_bo(settings, "server", "init", "--config-dir", settings)
        for directory, stem in ((home, "id"), (settings, "server")):
            names = sorted(path.name for path in directory.iterdir() if path.name.startswith(stem))
            expected = [stem + ".key", stem + ".crt", stem + ".pub", stem + "-x25519.key", stem + "-x25519.pub"]
            assert names == sorted(expected), names
            if os.name != "nt":
                for private in (stem + ".key", stem + "-x25519.key"):
                    mode = (directory / private).stat().st_mode & 0o777
                    assert mode == 0o600, f"{private} is not for the owner only: {mode:o}"


def test_server_init_makes_the_settings_again_and_keeps_the_keys():
    """The settings of the server are lost and its keys are there: 'bo server init' makes the
    settings and the clients directory again, and keeps the keys"""
    with place("server") as settings:
        made = run_bo(settings, "server", "init", "--config-dir", settings)
        assert made.returncode == 0, made.stdout + made.stderr
        key = (settings / "server.key").read_bytes()
        (settings / "bo-server.yml").unlink()
        shutil.rmtree(settings / "clients")
        again = run_bo(settings, "server", "init", "--config-dir", settings)
        assert again.returncode == 0 and (settings / "bo-server.yml").is_file(), again.stdout + again.stderr
        assert (settings / "clients").is_dir() and (settings / "server.key").read_bytes() == key, (
            again.stdout + again.stderr
        )
