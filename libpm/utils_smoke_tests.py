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

"""
Helper tool for smoke tests
"""

import os
import shutil
from .pm_config import FolderSwitcher
from .utils_shell import UtilsShell

ROOT_DIR = os.path.dirname(os.path.realpath(__file__))
ROOT_DIR = os.path.join(ROOT_DIR, "..")
ROOT_DIR = os.path.normpath(ROOT_DIR)


class UtilsSmokeTests:
    """ UtilsSmokeTests """

    @staticmethod
    def step_compile_bo(_log):
        """ compile_bo """
        _log.info("-> Start compiling bo ...")
        with FolderSwitcher(_log, ROOT_DIR) as _:
            UtilsShell.run_command(
                ["./build_simple.sh"],
                _log=_log,
                print_output_on_exit=True
            )
        _log.info(" ... Compiling done. [PASS]")

    @staticmethod
    def remove_if_dir_exists(_log, _parent_dir, _sub_dir):
        """ remove_if_dir_exists """
        _dir = os.path.join(_parent_dir, _sub_dir)
        if os.path.isdir(_dir):
            shutil.rmtree(_dir)
            _log.debug("Removed: %s", _dir)
            return 1
        return 0
