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

""" A scenario of bo: a server, the project of the client and 'bo' run in it.

    with Scenario("sync") as s:
        s.project.write({"hello.txt": "hello\\n"})
        s.bo("sync")
        assert s.server.read() == {"hello.txt": "hello\\n"}

Every test in python is run by 'pm.py tests' (libpm/tests); one file of them can be started
itself (python3 -m libpm.tests.test_scenario_sync) or by pytest.

The binary is bo of the repository (bo.exe on windows) or the one named in the environment BO.
The environment BO_TEST_TLS_IMPL names the implementation of the secure connection of every
scenario unless a test says its own: 'openssl' (TLS, the default) or 'self-crypto' (the own
crypto of bo).
"""

import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def binary():
    """bo of the repository (bo.exe on windows), or the binary named in the environment BO"""
    for path in (os.environ.get("BO"), ROOT / ("bo.exe" if os.name == "nt" else "bo")):
        if path and Path(path).exists():
            return str(path)
    raise FileNotFoundError("bo is not built (./build_simple.sh), or name the binary in BO")


BO = binary()


def tls_impl_from_environment():
    """The implementation named in the environment BO_TEST_TLS_IMPL: 'openssl' when it says nothing"""
    name = os.environ.get("BO_TEST_TLS_IMPL", "").strip()
    if not name or name == "openssl":
        return "openssl"
    if name == "self-crypto":
        return "self-crypto"
    raise ValueError(f"BO_TEST_TLS_IMPL must be openssl or self-crypto, got '{name}'")


def quoted(text):
    """The text in double quotes for YAML: a backslash and a quote are escaped in them"""
    return '"' + str(text).replace("\\", "\\\\").replace('"', '\\"') + '"'


def rights_text(rights):
    """'rights' of bo-server.yml as its text: {"default": {"remote-ps": "bo"}, "clients": {"bot": {...}}}"""
    lines = ["rights:"]
    for section, value in rights.items():
        lines.append("  " + section + ":")
        for name, fields in value.items():
            if isinstance(fields, dict):
                lines.append("    " + name + ":")
                lines += ["      " + field + ": " + str(flag).lower() for field, flag in fields.items()]
            else:
                lines.append("    " + name + ": " + str(fields).lower())
    return "\n".join(lines) + "\n"


def free_port():
    """A port that nothing listens on right now (the system gives one)"""
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def wait_port(port):
    """Waits until something accepts connections on the port (10 seconds at the most)"""
    for _ in range(100):
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return
        except OSError:
            time.sleep(0.1)
    raise RuntimeError(f"the server did not start on the port {port}")


class Files:
    """A directory with files: write({'src/a.txt': 'text'}) makes them, read() gives them all"""

    def __init__(self, path):
        self.path = Path(path)
        self.path.mkdir(parents=True, exist_ok=True)

    def write(self, files):
        """Makes the files ({'src/a.txt': 'text'}), with the directories they need"""
        for name, content in files.items():
            path = self.path / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding="utf-8")

    def remove(self, *names):
        """Deletes the files; a directory goes with everything in it"""
        for name in names:
            path = self.path / name
            if path.is_dir():
                shutil.rmtree(path)
            else:
                path.unlink()

    def read(self):
        """Every file with its content: {'src/a.txt': 'text'}"""
        return {
            path.relative_to(self.path).as_posix(): path.read_text(encoding="utf-8")
            for path in sorted(self.path.rglob("*"))
            if path.is_file()
        }


