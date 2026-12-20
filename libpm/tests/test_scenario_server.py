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


""" The scenarios of the settings of the server (bo-server.yml) as the client sees them: the keys
made by 'bo server init', the default settings (nobody may connect until a key lies in clients),
'port', '--config-dir', several clients directories, the key of a machine in clients, the keys
of the server itself ('server-key-private'), allowed-dirs with 'bo sync', what the log tells
(the rights, the implementation). Through a raw socket the same settings are tried in the
conformance suite of C++ (test_bo_protocol_server.cpp); what needs no server at all is in
test_command_server.py """

import hashlib
import os
import shutil
import socket
import subprocess
import sys
import time

# the scenario of the client 'bot' with its rights is the same six lines as in
# test_scenario_remote.py: a test of the rights from the side of the server
# pylint: disable=duplicate-code

from ..utils_bo_scenario import (
    BO, WINDOWS_SERVER, Scenario, ScenarioConfig, body_of_block, fingerprint, run_all, said,
)
from ..utils_tests import PLATFORM, kind, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()
SERVER_KEYS = ("server.key", "server.crt", "server.pub", "server-x25519.key", "server-x25519.pub")


def both_keys(home):
    """ The keys of a machine for a file of a clients directory: the PEM block and the block of
    X25519 (the own crypto of bo) """
    return (home / "id.pub").read_text(encoding="utf-8") + (home / "id-x25519.pub").read_text(encoding="utf-8")


def identity_in(home):
    """ The keys of a machine made by bo in a BO_HOME of its own """
    subprocess.run([BO, "config", "pubkey"], cwd=home, env={**os.environ, "BO_HOME": str(home)},
                   capture_output=True, check=True)


def refused_because_of_the_key(result):
    """ The server did not accept the key of the machine (exit code 12 with the reason) """
    out = said(result)
    return result.returncode == 12 and "The server does not accept the key of this machine" in out, out


def test_server_uses_the_keys_of_init():
    """The server started in the directory made by 'bo server init' uses the keys made there:
    its log names the certificate (TLS) or the key of X25519 (the own crypto)"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-init")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        log = s.server_log()
        if s.tls_impl == "self-crypto":
            assert "public key sha256 " + fingerprint(s.settings / "server-x25519.pub") in log, log
        else:
            certificate = (s.settings / "server.crt").read_text(encoding="utf-8")
            assert "certificate sha256 " + hashlib.sha256(body_of_block(certificate)).hexdigest() in log, log


def test_server_default_settings():
    """With the default settings nobody may connect — the clients directory is empty, and the
    log of the server says so and where the keys have to be put; a key file put into the clients
    directory while the server runs lets the machine in at once"""
    sc_cfg = ScenarioConfig()
    sc_cfg.name("server-default")  # no client: the key of this machine does not go into clients
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        ok, out = refused_because_of_the_key(s.bo("sync", ok=False))
        assert ok, out
        log = s.server_log()
        assert "nobody is accepted" in log and str(s.settings / "clients") in log, log
        (s.settings / "clients" / "test-machine.pub").write_text(both_keys(s.home), encoding="utf-8")
        s.bo("sync")
        assert s.server.read() == {"hello.txt": "hello\n"}


def test_server_port_of_the_settings():
    """The server listens on the port of its settings, and not on the default one"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-port")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        with socket.create_connection(("127.0.0.1", s.port), timeout=2):
            pass
        try:
            socket.create_connection(("127.0.0.1", 4319), timeout=1).close()
        except OSError:
            pass
        else:
            raise AssertionError("something listens on the default port 4319 while the settings name another one")


def test_server_config_dir():
    """'bo server --config-dir <dir>': the settings and the keys are taken from another
    directory than the working one"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-config-dir")
    sc_cfg.elsewhere(True)
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        assert (s.settings / "bo-server.yml").is_file() and all((s.settings / name).is_file() for name in SERVER_KEYS)
        assert not (s.server_cwd / "bo-server.yml").exists(), "the settings are not looked for in the working directory"


def test_server_clients_directories():
    """Several clients directories with relative paths: an empty one and a missing one — nobody
    may connect; a key in the first one lets the machine in, so does one in the second; when
    that directory disappears nobody may connect any more"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-clients")
    sc_cfg.clients(["keys/first", "keys/second"])
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        (s.settings / "keys/first").mkdir(parents=True)  # the second one does not exist
        ok, out = refused_because_of_the_key(s.bo("sync", ok=False))
        assert ok, out
        (s.settings / "keys/first/machine.pub").write_text(both_keys(s.home), encoding="utf-8")
        s.bo("sync")
        shutil.rmtree(s.settings / "keys/first")
        (s.settings / "keys/second").mkdir()
        (s.settings / "keys/second/machine.pub").write_text(both_keys(s.home), encoding="utf-8")
        s.project.write({"later.txt": "later\n"})
        s.bo("sync")
        assert s.server.read() == {"hello.txt": "hello\n", "later.txt": "later\n"}
        shutil.rmtree(s.settings / "keys/second")
        s.project.write({"latest.txt": "latest\n"})
        ok, out = refused_because_of_the_key(s.bo("sync", ok=False))
        assert ok, out


