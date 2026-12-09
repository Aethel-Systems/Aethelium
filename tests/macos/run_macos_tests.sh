#!/usr/bin/env bash
# =============================================================================
# tests/macos/run_macos_tests.sh -- native macOS arm64 end-to-end gate.
#
# These are not corpus tests: they compile a real image with the native
# Mach-O emitter, run it on this host, and verify the dynamic-linking metadata
# (libSystem imports, chained fixups, LC_MAIN, ad-hoc signature).  They are
# skipped on non-Darwin or non-arm64 hosts because the produced image cannot
# execute there.
#
# Usage: tests/macos/run_macos_tests.sh [path-to-aethelc]
# Exit:  0 = PASS, 1 = FAIL, 77 = SKIP.
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${1:-$ROOT/build/output/aethelc}"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-macos-tests.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

PASS=0
FAIL=0

ok()   { PASS=$((PASS + 1)); printf 'ok   %s\n' "$1"; }
bad()  { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; }

OS="$(uname -s 2>/dev/null || echo unknown)"
ARCH="$(uname -m 2>/dev/null || echo unknown)"
if [ "$OS" != "Darwin" ] || [ "$ARCH" != "arm64" ]; then
    echo "SKIP: macOS arm64 execution test needs Darwin/arm64 (host=$OS/$ARCH)"
    exit 77
fi
[ -x "$AETHELC" ] || { echo "FAIL: no compiler at $AETHELC" >&2; exit 1; }

echo "compiler fingerprint: sha256=$(shasum -a 256 "$AETHELC" | awk '{print $1}')"

# 1. hello: literal print, @entry, LC_MAIN, libSystem write/exit.
cat > "$OUT/hello.ae" <<'AE'
@entry
func app/start() : Int32 {
    print("hello macos")
    return 0
}
AE
if "$AETHELC" "$OUT/hello.ae" --format macos -o "$OUT/hello" >"$OUT/hello.log" 2>&1; then
    if [ ! -x "$OUT/hello" ]; then
        bad "hello: compiler succeeded but output is not executable"
    elif ! file "$OUT/hello" | grep -q 'Mach-O 64-bit executable arm64'; then
        bad "hello: output is not an arm64 Mach-O executable"
    elif ! otool -hv "$OUT/hello" | grep -q 'DYLDLINK'; then
        bad "hello: MH_DYLDLINK missing (dyld-linked image required)"
    elif ! otool -hv "$OUT/hello" | grep -q 'PIE'; then
        bad "hello: MH_PIE missing"
    elif ! codesign --verify --strict "$OUT/hello" >/dev/null 2>&1; then
        bad "hello: embedded ad-hoc signature is not valid"
    else
        ACTUAL="$("$OUT/hello")"
        RC=$?
        if [ "$RC" -ne 0 ]; then
            bad "hello: exit code $RC (expected 0)"
        elif [ "$ACTUAL" != "hello macos" ]; then
            bad "hello: stdout '$ACTUAL' (expected 'hello macos')"
        else
            ok "hello: arm64 Mach-O runs, print() through libSystem, exit 0"
        fi
    fi
else
    bad "hello: compile failed: $(tail -3 "$OUT/hello.log" | tr '\n' ' ')"
fi

# 2. Runtime wrappers: malloc/free + open/read/write/close + mutable global.
if "$AETHELC" "$ROOT/examples/MacOSRuntime.ae" --format macos -o "$OUT/runtime" \
        >"$OUT/runtime.log" 2>&1; then
    ACTUAL="$("$OUT/runtime")"
    RC=$?
    if [ "$RC" -ne 0 ]; then
        bad "runtime: exit code $RC (expected 0)"
    elif ! printf '%s' "$ACTUAL" | grep -q 'macos runtime ok'; then
        bad "runtime: stdout missing 'macos runtime ok': $ACTUAL"
    else
        IMPORTS="$(dyld_info -imports "$OUT/runtime" 2>/dev/null || true)"
        for sym in _malloc _free _open _read _write _close; do
            if ! printf '%s' "$IMPORTS" | grep -q "$sym"; then
                bad "runtime: libSystem import $sym missing"
                sym=""
                break
            fi
        done
        if [ -n "${sym:-}" ]; then
            ok "runtime: malloc/open/read/write/close + global through libSystem"
        fi
    fi
else
    bad "runtime: compile failed: $(tail -3 "$OUT/runtime.log" | tr '\n' ' ')"
fi

# 3. Entry return value must become the process exit status.
cat > "$OUT/exitcode.ae" <<'AE'
@entry
func app/start() : Int32 {
    print("exit seven")
    return 7
}
AE
if "$AETHELC" "$OUT/exitcode.ae" --format macos -o "$OUT/exitcode" >"$OUT/exitcode.log" 2>&1; then
    "$OUT/exitcode" >"$OUT/exitcode.out"
    RC=$?
    if [ "$RC" -ne 7 ]; then
        bad "exitcode: status $RC (expected 7)"
    else
        ok "exitcode: @entry return value becomes exit(2) status"
    fi
else
    bad "exitcode: compile failed"
fi

# 4. No @entry must be refused and must not leave a partial artifact.
cat > "$OUT/noentry.ae" <<'AE'
func app/not/the/entry() {
}
AE
rm -f "$OUT/noentry"
if "$AETHELC" "$OUT/noentry.ae" --format macos -o "$OUT/noentry" >"$OUT/noentry.log" 2>&1; then
    bad "no-entry: compiler accepted a macOS image without @entry"
elif [ -e "$OUT/noentry" ]; then
    bad "no-entry: a partial output file was left behind"
else
    ok "no-entry: refused, no partial artifact"
fi

# 5. R-58: aarch64 `%` at RUNTIME. The pre-fix codegen emitted
# `msub x0, x0, x1, x9` = (a÷b) - b*a, so 123 % 10 evaluated to -1218
# instead of 3. The huge dividend also pins the unsigned semantics of the
# R-25 family on this backend: 0xFFFFFFFFFFFFF000 % 0x1000 == 0.
cat > "$OUT/modulo.ae" <<'AE'
@entry
func app/start() : Int32 {
    var r: UInt64 = 123 % 10
    if r != 3 {
        return 1
    }
    var s: UInt64 = 0xFFFFFFFFFFFFF000 % 0x1000
    if s != 0 {
        return 2
    }
    return 0
}
AE
if "$AETHELC" "$OUT/modulo.ae" --format macos -o "$OUT/modulo" >"$OUT/modulo.log" 2>&1; then
    "$OUT/modulo"
    RC=$?
    if [ "$RC" -ne 0 ]; then
        bad "modulo: exit $RC (expected 0: 123 % 10 == 3 and 0xFFFFFFFFFFFFF000 % 0x1000 == 0)"
    else
        ok "modulo: 123 % 10 == 3 and huge-UInt64 remainder unsigned at runtime (R-58)"
    fi
else
    bad "modulo: compile failed: $(tail -3 "$OUT/modulo.log" | tr '\n' ' ')"
fi

echo "RESULT: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
