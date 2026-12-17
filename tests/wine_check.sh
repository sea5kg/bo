#!/bin/bash
# The windows build under wine: bo-win-<version>.zip (made by build_simple.sh) is unpacked and
#   1. the tests are run with the windows server (the client is ./bo of this machine): the C++
#      binaries from tmp/release/tests,
#   2. the windows client and the windows server work together with non-ascii (utf-8) paths:
#      in the working directory, in the target directory, in BO_HOME (the TLS identity is
#      created there) and in the directory of a remote command. The suites can not do this:
#      they give posix paths to the client.
# Needs wine (wine64), the built ./bo and the tests (./build_simple.sh makes both; to unpack
# the archive: unzip or python3). Run it from anywhere:
#   tests/wine_check.sh
# The wine prefix (about 1.2 GB) and the logs live in $BO_WINE_CHECK_DIR (default:
# /tmp/bo-wine-check). The prefix is made anew for every run and is removed when the script
# ends: where /tmp is tmpfs it would keep 1.2 GB of the RAM between the runs otherwise.
# BO_WINE_CHECK_KEEP=1 keeps it, to look into it.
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
# the prefix of the previous run is removed first: its space counts as free below
rm -rf "$WORK/prefix"
# ... and this one goes when the script ends, however it ends (the wineserver of it is
# stopped first: it writes the registry files of the prefix on its way out)
trap 'wineserver -k > /dev/null 2>&1; sleep 2; [ -z "${BO_WINE_CHECK_KEEP:-}" ] && rm -rf "$WORK/prefix"' EXIT
# the wine prefix takes about 1.2 GB: without the space wine breaks in random ways
# (a wineserver that "can't map error: Disk quota exceeded"), so it is checked first
FREE_KB=$(df -Pk "$(dirname "$WORK")" 2> /dev/null | awk 'NR==2 {print $4}')
if [ -n "$FREE_KB" ] && [ "$FREE_KB" -lt 1500000 ]; then
    echo "!!! not enough space for the wine prefix (about 1.2 GB): only $((FREE_KB / 1024)) MB free where $WORK lives"
    echo "    (clean the directory, or point BO_WINE_CHECK_DIR to a filesystem with more space)"
    exit 2
fi
rm -rf "$WORK/unz" "$WORK/w" "$WORK"/*.log
mkdir -p "$WORK/unz"
if command -v unzip > /dev/null 2>&1; then
    unzip -q -o "$ARCHIVE" -d "$WORK/unz" || exit 2
else
    python3 -m zipfile -e "$ARCHIVE" "$WORK/unz" || exit 2
fi
BO_EXE="$WORK/unz/bo.exe"
export WINEDEBUG=-all WINEDLLOVERRIDES=mscoree,mshtml@,mshtml@ WINEPREFIX="$WORK/prefix"
PORT=4319
STATUS=0
TESTS_DIR="${BO_TEST_TESTS_DIR:-$PWD/tmp/release/tests}"  # made by build_simple.sh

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

echo "=== 1. the tests with the windows server ($ARCHIVE) ==="
export BO_TEST_CLIENT="$PWD/bo"
export BO_TEST_SERVER="wine $BO_EXE"
KNOWN='remote run |remote command works|output line is not truncated|bo remote run -b. returns at once|bo remote run -b. without -o|bo remote run -b.: the command was still running|bo remote ps.: a process that goes on'  # cmd.exe and CRLF under wine; a posix shell for the background command
for test in test_bo_sync test_bo_remote test_bo_tls test_bo_server test_bo_protocol; do
    if [ ! -x "$TESTS_DIR/$test" ]; then
        echo "FAIL: $TESTS_DIR/$test not found (build it: ./build_simple.sh)"
        STATUS=$((STATUS + 1))
        continue
    fi
    timeout 900 "$TESTS_DIR/$test" > "$WORK/$test.log" 2>&1
    code=$?
    known=$(grep '^FAIL' "$WORK/$test.log" | grep -c -E "$KNOWN")
    unexpected=$(grep '^FAIL' "$WORK/$test.log" | grep -v -E "$KNOWN")
    echo "$test: $(grep -c '^OK' "$WORK/$test.log") OK, $known known under wine"
    echo "$unexpected" | grep -v '^$' | cut -c1-150
    STATUS=$((STATUS + $(echo "$unexpected" | grep -c -v '^$')))
    if [ "$code" -ne 0 ] && [ "$known" -eq 0 ]; then
        echo "FAIL: $test exited with the code $code"
        STATUS=$((STATUS + 1))
    fi
    free_port || STATUS=$((STATUS + 1))
done

echo "=== 2. the windows client and the windows server with non-ascii paths ==="
W="$WORK/w"
HOME_DIR="$W/users/Дмитрий/.bo-by-sea5kg"
WORK_DIR="$W/проект demo.git"
TARGET_DIR="$W/цель"
SUB_DIR="MyApplication/Müllerberg, Bergland"
mkdir -p "$HOME_DIR" "$WORK_DIR/$SUB_DIR" "$TARGET_DIR" "$W/server_cwd"
# the settings of the server (bo-server.yml) are read from the working directory; the server
# lets in only the machines of its clients directories: the key of the windows client goes there first
printf 'port: %s\n' "$PORT" > "$W/server_cwd/bo-server.yml"
export BO_HOME="Z:${HOME_DIR//\//\\}" # the identity of the windows client is made in its home
printf 'y\n' | (cd "$W" && timeout 120 wine "$BO_EXE" config pubkey > "$W/pubkey.log" 2>&1)
mkdir -p "$W/server_cwd/clients"
cp "$HOME_DIR/id.pub" "$W/server_cwd/clients/windows-client.pub"
printf 'hello\n' > "$WORK_DIR/Grüße.txt"
printf 'привет\n' > "$WORK_DIR/$SUB_DIR/настройки.txt"

# the config of the windows client: the paths as windows sees them (wine mounts / as Z:);
# in a double-quoted YAML scalar a backslash is escaped, so every separator is written twice
win_path() {
    printf 'Z:%s' "$1" | sed 's|/|\\\\|g'
}
cat > "$HOME_DIR/config.yml" <<EOF
bo_version: test
workdirs:
  "$(win_path "$WORK_DIR")":
    servers:
      base:
        host: 127.0.0.1
        port: 4319
        target_dir: "$(win_path "$TARGET_DIR")"
        cache_path: "$(win_path "$HOME_DIR/cache.yml")"
EOF
run_client() {  # run_client <working directory> <log file> <arguments...>
    # "y" answers the question about the key of the server (known_hosts) on the first contact
    (cd "$1" && printf 'y\n' | timeout 120 wine "$BO_EXE" "${@:3}") > "$2" 2>&1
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
expect "the first sync (over TLS)" $? "$W/sync1.log" "TLS \(openssl\): OpenSSL"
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
