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

""" subcommand build: the windows build (--win), the macos build (--mac) """

import hashlib
import io
import logging
import os
import platform
import shutil
import subprocess
import sys
import tarfile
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

# The macos build: natively on a mac (by CMake) or, from another system, the cross build with
# zig — its clang brings the headers of macOS, its own libc++ and the linker for Mach-O, so
# the SDK of Apple is not needed. The TLS libraries are a part of the archives, like the ones
# of windows (MAC_OPENSSL_PACKAGES)
# The version of macOS is a part of the target for zig: without it the binary is made for
# macOS 15 and newer, and -mmacosx-version-min is ignored
MAC_TARGETS = [
    ("arm64", "aarch64-macos"),  # Apple silicon
    ("x86_64", "x86_64-macos"),  # Intel
]
MAC_MIN_VERSION = "11.0"  # the oldest macOS the binary is made for

# The TLS libraries for macos: ready-made OpenSSL 3 (it is not built here) from the packages
# of conda-forge, one package per processor. bo loads them at run time from its directory, as
# the ones of windows. The libraries are relocatable and for macOS 11 and newer. A fixed
# version, checked by sha256. They are always a part of the archives: when they can not be
# had, the build fails and the archives are not made
MAC_OPENSSL_VERSION = "3.6.5"
MAC_OPENSSL_URL = "https://conda.anaconda.org/conda-forge/"
MAC_OPENSSL_PACKAGES = {
    "arm64": {
        "dir": "osx-arm64",
        "name": "openssl-3.6.5-h55eecbc_0.conda",
        "sha256": "44fbc526456571a9fb8fa18157f6f269d4d4bd40eef20183a93b9c9296f94497",
    },
    "x86_64": {
        "dir": "osx-64",
        "name": "openssl-3.6.5-h332eb6d_0.conda",
        "sha256": "d992d27aec2f1beac81f792c85b449546c030f06937b5b3ea7cf58431861dde4",
    },
}
MAC_README = """bo @VERSION@ for macos (@ARCH@)

Files:
  bo                       the program
  libssl.3.dylib, libcrypto.3.dylib
                           OpenSSL @OPENSSL_VERSION@ (Apache-2.0, see LICENSE-openssl.txt);
                           needed for TLS only. Keep them in the same directory as bo.
  README.txt               this file
  LICENSE.txt              the license of bo

Usage:
  ./bo help
  ./bo config init         register the current directory for syncing, then: ./bo sync
  ./bo config pubkey       the public key of this machine: a file in the directory 'clients'
                           of the server that must accept this machine
  ./bo server init         the settings, the keys of the server and the directory 'clients'
  ./bo server              the server (the settings are in bo-server.yml)

If macos refuses to start bo after the archive was downloaded (the program is not signed):
  xattr -d com.apple.quarantine bo

The configuration and the identity of the client live in ~/.bo-by-sea5kg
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
            description='Build (the windows build: --win; the macos build: --mac)'
        )
        _parser_build.add_argument(
            '--win',
            dest='win',
            help='build bo.exe for windows and pack bo-win-<version>.zip (the cross build)',
            action='store_true',
        )
        _parser_build.add_argument(
            '--mac',
            dest='mac',
            help='build bo for macos (natively on a mac, or the cross build with zig) and pack '
                 'bo-mac-<arch>-<version>.zip',
            action='store_true',
        )
        _parser_build.set_defaults(subparser=self.__subcommand_name)

    def execute(self, args):
        """ executing """
        self.__log.info("Start...")
        if args.win:
            self.__build_windows()  # a skip does not stop the macos build
        if args.mac:
            self.__build_macos()
        if not args.win and not args.mac:
            self.__log.info(
                "Nothing to do: 'pm.py build --win' builds bo.exe for windows, "
                "'pm.py build --mac' builds bo for macos (on a mac), "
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
            return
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

    @staticmethod
    def __sources():
        """ the sources of bo: the same as CMakeLists.txt (the paths are relative to the root) """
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
        return sources

    @staticmethod
    def __include_dirs():
        """ the same as CMakeLists.txt (the paths are relative to the root) """
        return [
            "-I", "src",
            "-I", "src/include",
            "-I", "src/third_party/sqlite3/src",
            "-I", "src.wsjcpp/sea5kg_sqlite3_wrapper",
            "-I", "src/third_party/monocypher",
        ]

    def __compile_c(self, root_dir, cc, source, obj_file, what_it_is, what):
        """ A file in C (SQLite for the cache of the files, Monocypher for the own crypto) is
        made into an object file by the C compiler of the toolchain (cc is the command).
        Returns the path of the object file; what names the step in the messages """
        try:
            code = subprocess.call(cc + ["-O2", "-w", "-c", source, "-o", obj_file], cwd=root_dir)
        except OSError as err:
            self.__fail(1, what + ": could not start " + cc[0] + " (" + what_it_is + ")", [str(err)])
        if code != 0:
            self.__fail(code, what + " -> " + what_it_is)
        return obj_file

    def __c_objects(self, root_dir, cc, out_dir, what):
        """ The object files of the C code of bo for one toolchain: SQLite and Monocypher """
        objects = []
        os.makedirs(out_dir, exist_ok=True)
        for name, source in (
            ("SQLite", "src/third_party/sqlite3/src/sqlite3.c"),
            ("Monocypher", "src/third_party/monocypher/monocypher.c"),
        ):
            objects.append(
                self.__compile_c(root_dir, cc, source, os.path.join(out_dir, name.lower() + ".o"), name, what)
            )
        return objects

    def __compile(self, root_dir, win_cxx, win_res):
        """ bo.exe: the same sources as CMakeLists.txt; -static: only the system DLLs are needed """
        win_prefix = win_cxx[:-len("-g++-posix")] if win_cxx.endswith("-g++-posix") else win_cxx[:-len("-g++")]
        win_cc = win_prefix + "-gcc"
        c_objects = self.__c_objects(
            root_dir, [win_cc], os.path.join(root_dir, "tmp", "win-objects"), "windows cross build (" + win_cc + ")"
        )
        command = [win_cxx, "-std=c++17", "-O2", "-DNDEBUG", "-static", "-pthread"]
        command.append('-DWSJCPP_APP_VERSION="' + self.__config.get_version() + '"')
        command += self.__include_dirs()
        command += self.__sources()
        if win_res:
            command.append(win_res)
        command += c_objects
        # bcrypt: the randomness of the system (BCryptGenRandom)
        command += ["-o", "bo.exe", "-lws2_32", "-lbcrypt"]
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
        self.__write_archive(root_dir, package_dir, archive)
        self.__success("windows archive -> " + archive + " (with the TLS libraries)")

    @staticmethod
    def __write_archive(root_dir, package_dir, archive):
        """ the files of the directory as the zip archive in the root of the repository """
        archive_path = os.path.join(root_dir, archive)
        if os.path.exists(archive_path):
            os.remove(archive_path)
        with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED) as zipper:
            for name in sorted(os.listdir(package_dir)):
                zipper.write(os.path.join(package_dir, name), arcname=name)

    # ---------------------------------------------------------------------
    # the macos build

    def __build_macos(self):
        """ bo for macos and its archives: natively on a mac (by CMake), or as the cross
        build with zig from another system """
        root_dir = self.__config.get_root_dir()
        if sys.platform == "darwin":
            self.__build_macos_native(root_dir)
            return
        zig = shutil.which("zig")
        if zig is None:
            # without zig the build is skipped with a hint
            self.__skipped(
                "macos build (bo): the cross build is done by zig, it is not installed",
                [
                    "download it from https://ziglang.org/download/ and unpack it, for example into /opt/zig",
                    "then: sudo ln -s /opt/zig/zig /usr/local/bin/zig",
                    "details: README.md, 'macOS (not verified yet)'",
                ]
            )
            return
        for arch, target in MAC_TARGETS:
            self.__build_macos_cross(root_dir, zig, arch, target)

    def __build_macos_native(self, root_dir):
        """ on a mac: bo by CMake (into tmp/macos) and one archive, for the processor of this mac """
        if shutil.which("cmake") is None:
            self.__skipped(
                "macos build (bo): cmake is not installed",
                ["brew install cmake", "the compiler and the SDK: xcode-select --install"]
            )
            return
        build_dir = os.path.join(root_dir, "tmp", "macos")
        steps = [
            ("configure", ["cmake", "-S", root_dir, "-B", build_dir, "-DCMAKE_BUILD_TYPE=Release"]),
            ("build", ["cmake", "--build", build_dir, "--config", "Release", "-j", str(os.cpu_count() or 1)]),
        ]
        for step, command in steps:
            code = subprocess.call(command, cwd=root_dir)
            if code != 0:
                self.__fail(code, "macos build: " + step + " (" + build_dir + ")")
        self.__success("macos build -> " + os.path.join(root_dir, "bo"))
        self.__ship_macos(root_dir, platform.machine(), os.path.join(root_dir, "bo"))

    def __build_macos_cross(self, root_dir, zig, arch, target):
        """ the cross build with zig: bo for one processor of the mac (into tmp/mac-<arch>)
        and its archive """
        out_dir = os.path.join(root_dir, "tmp", "mac-" + arch)
        os.makedirs(out_dir, exist_ok=True)
        what = "macos cross build (" + target + ")"
        zig_cc = [zig, "cc", "-target", target + "." + MAC_MIN_VERSION]
        zig_cxx = [zig, "c++", "-target", target + "." + MAC_MIN_VERSION]
        c_objects = self.__c_objects(root_dir, zig_cc, out_dir, what)
        command = zig_cxx + ["-std=c++17", "-O2", "-DNDEBUG", "-pthread"]
        command.append('-DWSJCPP_APP_VERSION="' + self.__config.get_version() + '"')
        command += self.__include_dirs()
        command += self.__sources()
        command += c_objects
        command += ["-o", os.path.join(out_dir, "bo")]
        code = subprocess.call(command, cwd=root_dir)
        if code != 0:
            self.__fail(code, what + " -> bo")
        self.__success(what + " -> " + os.path.join(out_dir, "bo"))
        self.__ship_macos(root_dir, arch, os.path.join(out_dir, "bo"))

    def __ship_macos(self, root_dir, arch, binary):
        """ the TLS libraries for that processor go next to bo, then the archive is made """
        libs_dir = os.path.join(root_dir, "tmp", "mac-libs", arch)
        self.__download_macos_tls_libs(arch, libs_dir)
        self.__pack_macos(root_dir, arch, binary, libs_dir)

    def __download_macos_tls_libs(self, arch, libs_dir):
        """ the TLS libraries for macos (the processor arch) in the directory (downloaded
        once): libssl.3.dylib, libcrypto.3.dylib and LICENSE.txt out of the package of
        conda-forge. Without them the build stops: bo is shipped only together with them """
        package = MAC_OPENSSL_PACKAGES.get(arch)
        ssl_lib = os.path.join(libs_dir, "libssl.3.dylib")
        crypto_lib = os.path.join(libs_dir, "libcrypto.3.dylib")
        not_shipped = (
            "the archive bo-mac-" + arch + "-<version>.zip is not made: bo is shipped only with the TLS libraries"
        )
        if package is None:
            self.__fail(1, "the TLS libraries for macos: there is no package for the processor " + arch, [not_shipped])
        libs = [ssl_lib, crypto_lib, os.path.join(libs_dir, "LICENSE.txt")]
        if all(os.path.isfile(path) for path in libs):
            print("macos TLS libraries (" + arch + "): already downloaded (" + ssl_lib + ", " + crypto_lib + ")")
            return
        shutil.rmtree(libs_dir, ignore_errors=True)
        os.makedirs(libs_dir)
        url = MAC_OPENSSL_URL + package["dir"] + "/" + package["name"]
        package_path = os.path.join(libs_dir, package["name"])
        error = self.__download(url, package_path)
        if error is not None:
            self.__fail(
                1,
                "the TLS libraries for macos (" + arch + "): could not download " + package["name"],
                [
                    not_shipped,
                    "download it yourself from " + url + " and put it into " + libs_dir + "/",
                    "the error: " + error,
                ]
            )
        with open(package_path, "rb") as file:
            digest = hashlib.sha256(file.read()).hexdigest()
        if digest != package["sha256"]:
            shutil.rmtree(libs_dir, ignore_errors=True)
            self.__fail(
                1,
                "the TLS libraries for macos (" + arch + "): the sha256 of " + package["name"] + " is not as expected",
                [
                    not_shipped,
                    "expected " + package["sha256"],
                    "the file was removed; check the source or update MAC_OPENSSL_PACKAGES "
                    "in libpm/command_build.py",
                ]
            )
        try:
            with zipfile.ZipFile(package_path) as archive:
                members = {name: archive.read(name) for name in archive.namelist()}
        except (zipfile.BadZipFile, OSError):
            members = {}
        what = "the TLS libraries for macos (" + arch + ")"
        if not self.__unpack_macos_tls_libs(members, libs_dir, what, not_shipped):
            shutil.rmtree(libs_dir, ignore_errors=True)
            self.__fail(1, what + ": could not unpack " + package["name"], [not_shipped])
        os.remove(package_path)
        self.__success(what + " -> " + ssl_lib + ", " + crypto_lib)

    def __unpack_macos_tls_libs(self, members, libs_dir, what, not_shipped):
        """ out of the members of the package of conda-forge (a zip of zstd tarballs): the
        two libraries and the license into the directory. Returns false when they are not
        there; stops the build when there is nothing to unpack zstd with """
        wanted = {
            "pkg-": {"lib/libssl.3.dylib": "libssl.3.dylib", "lib/libcrypto.3.dylib": "libcrypto.3.dylib"},
            "info-": {"info/licenses/LICENSE.txt": "LICENSE.txt"},
        }
        for prefix, files in wanted.items():
            names = [name for name in members if name.startswith(prefix)]
            if len(names) != 1:
                return False
            raw = self.__unpack_zstd(members[names[0]])
            if raw is None:
                shutil.rmtree(libs_dir, ignore_errors=True)  # the package is of no use here
                self.__fail(
                    1,
                    what + ": could not unpack the package, zstd is needed",
                    [
                        not_shipped,
                        "python 3.14 or newer, or the module 'zstandard' (pip install zstandard), "
                        "or the program 'zstd'",
                    ]
                )
            with tarfile.open(fileobj=io.BytesIO(raw), mode="r:") as tar:
                for member, target in files.items():
                    source = tar.extractfile(member)
                    if source is None:
                        return False
                    target = os.path.join(libs_dir, target)
                    with source, open(target, "wb") as out:
                        shutil.copyfileobj(source, out)
                    os.chmod(target, 0o755 if target.endswith(".dylib") else 0o644)
        return True

    @staticmethod
    def __unpack_zstd(data):
        """ the unpacked bytes of a zstd stream, or None when there is nothing here to do
        it: python 3.14+, the module 'zstandard' or the program 'zstd' is needed """
        try:
            from compression import zstd  # python 3.14+
            return zstd.decompress(data)
        except ImportError:
            pass
        try:
            import zstandard
            return zstandard.ZstdDecompressor().stream_reader(io.BytesIO(data)).read()
        except ImportError:
            pass
        if shutil.which("zstd") is not None:
            return subprocess.run(["zstd", "-d", "-c"], input=data, stdout=subprocess.PIPE, check=False).stdout
        return None

    def __pack_macos(self, root_dir, arch, binary, libs_dir):
        """ bo-mac-<arch>-<version>.zip in the root of the repository: bo, the license, the
        README and the TLS libraries (always together: see __download_macos_tls_libs) """
        package_dir = os.path.join(root_dir, "tmp", "mac-package-" + arch)
        shutil.rmtree(package_dir, ignore_errors=True)
        os.makedirs(package_dir)
        shutil.copy(binary, package_dir)
        shutil.copy(os.path.join(root_dir, "LICENSE"), os.path.join(package_dir, "LICENSE.txt"))
        for name in ("libssl.3.dylib", "libcrypto.3.dylib"):
            shutil.copy(os.path.join(libs_dir, name), package_dir)
        shutil.copy(os.path.join(libs_dir, "LICENSE.txt"), os.path.join(package_dir, "LICENSE-openssl.txt"))
        readme = MAC_README
        for old, new in [
            ("@VERSION@", self.__config.get_version()),
            ("@OPENSSL_VERSION@", MAC_OPENSSL_VERSION),
            ("@ARCH@", arch),
        ]:
            readme = readme.replace(old, new)
        with open(os.path.join(package_dir, "README.txt"), "w", encoding="utf-8") as file:
            file.write(readme)
        archive = "bo-mac-" + arch + "-" + self.__config.get_version() + ".zip"
        self.__write_archive(root_dir, package_dir, archive)
        self.__success("macos archive -> " + archive + " (with the TLS libraries)")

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
