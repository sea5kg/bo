#!/bin/bash
# The windows build under wine: bo-win-<version>.zip (made by build_simple.sh) is unpacked and
#   1. the test suites are run with the windows server (the client is ./bo of this machine):
#      the python ones in tests/ and the conformance test of the protocol (a C++ binary),
#   2. the windows client and the windows server work together with non-ascii (utf-8) paths:
#      in the working directory, in the target directory, in BO_HOME (the TLS identity is
#      created there) and in the directory of a remote command. The suites can not do this:
#      they give posix paths to the client.
# Needs wine (wine64), python3 with pyyaml and the built ./bo. Run it from anywhere:
#   tests/wine_check.sh
# The wine prefix (about 1 GB) and the logs live in $BO_WINE_CHECK_DIR (default:
# /tmp/bo-wine-check); the prefix is kept between the runs, BO_WINE_CHECK_FRESH=1 recreates it.
# The exit code is 0 when everything expected passes. Under wine the windows server runs the
# commands through cmd.exe with CRLF line ends: the checks of the suites that compare the
# output of a remote command with a posix shell are known to fail there and are ignored.
set -u

cd "$(dirname "$0")/.." || exit 2
ARCHIVE=$(ls bo-win-v*.zip 2> /dev/null | sort -V | tail -n 1)  # the newest version
if [ -z "$ARCHIVE" ] || [ ! -x ./bo ]; then
    echo "!!! bo-win-<version>.zip or ./bo not found: run ./build_simple.sh first"
    exit 2
fi
if ! command -v wine > /dev/null 2>&1; then
    echo "!!! wine is not installed (Ubuntu/Debian: sudo apt-get install wine64)"
    exit 2
fi

