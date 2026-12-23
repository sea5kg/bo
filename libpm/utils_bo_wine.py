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


""" The windows build of bo under wine (linux): the archive bo-win-<version>.zip unpacked, and
a wine prefix of its own. What runs under wine: the suites of C++ with the windows server
(SUITES), the files of scenarios of python with it (SCENARIOS, the client is bo of this
machine), and the windows client with the windows server on paths with non-ascii letters.

The prefix (about 1.2 GB) and the logs live in a directory of its own in the temporary
directory of the system, or in BO_WINE_CHECK_DIR; the prefix is made anew for every run and
removed when the tests are over (where the temporary directory is tmpfs it would keep 1.2 GB
of the RAM between the runs otherwise). BO_WINE_CHECK_KEEP=1 keeps everything.

When there is no wine here, or no windows archive (./pm.py build --win makes it), the tests
are skipped: SkipTest says why.

Under wine the windows server runs the commands through cmd.exe with CRLF line ends: the
checks of the suites that compare the output of a remote command with a posix shell are known
to fail there and are not counted (KNOWN_UNDER_WINE) """

from contextlib import contextmanager
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from unittest import SkipTest
import zipfile

from .utils_bo_scenario import ROOT, quoted

PORT = 4319  # of the suites and of the windows server: the tests run one after another
SUITES = ["test_bo_protocol"]
# The files of scenarios of libpm/tests that run with the windows server too: each one is started
# as a program, with BO_SERVER naming the server under wine (the client is bo of this machine).
# The scenarios that were suites of C++ come here as they move to python
SCENARIOS = [
    "test_scenario_client_cache",
    "test_scenario_cli",
    "test_scenario_diff",
    "test_scenario_ignore",
    "test_scenario_remote",
    "test_scenario_server",
    "test_scenario_server_cache",
    "test_scenario_sync",
    "test_scenario_sync_back",
    "test_scenario_trust",
]
# The scenarios that are known to fail with a windows server under wine: cmd.exe has no pipes
# of a shell and quotes its own way, and the paths it prints are windows ones
SCENARIOS_KNOWN_UNDER_WINE = (
    "test_remote_run_arguments_and_output",
    "test_remote_run_in_background",
    "test_remote_ps_running",
)
# a line of a test in the output of a file of scenarios started as a program (utils_tests.test_line)
TEST_LINE = re.compile(r"^(OK|FAIL|SKIP)\s+(test_\w+)\b")

# the checks of the suites of C++ that are known to fail under wine (the docstring of the module
# says why)
KNOWN_UNDER_WINE = (
    'remote run |remote command works|output line is not truncated|bo remote run -b. returns at once'
    '|bo remote run -b. without -o|bo remote run -b.: the command was still running'
    '|bo remote ps.: a process that goes on'
)  # cmd.exe and CRLF under wine; a posix shell for the background command
# the passes of non_ascii_paths: the implementation, what Grüße.txt holds before the pass (after
# its first sync), and what it is changed to
PASSES = (("openssl", "hello", "hello v2"), ("self-crypto", "hello v3", "hello v4"))


def processes_of(prefix, name=None):
    """ The numbers of the processes that work with this wine prefix — wine, the wineserver and
    what it started: the environment of a process names the prefix. name: only the processes
    with this name (for example 'wineserver'). Linux: /proc """
    wanted = ("WINEPREFIX=" + str(prefix)).encode("utf-8") + b"\0"
    numbers = []
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            if name is not None and (entry / "comm").read_text(encoding="utf-8").strip() != name:
                continue
            if wanted in (entry / "environ").read_bytes():
                numbers.append(int(entry.name))
        except OSError:
            continue  # the process is gone already, or it is of another user
    return numbers


def windows_path(path):
    """ The path as windows sees it under wine (it mounts / as Z:): backslashes, and in a
    double-quoted scalar of YAML every backslash is written twice """
    return quoted("Z:" + str(path).replace("/", "\\"))


def version_of(archive):
    """ The version in the name of an archive bo-win-v<version>.zip, to sort them """
    return [int(number) for number in re.findall(r"\d+", archive.name)]


