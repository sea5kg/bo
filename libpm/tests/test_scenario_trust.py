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


""" Whom the client trusts and whom the server lets in — with TLS and with the own crypto of bo
alike: the implementation is the one BO_TEST_TLS_IMPL names. It was test_bo_tls in C++:
tls_fingerprint of the config, known_hosts and the question "trust this server?", 'tls_impl' of
the config, and the keys of the machines in the clients directory of the server """

import collections
import hashlib
import os
import shutil
import subprocess
import sys

from ..utils_bo_scenario import (
    BO, WINDOWS_SERVER, Scenario, ScenarioConfig, body_of_block, fingerprint, run_all, said, tls_impl_from_environment,
)
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()
IMPL = tls_impl_from_environment()
OTHER_IMPL = "openssl" if IMPL == "self-crypto" else "self-crypto"
MARKER = "the server public key sha256 "  # printed by the client after the handshake
REFUSED_KEY = "The server does not accept the key of this machine"


# the keys of a machine in its directory: the PEM block of its public key, its certificate, and
# the block of its key of X25519 (for the own crypto of bo)
Machine = collections.namedtuple("Machine", "pem certificate x25519")


def machine(directory, stem="id"):
    """ The keys of a machine that are in the directory ('id.*' of a client, 'server.*' of the
    server) """
    return Machine(*[(directory / (stem + ending)).read_text(encoding="utf-8")
                     for ending in (".pub", ".crt", "-x25519.pub")])


def key_of(keys, certificate=False):
    """ What the clients directory of the server gets for a machine: its PEM block — the
    certificate instead of the key when asked for (TLS only: there are no certificates for the
    own crypto) — and with the own crypto the block of X25519 next to it """
    block = keys.certificate if certificate and IMPL == "openssl" else keys.pem
    return block + (keys.x25519 if IMPL == "self-crypto" else "")


def other_machine(s):
    """ A machine more, made by bo itself in a BO_HOME of its own """
    home = s.dir / "other_home"
    home.mkdir()
    subprocess.run([BO, "config", "pubkey"], cwd=home, env={**os.environ, "BO_HOME": str(home)},
                   capture_output=True, check=True)
    return machine(home)


def server_fingerprint(s):
    """ What 'tls_fingerprint' pins: the sha-256 of the certificate of the server with TLS, the
    fingerprint of its key of X25519 with the own crypto """
    if IMPL == "self-crypto":
        return fingerprint(s.settings / "server-x25519.pub")
    return hashlib.sha256(body_of_block((s.settings / "server.crt").read_text(encoding="utf-8"))).hexdigest()


def server_key_hash(s):
    """ The hash of the public key of the server: what known_hosts keeps. The sha-256 of the DER
    form of the key with TLS — the way openssl computes it too """
    if IMPL == "self-crypto":
        return server_fingerprint(s)
    return hashlib.sha256(body_of_block((s.settings / "server.pub").read_text(encoding="utf-8"))).hexdigest()


def server_key_block(s):
    """ The key of the server as a file of known_hosts can hold it: its PEM block with TLS, its
    block of X25519 with the own crypto """
    name = "server-x25519.pub" if IMPL == "self-crypto" else "server.pub"
    return (s.settings / name).read_text(encoding="utf-8")


def set_keys(s, text=""):
    """ The clients directory of the server anew, with one file holding the keys given — or
    empty: then nobody may connect """
    clients = s.settings / "clients"
    shutil.rmtree(clients)
    clients.mkdir()
    if text:
        (clients / "key.pub").write_text(text, encoding="utf-8")


def expect_synced(s, answer=""):
    """ The sync works and the remote commands too; answer is typed in (the question about the
    key of the server is answered with it) """
    synced = s.bo("sync", answer=answer, ok=False)
    assert synced.returncode == 0 and s.server.read() == s.project.read(), said(synced)
    assert MARKER in said(synced), said(synced)  # the key of the server is shown after the handshake
    if WINDOWS_SERVER:
        return  # cmd.exe under wine has no pipes of a shell: the remote commands are of the suites there
    run = s.bo("remote", "run", "echo", "via", "tls", answer=answer, ok=False)
    assert run.returncode == 0 and "via tls\n" in said(run), said(run)
    # a line longer than one TLS record (16 KB) has to arrive complete
    long = s.bo("remote", "run", "head -c 20000 /dev/zero | tr '\\0' a", answer=answer, ok=False)
    assert long.returncode == 0 and "a" * 20000 in said(long), said(long)[:300]


def expect_refused(s, code, text):
    """ The client refuses the server: nothing is synced """
    refused = s.bo("sync", ok=False)
    assert refused.returncode == code and text in said(refused), said(refused)
    assert s.server.read() == {}, s.server.read()


def expect_key_refused(s, name):
    """ The server refuses the key of the client: the client says so, shows its public key and
    where to add it """
    refused = s.bo("sync", ok=False)
    out = said(refused)
    assert refused.returncode == 12 and REFUSED_KEY in out, name + ":\n" + out
    assert "Save it as a file in a directory listed under 'clients'" in out, name + ":\n" + out
    assert "-----BEGIN PUBLIC KEY-----" in out and "Public key sha256: " in out, name + ":\n" + out