WORK="${BO_WINE_CHECK_DIR:-${TMPDIR:-/tmp}/bo-wine-check}"
rm -rf "$WORK/unz" "$WORK/w" "$WORK"/*.log
[ -z "${BO_WINE_CHECK_FRESH:-}" ] && rm -rf "$WORK/prefix"
mkdir -p "$WORK/unz"
python3 -m zipfile -e "$ARCHIVE" "$WORK/unz" || exit 2
BO_EXE="$WORK/unz/bo.exe"
export WINEDEBUG=-all WINEDLLOVERRIDES=mscoree,mshtml@,mshtml@ WINEPREFIX="$WORK/prefix"
PORT=4319
STATUS=0
PROTOCOL_TEST="${BO_TEST_PROTOCOL_BIN:-$PWD/tmp/release/tests/test_bo_protocol}"  # made by build_simple.sh

free_port() {
    # the server of a previous scenario must be gone (nothing else listens on the port of bo)
    for _ in $(seq 1 10); do
        if ! ss -ltn 2> /dev/null | grep -q ":$PORT "; then
            return 0
        fi
        wineserver -k > /dev/null 2>&1
        sleep 1
    done
    echo "!!! something still listens on the port $PORT"
    return 1
}

if [ ! -d "$WINEPREFIX" ]; then
    timeout 300 wine wineboot --init > /dev/null 2>&1
    sleep 2
    wineserver -k > /dev/null 2>&1
    sleep 1
fi

echo "=== 1. the test suites with the windows server ($ARCHIVE) ==="
export BO_TEST_CLIENT="$PWD/bo"
export BO_TEST_SERVER="wine $BO_EXE"
KNOWN='remote run |remote command works|output line is not truncated'  # cmd.exe and CRLF under wine
for suite in sync remote tls; do
    timeout 900 python3 "tests/test_bo_$suite.py" > "$WORK/$suite.log" 2>&1
    unexpected=$(grep '^FAIL' "$WORK/$suite.log" | grep -v -E "$KNOWN")
    echo "test_bo_$suite: $(grep -c '^OK' "$WORK/$suite.log") OK, $(grep '^FAIL' "$WORK/$suite.log" | grep -c -E "$KNOWN") known under wine"
    echo "$unexpected" | grep -v '^$' | cut -c1-150
    STATUS=$((STATUS + $(echo "$unexpected" | grep -c -v '^$')))
    free_port || STATUS=$((STATUS + 1))
done
# the conformance test of the protocol is a C++ binary: it runs natively, the server is bo.exe
if [ -x "$PROTOCOL_TEST" ]; then
    timeout 900 "$PROTOCOL_TEST" > "$WORK/protocol.log" 2>&1
    code=$?
    failed=$(grep -c '^FAIL' "$WORK/protocol.log")
    echo "test_bo_protocol (c++): $(grep -c '^OK' "$WORK/protocol.log") OK, $failed FAIL"
    grep '^FAIL' "$WORK/protocol.log" | cut -c1-150
    STATUS=$((STATUS + failed))
    if [ "$code" -ne 0 ] && [ "$failed" -eq 0 ]; then
        echo "FAIL: the conformance test exited with the code $code"
        STATUS=$((STATUS + 1))
    fi
else
    echo "FAIL: $PROTOCOL_TEST not found (build it: ./build_simple.sh)"
    STATUS=$((STATUS + 1))
fi
free_port || STATUS=$((STATUS + 1))

echo "=== 2. the windows client and the windows server with non-ascii paths ==="
W="$WORK/w"
HOME_DIR="$W/users/Дмитрий/.bo-by-sea5kg"
WORK_DIR="$W/проект demo.git"
TARGET_DIR="$W/цель"
SUB_DIR="MyApplication/Müllerberg, Bergland"
mkdir -p "$HOME_DIR" "$WORK_DIR/$SUB_DIR" "$TARGET_DIR" "$W/server_cwd"
printf 'hello\n' > "$WORK_DIR/Grüße.txt"
printf 'привет\n' > "$WORK_DIR/$SUB_DIR/настройки.txt"

# the config of the windows client: the paths as windows sees them (wine mounts / as Z:)
python3 - "$W" <<'PYEOF'
import sys
import yaml
base = sys.argv[1]
def win(path):
    return "Z:" + path.replace("/", "\\")
cfg = {"bo_version": "test", "workdirs": {win(base + "/проект demo.git"): {"servers": {"base": {
    "host": "127.0.0.1", "port": 4319, "target_dir": win(base + "/цель"),
    "cache_path": win(base + "/users/Дмитрий/.bo-by-sea5kg/cache.yml")}}}}}
with open(base + "/users/Дмитрий/.bo-by-sea5kg/config.yml", "w", encoding="utf-8") as f:
    yaml.dump(cfg, f, indent=2, allow_unicode=True)
PYEOF
export BO_HOME="Z:${HOME_DIR//\//\\}"

run_client() {  # run_client <working directory> <log file> <arguments...>
    (cd "$1" && timeout 120 wine "$BO_EXE" "${@:3}") > "$2" 2>&1
    return $?
}

expect() {  # expect <description> <exit code> <log file> <regexp that must be in the log>
    if [ "$2" -eq 0 ] && grep -a -q -E "$4" "$3"; then
        echo "OK: $1"
    else
        echo "FAIL: $1 (exit $2)"
        STATUS=$((STATUS + 1))
    fi
}

check() {  # check <description> <condition...>
    if "${@:2}"; then
        echo "OK: $1"
    else
        echo "FAIL: $1"
        STATUS=$((STATUS + 1))
    fi
}

(cd "$W/server_cwd" && exec wine "$BO_EXE" server > "$W/server.log" 2>&1) &
SERVER_PID=$!
for _ in $(seq 1 40); do
    ss -ltn 2> /dev/null | grep -q ":$PORT " && break
    sleep 1
done

if grep -a -q "activeCodePage" "$BO_EXE"; then
    echo "OK: the manifest (activeCodePage UTF-8) is embedded in bo.exe"
else
    echo "NOTE: bo.exe has no manifest inside (built without windres?)"
fi
run_client "$WORK_DIR" "$W/sync1.log" sync
expect "the first sync (over TLS)" $? "$W/sync1.log" "TLS: OpenSSL"
check "the TLS identity is created in a non-ascii BO_HOME" test -f "$HOME_DIR/id.key" -a -f "$HOME_DIR/id.crt"
check "the files are in the non-ascii directories of the target" test "$(cat "$TARGET_DIR/$SUB_DIR/настройки.txt")" = "привет" -a "$(cat "$TARGET_DIR/Grüße.txt")" = "hello"
run_client "$WORK_DIR" "$W/sync2.log" sync
expect "a sync without changes has nothing to do" $? "$W/sync2.log" "Changes:  0 ,"
sleep 1.1
printf 'hello v2\n' > "$WORK_DIR/Grüße.txt"
run_client "$WORK_DIR" "$W/sync3.log" sync
expect "a changed file is noticed and synced" $? "$W/sync3.log" "Changes:  1 ,"
check "the new content is on the server" test "$(cat "$TARGET_DIR/Grüße.txt")" = "hello v2"
run_client "$WORK_DIR/$SUB_DIR" "$W/remote.log" remote run cd
expect "a remote command runs in the non-ascii directory" $? "$W/remote.log" "Exit status: 0"
if grep -a -q "ERROR" "$W/server.log"; then
    echo "FAIL: errors in the server log:"
    grep -a "ERROR" "$W/server.log" | cut -c1-150
    STATUS=$((STATUS + 1))
fi
kill "$SERVER_PID" 2> /dev/null
sleep 1
free_port || STATUS=$((STATUS + 1))

if [ "$STATUS" -eq 0 ]; then
    echo "=== SUCCESS: the windows build works under wine ==="
else
    echo "=== FAILED: $STATUS problem(s), see the logs in $WORK ==="
fi
exit "$STATUS"
