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

BO_BIN="$(pwd)/bo"
if [ ! -x "$BO_BIN" ]; then
    echo "!!! $BO_BIN not found: build it first with ./build_simple.sh"
    exit 1
fi

for py_file in tests/bo_test_utils.py tests/test_bo_sync.py tests/test_bo_remote.py tests/test_bo_protocol.py tests/test_bo_tls.py; do
    python3 -m pylint $py_file
    check_ret $? "pylint $py_file"

    python3 -m pycodestyle --max-line-length=100 $py_file
    check_ret $? "pycodestyle $py_file"
done

export BO_TEST_CLIENT="$BO_BIN"
export BO_TEST_SERVER="$BO_BIN"
for test_file in tests/test_bo_sync.py tests/test_bo_remote.py tests/test_bo_protocol.py tests/test_bo_tls.py; do
    python3 $test_file
    check_ret $? "$test_file"
done