def test_trust_on_the_question():
    """ The client without settings: the sync works, the server is trusted on the question, and
    is not asked about again; known_hosts gets the line '<host>:<port> <hash of the key of the
    server>' """
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("trust-question")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        expect_synced(s, answer="y\n")  # the first contact: the question about the key of the server
        again = s.bo("sync", ok=False)
        assert again.returncode == 0 and "Trust this server" not in said(again), said(again)
        line = f"127.0.0.1:{s.port} {server_key_hash(s)}"
        assert line in (s.home / "known_hosts").read_text(encoding="utf-8")


def test_trust_pinned_by_the_fingerprint():
    """ tls_fingerprint of the config is the key of the server: no question is asked, and
    known_hosts is not made """
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("trust-pinned")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.write_config(tls_fingerprint=server_fingerprint(s))
        expect_synced(s)  # pinned: there is no question to answer
        assert not (s.home / "known_hosts").exists()


def test_trust_a_wrong_fingerprint():
    """ tls_fingerprint of another key: the client refuses the server, nothing is synced """
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("trust-wrong")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.write_config(tls_fingerprint="0" * 64)
        expect_refused(s, 12, "does not match")


def test_trust_impl_of_the_config():
    """ 'tls_impl' of the config: the implementation of the server works as without the field;
    the other one does not get through the handshake, and the client says what to look at;
    another value is a mistake of the config """
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("trust-impl")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.write_config(tls_fingerprint=server_fingerprint(s), tls_impl=IMPL)
        synced = s.bo("sync", ok=False)
        assert synced.returncode == 0 and s.server.read() == s.project.read(), said(synced)
        assert f"TLS ({IMPL}): " in said(synced), said(synced)
        s.write_config(tls_impl=OTHER_IMPL)
        wrong = s.bo("sync", ok=False)
        assert wrong.returncode == 12 and "tls_impl of this server in config.yml has to be the one" in said(wrong), (
            said(wrong)
        )
        assert not (s.home / "known_hosts").exists() and s.server.read() == s.project.read()
        s.write_config(tls_impl="self")
        invalid = s.bo("sync", ok=False)
        assert invalid.returncode == 2 and "'tls_impl' of the server 'base'" in said(invalid), said(invalid)
        assert "openssl or self-crypto (got 'self')" in said(invalid), said(invalid)


def test_trust_the_question():
    """ A server that is not in known_hosts: 'n' refuses it; no answer (a script) refuses it and
    tells how to trust it; 'y' trusts it and adds the line to known_hosts, and it is not asked
    about again. A known server with another key is refused without a question; known_hosts
    with the key of the server itself trusts it on any address """
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("trust-unknown")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        known_hosts = s.home / "known_hosts"
        line = f"127.0.0.1:{s.port} {server_key_hash(s)}"
        no = s.bo("sync", answer="n\n", ok=False)
        assert no.returncode == 12 and "not trusted" in said(no) and "Trust this server" in said(no), said(no)
        assert not known_hosts.exists()
        script = s.bo("sync", answer="", ok=False)  # no answer: the standard input is closed
        assert script.returncode == 12 and "in a terminal once" in said(script), said(script)
        assert line in said(script), said(script)
        yes = s.bo("sync", answer="y\n", ok=False)
        assert yes.returncode == 0 and "Trust this server and add its key to known_hosts?" in said(yes), said(yes)
        assert "added to " + str(known_hosts) in said(yes), said(yes)
        text = known_hosts.read_text(encoding="utf-8")
        assert "\n" + line + "\n" in text, text
        quiet = s.bo("sync", ok=False)
        assert quiet.returncode == 0 and "Trust this server" not in said(quiet) and "(known_hosts)" in said(quiet), (
            said(quiet)
        )
        # a known server with another key
        known_hosts.write_text(text.replace(line, f"127.0.0.1:{s.port} " + "0" * 64), encoding="utf-8")
        changed = s.bo("sync", answer="y\n", ok=False)  # would be trusted if the client asked
        assert changed.returncode == 12 and "has changed" in said(changed), said(changed)
        assert "Trust this server" not in said(changed), said(changed)
        # known_hosts with the key of the server itself
        known_hosts.write_text(server_key_block(s), encoding="utf-8")
        expect_synced(s)
        assert "(known_hosts)" in said(s.bo("sync", ok=False))


def test_trust_the_keys_of_the_machines():
    """ The clients directory of the server: the key of another machine there — this machine is
    refused and shown where to add its key; a certificate instead of the key lets it in (with
    TLS), so does a file with comments and another key; one file per machine; a key added while
    the server runs lets the machine in at once; an empty directory and a missing one refuse
    everybody """
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("trust-keys")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        (s.home / "known_hosts").write_text(server_key_block(s), encoding="utf-8")  # the client trusts the server
        this = machine(s.home)
        other = other_machine(s)
        expect_synced(s)
        set_keys(s, key_of(other))
        expect_key_refused(s, "the key of another machine is in the keys")
        text = "# the machine of Alice\n\n" + key_of(this, certificate=True) + "\n# a second key:\n" + key_of(other)
        set_keys(s, text)
        expect_synced(s)
        set_keys(s)  # one file per machine: only the other one
        (s.settings / "clients" / "other.pub").write_text(key_of(other), encoding="utf-8")
        expect_key_refused(s, "a file of another machine in the clients directory")
        # added while the server runs
        (s.settings / "clients" / "this-machine.pub").write_text(key_of(this), encoding="utf-8")
        assert s.bo("sync", ok=False).returncode == 0
        set_keys(s)
        expect_key_refused(s, "an empty clients directory")
        shutil.rmtree(s.settings / "clients")
        expect_key_refused(s, "a missing clients directory")


if __name__ == "__main__":
    sys.exit(run_all(globals()))
