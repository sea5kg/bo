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


""" The commands of the server without a running server: 'bo server' that does not start (no
settings, a broken bo-server.yml, keys of the settings that do not pass), 'bo server init' and
its keys, 'bo win-service' without the service manager. It was a part of test_bo_server in C++ """

import os
import shutil
import sys
from unittest import SkipTest

from ..utils_bo_commands import place, run_bo
from ..utils_bo_scenario import run_all, said
from ..utils_tests import PLATFORM

KIND = "bo:" + PLATFORM
SERVER_KEYS = ("server.key", "server.crt", "server.pub", "server-x25519.key", "server-x25519.pub")


def test_server_without_settings():
    """'bo server' without bo-server.yml does not start: exit code 22, and it says where to get
    the settings; with --config-dir the directory is named in the error"""
    with place("server") as home, place("server") as directory:
        result = run_bo(home, "server", cwd=directory)
        out = said(result)
        assert result.returncode == 22 and "bo-server.yml is not found" in out, out
        assert "bo server init" in out, out
        other = directory / "elsewhere"
        other.mkdir()
        result = run_bo(home, "server", "--config-dir", str(other), cwd=directory)
        assert result.returncode == 22 and str(other) in said(result), said(result)


def test_server_init():
    """'bo server init': creates bo-server.yml and the directory clients (empty: nobody may
    connect yet), and the keys of the server; the default settings are port 4319 with
    clients: ./clients, and the template names 'tls-impl'; the private key is for the owner
    only; it prints what it created"""
    with place("server") as settings:
        result = run_bo(settings, "server", "init", cwd=settings)
        config = settings / "bo-server.yml"
        clients = settings / "clients"
        out = said(result)
        assert result.returncode == 0 and config.is_file() and clients.is_dir(), out
        for name in SERVER_KEYS:
            assert (settings / name).is_file(), name + " is not made"
        text = config.read_text(encoding="utf-8")
        assert "port: 4319" in text and "  - ./clients" in text, text
        assert "# tls-impl: openssl" in text, text  # the template names the implementation
        assert not list(clients.iterdir()), "the default clients directory is not empty"
        if os.name != "nt":
            assert (settings / "server.key").stat().st_mode & 0o777 == 0o600, "the private key is for the owner only"
        for created in (config, clients, settings / "server.key", settings / "server.pub"):
            assert str(created) in out, (str(created) + " is not named", out)


def test_server_init_with_existing_settings():
    """'bo server init' with an existing bo-server.yml: it is not changed, exit code 24; the
    keys of the server that are missing are made"""
    with place("server") as settings:
        run_bo(settings, "server", "init", cwd=settings)
        config = settings / "bo-server.yml"
        config.write_text("port: 4321\n", encoding="utf-8")
        for name in ("server.key", "server.crt", "server.pub"):  # the keys are lost
            (settings / name).unlink()
        result = run_bo(settings, "server", "init", cwd=settings)
        out = said(result)
        assert result.returncode == 24 and config.read_text(encoding="utf-8") == "port: 4321\n", out
        assert "already exists" in out, out
        assert all((settings / name).is_file() for name in ("server.key", "server.crt", "server.pub")), out
        assert str(settings / "server.key") in out and "Created " + str(config) not in out, out


def test_server_init_in_another_directory():
    """'bo server init --config-dir <dir>': the settings, the clients directory and the keys of
    the server are created there"""
    with place("server") as settings:
        other = settings / "new" / "nested"
        result = run_bo(settings, "server", "init", "--config-dir", str(other), cwd=settings)
        assert result.returncode == 0 and (other / "bo-server.yml").is_file(), said(result)
        assert (other / "clients").is_dir() and all((other / name).is_file() for name in SERVER_KEYS), said(result)