def say(text):
    """ A line for the one who runs the tests, at once (the output may go to a file: the tests
    under wine take minutes). The lines printed while the tests clean up after themselves must
    not fail even when the standard output is gone already """
    try:
        print(text, flush=True)
    except OSError:
        pass


class Report:
    """ What one scenario found: every step is said at once (OK: / FAIL:), the failures are kept
    as the problems of the test """

    def __init__(self):
        self.problems = []

    def expect(self, code, log, line, description):
        """ The program ended well and said the line; otherwise what it said is in the problem """
        if code == 0 and line in log:
            say("OK: " + description)
        else:
            said = " | ".join(part.strip() for part in log.splitlines() if part.strip())[:300]
            say(f"FAIL: {description} (exit {code}): {said}")
            self.problems.append(f"{description} (exit {code}): {said}")

    def check(self, description, condition):
        """ The condition holds """
        if condition:
            say("OK: " + description)
        else:
            say("FAIL: " + description)
            self.problems.append(description)


class NonAsciiPaths:  # pylint: disable=too-many-instance-attributes
    """ The files of the scenario where the windows client and the windows server work together
    on paths with non-ascii (utf-8) letters: the directory of the server, BO_HOME of the client
    with its config, the project and the target directory. The config names the paths as
    windows sees them under wine """

    def __init__(self, work):
        place = work / "w"
        self.place = place
        self.home = place / "users" / "Дмитрий" / ".bo-by-sea5kg"
        self.project = place / "проект demo.git"
        self.target = place / "цель"
        self.sub_dir = Path("MyApplication/Müllerberg, Bergland")
        self.server_dir = place / "server_cwd"
        self.settings = self.server_dir / "bo-server.yml"  # the server reads them from its directory
        self.config = self.home / "config.yml"
        self.environment = {"BO_HOME": "Z:" + str(self.home).replace("/", "\\")}  # the identity is made there

    def prepare(self, build):
        """ Makes the directories, the settings of the server, the keys of the client (the PEM
        one and the one of X25519 go to the clients directory of the server), the config of the
        client and the files of the project. Returns the problems """
        for directory in (self.home, self.project / self.sub_dir, self.target, self.server_dir):
            directory.mkdir(parents=True, exist_ok=True)
        self.settings.write_text(f"port: {PORT}\n", encoding="utf-8")
        code, output = build.said("config", "pubkey", cwd=self.place, extra_env=self.environment)
        if code != 0:
            return [f"bo config pubkey under wine: exit code {code}\n{output}"]
        keys = "".join((self.home / name).read_text(encoding="utf-8") for name in ("id.pub", "id-x25519.pub"))
        (self.server_dir / "clients").mkdir(exist_ok=True)
        (self.server_dir / "clients" / "windows-client.pub").write_text(keys, encoding="utf-8")  # both keys
        (self.project / "Grüße.txt").write_text("hello\n", encoding="utf-8")
        (self.project / self.sub_dir / "настройки.txt").write_text("привет\n", encoding="utf-8")
        self.config.write_text(
            "bo_version: test\n"
            "workdirs:\n"
            f"  {windows_path(self.project)}:\n"
            "    servers:\n"
            "      base:\n"
            "        host: 127.0.0.1\n"
            f"        port: {PORT}\n"
            f"        target_dir: {windows_path(self.target)}\n"
            f"        cache_path: {windows_path(self.home / 'cache.yml')}\n",
            encoding="utf-8",
        )
        return []

    def switch_to_own_crypto(self, change):
        """ The server and the client go over to the own crypto of bo: the server names it in its
        settings, the client in its config; known_hosts is dropped (the server has another key).
        change: what Grüße.txt is made into, to send it in the first sync then """
        with self.settings.open("a", encoding="utf-8") as file:
            file.write("tls-impl: self-crypto\n")
        with self.config.open("a", encoding="utf-8") as file:
            file.write('        tls_impl: "self-crypto"\n')
        (self.home / "known_hosts").unlink(missing_ok=True)
        (self.project / "Grüße.txt").write_text(change + "\n", encoding="utf-8")

    def content(self, path):
        """ What the file holds (path: relative to the target directory); "" when there is no
        such file — a check of the scenario names it then, instead of the test breaking off """
        try:
            return (self.target / path).read_text(encoding="utf-8")
        except OSError:
            return ""