def test_server_clients_key():
    """A machine whose key is in the clients directory is let in; a machine with another key is
    refused with the reason"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-clients-key")
    sc_cfg.client("known")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")  # the key of this machine lies in clients/known.pub
        assert s.server.read() == {"hello.txt": "hello\n"}
        other = s.dir / "other_home"
        other.mkdir()
        identity_in(other)
        shutil.copy(s.home / "config.yml", other / "config.yml")
        stranger = s.bo("sync", home=other, ok=False)
        ok, out = refused_because_of_the_key(stranger)
        assert ok, out
        assert s.server.read() == {"hello.txt": "hello\n"}


@kind(KIND, crypto="openssl")
def test_server_keys_of_the_settings():
    """'server-key-private' names the key of the server: the public key is made from it
    ('server-key-public'), and the log tells the key and the certificate it uses; the certificate
    is made from the key when it is missing; 'server-key-private' alone: the certificate is made
    and is enough for the server. The keys of openssl: TLS only"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-keys")
    sc_cfg.tls_impl("openssl")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        keys = s.dir / "mykeys"
        keys.mkdir()
        identity_in(keys)  # its id.key is taken as the key of the server
        (keys / "id.crt").unlink()
        config = s.settings / "bo-server.yml"
        config.write_text(f"port: {s.port}\nserver-key-private: {keys}/id.key\n"
                          f"server-key-public: {keys}/server.pub\n", encoding="utf-8")
        s.stop_server()
        s.start_server()
        assert (keys / "server.pub").is_file()  # made from the private key
        log = s.server_log()
        certificate = (keys / "id.crt").read_text(encoding="utf-8")
        digest = hashlib.sha256(body_of_block(certificate)).hexdigest()
        assert "the private key " in log and str(keys / "id.key") in log, log
        assert "the certificate " in log and str(keys / "id.crt") in log, log
        assert "certificate sha256 " + digest in log, log
        s.bo("sync")  # the server works with these keys
        assert s.server.read() == {"hello.txt": "hello\n"}

        (keys / "id.crt").unlink()  # the certificate is made from the key when it is missing
        s.stop_server()
        s.start_server()
        assert (keys / "id.crt").is_file()
        certificate = (keys / "id.crt").read_text(encoding="utf-8")
        digest = hashlib.sha256(body_of_block(certificate)).hexdigest()
        assert "certificate sha256 " + digest in s.server_log(), s.server_log()

        config.write_text(f"port: {s.port}\nserver-key-private: {keys}/id.key\n", encoding="utf-8")
        (keys / "id.crt").unlink()
        s.stop_server()
        s.start_server()
        s.project.write({"again.txt": "again\n"})
        s.bo("sync")  # the certificate made from the key is enough for the server
        assert s.server.read() == {"hello.txt": "hello\n", "again.txt": "again\n"}


def test_sync_in_allowed_dirs():
    """allowed-dirs: 'bo sync' into an allowed directory works; into a directory outside the
    list: exit code 13 with the reason, nothing is written; a symbolic link inside the target
    directory that leads out of the list: the file is not written through it (exit code 7)"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-allowed")
    sc_cfg.allowed_dirs(["allowed"])
    sc_cfg.target("allowed/proj")
    with Scenario(sc_cfg) as s:
        other = s.dir / "other"  # not allowed
        other.mkdir()
        s.project.write({"a.txt": "a\n"})
        s.bo("sync")
        assert (s.server.path / "a.txt").is_file()
        if not WINDOWS_SERVER and os.name != "nt":
            link = s.server.path / "link"
            link.symlink_to(other)
            time.sleep(1.1)
            s.project.write({"link/escaped.txt": "through the link\n"})
            result = s.bo("sync", ok=False)
            out = said(result)
            assert result.returncode == 7 and "leads outside allowed-dirs" in out, out
            assert not (other / "escaped.txt").exists()
            s.project.remove("link")
            link.unlink()
        outside = s.dir / "outside"
        outside.mkdir()
        s.write_config(target=outside / "proj")
        result = s.bo("sync", answer="y\n", ok=False)
        out = said(result)
        assert result.returncode == 13 and "not in 'allowed-dirs' of bo-server.yml" in out, out
        assert not (outside / "proj").exists()


def test_server_tells_its_rights():
    """The log of the server tells the rights: a client that is not named gets 'default', and
    the machines that are named"""
    rights = {"default": {"remote-run": False, "remote-ps": "none"}, "clients": {"bot": {"remote-run": True}}}
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-rights")
    sc_cfg.rights(rights)
    sc_cfg.client("bot")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        log = s.server_log()
        assert "Rights (rights): a client that is not named" in log and "'bot'" in log, log


def test_server_names_its_implementation():
    """The log of the server names the implementation of the secure connection: TLS of openssl,
    or the own crypto of bo with the fingerprint of the key of the server"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("server-impl")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        log = s.server_log()
        if s.tls_impl == "self-crypto":
            assert "The own crypto of bo (Noise_XX_25519_ChaChaPoly_SHA256)" in log, log
            assert "public key sha256 " + fingerprint(s.settings / "server-x25519.pub") in log, log
        else:
            assert "TLS (openssl): " in log, log


if __name__ == "__main__":
    sys.exit(run_all(globals()))
