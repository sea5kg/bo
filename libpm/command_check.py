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

""" subcommand calculate statistics by source code """

import os
import sys
import re
import logging

from .pm_config import PmConfig
from .utils_files import UtilsFiles
from .utils_copyrights import UtilsCopyrights

logging.basicConfig()


class CommandCheck:
    """ CommandCheck """
    def __init__(self, config: PmConfig):
        self.__log = logging.getLogger("CommandCheck")
        self.__log.setLevel(logging.DEBUG)
        self.__config = config
        self.__subcommand_name = "check"
        self.__copyrights = UtilsCopyrights(
            os.path.join(self.__config.get_root_dir(), "LICENSE")
        )
        self.__errors = []
        self.__ignore_dirs = [
            "third_party",
            "src.wsjcpp",
            "node_modules",
            "tmp",
            "data",
            ".wsjcpp",
            "wsjcpp_resources",
            "docker-openvpn",
            "src-resources.wsjcpp",
            "tests",
        ]

    def get_name(self):
        """ return subcommand name """
        return self.__subcommand_name

    def do_register(self, subparsers):
        """ registering sub command """
        _parser_check = subparsers.add_parser(
            name=self.__subcommand_name,
            description='Check copyrights'
        )
        _parser_check.set_defaults(subparser=self.__subcommand_name)

    @staticmethod
    def __cpp_filter(_filepath):
        if _filepath.endswith(".cpp") or _filepath.endswith(".h"):
            return True
        if _filepath.endswith(".cc") or _filepath.endswith(".hpp"):
            return True
        return False

    @staticmethod
    def __cmake_filter(_filepath):
        return _filepath.endswith("CMakeLists.txt")

    @staticmethod
    def __shell_filter(_filepath):
        return _filepath.endswith(".sh")

    @staticmethod
    def __py_filter(_filepath):
        return _filepath.endswith(".py")

    def __check_copyrights(self, _copyright, _filter):
        root_dir = self.__config.get_root_dir()
        _files = UtilsFiles.get_all_files(
            os.path.join(root_dir),
            ignore_dirs=self.__ignore_dirs
        )
        for _filepath in _files:
            if not _filter(_filepath):
                continue  # skip
            _source_lines = UtilsFiles.safe_read_file(_filepath)
            if not UtilsFiles.compare_first_lines(_source_lines, _copyright):
                self.__log.error(
                    "\nExpected copyright %s in file %s\n",
                    "\n=======\n" + "\n".join(_copyright) + "\n======\n",
                    _filepath
                )
                self.__errors.append(_filepath)

    def __collect_files(self, _files):
        ret = []
        for _file in _files:
            if os.path.isfile(_file):
                ret.append(_file)
                continue
            if os.path.isdir(_file):
                ret.extend(UtilsFiles.get_all_files(_file))
        return ret

    def __check_version(self):
        root_dir = self.__config.get_root_dir()
        _version = self.__config.get_version()
        self.__log.info("Read version: %s", _version)
        _rules = [{
            're': re.compile(r'.*\b(v\d+\.\d+\.\d+)\b.*'),
            'files': [
                os.path.join(root_dir, "README.md"),
                os.path.join(root_dir, "LICENSE"),
                os.path.join(root_dir, "src"),
                os.path.join(root_dir, "src.wsjcpp"),
                os.path.join(root_dir, "wsjcpp.yml"),
                # os.path.join(root_dir, "src", "bo"),
                # os.path.join(root_dir, "src", "include"),
                os.path.join(root_dir, "docs"),
                os.path.join(root_dir, "tests"),
                os.path.join(root_dir, "build_simple.sh"),
            ]
        }]

        for _rule in _rules:
            _re = _rule['re']
            _files = self.__collect_files(_rule['files'])
            for _file in _files:
                if "BACKLOG.md" in _file:
                    continue  # skip check backlog
                if "__pycache__" in _file or _file.endswith(".pyc"):
                    continue  # the compiled python of the scenarios is not a text
                _lines = UtilsFiles.safe_read_file(_file)
                _line_num = 0
                for _line in _lines:
                    _line_num += 1
                    if "wsjcpp.hold.yml" in _file:
                        break  # skip all wsjcpp.hold.yml
                    if "wsjcpp" in _file and 'dependencies:' in _line:
                        break  # skip any next lines versions in dependencies
                    if "src.wsjcpp/CMakeLists.txt" in _file and 'WSJCPP_APP_NAME' in _line:
                        break  # skip any next lines versions in dependencies
                    if "src.wsjcpp/CMakeLists.txt" in _file and 'generated by wsjcpp@' in _line:
                        continue  # skip current line
                    if "README.md" in _file and '### Third-party' in _line:
                        break  # skip versions in third-party
                    _m = re.match(_re, _line)
                    if not _m:
                        continue
                    if _m.group(1) != _version:
                        self.__log.error(
                            "Expected version %s, but got %s in file %s:%s",
                            _version,
                            _m.group(1),
                            _file, str(_line_num)
                        )
                        self.__errors.append(_file)

    def execute(self, _):
        """ executing """
        self.__log.info("Start...")

        self.__check_copyrights(
            self.__copyrights.get_cpp_copyrights(),
            CommandCheck.__cpp_filter,
        )
        self.__check_copyrights(
            self.__copyrights.get_bash_copyrights(),
            CommandCheck.__shell_filter,
        )
        self.__check_copyrights(
            self.__copyrights.get_cmake_copyrights(),
            CommandCheck.__cmake_filter,
        )
        self.__check_copyrights(
            self.__copyrights.get_python_copyrights(),
            CommandCheck.__py_filter,
        )
        self.__check_version()

        if len(self.__errors) > 0:
            self.__log.info("Errors %s", len(self.__errors))
            sys.exit(1)
        self.__log.info("Everything is fine")
        sys.exit(0)
