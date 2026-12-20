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

""" The scenarios of 'bo sync': the first synchronization and what it names, the changes, one
directory, one path ('bo sync <file|dir>' and -f), the files the server can not write, the
rights of the files, the whole tree with the names that need quoting. What was test_bo_sync and
the sync of test_bo_remote in C++ """

import os
import sys
import time
from unittest import SkipTest

from ..utils_bo_scenario import WINDOWS_SERVER, Scenario, ScenarioConfig, mode_of, run_all, said
from ..utils_tests import PLATFORM, server_platform

KIND = "cli:" + PLATFORM + "-srv:" + server_platform()


def test_sync():
    """The first synchronization sends everything; then a changed and a new file go, a deleted
    one is deleted on the server"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n", "src/main.cpp": "int main() {}\n"})

        sent = s.bo("sync")
        assert "SEND FILE hello.txt" in sent.stdout
        assert s.server.read() == {"hello.txt": "hello\n", "src/main.cpp": "int main() {}\n"}

        s.project.write({"hello.txt": "hello again\n", "readme.md": "# bo\n"})
        s.project.remove("src/main.cpp")

        synced = s.bo("sync")
        assert "DELETED src/main.cpp" in synced.stdout
        assert s.server.read() == {"hello.txt": "hello again\n", "readme.md": "# bo\n"}


def test_sync_of_one_directory():
    """'bo sync <dir>' sends that directory only; the next 'bo sync' sends the rest"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-dir")
    with Scenario(sc_cfg) as s:
        s.project.write({"src/main.cpp": "one\n", "docs/readme.md": "one\n"})

        s.bo("sync", "src")
        assert s.server.read() == {"src/main.cpp": "one\n"}

        s.bo("sync")
        assert s.server.read() == {"src/main.cpp": "one\n", "docs/readme.md": "one\n"}


def test_sync_whole_tree():
    """The end-to-end test of 'bo sync' (it was test_bo_sync in C++): names that need quoting in
    the snapshot (unicode and spaces, an apostrophe, a hash), an empty file, a path longer than
    128 characters and a deep directory; then a new, a changed and a deleted file, and a deleted
    directory — the whole tree has to match after every sync"""
    long_name = "long/" + "x" * 45 + "/" + "y" * 45 + "/" + "z" * 45 + ".txt"
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-tree")
    with Scenario(sc_cfg) as s:
        s.project.write({
            "hello.txt": "hello world\n",
            "sub/nested.txt": "nested content\n",
            "sub/deep/deep.txt": "deep content\n",
            "empty.txt": "",
            "юникод и пробел.txt": "unicode\n",
            "it's.txt": "apostrophe\n",
            "hash # not special.txt": "special\n",
            long_name: "long path\n",
        })
        s.bo("sync")
        assert s.server.read() == s.project.read()

        time.sleep(1.1)  # the changes have to be newer than the cache remembers the files
        s.project.write({
            "hello.txt": "hello world v2\n",
            "new.txt": "brand new file\n",
            "sub/nested.txt": "nested v2\n",
            "юникод и пробел.txt": "unicode v2\n",
        })
        s.project.remove("empty.txt")
        s.bo("sync")
        assert s.server.read() == s.project.read()

        time.sleep(1.1)
        s.project.remove("new.txt", "it's.txt", "sub/deep")
        s.bo("sync")
        assert s.server.read() == s.project.read()


