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

""" subcommand 'tests': the tests of bo written in python (the package libpm.tests) — the
scenarios with a server and the commands without it. They need the built bo. The environment
BO_TEST_TLS_IMPL=self-crypto runs them over the own crypto of bo instead of TLS """

import sys
from .utils_log import UtilsLog
from .pm_config import PmConfig
from .utils_tests import UtilsTests


class CommandTests:
    """ CommandTests """
    def __init__(self, config: PmConfig):
        self.__log = UtilsLog("CommandTests").get_logger()
        self.__config = config
        self.__subcommand_name = "tests"

    def get_name(self):
        """ return subcommand name """
        return self.__subcommand_name

    def do_register(self, subparsers):
        """ registering sub command """
        _parser_tests = subparsers.add_parser(
            name=self.__subcommand_name,
            description='Run the tests of bo written in python (the scenarios with a server '
                        'and the commands without it): pm.py tests [word ...]'
        )
        _parser_tests.add_argument(
            'words',
            nargs='*',
            help='only the tests with one of these words in the name (all of them without)'
        )
        _parser_tests.set_defaults(subparser=self.__subcommand_name)

    def execute(self, args):
        """ executing """
        self.__log.info("Running the tests in python (%s)...", self.__config.get_root_dir())
        sys.exit(UtilsTests.run(args.words))
