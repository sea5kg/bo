#!/usr/bin/env python3
##################################################################################
#
# bo v0.2.1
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

""" subcommand build: the windows build (--win) """

import hashlib
import logging
import os
import shutil
import subprocess
import sys
import urllib.error
import urllib.request
import zipfile

from .pm_config import PmConfig

logging.basicConfig()

# The TLS libraries for windows: ready-made OpenSSL 3 (it is not built here). bo loads them
# at run time from the directory of bo.exe. A fixed version from a community repository of
# windows builds, checked by sha256. They are always a part of the archive: when they can not
# be had, the build fails and the archive is not made
WIN_OPENSSL_VERSION = "3.3.2"
WIN_OPENSSL_NAME = "openssl-" + WIN_OPENSSL_VERSION + "-win64.zip"
WIN_OPENSSL_URL = (
    "https://raw.githubusercontent.com/IndySockets/OpenSSL-Binaries/master/openssl-3_x/"
    + WIN_OPENSSL_NAME
)
WIN_OPENSSL_SHA256 = "86fb8e301e53e0521c6e207740c1bb1b09fc15aed4b72dadd249c66d23ab58ae"

# the cross compilers, in the order they are tried
WIN_COMPILERS = ["x86_64-w64-mingw32-g++-posix", "x86_64-w64-mingw32-g++"]

WIN_README = """bo @VERSION@ for windows (x64)

Files:
  bo.exe                   the program (needs only the system DLLs of windows)
  @SSL_DLL@, @CRYPTO_DLL@
                           OpenSSL @OPENSSL_VERSION@ (Apache-2.0, see LICENSE-openssl.txt);
                           needed for TLS only. Keep them in the same directory as bo.exe.
  LICENSE.txt              the license of bo
  LICENSE-openssl.txt      the license of OpenSSL

Usage:
  bo help
  bo config init           register the current directory for syncing, then: bo sync
  bo config pubkey         the public key of this machine: a file in the directory 'clients'
                           of the server that must accept this machine
  bo server init           the settings, the keys of the server and the directory 'clients'
  bo server                the server (the settings are in bo-server.yml)

The configuration and the identity of the client live in %USERPROFILE%\\.bo-by-sea5kg
(the environment variable BO_HOME points bo to another directory).
"""