def test_sync_names_the_file_and_needs_no_snapshot_file():
    """The first sync names a file before it sends it (SEND FILE); the snapshot of the cache goes
    to the server from the memory — no file with it is made; a sync without changes has nothing
    to do; the server leaves no 'test' file in its working directory"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-first")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello world\n"})
        first = s.bo("sync")
        assert "SEND FILE hello.txt\n" in first.stdout, first.stdout
        assert not [name for name in s.home.iterdir() if ".to_update.yaml" in name.name]
        assert not [name for name in s.project.path.iterdir() if ".to_update.yaml" in name.name]
        again = s.bo("sync")
        assert "Changes:  0 ," in again.stdout and "Updated 0/0" in again.stdout, again.stdout
        assert not (s.settings / "test").exists()


def test_sync_nested_and_empty_directories():
    """'bo sync' makes the nested directories; the directories that are empty after a delete are
    removed on the server; 'Changes' counts a modified file"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-dirs")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n", "sub/deep/deep.txt": "deep\n"})
        s.bo("sync")
        assert (s.server.path / "sub/deep/deep.txt").is_file()
        time.sleep(1.1)
        s.project.remove("sub/deep")
        s.bo("sync")
        assert not (s.server.path / "sub").exists()  # empty directories are removed on the server
        time.sleep(1.1)
        s.project.write({"hello.txt": "hello v2\n"})
        assert "Changes:  1 ," in s.bo("sync").stdout


def test_sync_files_the_server_can_not_write():
    """The files the server can not write are skipped and listed at the end with the reason (exit
    code 7), the files after them are synced, no temporary file is left; the next sync sends them
    again; once the obstacles are gone they are synced; a directory where nothing can be created"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-skipped")
    with Scenario(sc_cfg) as s:
        s.project.write({
            "hello.txt": "hello\n",
            "skipped.txt": "to be synced\n",
            "blocker/inner.txt": "inner\n",
            "zz-last.txt": "last\n",
        })
        obstacle = s.server.path / "skipped.txt"
        obstacle.mkdir()  # a directory where the file must go: the move fails every time
        blocker = s.server.path / "blocker"
        blocker.write_text("a file where the directory must be\n", encoding="utf-8")
        started = time.time()
        result = s.bo("sync", ok=False)
        elapsed = time.time() - started
        out = said(result)
        assert result.returncode == 7, out[-600:]
        at = out.find("ERROR (7)")
        summary = out[at:] if at >= 0 else ""
        header = "ERROR (7) Sync failed: 2 file(s) could not be written on the server:"
        assert summary.startswith(header), out[-600:]
        assert "skipped.txt: could not replace the file:" in summary, summary
        assert "blocker/inner.txt: could not create the directory" in summary, summary
        # the server tries the move again only while the target is busy (a file another program
        # holds for a moment, on windows): a directory in the place of the file is said at once
        assert elapsed < 5.0, elapsed
        assert obstacle.is_dir() and blocker.is_file()  # the obstacles are not touched
        assert (s.server.path / "zz-last.txt").read_text(encoding="utf-8") == "last\n"
        assert not [name for name in s.server.path.iterdir() if name.name.startswith(".bo-")]
        again = s.bo("sync", ok=False)
        assert again.returncode == 7 and "2 file(s) could not be written" in said(again), said(again)[-400:]
        obstacle.rmdir()
        blocker.unlink()
        s.bo("sync")
        assert (s.server.path / "skipped.txt").read_text(encoding="utf-8") == "to be synced\n"
        assert (s.server.path / "blocker/inner.txt").read_text(encoding="utf-8") == "inner\n"
        if os.name == "nt" or not hasattr(os, "geteuid") or os.geteuid() == 0:
            return  # root may write into a directory without the write permission
        readonly = s.server.path / "readonly"
        readonly.mkdir()
        s.project.write({"readonly/file.txt": "read only\n"})
        readonly.chmod(0o555)
        result = s.bo("sync", ok=False)
        readonly.chmod(0o755)
        assert result.returncode == 7, said(result)[-400:]
        assert "readonly/file.txt: Could not create a temporary file in" in said(result), said(result)[-400:]


def test_sync_non_ascii_names():
    """Files with non-ascii names are synced; the mtimes of such files survive the cache file; a
    change of such a file is noticed and synced"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-unicode")
    with Scenario(sc_cfg) as s:
        name = "MyApplication/Müllerberg, Bergland/настройки.txt"
        s.project.write({name: "привет\n", "Grüße.txt": "hello\n"})
        s.bo("sync")
        assert s.server.read()[name] == "привет\n" and s.server.read()["Grüße.txt"] == "hello\n"
        assert "Changes:  0 ," in s.bo("sync").stdout
        time.sleep(1.1)
        s.project.write({name: "привет v2\n"})
        changed = s.bo("sync")
        assert "Changes:  1 ," in changed.stdout and s.server.read()[name] == "привет v2\n", changed.stdout


