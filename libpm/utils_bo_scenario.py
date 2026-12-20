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
    sc_cfg = ScenarioConfig()
    sc_cfg.name("sync")
    with Scenario(cfg) as s:
        s.project.write({"hello.txt": "hello\\n"})
        s.bo("sync")
        assert s.server.read() == {"hello.txt": "hello\\n"}

Every test in python is run by 'pm.py tests' (libpm/tests); one file of them can be started
itself (python3 -m libpm.tests.test_scenario_sync) or by pytest. The server of a scenario is bo
of this machine too, unless the environment BO_SERVER names another command — the windows build
under wine, for example ('wine ./bo.exe'): the tests of libpm/tests/test_scenario_wine.py start
the scenario files that way.

The binary is bo of the repository (bo.exe on windows) or the one named in the environment BO.
The environment BO_TEST_TLS_IMPL names the implementation of the secure connection of every
scenario unless a test says its own: 'openssl' (TLS, the default) or 'self-crypto' (the own
crypto of bo).
"""

import base64
import hashlib
import os
from pathlib import Path
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import traceback
from unittest import SkipTest

from .utils_tests import SERVER_COMMAND, WINDOWS_SERVER

ROOT = Path(__file__).resolve().parents[1]


def binary():
    """bo of the repository (bo.exe on windows), or the binary named in the environment BO"""
    for path in (os.environ.get("BO"), ROOT / ("bo.exe" if os.name == "nt" else "bo")):
        if path and Path(path).exists():
            return str(path)
    raise FileNotFoundError("bo is not built (./build_simple.sh), or name the binary in BO")


BO = binary()

# The command the server of a scenario is started with ('server' is appended), and whether it
# is the windows build under wine: utils_tests knows (it names the platform of the server in
# the lines of the output)
SERVER = SERVER_COMMAND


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


def said(result):
    """Everything bo printed: its errors go to stderr"""
    return result.stdout + result.stderr


def body_of_block(block):
    """The bytes a PEM-like block holds: the base64 of its lines (the lines of dashes are not
    a part of it)"""
    return base64.b64decode("".join(line for line in block.splitlines() if not line.startswith("-----")))


def fingerprint(public_key):
    """sha256 of the 32 bytes of a key of X25519: given as a block of the public key, or as the
    file of it"""
    if not isinstance(public_key, str) or not public_key.startswith("-----"):
        public_key = Path(public_key).read_text(encoding="utf-8")
    return hashlib.sha256(body_of_block(public_key)).hexdigest()


def file_has(path, text, seconds):
    """Waits until the file holds the text (a fifth of a second at a time)"""
    for _ in range(int(seconds * 5)):
        try:
            if text in Path(path).read_text(encoding="utf-8", errors="replace"):
                return True
        except OSError:
            pass
        time.sleep(0.2)
    return False


def mode_of(path):
    """The rights of a file (the mode, without the bits of the type)"""
    return Path(path).stat().st_mode & 0o777


def server_cache(s):
    """ The cache of the files of the server — its SQLite base — opened read-only. The server
    keeps it open: a reader waits for the moment between its writes (timeout). The tables:
    files (target_dir, path, md5, size, updated_at, client, mtime_sec, mtime_ns) and targets
    (target_dir, scanned_at, ignore_patterns — one pattern a line) """
    path = s.settings / "bo-server-cache-files.sqlite"
    return sqlite3.connect("file:" + str(path) + "?mode=ro", uri=True, timeout=10)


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


def port_open(port):
    """Does something accept connections on the port?"""
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=0.2):
            return True
    except OSError:
        return False


def wait_port(port, attempts=100):
    """Waits until something accepts connections on the port (a tenth of a second an attempt)"""
    for _ in range(attempts):
        if port_open(port):
            return
        time.sleep(0.1)
    raise RuntimeError(f"the server did not start on the port {port}")


def wait_port_free(port, attempts=30):
    """Waits until nothing accepts connections on the port any more: the socket of a server that
    was stopped can stay for a moment (under wine the wineserver keeps it). Returns false when
    the port still answers"""
    for _ in range(attempts):
        if not port_open(port):
            return True
        time.sleep(0.1)
    return not port_open(port)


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


class ScenarioConfig:
    """ config for scenarios """
    def __init__(self):
        self.__options = {
            "name": "bo",
            "rights": None,
            "client": None,
            "tls_impl": None,
            "clients": None,
            "allowed_dirs": None,
            "target": None,
            "elsewhere": False,
        }

    def __opt(self, name, val=None):
        if name not in self.__options:
            sys.exit("Unknown scenario option '" + name + "'")
        if val is not None:
            self.__options[name] = val
        return self.__options[name]

    def name(self, val=None):
        """ scenario.name """
        return self.__opt("name", val)

    def rights(self, val=None):
        """ scenario.rights """
        return self.__opt("rights", val)

    def client(self, val=None):
        """ scenario.client """
        return self.__opt("client", val)

    def tls_impl(self, val=None):
        """ scenario.tls_impl """
        return self.__opt("tls_impl", val)

    def clients(self, val=None):
        """ scenario.clients """
        return self.__opt("clients", val)

    def allowed_dirs(self, val=None):
        """ scenario.allowed_dirs """
        return self.__opt("allowed_dirs", val)

    def target(self, val=None):
        """ scenario.target """
        return self.__opt("target", val)

    def elsewhere(self, val=None):
        """ scenario.elsewhere """
        return self.__opt("elsewhere", val)


class Scenario:  # pylint: disable=too-many-instance-attributes
    """A scenario of bo: the server in a directory of its own, the project of the client and
    its BO_HOME; 'with Scenario() as s:' starts the server and stops it. The attributes:
    project (a Files: write the files of the project there), server (a Files: the target
    directory of the server), home (BO_HOME), settings (the directory of bo-server.yml), port,
    and bo(*args) runs the client in the project"""

    # the attributes are what a test works with: the directories, the server, the settings
    def __init__(self, cfg: ScenarioConfig):
        # rights: 'rights' of bo-server.yml; client: the name of the file of the key of this machine
        # (None: the key is not put into clients — the test does with the keys what it needs);
        # tls_impl: the implementation of the secure connection on both sides ('openssl' or
        # 'self-crypto', the own crypto of bo); None: the one the environment BO_TEST_TLS_IMPL
        # names, openssl when it says nothing; clients: the directories with the keys for
        # 'clients' of the settings instead of the one of the scenario (the keys are the test's);
        # allowed_dirs: the list for 'allowed-dirs' of the settings; target: the target directory
        # of the server (the directory 'server' of the scenario by default) — a relative path is
        # of the directory of the scenario; elsewhere: the
        # server runs in another directory and gets '--config-dir' with its settings
        self.__cfg = cfg
        self.rights = cfg.rights()
        self.client = cfg.client()
        self.tls_impl = cfg.tls_impl() if cfg.tls_impl() is not None else tls_impl_from_environment()
        self.clients = cfg.clients()
        self.elsewhere = cfg.elsewhere()
        self.dir = Path(tempfile.mkdtemp(prefix="bo-scenario-" + self.__cfg.name() + "-"))
        self.project = Files(self.dir / "project")
        self.server = Files(self.place(cfg.target()) if cfg.target() else self.dir / "server")
        self.allowed_dirs = None
        if cfg.allowed_dirs() is not None:
            self.allowed_dirs = [self.place(path) for path in cfg.allowed_dirs()]
        self.home = self.dir / "home"
        self.settings = self.dir / "server-settings"
        self.server_cwd = self.dir / "elsewhere" if cfg.elsewhere() else self.settings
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
        settings = bo_server.read_text(encoding="utf-8")
        if self.clients is not None:  # the directories of the test instead of the one of the template
            listed = "".join("  - " + quoted(path) + "\n" for path in self.clients)
            settings = settings.replace("  - ./clients\n", listed)
        if self.tls_impl != "openssl":
            settings += "tls-impl: " + self.tls_impl + "\n"
        if self.allowed_dirs is not None:
            settings += "allowed-dirs:\n" + "".join("  - " + quoted(str(path)) + "\n" for path in self.allowed_dirs)
        if self.rights is not None:
            settings += rights_text(self.rights)
        bo_server.write_text(settings, encoding="utf-8")
        self.home.mkdir()
        self.bo("config", "pubkey")
        if self.client is not None:
            # both keys of the machine: the PEM one (openssl) and the one of X25519 (the own crypto)
            keys = (self.home / "id.pub").read_text(encoding="utf-8")
            keys += (self.home / "id-x25519.pub").read_text(encoding="utf-8")
            (self.settings / "clients" / (self.client + ".pub")).write_text(keys, encoding="utf-8")
        self.write_config()
        self.start_server()
        return self

    def write_config(self, with_cache=True, target=None, **fields):
        """ The config of the client (config.yml of BO_HOME) anew: the project of the scenario
        with its server 'base', and the fields given (for example tls_fingerprint=...) — no
        other. with_cache: cache_path names the usual file of the scenario; without it the cache
        gets its usual place of itself. target: another target directory than the one of the
        scenario """
        lines = [
            "bo_version: test",
            "workdirs:",
            "  " + quoted(self.project.path) + ":",
            "    servers:",
            "      base:",
            '        host: "127.0.0.1"',
            "        port: " + str(self.port),
            "        target_dir: " + quoted(self.server_dir() if target is None else self.path_for_server(target)),
        ]
        if with_cache:
            lines.append("        cache_path: " + quoted((self.home / "cache.sqlite").as_posix()))
        if self.tls_impl != "openssl":  # the implementation of the server, unless a field names another one
            fields = {"tls_impl": self.tls_impl, **fields}
        lines += ["        " + name + ": " + quoted(value) for name, value in fields.items()]
        (self.home / "config.yml").write_text("\n".join(lines) + "\n", encoding="utf-8")

    def place(self, path):
        """ A path of the scenario: a relative one is of its directory (known only once the
        scenario is made — that is why the parameters take relative paths) """
        return Path(path) if os.path.isabs(str(path)) else self.dir / path

    def server_dir(self):
        """ The target directory as the client names it to the server: as it is — or as windows
        sees it for a server under wine (Z: is / there) """
        if WINDOWS_SERVER:
            return "Z:" + str(self.server.path).replace("/", "\\")
        return self.server.path.as_posix()

    def path_for_server(self, path):
        """ Another path as the client names it to the server (see server_dir) """
        if WINDOWS_SERVER:
            return "Z:" + str(path).replace("/", "\\")
        return str(path)

    def start_server(self):
        """Starts the server of the scenario: it reads its settings and its keys at the start.
        Under wine it starts slowly now and then: 40 seconds are given there"""
        # the socket of the server that was stopped must be gone, or the port would answer before
        # the new server is up
        wait_port_free(self.port)
        # the file is closed in stop_server(): the server goes on writing into it
        self.log = (self.dir / "server.log").open("ab")  # pylint: disable=consider-using-with
        # the server goes on after this method: it is stopped in stop_server()
        command = [*(SERVER or [BO]), "server"]
        if self.elsewhere:
            self.server_cwd.mkdir(parents=True, exist_ok=True)
            command += ["--config-dir", str(self.settings)]
        self.process = subprocess.Popen(  # pylint: disable=consider-using-with
            command, cwd=self.server_cwd, stdin=subprocess.DEVNULL, stdout=self.log, stderr=subprocess.STDOUT,
        )
        # The port alone is not enough: under wine the socket of the stopped server can stay in
        # the wineserver, and the port answers before the new server printed a line. The server
        # is believed on its own line — and that one comes with everything it tells at the start
        # (the keys, the rights), what the tests read right after the start
        for _ in range(400 if WINDOWS_SERVER else 100):
            if port_open(self.port) and "Start service listening" in self.server_log():
                return
            time.sleep(0.1)
        raise RuntimeError(f"the server did not start on the port {self.port}")

    def stop_server(self):
        """Stops the server (killed when it does not end in 10 seconds)"""
        if self.process is not None:
            self.process.terminate()
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
            self.process = None
            wait_port_free(self.port)
        if self.log is not None:
            self.log.close()
            self.log = None

    def server_log(self):
        """What the server printed since it was started the last time (the paths as windows
        prints them under wine are made the posix way)"""
        log = (self.dir / "server.log").read_text(encoding="utf-8", errors="replace")
        starts = [at for at in range(len(log)) if log.startswith("Welcome to bo (", at)]
        return log[starts[-1]:].replace("\\", "/") if starts else log.replace("\\", "/")

    def __exit__(self, error, *_):
        """Stops the server; the directory of the scenario is removed — unless the test failed"""
        self.stop_server()
        if error is None:
            shutil.rmtree(self.dir)
        else:
            print("the files of the scenario are kept in " + str(self.dir))

    def bo(self, *args, ok=True, answer="y\n", cwd=None, home=None):
        """'bo <args>' in the project of the client (or in cwd), with BO_HOME of the scenario
        (or home). answer: what it gets on the standard input ('y' answers the question about
        the key of the server on the first contact). ok: the exit code has to be 0 (the output
        is in the message of the failure). What a command prints that is not utf-8 is replaced,
        not a failure of the test"""
        result = subprocess.run(
            [BO, *args], cwd=str(cwd or self.project.path), env={**os.environ, "BO_HOME": str(home or self.home)},
            input=answer, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False,
        )
        output = f"bo {' '.join(args)}: exit code {result.returncode}\n{result.stdout}{result.stderr}"
        assert not ok or result.returncode == 0, output
        return result


def run_all(tests):
    """Runs the functions test_* of the module when the file is started itself (python3 -m
    libpm.tests.test_scenario_sync) — the tests under wine do it — and prints the same lines
    as 'pm.py tests' (utils_tests.test_line), with the server named as the one it works with.
    Returns the exit code: 1 when a test failed"""
    from .utils_tests import tag_of, test_line  # pylint: disable=import-outside-toplevel
    names = sorted(name for name, test in tests.items() if name.startswith("test_") and callable(test))
    failed = 0
    skipped = 0
    for name in names:
        test = tests[name]
        before = time.time()
        try:
            test()
        except SkipTest as reason:
            skipped += 1
            print(test_line("SKIP", name, tag_of(test), note=str(reason)), flush=True)
            continue
        # a test fails by any exception: the others go on
        except Exception:  # pylint: disable=broad-except
            failed += 1
            print(test_line("FAIL", name, tag_of(test)), flush=True)
            traceback.print_exc(file=sys.stdout)
            continue
        print(test_line("OK", name, tag_of(test), time.time() - before), flush=True)
    print(f"=== {len(names) - failed - skipped} passed, {failed} failed, {skipped} skipped ===", flush=True)
    return 1 if failed else 0