class WineBuild:
    """ The windows build under wine, made once for all the tests of a run. Raises SkipTest when
    there is no wine here or no windows archive; RuntimeError when there is no place for the
    prefix """

    def __init__(self):
        self.keep = False  # the files are kept when a test failed, to look into the logs
        self.prefix = None  # not made yet (close() may come here already)
        archives = sorted(ROOT.glob("bo-win-v*.zip"), key=version_of)
        if not archives:
            raise SkipTest(f"bo-win-<version>.zip is not found in {ROOT} (./pm.py build --win makes it)")
        if shutil.which("wine") is None:
            raise SkipTest("wine is not installed (ubuntu/debian: sudo apt-get install wine64)")
        if not os.access(ROOT / "bo", os.X_OK):
            raise RuntimeError(f"bo is not built ({ROOT / 'bo'}): run ./build_simple.sh")
        # the directory is removed with everything in it when it was made here; the one that
        # was named in the environment keeps what is not ours
        self.own_directory = os.environ.get("BO_WINE_CHECK_DIR") is None
        if self.own_directory:
            self.work = Path(tempfile.mkdtemp(prefix="bo-wine-check-"))
        else:
            self.work = Path(os.environ["BO_WINE_CHECK_DIR"])
        self.work.mkdir(parents=True, exist_ok=True)
        if not self.own_directory:
            self.remove_files()  # what a previous run left there (BO_WINE_CHECK_KEEP=1)
        self.archive = archives[-1]
        try:
            self.__make_prefix()
        except BaseException:
            self.close()
            raise
        say(f"the windows build under wine: {self.archive.name}, the files are in {self.work}")

    def __make_prefix(self):
        """ Unpacks the archive and makes the wine prefix (about 1.2 GB: without the space wine
        breaks in random ways — a wineserver that "can't map error: Disk quota exceeded") """
        free = shutil.disk_usage(self.work).free
        if free < 1500 * 1000 * 1000:
            raise RuntimeError(
                f"not enough space for the wine prefix (about 1.2 GB): only {free // (1000 * 1000)} MB free "
                f"where {self.work} lives (clean the directory, or point BO_WINE_CHECK_DIR to a "
                "filesystem with more space)"
            )
        self.prefix = self.work / "prefix"
        self.environment = {
            "WINEDEBUG": "-all",
            "WINEDLLOVERRIDES": "mscoree,mshtml@,mshtml@",
            "WINEPREFIX": str(self.prefix),
        }
        with zipfile.ZipFile(self.archive) as archive:
            archive.extractall(self.work / "unz")
        self.bo_exe = self.work / "unz" / "bo.exe"
        if b"activeCodePage" in self.bo_exe.read_bytes():
            say("OK: the manifest (activeCodePage UTF-8) is embedded in bo.exe")
        else:
            say("NOTE: bo.exe has no manifest inside (built without windres?)")
        # the wineserver writes the registry files of the prefix on its way out: it is
        # stopped, and started again by the first program under wine
        self.run_to_log(["wine", "wineboot", "--init"], "wineboot.log", timeout=300, cwd=self.work)
        time.sleep(2)
        self.stop_wineserver()

    def close(self):
        """ Stops everything under wine; removes the prefix and the logs — unless they are kept
        (a test failed: to look into them) """
        if not self.work.exists():
            return
        self.reset()
        if self.keep or os.environ.get("BO_WINE_CHECK_KEEP"):
            say(f"the files of the tests under wine are kept in {self.work}")
            return
        self.remove_files()

    def reset(self):
        """ The wineserver of the prefix is stopped — killed when it does not react in a few
        seconds — and everything it started goes with it: the next test starts from a clean wine """
        self.stop_wineserver()
        time.sleep(2)
        for number in processes_of(self.prefix or ""):
            try:
                os.kill(number, signal.SIGKILL)
            except OSError:
                pass
        time.sleep(0.5)

    def remove_files(self):
        """ The prefix, the unpacked archive, the files of the scenarios and the logs: the
        directory itself goes too when it was made for this run """
        if self.own_directory:
            shutil.rmtree(self.work, ignore_errors=True)
            return
        for name in ("prefix", "unz", "w"):
            shutil.rmtree(self.work / name, ignore_errors=True)
        for log in self.work.glob("*.log"):
            log.unlink(missing_ok=True)

    def stop_wineserver(self):
        """ Asks the wineserver of the prefix to stop; one that does not react is killed (it
        happens once in a while: such a one keeps the sockets and the pipes of the processes
        it served) """
        if self.prefix is None or not self.prefix.exists():
            return
        try:
            subprocess.run(["wineserver", "-k"], env={**os.environ, **self.environment}, stdin=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False, timeout=30)
        except (OSError, subprocess.TimeoutExpired):
            pass
        for _ in range(10):  # it stops a few seconds later, when the processes it served are gone
            if not processes_of(self.prefix, "wineserver"):
                return
            time.sleep(0.5)
        for number in processes_of(self.prefix, "wineserver"):
            say(f"NOTE: the wineserver {number} of the prefix does not stop: it is killed")
            try:
                os.kill(number, signal.SIGKILL)
            except OSError:
                pass

    # ---------------------------------------------------------------------
    # running

    def run_to_log(self, command, log, timeout, **options):
        """ A command with the environment of the prefix; what it printed goes to the file
        'log' in the directory of the build. Returns the exit code. options: cwd (the working
        directory) and extra_env (what goes into the environment besides that of the prefix) """
        environment = {**os.environ, **self.environment, **options.get("extra_env", {})}
        with open(self.work / log, "wb") as output:
            return subprocess.run(
                command, cwd=options.get("cwd"), env=environment, stdin=subprocess.DEVNULL, stdout=output,
                stderr=subprocess.STDOUT, timeout=timeout, check=False,
            ).returncode

    def said(self, *args, cwd=None, timeout=120, extra_env=None, stdin=b"y\n"):
        """ 'wine bo.exe <args>': the exit code and what it printed (stdout and stderr together).
        stdin: what it gets on the standard input ('y' answers the question about the key of
        the server on the first contact) """
        result = subprocess.run(
            ["wine", str(self.bo_exe), *args], cwd=cwd, env={**os.environ, **self.environment, **(extra_env or {})},
            input=stdin, capture_output=True, timeout=timeout, check=False,
        )
        return result.returncode, (result.stdout + result.stderr).decode("utf-8", "replace")

    @staticmethod
    def port_listened():
        """ Does a socket listen on the port? Under linux it is read from /proc/net/tcp: a
        connection is not the way to tell it under wine. The wineserver of the prefix keeps the
        listening socket of a server that was killed, nobody accepts the connections, the
        backlog gets full — and then the connections do not get through at all, as if there
        were no socket """
        for name in ("tcp", "tcp6"):
            try:
                with open("/proc/net/" + name, encoding="utf-8") as table:
                    # the columns: number, local address, remote address, state ...; "0A" is LISTEN
                    rows = [line.split() for line in table.read().splitlines()[1:]]
            except OSError:
                return WineBuild.port_answers()
            for row in rows:
                if len(row) > 3 and row[3] == "0A" and int(row[1].rsplit(":", 1)[1], 16) == PORT:
                    return True
        return False

    @staticmethod
    def port_answers():
        """ Does a connection to the port get through? """
        try:
            with socket.create_connection(("127.0.0.1", PORT), timeout=0.5):
                return True
        except OSError:
            return False

    def free_port(self):
        """ Waits until nothing listens on the port: the server of a previous test must be gone.
        Once in a while the wineserver does not react to 'wineserver -k' and keeps the listening
        socket of a server that was killed (the suites stop their servers the same way): such a
        one is killed. Returns false when the port is busy still """
        for _ in range(10):
            if not self.port_listened():
                return True
            self.stop_wineserver()
            time.sleep(0.5)
        for _ in range(20):
            if not self.port_listened():
                return True
            time.sleep(0.5)
        return False

    # ---------------------------------------------------------------------
    # the suites with the windows server

    def suites(self, own_crypto):
        """ The suites of C++ and the files of scenarios with the windows server under wine, the
        client is bo of this machine (BO_TEST_CLIENT and BO_TEST_SERVER for the suites, BO_SERVER
        for the scenarios); own_crypto: BO_TEST_TLS_IMPL=self-crypto makes them run over the own
        crypto of bo instead of TLS. Returns the problems: a check that failed and is not known
        to fail under wine, a run that exited with a code """
        tests_dir = Path(os.environ.get("BO_TEST_TESTS_DIR") or ROOT / "tmp" / "release" / "tests")
        if not all(os.access(tests_dir / name, os.X_OK) for name in SUITES):
            raise SkipTest(f"the tests of C++ are not built in {tests_dir} (./build_simple.sh builds them)")
        extra_env = {
            "BO_TEST_CLIENT": str(ROOT / "bo"),
            "BO_TEST_SERVER": "wine " + str(self.bo_exe),
            "BO_TEST_TLS_IMPL": "self-crypto" if own_crypto else "openssl",  # whatever the environment says
        }
        problems = []
        for name in SUITES:
            problems += self._suite(name, tests_dir, extra_env, own_crypto)
        for name in SCENARIOS:
            problems += self._scenarios(name, own_crypto)
        return problems

    def _logged(self, command, log, extra_env):
        """ A test run with what it printed in the file 'log': the exit code and the lines of
        the file. One that does not end (900 seconds) is killed, and wine is started anew for
        the next test """
        try:
            code = self.run_to_log(command, log, timeout=900, cwd=ROOT, extra_env=extra_env)
            lines = (self.work / log).read_text(encoding="utf-8", errors="replace").splitlines()
        except BaseException:
            self.reset()
            raise
        return code, lines

    def _suite(self, name, tests_dir, extra_env, own_crypto):
        """ One suite of C++: its line for the one who runs the tests, and its problems """
        log = ("own-crypto-" if own_crypto else "") + name + ".log"
        code, lines = self._logged([str(tests_dir / name)], log, extra_env)
        failed = [line[5:].strip() for line in lines if line.startswith("FAIL")]
        known = [line for line in failed if re.search(KNOWN_UNDER_WINE, line)]
        passed = sum(1 for line in lines if line.startswith("OK"))
        say(f"{name}: {passed} OK, {len(known)} known under wine")
        problems = [name + ": " + line[:150] for line in failed if line not in known]
        if code != 0 and not known:
            problems.append(f"{name} exited with the code {code}")
        if not self.free_port():
            problems.append(f"something still listens on the port {PORT} after {name}")
        return problems

    def _scenarios(self, name, own_crypto):
        """ One file of scenarios of libpm/tests with the windows server under wine: the file is
        started as a program, and its lines — the same as 'pm.py tests' prints, with the server
        named as the one it works with — are repeated here; a test known to fail under wine is
        KNOWN. Returns the problems: a test that failed and is not known to, a run that ended
        without one line of a test """
        log = ("own-crypto-" if own_crypto else "") + name + ".log"
        extra_env = {
            "BO_SERVER": "wine " + str(self.bo_exe),
            "BO_TEST_TLS_IMPL": "self-crypto" if own_crypto else "openssl",
        }
        code, lines = self._logged([sys.executable, "-m", "libpm.tests." + name], log, extra_env)
        problems = []
        shown = 0
        failed_at = -1  # the line of the last failure that is not known: its traceback follows it
        for number, line in enumerate(lines):
            found = TEST_LINE.match(line)
            if found is None:
                continue  # the steps of a test, a traceback: they are in the log
            shown += 1
            status, test = found.group(1), found.group(2)
            if status == "FAIL" and test in SCENARIOS_KNOWN_UNDER_WINE:
                say("KNOWN" + line[len("FAIL"):] + "  known to fail under wine")
                continue
            say(line)
            if status == "FAIL":
                problems.append(f"{name}: {test} failed under wine, its output is in {self.work / log}")
                failed_at = number
        if failed_at >= 0:  # why it failed: the traceback of the test, as far as it goes
            say(f"      the output is in {self.work / log}; what the test said:")
            for line in lines[failed_at + 1:failed_at + 16]:
                if TEST_LINE.match(line) or line.startswith("==="):
                    break
                say("      " + line[:150])
        if code != 0 and shown == 0:
            problems.append(f"{name} exited with the code {code} before any test ended, the output is in "
                            f"{self.work / log}")
        return problems

    # ---------------------------------------------------------------------
    # the windows client with the windows server on paths with non-ascii letters

    def non_ascii_paths(self):
        """ The windows client and the windows server work together with non-ascii (utf-8)
        paths: in the working directory, in the target directory, in BO_HOME (the identity is
        created there) and in the directory of a remote command — the suites can not do this,
        they give posix paths to the client. Twice: over TLS, then over the own crypto of bo.
        Returns the problems """
        self.free_port()  # the server of a suite may be gone with its socket left behind
        place = NonAsciiPaths(self.work)
        problems = place.prepare(self)
        for implementation, before, hello in PASSES:
            if implementation == "self-crypto":
                place.switch_to_own_crypto(before)
            problems += self._non_ascii_pass(place, implementation, before, hello)
        return problems

    @contextmanager
    def server_of(self, place):
        """ The windows server under wine in its directory; what it prints goes to server.log in
        the directory of the build (the block gets the path). The server is killed at the end """
        server_log = self.work / "server.log"
        with open(server_log, "wb") as output:
            server = subprocess.Popen(  # pylint: disable=consider-using-with
                ["wine", str(self.bo_exe), "server"], cwd=place.server_dir, env={**os.environ, **self.environment},
                stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.STDOUT,
            )
            try:
                for _ in range(80):  # the server under wine starts slowly
                    if self.port_listened():
                        break
                    time.sleep(0.5)
                yield server_log
            finally:
                server.kill()
                server.wait(timeout=30)

    def _non_ascii_pass(self, place, implementation, before, hello):
        """ One pass of non_ascii_paths: the windows server and the windows client over
        'implementation' ('openssl' or 'self-crypto'); Grüße.txt has to become 'hello <hello>' in
        the target """
        say(f"--- the windows client and the windows server on non-ascii paths, over {implementation} ---")
        own = implementation == "self-crypto"
        tls_line = "TLS (self-crypto): the own crypto of bo" if own else "TLS (openssl): OpenSSL"
        identity = "id-x25519.key" if own else "id.key"
        report = Report()
        client = {"cwd": place.project, "extra_env": place.environment}
        with self.server_of(place) as server_log:
            code, log = self.said("sync", **client)
            report.expect(code, log, tls_line, f"the first sync over {implementation}")
            report.check(f"the identity for {implementation} is created in a non-ascii BO_HOME",
                         (place.home / identity).is_file())
            report.check("the files are in the non-ascii directories of the target",
                         place.content(place.sub_dir / "настройки.txt") == "привет\n"
                         and place.content("Grüße.txt") == before + "\n")
            code, log = self.said("sync", **client)
            report.expect(code, log, "Changes:  0 ,", "a sync without changes has nothing to do")
            time.sleep(1.1)
            (place.project / "Grüße.txt").write_text(hello + "\n", encoding="utf-8")
            code, log = self.said("sync", **client)
            report.expect(code, log, "Changes:  1 ,", "a changed file is noticed and synced")
            report.check("the new content is on the server", place.content("Grüße.txt") == hello + "\n")
            code, log = self.said("remote", "run", "cd", cwd=place.project / place.sub_dir,
                                  extra_env=place.environment)
            report.expect(code, log, "Exit status: 0", "a remote command runs in the non-ascii directory")
            errors = [line for line in server_log.read_text(encoding="utf-8", errors="replace").splitlines()
                      if "ERROR" in line]
            report.check(f"no errors in the log of the server ({implementation})", not errors)
            for line in errors[:5]:
                say("    " + line[:150])
        if not self.free_port():
            report.problems.append(f"something still listens on the port {PORT}")
        return report.problems
