#!/usr/bin/env bash
# -----------------------------------------------------------------------------
# Aethelium Windows real-machine test runner.
#
# Compiles .ae test programs on the host, copies each PE to a real Windows
# machine, runs it and verifies its output.  This is the only gate that proves
# the Windows library actually executes; compile-only checks are not enough.
#
# Required environment:
#   AEL_WIN_PASS   password for the Windows account (never stored in the repo)
# Optional:
#   AEL_WIN_HOST   default 192.168.1.104
#   AEL_WIN_USER   default jyld
#   AEL_WIN_DIR    default C:/Users/jyld/aetheltest
#   AETHELC        default <repo>/build/output/aethelc
#   AEL_EXTRA_ARGS extra compiler arguments (word-split), e.g. "--config tests/config.aecf"
#
# Usage:
#   tests/windows/run_windows_tests.sh Library/Windows/tests/*.ae
#
# For every <test>.ae the runner looks for <test>.expect next to it.  A test
# passes when the process exits 0 and stdout equals the expect file (when one
# exists).  Exit status is non-zero if any test failed.
# -----------------------------------------------------------------------------
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${AETHELC:-$ROOT/build/output/aethelc}"
HOST="${AEL_WIN_HOST:-192.168.1.104}"
USER_NAME="${AEL_WIN_USER:-jyld}"
REMOTE_DIR="${AEL_WIN_DIR:-C:/Users/jyld/aetheltest}"
AEL_EXTRA_ARGS="${AEL_EXTRA_ARGS:-}"

if [ -z "${AEL_WIN_PASS:-}" ]; then
    echo "AEL_WIN_PASS is not set; refusing to contact the Windows host." >&2
    exit 2
fi
if [ ! -x "$AETHELC" ]; then
    echo "no compiler at $AETHELC" >&2
    exit 2
fi

TMP="$(mktemp -d "${TMPDIR:-/tmp}/ael-win-tests.XXXXXX")"
ASKPASS="$TMP/askpass.sh"
cleanup() {
    rm -rf "$TMP"
}
trap cleanup EXIT

umask 077
printf '#!/bin/sh\nprintf %%s "$AEL_WIN_PASS"\n' > "$ASKPASS"
chmod 700 "$ASKPASS"
export AEL_WIN_PASS
export DISPLAY="${DISPLAY:-:0}"
export SSH_ASKPASS="$ASKPASS"
export SSH_ASKPASS_REQUIRE=force

SSH_OPTS=(-T -o StrictHostKeyChecking=no -o ConnectTimeout=10
          -o PreferredAuthentications=password -o PubkeyAuthentication=no)
SCP_OPTS=(-o StrictHostKeyChecking=no -o ConnectTimeout=10
          -o PreferredAuthentications=password -o PubkeyAuthentication=no)

remote() {
    ssh "${SSH_OPTS[@]}" "$USER_NAME@$HOST" "$1"
}

upload() {
    scp "${SCP_OPTS[@]}" "$1" "$USER_NAME@$HOST:$REMOTE_DIR/$(basename "$2")" >/dev/null
}

PASS=0
FAIL=0
ok()  { PASS=$((PASS + 1)); printf 'ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; }

run_one() {
    local src="$1"
    local base out exe expected actual rc
    base="$(basename "$src" .ae)"
    out="$TMP/$base"
    mkdir -p "$out"
    exe="$out/$base.exe"
    # shellcheck disable=SC2086
    if ! "$AETHELC" $AEL_EXTRA_ARGS "$src" --format exe -o "$exe" >"$out/compile.log" 2>&1; then
        bad "$base: compile failed: $(tail -2 "$out/compile.log" | tr '\n' ' ')"
        return
    fi
    if ! upload "$exe" "$base.exe"; then
        bad "$base: upload failed"
        return
    fi
    actual="$TMP/$base/stdout.txt"
    # The remote shell is cmd.exe; send one command line.  stderr is merged so a
    # crash report is visible in the diff.
    remote "C:\\Users\\jyld\\aetheltest\\$base.exe 2>&1" >"$actual"
    rc=$?
    if [ "$rc" -ne 0 ]; then
        bad "$base: remote exit=$rc output=$(tr '\n' ' ' <"$actual" | head -c 200)"
        return
    fi
    expected="${src%.ae}.expect"
    if [ -f "$expected" ]; then
        if diff -u "$expected" "$actual" >"$out/diff.txt"; then
            ok "$base"
        else
            bad "$base: output mismatch"
            sed -n '1,20p' "$out/diff.txt"
        fi
    else
        ok "$base (no .expect; output follows)"
        sed -n '1,40p' "$actual"
    fi
}

if [ "$#" -eq 0 ]; then
    echo "usage: $0 <test.ae> [...]" >&2
    exit 2
fi

for src in "$@"; do
    case "$src" in
        *.ae) run_one "$src" ;;
        *) echo "skip (not .ae): $src" >&2 ;;
    esac
done

echo "RESULT: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
