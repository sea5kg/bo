#!/bin/bash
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

# configure (tmp/release), build, ctest, then the optional builds for other systems: the
# windows cross build ('./pm.py build --win' makes bo.exe, the TLS libraries for it and
# bo-win-<version>.zip) and the macos build, on a mac only ('./pm.py build --mac' makes
# bo-mac-<version>.zip)

check_ret() {
    if [ $1 -ne 0 ]; then
        echo ""
        echo "!!! FAIL: $2"
        echo "********************************************************************************"
        echo ""
        exit $1
    else
        echo ""
        echo "*** SUCCESS: $2"
        echo "********************************************************************************"
        echo ""
    fi
}

if [ ! -d tmp ]; then
	mkdir -p tmp
fi

cmake -S . -B./tmp/release -DCMAKE_BUILD_TYPE=Release
check_ret $? "configure"

cmake --build ./tmp/release --config Release
check_ret $? "build"

(cd ./tmp/release && ctest --output-on-failure)
TEST_RET=$?
if [ $TEST_RET -ne 0 ]; then
    check_ret $TEST_RET "tests (ctest)"
fi

# ---- windows cross build (optional): bo.exe, the TLS libraries, bo-win-<version>.zip ----
# The whole step is in libpm/command_build.py ('./pm.py build --win'). Without the cross
# compiler it is skipped with a hint and the build goes on; a failed step (for example the
# TLS libraries could not be downloaded) stops the build with its code — the tests are run
# before it
./pm.py build --win
WIN_RET=$?
if [ $WIN_RET -ne 0 ]; then
    check_ret $WIN_RET "windows build (bo.exe, bo-win-<version>.zip)"
fi

# ---- macos build (on a mac only): bo-mac-<version>.zip ----
# './pm.py build --mac' builds bo by CMake into tmp/macos and packs bo-mac-<version>.zip.
# On another system the step is skipped with a hint: it needs the SDK of macOS
./pm.py build --mac
MAC_RET=$?
if [ $MAC_RET -ne 0 ]; then
    check_ret $MAC_RET "macos build (bo-mac-<version>.zip)"
fi