def test_server_init_with_a_key_of_the_settings():
    """'bo server init' with 'server-key-private': the certificate and the public key of that key
    are made; with a private key that is not there: exit code 24, nothing is made"""
    with place("server") as settings:
        keys = settings / "mykeys"
        keys.mkdir()
        run_bo(keys, "config", "pubkey")  # its id.key is taken as the key of the server
        (keys / "id.crt").unlink()
        config = settings / "bo-server.yml"
        config.write_text("port: 4319\nserver-key-private: mykeys/id.key\nserver-key-public: mykeys/server.pub\n",
                          encoding="utf-8")
        result = run_bo(settings, "server", "init", cwd=settings)
        out = said(result)
        assert result.returncode == 24 and (keys / "id.crt").is_file() and (keys / "server.pub").is_file(), out
        assert str(keys / "server.pub") in out and str(keys / "id.crt") in out, out
        config.write_text("port: 4319\nserver-key-private: mykeys/missing.key\n", encoding="utf-8")
        (keys / "id.crt").unlink()
        result = run_bo(settings, "server", "init", cwd=settings)
        assert result.returncode == 24 and "The private key of the server is not found" in said(result), said(result)
        assert not (keys / "id.crt").exists()


def test_invalid_settings():
    """A broken bo-server.yml: the server does not start, exit code 23, and says what is wrong"""
    with place("server") as settings:
        config = settings / "bo-server.yml"
        run_bo(settings, "server", "init", cwd=settings)  # the keys of the server
        named = str(config)
        cases = [
            ("must be a number from 1 to 65535", "port: abc\n"),
            ("Unknown key 'prot'", "prot: 1\n"),
            ("'tls-impl' in " + named + " must be openssl or self-crypto (got 'self')", "tls-impl: self\n"),
            ("Unknown key 'require_tls'", "require_tls: false\n"),  # the settings of an earlier version
            ("'clients' in " + named + " must be the list of the directories with the keys",
             "clients: ./auth_keys\n"),
            ("'clients' in " + named + " has an empty path", "clients:\n  - ./auth_keys\n  - \n"),
            ("'rights' in " + named + " must be the mapping with 'default' and 'clients'", "rights: everybody\n"),
            ("Unknown key 'machines' in 'rights' of " + named, "rights:\n  machines: {}\n"),
            ("'clients' of 'rights' in " + named + " must be the mapping of the machines", "rights:\n  clients: []\n"),
            ("Unknown key 'speed' in 'default' of 'rights' (" + named + ")",
             "rights:\n  default:\n    speed: fast\n"),
            ("'remote-run' in 'default' of 'rights' (" + named + ") must be true or false",
             "rights:\n  default:\n    remote-run: yes\n"),
            ("'remote-ps' in 'bot' of 'clients' in 'rights' (" + named + ") must be none, bo or all",
             "rights:\n  clients:\n    bot:\n      remote-ps: maybe\n"),
            ("is not a YAML mapping", "{[not yaml"),
        ]
        for message, text in cases:
            config.write_text(text, encoding="utf-8")
            result = run_bo(settings, "server", cwd=settings)
            out = said(result)
            assert result.returncode == 23 and message in out, (repr(text), message, out)


def test_server_keys_that_do_not_pass():
    """'server-key-private' with a file that does not exist, 'server-key-public' with the key of
    another machine, a certificate next to the key that belongs to another key: the server does
    not start, exit code 31; mistakes in the settings: exit code 23"""
    with place("server") as settings:
        keys = settings / "mykeys"
        other = settings / "other_machine"
        keys.mkdir()
        other.mkdir()
        run_bo(keys, "config", "pubkey")  # its id.key is taken as the key of the server
        run_bo(other, "config", "pubkey")
        config = settings / "bo-server.yml"
        named = str(config)
        config.write_text("port: 4319\nserver-key-private: mykeys/missing.key\n", encoding="utf-8")
        result = run_bo(settings, "server", cwd=settings)
        out = said(result)
        assert result.returncode == 31 and "The private key of the server is not found" in out, out
        config.write_text("port: 4319\nserver-key-private: mykeys/id.key\nserver-key-public: other_machine/id.pub\n",
                          encoding="utf-8")
        result = run_bo(settings, "server", cwd=settings)
        out = said(result)
        assert result.returncode == 31 and "does not belong to the private key" in out, out
        shutil.copy(other / "id.crt", keys / "id.crt")
        config.write_text("port: 4319\nserver-key-private: mykeys/id.key\n", encoding="utf-8")
        result = run_bo(settings, "server", cwd=settings)
        out = said(result)
        assert result.returncode == 31 and "does not belong to the private key" in out, out
        mistakes = [
            ("'server-key-public' in " + named + " goes only together with 'server-key-private'",
             "server-key-public: mykeys/server.pub\n"),
            ("'server-key-private' in " + named + " must be the path of the key", "server-key-private: []\n"),
            ("Unknown key 'server-key'", "server-key: mykeys/id.key\n"),
        ]
        for message, text in mistakes:
            config.write_text("port: 4319\n" + text, encoding="utf-8")
            result = run_bo(settings, "server", cwd=settings)
            out = said(result)
            assert result.returncode == 23 and message in out, (repr(text), message, out)