def paths_waiting(s):
    """ For a scenario that has 'hello.txt' synchronized: three files more and a change of
    'hello.txt' that no sync has sent yet — the state the tests of the paths start from """
    s.project.write({"syncpath/one.txt": "one\n", "syncpath/sub/two.txt": "two\n", "lonely.txt": "lonely\n"})
    time.sleep(1.1)
    s.project.write({"hello.txt": "hello for the paths\n"})


def content(s, name):
    """ What the file of the target directory holds ("" when it is not there) """
    return s.server.read().get(name, "")


def test_sync_one_path():
    """'bo sync <file>': only that file goes to the server, the other changes wait; 'bo sync
    <dir>': the files of the directory; '.' in a subdirectory of the project is that
    subdirectory; there is no key word for 'everything' — a word that is not a path of the
    project is a mistake (exit code 14); 'bo sync' without a path sends everything that changed"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-path")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello v5\n"})
        s.bo("sync")
        paths_waiting(s)
        on_server = s.server.path / "syncpath"

        one = s.bo("sync", "lonely.txt")  # one file: the other changes wait in the cache
        out = said(one)
        assert ">only: lonely.txt (the file)" in out and "Updated 1/1" in out, out
        assert content(s, "lonely.txt") == "lonely\n" and not on_server.exists()
        assert content(s, "hello.txt") == "hello v5\n"

        two = s.bo("sync", "syncpath")  # the directory
        out = said(two)
        assert ">only: syncpath/ (the directory)" in out and "Updated 2/2" in out, out
        assert content(s, "syncpath/one.txt") == "one\n" and content(s, "syncpath/sub/two.txt") == "two\n"
        assert content(s, "hello.txt") == "hello v5\n"

        s.project.write({"syncpath/sub/three.txt": "three\n"})
        dot = s.bo("sync", ".", cwd=s.project.path / "syncpath/sub")  # '.' is that subdirectory
        out = said(dot)
        assert ">only: syncpath/sub/ (the directory)" in out and "Updated 1/1" in out, out
        assert content(s, "syncpath/sub/three.txt") == "three\n" and content(s, "hello.txt") == "hello v5\n"

        everything = s.bo("sync", "all", ok=False)  # there is no key word for "everything"
        assert everything.returncode == 14, said(everything)
        assert "'all' is not a file or a directory of the project" in said(everything), said(everything)
        whole = s.bo("sync")
        assert ">only:" not in whole.stdout and content(s, "hello.txt") == "hello for the paths\n", whole.stdout
        assert "Nothing to synchronize" in s.bo("diff").stdout


def test_sync_forced_paths():
    """-f with a path: only the files of the path go to the server again, the others do not; a
    file changed on the server is not sent again by a plain sync; '--force <file>'; 'bo sync -f'
    without a path sends every file again"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-forced")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello v5\n"})
        s.bo("sync")
        paths_waiting(s)
        s.project.write({"syncpath/sub/three.txt": "three\n"})
        s.bo("sync")
        on_server = s.server.path / "syncpath"
        hello = s.server.path / "hello.txt"

        s.server.write({"lonely.txt": "changed on the server\n", "syncpath/one.txt": "changed on the server\n"})
        s.bo("sync")  # a file changed on the server is not sent again: nothing changed locally
        assert content(s, "syncpath/one.txt") == "changed on the server\n"
        forced = s.bo("sync", "-f", "syncpath")
        out = said(forced)
        assert ">forced:" in out and ">only: syncpath/ (the directory)" in out and "Updated 3/3" in out, out
        assert content(s, "syncpath/one.txt") == "one\n" and content(s, "lonely.txt") == "changed on the server\n"
        s.bo("sync", "--force", "lonely.txt")
        assert content(s, "lonely.txt") == "lonely\n"
        (on_server / "sub/two.txt").write_text("changed on the server\n", encoding="utf-8")
        hello.write_text("changed on the server\n", encoding="utf-8")
        all_forced = s.bo("sync", "-f")
        out = said(all_forced)
        assert ">forced:" in out and ">only:" not in out, out
        assert content(s, "syncpath/sub/two.txt") == "two\n" and content(s, "hello.txt") == "hello for the paths\n"