class CommandBuild:
    """ CommandBuild """

    def __init__(self, config: PmConfig):
        self.__log = logging.getLogger("CommandBuild")
        self.__log.setLevel(logging.DEBUG)
        self.__config = config
        self.__subcommand_name = "build"
        self.__opt = {
            "win_ssl_dll": "libssl-3-x64.dll",
            "win_crypto_dll": "libcrypto-3-x64.dll",
        }

    def get_name(self):
        """ return subcommand name """
        return self.__subcommand_name

    def do_register(self, subparsers):
        """ registering sub command """
        _parser_build = subparsers.add_parser(
            name=self.__subcommand_name,
            description='Build (the windows build: --win)'
        )
        _parser_build.add_argument(
            '--win',
            dest='win',
            help='build bo.exe for windows and pack bo-win-<version>.zip (the cross build)',
            action='store_true',
        )
        _parser_build.set_defaults(subparser=self.__subcommand_name)

    def execute(self, args):
        """ executing """
        self.__log.info("Start...")
        if args.win:
            self.__build_windows()
            return
        self.__log.info(
            "Nothing to do: 'pm.py build --win' builds bo.exe for windows, "
            "the linux build is ./build_simple.sh"
        )
        sys.exit(0)

    # ---------------------------------------------------------------------
    # the windows build

    def __build_windows(self):
        """ the cross build: bo.exe, the TLS libraries for it and bo-win-<version>.zip """
        root_dir = self.__config.get_root_dir()
        win_cxx = ""
        for _candidate in WIN_COMPILERS:
            if shutil.which(_candidate) is not None:
                win_cxx = _candidate
                break
        if not win_cxx:
            # without the cross compiler the build is skipped with a hint
            self.__skipped(
                "windows build (bo.exe): the cross compiler x86_64-w64-mingw32-g++ is not installed",
                [
                    "Ubuntu/Debian: sudo apt-get install g++-mingw-w64-x86-64",
                    "details: README.md, 'Windows (MinGW-w64)'",
                ]
            )
            sys.exit(0)
        tmp_dir = os.path.join(root_dir, "tmp")
        os.makedirs(tmp_dir, exist_ok=True)
        win_res = self.__compile_manifest(root_dir, tmp_dir, win_cxx)
        self.__compile(root_dir, win_cxx, win_res)
        libs_dir = os.path.join(tmp_dir, "win-libs")
        self.__download_tls_libs(libs_dir)
        self.__pack(root_dir, tmp_dir, libs_dir)

    def __compile_manifest(self, root_dir, tmp_dir, win_cxx):
        """ the manifest of bo.exe (activeCodePage UTF-8) as a resource object file, '' without it """
        if not os.path.isfile(os.path.join(root_dir, "src", "bo-win.manifest")):
            self.__skipped(
                "the manifest of bo.exe: src/bo-win.manifest is missing in this checkout",
                ["it has to be in the repository (git pull), bo.exe is built without it for now"]
            )
            return ""
        win_prefix = win_cxx[:-len("-g++-posix")] if win_cxx.endswith("-g++-posix") else win_cxx[:-len("-g++")]
        windres = win_prefix + "-windres"
        if shutil.which(windres) is None:
            return ""  # bo itself uses the wide functions of the system: it works without the manifest
        win_res = os.path.join(tmp_dir, "win-manifest.res")
        # from the directory of the resource script: older versions of windres look up the
        # manifest named in it relative to the current directory only
        code = subprocess.call(
            [windres, "-i", "bo-win.rc", "-O", "coff", "-o", "../tmp/win-manifest.res"],
            cwd=os.path.join(root_dir, "src")
        )
        if code != 0:
            self.__skipped(
                "the manifest of bo.exe: windres could not compile src/bo-win.rc",
                ["bo.exe is built without it, everything works as well"]
            )
            return ""
        self.__success("windows manifest (activeCodePage UTF-8)")
        return win_res

    def __compile_sqlite(self, root_dir, win_cxx):
        """ SQLite (the cache of the files of the server) is in C: it is made into an object
        file by the C compiler of the toolchain. Returns the path of the object file """
        win_prefix = win_cxx[:-len("-g++-posix")] if win_cxx.endswith("-g++-posix") else win_cxx[:-len("-g++")]
        win_cc = win_prefix + "-gcc"
        sqlite_object = os.path.join(root_dir, "tmp", "win-sqlite3.o")
        try:
            code = subprocess.call(
                [win_cc, "-O2", "-c", "src/third_party/sqlite3/src/sqlite3.c", "-o", sqlite_object],
                cwd=root_dir
            )
        except OSError as err:
            self.__fail(1, "windows cross build: could not start " + win_cc + " (SQLite for bo.exe)", [str(err)])
        if code != 0:
            self.__fail(code, "windows cross build (" + win_cc + ") -> SQLite for bo.exe")
        return sqlite_object

    def __compile(self, root_dir, win_cxx, win_res):
        """ bo.exe: the same sources as CMakeLists.txt; -static: only the system DLLs are needed """
        sources = ["src/main.cpp"]
        src_dirs = [
            os.path.join("src", "bo")
        ]
        while len(src_dirs) > 0:
            src_dir = src_dirs[0]
            src_dirs = src_dirs[1:]
            for _file in os.listdir(src_dir):
                _file = os.path.join(src_dir, _file)
                if os.path.isfile(_file):
                    if _file.lower().endswith(".cpp"):
                        sources.append(_file)
                elif os.path.isdir(_file):
                    src_dirs.append(_file)
        sources.append("src/third_party/md5/md5.cpp")
        sources.append("src.wsjcpp/sea5kg_sqlite3_wrapper/sea5kg_sqlite3_wrapper.cpp")
        sqlite_object = self.__compile_sqlite(root_dir, win_cxx)
        command = [win_cxx, "-std=c++17", "-O2", "-DNDEBUG", "-static", "-pthread"]
        command.append('-DWSJCPP_APP_VERSION="' + self.__config.get_version() + '"')
        command += [
            "-I", "src",
            "-I", "src/include",
            "-I", "src/third_party/sqlite3/src",
            "-I", "src.wsjcpp/sea5kg_sqlite3_wrapper",
        ]
        command += sources
        if win_res:
            command.append(win_res)
        command.append(sqlite_object)
        command += ["-o", "bo.exe", "-lws2_32"]
        code = subprocess.call(command, cwd=root_dir)
        if code != 0:
            self.__fail(code, "windows cross build (" + win_cxx + ") -> bo.exe")
        self.__success("windows cross build (" + win_cxx + ") -> bo.exe")
        if win_res:
            with open(os.path.join(root_dir, "bo.exe"), "rb") as file:
                if b"activeCodePage" not in file.read():
                    print("WARNING: bo.exe was built without the manifest")

    @staticmethod
    def __download(url, path):
        """ downloads the url into the file. Returns the text of the error, or None when it worked """
        try:
            request = urllib.request.Request(url, headers={"User-Agent": "bo-build"})
            with urllib.request.urlopen(request, timeout=120) as response:
                with open(path, "wb") as file:
                    shutil.copyfileobj(response, file)
        except (OSError, urllib.error.URLError, ValueError) as err:
            return str(err)
        return None

    def __download_tls_libs(self, libs_dir):
        """ the TLS libraries for windows in the directory (downloaded once). Without them the
        build stops: bo.exe is shipped only together with them """
        ssl_dll = os.path.join(libs_dir, self.__opt["win_ssl_dll"])
        crypto_dll = os.path.join(libs_dir, self.__opt["win_crypto_dll"])
        if os.path.isfile(ssl_dll) and os.path.isfile(crypto_dll):
            print("windows TLS libraries: already downloaded (" + ssl_dll + ", " + crypto_dll + ")")
            return
        shutil.rmtree(libs_dir, ignore_errors=True)
        os.makedirs(libs_dir)
        zip_path = os.path.join(libs_dir, WIN_OPENSSL_NAME)
        not_shipped = "the archive bo-win-<version>.zip is not made: bo.exe is shipped only with the TLS libraries"
        error = self.__download(WIN_OPENSSL_URL, zip_path)
        if error is not None:
            self.__fail(
                1,
                "the TLS libraries for windows: could not download " + WIN_OPENSSL_NAME,
                [
                    not_shipped,
                    "download it yourself from " + WIN_OPENSSL_URL + " and unpack it into " + libs_dir + "/",
                    "the error: " + error,
                ]
            )
        with open(zip_path, "rb") as file:
            digest = hashlib.sha256(file.read()).hexdigest()
        if digest != WIN_OPENSSL_SHA256:
            shutil.rmtree(libs_dir, ignore_errors=True)
            self.__fail(
                1,
                "the TLS libraries for windows: the sha256 of " + WIN_OPENSSL_NAME + " is not as expected",
                [
                    not_shipped,
                    "expected " + WIN_OPENSSL_SHA256,
                    "the file was removed; check the source or update WIN_OPENSSL_SHA256 "
                    "in libpm/command_build.py",
                ]
            )
        unpacked = False
        try:
            with zipfile.ZipFile(zip_path) as archive:
                archive.extractall(libs_dir)
            unpacked = os.path.isfile(ssl_dll) and os.path.isfile(crypto_dll)
        except (zipfile.BadZipFile, OSError):
            unpacked = False
        if not unpacked:
            shutil.rmtree(libs_dir, ignore_errors=True)
            self.__fail(
                1,
                "the TLS libraries for windows: could not unpack " + WIN_OPENSSL_NAME,
                [not_shipped]
            )
        os.remove(zip_path)
        self.__success("the TLS libraries for windows -> " + ssl_dll + ", " + crypto_dll)

    def __pack(self, root_dir, tmp_dir, libs_dir):
        """ bo-win-<version>.zip in the root of the repository: bo.exe, the licenses and the
        TLS libraries (always together: see __download_tls_libs) """
        package_dir = os.path.join(tmp_dir, "win-package")
        shutil.rmtree(package_dir, ignore_errors=True)
        os.makedirs(package_dir)
        shutil.copy(os.path.join(root_dir, "bo.exe"), package_dir)
        shutil.copy(os.path.join(root_dir, "LICENSE"), os.path.join(package_dir, "LICENSE.txt"))
        for name in (self.__opt["win_ssl_dll"], self.__opt["win_crypto_dll"]):
            shutil.copy(os.path.join(libs_dir, name), package_dir)
        openssl_license = os.path.join(libs_dir, "LICENSE.txt")
        if os.path.isfile(openssl_license):
            shutil.copy(openssl_license, os.path.join(package_dir, "LICENSE-openssl.txt"))
        readme = WIN_README
        for old, new in [
            ("@VERSION@", self.__config.get_version()),
            ("@OPENSSL_VERSION@", WIN_OPENSSL_VERSION),
            ("@SSL_DLL@", self.__opt["win_ssl_dll"]),
            ("@CRYPTO_DLL@", self.__opt["win_crypto_dll"]),
        ]:
            readme = readme.replace(old, new)
        with open(os.path.join(package_dir, "README.txt"), "w", encoding="utf-8") as file:
            file.write(readme)
        archive = "bo-win-" + self.__config.get_version() + ".zip"
        archive_path = os.path.join(root_dir, archive)
        if os.path.exists(archive_path):
            os.remove(archive_path)
        with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED) as zipper:
            for name in sorted(os.listdir(package_dir)):
                zipper.write(os.path.join(package_dir, name), arcname=name)
        self.__success("windows archive -> " + archive + " (with the TLS libraries)")

    # ---------------------------------------------------------------------
    # the messages, like the ones of build_simple.sh

    @staticmethod
    def __success(text):
        """ a step is done """
        print("")
        print("*** SUCCESS: " + text)
        print("")

    @staticmethod
    def __skipped(text, notes):
        """ an optional step that can not be done: say why """
        print("")
        print("--- SKIPPED: " + text)
        for note in notes:
            print("    " + note)
        print("")

    @staticmethod
    def __fail(code, text, notes=None):
        """ a step failed: the build stops here """
        print("")
        print("!!! FAIL: " + text)
        for note in (notes if notes else []):
            print("    " + note)
        print("*" * 80)
        print("")
        sys.exit(code if code > 0 else 1)