def test_allowed_dirs_mistakes():
    """allowed-dirs with an empty path, and with something that is not a path: the server does
    not start, exit code 23"""
    with place("server") as settings:
        config = settings / "bo-server.yml"
        config.write_text("port: 4319\nallowed-dirs:\n  - \n", encoding="utf-8")
        result = run_bo(settings, "server", cwd=settings)
        out = said(result)
        message = "'allowed-dirs' in " + str(config) + " has an empty path"
        assert result.returncode == 23 and message in out, out
        config.write_text("port: 4319\nallowed-dirs:\n  - " + str(settings) + ": not-a-directory\n", encoding="utf-8")
        result = run_bo(settings, "server", cwd=settings)
        assert result.returncode == 23, said(result)


def test_win_service_log():
    """'bo win-service log': without --config-dir it is exit code 80 with the hint; '-n 2' the
    last two lines of the log; the whole log when it is short; 'bo win-service' without an action
    is the usage; an unknown action: exit code 3"""
    with place("server") as settings:
        result = run_bo(settings, "win-service", "log", cwd=settings)
        out = said(result)
        assert result.returncode == 80 and "--config-dir" in out, out
        (settings / "bo-server.log").write_text("first\nsecond\nthird\n", encoding="utf-8")
        result = run_bo(settings, "win-service", "log", "-n", "2", "--config-dir", str(settings), cwd=settings)
        out = said(result)
        assert result.returncode == 0 and "second\nthird\n" in out and "first" not in out, out
        result = run_bo(settings, "win-service", "log", "--config-dir", str(settings), cwd=settings)
        out = said(result)
        assert result.returncode == 0 and "first\nsecond\nthird\n" in out, out
        result = run_bo(settings, "win-service", cwd=settings)
        assert result.returncode == 1 and "Usage" in said(result), said(result)
        result = run_bo(settings, "win-service", "fly", cwd=settings)
        assert result.returncode == 3, said(result)


def test_win_service_on_another_system():
    """'bo win-service' on a system that is not windows: the mistakes of the arguments are said
    (exit code 80 with the hint), the settings are checked before anything is registered, and
    what would work on windows only says that it is for windows only"""
    if os.name == "nt":
        raise SkipTest("the answers of another system than windows are tried not on windows")
    with place("server") as settings:
        result = run_bo(settings, "win-service", "install", cwd=settings)
        out = said(result)
        assert result.returncode == 80 and "--config-dir" in out, out
        result = run_bo(settings, "win-service", "install", "--config-dir", str(settings), cwd=settings)
        out = said(result)
        assert result.returncode == 80 and "--user system|<name>" in out, out
        result = run_bo(settings, "win-service", "install", "--user", "system", "--config-dir", str(settings),
                        "--startup", "never", cwd=settings)
        out = said(result)
        assert result.returncode == 80 and "--startup must be auto or manual" in out, out
        result = run_bo(settings, "win-service", "install", "--user", "system", "--config-dir", str(settings),
                        cwd=settings)
        out = said(result)
        assert result.returncode == 80 and "bo-server.yml is not found" in out, out  # the settings are checked first
        run_bo(settings, "server", "init", "--config-dir", str(settings), cwd=settings)
        cases = [
            ("install", "--user", "system", "--config-dir", str(settings)),
            ("install", "--user", "DOMAIN\\alice", "--config-dir", str(settings)),  # an account is taken as it is
            ("status",),
            ("uninstall",),
            ("run", "--config-dir", str(settings)),
        ]
        for args in cases:
            result = run_bo(settings, "win-service", *args, cwd=settings)
            out = said(result)
            assert result.returncode == 80 and "for windows only" in out, (args, out)


if __name__ == "__main__":
    sys.exit(run_all(globals()))