def test_sync_deletions_and_the_mistakes():
    """'bo sync <dir>': a file deleted locally in the directory is deleted on the server, outside
    the directory it stays until the next sync; the first word may be the server; a path that is
    not in the project is exit code 14 with the reason, so is one outside the project; too many
    words: the usage, exit code 3"""
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-delete")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello v5\n", "syncpath/one.txt": "one\n", "syncpath/sub/two.txt": "two\n",
                         "lonely.txt": "lonely\n"})
        s.bo("sync")
        on_server = s.server.path / "syncpath"
        s.project.remove("syncpath/sub/two.txt", "lonely.txt")
        s.bo("sync", "syncpath")
        assert not (on_server / "sub/two.txt").exists() and (s.server.path / "lonely.txt").exists()
        s.bo("sync")
        assert not (s.server.path / "lonely.txt").exists()  # the next full sync deletes that one too
        named = s.bo("sync", "base", "syncpath")  # the first word may be the server
        assert ">only: syncpath/ (the directory)" in said(named), said(named)
        assert ">only:" not in s.bo("sync", "base").stdout
        missing = s.bo("sync", "no-such-file", ok=False)
        assert missing.returncode == 14, said(missing)
        assert "'no-such-file' is not a file or a directory of the project" in said(missing), said(missing)
        outside = s.bo("sync", "../../../elsewhere", cwd=s.project.path / "syncpath/sub", ok=False)
        assert outside.returncode == 14, said(outside)
        many = s.bo("sync", "a", "b", "c", ok=False)
        assert many.returncode == 3 and "Usage: bo sync" in said(many), said(many)


def test_sync_file_rights():
    """The rights of a file go to the server with it: a chmod alone makes 'bo sync' send the file
    again; an executable script stays executable on the server, a file for the owner only stays
    so; a cache of an earlier version is not read: the next sync sends all the files once, into
    a new base"""
    if WINDOWS_SERVER or os.name == "nt":
        raise SkipTest("the rights of files are a thing of posix systems, not of a windows server")
    sc_cfg = ScenarioConfig()
    sc_cfg.client("key")
    sc_cfg.name("sync-mode")
    with Scenario(sc_cfg) as s:
        s.project.write({"hello.txt": "hello\n"})
        s.bo("sync")
        hello = s.project.path / "hello.txt"
        hello.chmod(0o751)  # only the rights changed
        sent = s.bo("sync")
        assert "Updated 1/1" in sent.stdout and mode_of(s.server.path / "hello.txt") == 0o751, sent.stdout
        assert "Updated 0/0" in s.bo("sync").stdout
        s.project.write({"mode-script.sh": "#!/bin/sh\necho hi\n", "mode-secret.txt": "for the owner only\n"})
        (s.project.path / "mode-script.sh").chmod(0o755)
        (s.project.path / "mode-secret.txt").chmod(0o600)
        s.bo("sync")
        assert mode_of(s.server.path / "mode-script.sh") == 0o755  # a new executable script stays so
        assert mode_of(s.server.path / "mode-secret.txt") == 0o600  # and a file for the owner only
        cache = s.home / "cache.sqlite"
        cache.unlink()
        resent = s.bo("sync")
        files = len(s.project.read())
        out = said(resent)
        assert f"Updated {files}/{files} at" in out and cache.is_file(), out
        assert "Updated 0/0" in s.bo("sync").stdout
        assert mode_of(s.server.path / "mode-script.sh") == 0o755


if __name__ == "__main__":
    sys.exit(run_all(globals()))
