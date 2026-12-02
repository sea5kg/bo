#!/bin/bash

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
    echo ""
    echo "--- SKIPPED: windows build (bo.exe): the cross compiler x86_64-w64-mingw32-g++ is not installed"
    echo "    Ubuntu/Debian: sudo apt-get install g++-mingw-w64-x86-64"
    echo "    details: README.md, 'Windows (MinGW-w64)'"
    echo ""
else
    # the version is taken from the same place as cmake takes it
    WIN_VERSION=$(grep -o 'WSJCPP_APP_VERSION="[^"]*"' src.wsjcpp/CMakeLists.txt | head -n 1 | cut -d'"' -f2)
    WIN_FLAGS=()
    if [ -n "$WIN_VERSION" ]; then
        WIN_FLAGS=(-DWSJCPP_APP_VERSION="\"$WIN_VERSION\"")
    fi
    # the same sources as in CMakeLists.txt; -static: only the system DLLs are needed at run time
    "$WIN_CXX" -std=c++17 -O2 -DNDEBUG -static -pthread "${WIN_FLAGS[@]}" -I src -I src/include \
        src/main.cpp src/bo/*.cpp src/third_party/md5/md5.cpp -o bo.exe -lws2_32
    check_ret $? "windows cross build ($WIN_CXX) -> bo.exe"
fi

cd ./tmp/release && ctest --output-on-failure
