#!/bin/bash
##################################################################################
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

# configure (tmp/release), build, the windows cross build (optional: bo.exe, the TLS
# libraries for it and the zip archive bo-win-<version>.zip) and ctest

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

# An optional step that can not be done: say why and let the build go on
skipped() {
    echo ""
    echo "--- SKIPPED: $1"
    shift
    while [ $# -gt 0 ]; do
        echo "    $1"
        shift
    done
    echo ""
}

if [ ! -d tmp ]; then
	mkdir -p tmp
fi

cmake -H. -B./tmp/release -DCMAKE_BUILD_TYPE=Release
check_ret $? "configure"

cmake --build ./tmp/release --config Release
check_ret $? "build"

# ---- windows cross build (optional): bo.exe next to bo ----
# Without the cross compiler the step is skipped with a hint and the build goes on.
WIN_CXX=""
for WIN_CANDIDATE in x86_64-w64-mingw32-g++-posix x86_64-w64-mingw32-g++; do
    if command -v "$WIN_CANDIDATE" > /dev/null 2>&1; then
        WIN_CXX="$WIN_CANDIDATE"
        break
    fi
done

if [ -z "$WIN_CXX" ]; then
    skipped "windows build (bo.exe): the cross compiler x86_64-w64-mingw32-g++ is not installed" \
        "Ubuntu/Debian: sudo apt-get install g++-mingw-w64-x86-64" \
        "details: README.md, 'Windows (MinGW-w64)'"
else
    # the version is taken from the same place as cmake takes it
    WIN_VERSION=$(grep -o 'WSJCPP_APP_VERSION="[^"]*"' src.wsjcpp/CMakeLists.txt | head -n 1 | cut -d'"' -f2)
    WIN_FLAGS=()
    if [ -n "$WIN_VERSION" ]; then
        WIN_FLAGS=(-DWSJCPP_APP_VERSION="\"$WIN_VERSION\"")
    fi
    # the same sources as in CMakeLists.txt; -static: only the system DLLs are needed at run time
    # the manifest of bo.exe (activeCodePage UTF-8) is embedded when windres is there;
    # without it bo.exe works as well: bo itself uses the wide functions of the system
    WIN_PREFIX="${WIN_CXX%-g++-posix}"
    WIN_PREFIX="${WIN_PREFIX%-g++}"
    WIN_RES=()
    if [ ! -f src/bo-win.manifest ]; then
        skipped "the manifest of bo.exe: src/bo-win.manifest is missing in this checkout" \
            "it has to be in the repository (git pull), bo.exe is built without it for now"
    elif command -v "$WIN_PREFIX-windres" > /dev/null 2>&1; then
        # from the directory of the resource script: older versions of windres look up the
        # manifest named in it relative to the current directory only
        if (cd src && "$WIN_PREFIX-windres" -i bo-win.rc -O coff -o ../tmp/win-manifest.res); then
            echo ""
            echo "*** SUCCESS: windows manifest (activeCodePage UTF-8)"
            echo ""
            WIN_RES=(tmp/win-manifest.res)
        else
            skipped "the manifest of bo.exe: windres could not compile src/bo-win.rc" \
                "bo.exe is built without it, everything works as well"
        fi
    fi
    "$WIN_CXX" -std=c++17 -O2 -DNDEBUG -static -pthread "${WIN_FLAGS[@]}" -I src -I src/include \
        src/main.cpp src/bo/utils/*.cpp src/bo/*.cpp src/third_party/md5/md5.cpp "${WIN_RES[@]}" -o bo.exe -lws2_32
    check_ret $? "windows cross build ($WIN_CXX) -> bo.exe"
    if [ ${#WIN_RES[@]} -gt 0 ] && ! grep -a -q "activeCodePage" bo.exe; then
        echo "WARNING: bo.exe was built without the manifest"
    fi

    # ---- the TLS libraries for windows: ready-made OpenSSL 3 (it is not built here) ----
    # bo loads them at run time from the directory of bo.exe. A fixed version from a
    # community repository of windows builds, checked by sha256; the step is skipped when
    # there is no network: then TLS is not available in bo.exe, the rest works.
    WIN_LIBS="tmp/win-libs"
    WIN_OPENSSL_VERSION="3.3.2"
    WIN_OPENSSL_NAME="openssl-$WIN_OPENSSL_VERSION-win64.zip"
    WIN_OPENSSL_URL="https://raw.githubusercontent.com/IndySockets/OpenSSL-Binaries/master/openssl-3_x/$WIN_OPENSSL_NAME"
    WIN_OPENSSL_SHA256="86fb8e301e53e0521c6e207740c1bb1b09fc15aed4b72dadd249c66d23ab58ae"
    WIN_SSL_DLL="$WIN_LIBS/libssl-3-x64.dll"
    WIN_CRYPTO_DLL="$WIN_LIBS/libcrypto-3-x64.dll"
    WIN_TLS="not included"
    if [ -f "$WIN_SSL_DLL" ] && [ -f "$WIN_CRYPTO_DLL" ]; then
        echo "windows TLS libraries: already downloaded ($WIN_SSL_DLL, $WIN_CRYPTO_DLL)"
        WIN_TLS="included"
    else
        rm -rf "$WIN_LIBS"
        mkdir -p "$WIN_LIBS"
        WIN_ZIP="$WIN_LIBS/$WIN_OPENSSL_NAME"
        WIN_DOWNLOADED="no"
        if command -v curl > /dev/null 2>&1; then
            curl -sSfL -A "bo-build" -o "$WIN_ZIP" "$WIN_OPENSSL_URL" && WIN_DOWNLOADED="yes"
        elif command -v wget > /dev/null 2>&1; then
            wget -q -O "$WIN_ZIP" "$WIN_OPENSSL_URL" && WIN_DOWNLOADED="yes"
        fi
        if [ "$WIN_DOWNLOADED" != "yes" ]; then
            skipped "the TLS libraries for windows: could not download $WIN_OPENSSL_NAME" \
                "TLS will not be available in bo.exe, the rest works" \
                "download it yourself from $WIN_OPENSSL_URL and unpack it into $WIN_LIBS/"
        elif ! echo "$WIN_OPENSSL_SHA256  $WIN_ZIP" | sha256sum -c --status --quiet; then
            rm -rf "$WIN_LIBS"
            skipped "the TLS libraries for windows: the sha256 of $WIN_OPENSSL_NAME is not as expected" \
                "expected $WIN_OPENSSL_SHA256" \
                "the file was removed; check the source or update WIN_OPENSSL_SHA256 in this script"
        else
            if command -v python3 > /dev/null 2>&1; then
                python3 -m zipfile -e "$WIN_ZIP" "$WIN_LIBS"
            elif command -v unzip > /dev/null 2>&1; then
                unzip -o -q "$WIN_ZIP" -d "$WIN_LIBS"
            fi
            if [ -f "$WIN_SSL_DLL" ] && [ -f "$WIN_CRYPTO_DLL" ]; then
                rm -f "$WIN_ZIP"
                echo "*** SUCCESS: the TLS libraries for windows -> $WIN_SSL_DLL, $WIN_CRYPTO_DLL"
                WIN_TLS="included"
            else
                rm -rf "$WIN_LIBS"
                skipped "the TLS libraries for windows: could not unpack $WIN_OPENSSL_NAME" \
                    "python3 or unzip is needed"
            fi
        fi
    fi

    # ---- the zip archive for windows: bo-win-<version>.zip ----
    WIN_PACKAGE="tmp/win-package"
    rm -rf "$WIN_PACKAGE"
    mkdir -p "$WIN_PACKAGE"
    cp bo.exe "$WIN_PACKAGE/"
    cp LICENSE "$WIN_PACKAGE/LICENSE.txt"
    if [ "$WIN_TLS" = "included" ]; then
        cp "$WIN_SSL_DLL" "$WIN_CRYPTO_DLL" "$WIN_PACKAGE/"
        cp "$WIN_LIBS/LICENSE.txt" "$WIN_PACKAGE/LICENSE-openssl.txt" 2> /dev/null
    fi
    cat > "$WIN_PACKAGE/README.txt" <<EOF
bo ${WIN_VERSION} for windows (x64)

Files:
  bo.exe                   the program (needs only the system DLLs of windows)
  libssl-3-x64.dll, libcrypto-3-x64.dll
                           OpenSSL $WIN_OPENSSL_VERSION (Apache-2.0, see LICENSE-openssl.txt);
                           needed for TLS only. Keep them in the same directory as bo.exe.
  LICENSE.txt              the license of bo
  LICENSE-openssl.txt      the license of OpenSSL

The TLS libraries are $WIN_TLS in this archive$( [ "$WIN_TLS" = "included" ] && echo "." || echo ": without them TLS is not available, everything else works." )

Usage:
  bo help
  bo config pubkey         the identity of this machine (for authorized_keys / known_hosts)
  bo server                the server (set BO_AUTH_TOKEN to require a token)
  bo config init           register the current directory for syncing, then: bo sync

The configuration and the identity live in %USERPROFILE%\\.bo-by-sea5kg
(the environment variable BO_HOME points bo to another directory).
EOF
    WIN_ARCHIVE="bo-win-${WIN_VERSION:-unknown}.zip"
    rm -f "$WIN_ARCHIVE"
    if command -v python3 > /dev/null 2>&1; then
        (cd "$WIN_PACKAGE" && python3 -m zipfile -c "../../$WIN_ARCHIVE" .)
        check_ret $? "windows archive -> $WIN_ARCHIVE (TLS libraries $WIN_TLS)"
    elif command -v zip > /dev/null 2>&1; then
        (cd "$WIN_PACKAGE" && zip -q -r "../../$WIN_ARCHIVE" .)
        check_ret $? "windows archive -> $WIN_ARCHIVE (TLS libraries $WIN_TLS)"
    else
        skipped "the windows archive: python3 or zip is needed" \
            "bo.exe is built, see $WIN_PACKAGE/"
    fi
fi

cd ./tmp/release && ctest --output-on-failure
