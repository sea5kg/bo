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

"""The own crypto of bo ('tls-impl: self-crypto' of the server, 'tls_impl' of the client): the
handshake Noise_XX_25519_ChaChaPoly_SHA256 instead of TLS, both machines proving the second
key of X25519."""

import os
import shutil
import subprocess
import sys

from ..utils_bo_scenario import BO, Scenario, ScenarioConfig, fingerprint, run_all, said
from ..utils_tests import PLATFORM, kind, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()  # the client and the server: bo of this machine


CRYPTO = "self-crypto"  # both sides speak the own crypto of bo


def client_config(scenario, tls_impl, fingerprint_of_server=None):
    """The config of the client with these fields of the server (the other ones stay)"""
    lines = [
        line for line in (scenario.home / "config.yml").read_text(encoding="utf-8").splitlines()
        if "tls_impl:" not in line and "tls_fingerprint:" not in line
    ]
    lines.append(f'        tls_impl: "{tls_impl}"')
    if fingerprint_of_server is not None:
        lines.append("        tls_fingerprint: " + fingerprint_of_server)
    (scenario.home / "config.yml").write_text("\n".join(lines) + "\n", encoding="utf-8")


def test_self_crypto_sync():
    """The own crypto of bo on both sides: the sync, the question about the key of the server, the
    other commands over the same channel, and no errors in the log of the server"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("self-crypto")
    sc_cfg.tls_impl("self-crypto")
    with Scenario(sc_cfg) as s:
        s.project.write({"src/main.cpp": "int main() {}\n", "hello.txt": "hello\n"})
        expected = {"src/main.cpp": "int main() {}\n", "hello.txt": "hello\n"}
        key = fingerprint(s.settings / "server-x25519.pub")

        # the first contact: the question about the key of the server, as with TLS
        first = s.bo("sync")
        assert "TLS (self-crypto): the own crypto of bo (Noise_XX_25519_ChaChaPoly_SHA256)" in first.stdout
        assert "the server public key sha256 " + key in first.stdout, first.stdout
        assert "Trust this server and add its key to known_hosts? [y/N]" in first.stdout
        assert s.server.read() == expected
        assert key in (s.home / "known_hosts").read_text(encoding="utf-8")
        again = s.bo("sync")
        assert "(known_hosts)" in again.stdout and "Trust this server" not in again.stdout, again.stdout

        # the other commands go through the same channel
        assert "via-self-crypto" in s.bo("remote", "run", "echo", "via-self-crypto").stdout
        (s.server.path / "made.txt").write_text("made on the server\n")
        assert "GET FILE made.txt" in s.bo("sync", "back").stdout
        assert (s.project.path / "made.txt").read_text(encoding="utf-8") == "made on the server\n"

        # the server checked the second key of the client, not the one of openssl
        log = s.server_log()
        assert "The own crypto of bo (Noise_XX_25519_ChaChaPoly_SHA256)" in log
        assert "public key sha256 " + key in log
        client_key = fingerprint(s.home / "id-x25519.pub")
        assert ", the client public key sha256 " + client_key in log, log
        # the end of every session is the usual one: no "Socket error" for a client that just
        # closed the connection (four sessions: two syncs, the command, the sync back)
        assert log.count("Disconnected 127.0.0.1:") == 4, log
        assert "ERROR" not in log, log


def test_self_crypto_needs_the_second_key_of_the_client():
    """The server has the PEM key of the machine only: the own crypto proves the other key, and
    the machine is refused — the client shows the key it needs"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("self-crypto-key")
    sc_cfg.tls_impl("self-crypto")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        pem = (s.home / "id.pub").read_text(encoding="utf-8")
        (s.settings / "clients" / (s.client + ".pub")).write_text(pem, encoding="utf-8")
        refused = s.bo("sync", ok=False)
        assert refused.returncode == 12, said(refused)
        assert "The server does not accept the key of this machine" in refused.stdout, refused.stdout
        assert "-----BEGIN BO X25519 PUBLIC KEY-----" in refused.stdout, refused.stdout
        assert "Public key sha256: " + fingerprint(s.home / "id-x25519.pub") in refused.stdout
        assert s.server.read() == {}
        assert "Rejected 127.0.0.1:" in s.server_log() and "the key is not in" in s.server_log()


@kind(KIND, crypto="openssl+self-crypto")
def test_self_crypto_does_not_understand_openssl():
    """The implementations do not understand each other: whichever side is of the own crypto,
    the handshake fails at once and the client is told what to look at"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("self-crypto-openssl-server")
    sc_cfg.tls_impl("openssl")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        client_config(s, "self-crypto")
        wrong = s.bo("sync", ok=False)
        assert wrong.returncode == 12, said(wrong)
        # what is said first depends on the server: an alert of TLS that is not of this protocol, or
        # just the end of the connection
        spoken = "the server does not speak the own crypto of bo" in said(wrong)
        closed = "the peer closed the connection in the handshake" in said(wrong)
        assert spoken or closed, said(wrong)
        assert "tls_impl of this server in config.yml has to be the one the server names" in said(wrong)
        assert s.server.read() == {}
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("self-crypto-openssl-client")
    sc_cfg.tls_impl("self-crypto")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        client_config(s, "openssl")
        wrong = s.bo("sync", ok=False)
        assert wrong.returncode == 12, said(wrong)
        assert "tls_impl of this server in config.yml has to be the one the server names" in said(wrong)
        assert "the client does not speak the own crypto of bo" in s.server_log()
        assert s.server.read() == {}


def test_self_crypto_pinning():
    """tls_fingerprint is the fingerprint of the key of X25519 of the server: the right one lets
    the client in without the question, a wrong one stops it before anything is sent"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("self-crypto-pin")
    sc_cfg.tls_impl("self-crypto")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        key = fingerprint(s.settings / "server-x25519.pub")
        client_config(s, "self-crypto", key)
        pinned = s.bo("sync")
        assert "the server public key sha256 " + key + " (tls_fingerprint)" in pinned.stdout, pinned.stdout
        assert not (s.home / "known_hosts").exists()
        client_config(s, "self-crypto", "0" * 64)
        wrong = s.bo("sync", ok=False)
        assert wrong.returncode == 12, said(wrong)
        assert "The fingerprint of the server key does not match the config: expected " + "0" * 64 in said(wrong)


def test_self_crypto_a_changed_key_of_the_server():
    """The server is trusted by known_hosts; then it has another key: refused before anything
    is sent"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("self-crypto-changed")
    sc_cfg.tls_impl("self-crypto")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        s.project.write({"later.txt": "later\n"})
        other = s.dir / "other-home"
        other.mkdir()
        environment = {**os.environ, "BO_HOME": str(other)}
        subprocess.run([BO, "config", "pubkey"], cwd=s.project.path, env=environment, capture_output=True, check=True)
        s.stop_server()
        shutil.copy(other / "id-x25519.key", s.settings / "server-x25519.key")
        shutil.copy(other / "id-x25519.pub", s.settings / "server-x25519.pub")
        s.start_server()
        changed = s.bo("sync", ok=False)
        assert changed.returncode == 12, said(changed)
        assert "The public key of the server 127.0.0.1:" + str(s.port) + " has changed!" in said(changed), said(changed)
        # nothing was sent to the server with another key
        assert s.server.read() == {"hello.txt": "hello\n"}


if __name__ == "__main__":
    sys.exit(run_all(globals()))