class Scenario:  # pylint: disable=too-many-instance-attributes
    """A scenario of bo: the server in a directory of its own, the project of the client and
    its BO_HOME; 'with Scenario() as s:' starts the server and stops it. The attributes:
    project (a Files: write the files of the project there), server (a Files: the target
    directory of the server), home (BO_HOME), settings (the directory of bo-server.yml), port,
    and bo(*args) runs the client in the project"""

    # the attributes are what a test works with: the directories, the server, the settings
    def __init__(self, name="bo", rights=None, client="key", tls_impl=None):
        # rights: 'rights' of bo-server.yml; client: the name of the file of the key of this machine;
        # tls_impl: the implementation of the secure connection on both sides ('openssl' or
        # 'self-crypto', the own crypto of bo); None: the one the environment BO_TEST_TLS_IMPL
        # names, openssl when it says nothing
        self.rights = rights
        self.client = client
        self.tls_impl = tls_impl if tls_impl is not None else tls_impl_from_environment()
        self.dir = Path(tempfile.mkdtemp(prefix="bo-scenario-" + name + "-"))
        self.project = Files(self.dir / "project")
        self.server = Files(self.dir / "server")
        self.home = self.dir / "home"
        self.settings = self.dir / "server-settings"
        self.port = free_port()
        self.process = None
        self.log = None

    def __enter__(self):
        """Makes the settings of the server, the identity and the config of the client; starts
        the server"""
        self.settings.mkdir()
        subprocess.run([BO, "server", "init"], cwd=self.settings, check=True, capture_output=True)
        bo_server = self.settings / "bo-server.yml"
        bo_server.write_text(
            bo_server.read_text(encoding="utf-8").replace("port: 4319", "port: " + str(self.port)), encoding="utf-8"
        )
        if self.tls_impl != "openssl":
            bo_server.write_text(
                bo_server.read_text(encoding="utf-8") + "tls-impl: " + self.tls_impl + "\n", encoding="utf-8"
            )
        if self.rights is not None:
            bo_server.write_text(bo_server.read_text(encoding="utf-8") + rights_text(self.rights), encoding="utf-8")
        self.home.mkdir()
        self.bo("config", "pubkey")
        # both keys of the machine: the PEM one (openssl) and the one of X25519 (the own crypto)
        keys = (self.home / "id.pub").read_text(encoding="utf-8")
        keys += (self.home / "id-x25519.pub").read_text(encoding="utf-8")
        (self.settings / "clients" / (self.client + ".pub")).write_text(keys, encoding="utf-8")
        (self.home / "config.yml").write_text(
            "bo_version: test\n"
            "workdirs:\n"
            "  " + quoted(self.project.path) + ":\n"
            "    servers:\n"
            "      base:\n"
            '        host: "127.0.0.1"\n'
            "        port: " + str(self.port) + "\n"
            "        target_dir: " + quoted(self.server.path.as_posix()) + "\n"
            "        cache_path: " + quoted((self.home / "cache.sqlite").as_posix()) + "\n"
            + ("        tls_impl: " + quoted(self.tls_impl) + "\n" if self.tls_impl != "openssl" else ""),
            encoding="utf-8",
        )
        self.start_server()
        return self

    def start_server(self):
        """Starts the server of the scenario: it reads its settings and its keys at the start"""
        # the file is closed in stop_server(): the server goes on writing into it
        self.log = (self.dir / "server.log").open("ab")  # pylint: disable=consider-using-with
        # the server goes on after this method: it is stopped in stop_server()
        self.process = subprocess.Popen(  # pylint: disable=consider-using-with
            [BO, "server"], cwd=self.settings, stdin=subprocess.DEVNULL, stdout=self.log, stderr=subprocess.STDOUT
        )
        wait_port(self.port)

    def stop_server(self):
        """Stops the server (killed when it does not end in 10 seconds)"""
        if self.process is not None:
            self.process.terminate()
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
            self.process = None
        if self.log is not None:
            self.log.close()
            self.log = None

    def server_log(self):
        """What the server printed so far"""
        return (self.dir / "server.log").read_text(encoding="utf-8", errors="replace")

    def __exit__(self, error, *_):
        """Stops the server; the directory of the scenario is removed — unless the test failed"""
        self.stop_server()
        if error is None:
            shutil.rmtree(self.dir)
        else:
            print("the files of the scenario are kept in " + str(self.dir))

    def bo(self, *args, ok=True, answer="y\n"):
        """'bo <args>' in the project of the client. answer: what it gets on the standard input
        ('y' answers the question about the key of the server on the first contact). ok: the
        exit code has to be 0 (the output is in the message of the failure)"""
        result = subprocess.run(
            [BO, *args], cwd=self.project.path, env={**os.environ, "BO_HOME": str(self.home)}, input=answer,
            capture_output=True, text=True, encoding="utf-8", check=False,
        )
        output = f"bo {' '.join(args)}: exit code {result.returncode}\n{result.stdout}{result.stderr}"
        assert not ok or result.returncode == 0, output
        return result


def run_all(tests):
    """Runs the functions test_* of the module"""
    for name, test in sorted(tests.items()):
        if name.startswith("test_"):
            test()
            print("OK  " + name)
