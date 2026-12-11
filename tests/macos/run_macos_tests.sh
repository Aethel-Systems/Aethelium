#!/usr/bin/env bash
# Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <https://www.gnu.org/licenses/>.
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

# 6. Type-directed semantics at RUNTIME (signed ÷/%/comparisons, compound
# assignment, Float64/Float32 arithmetic and float printing).
#
# Each check returns a distinct status so a failure names the first broken rule:
#   1 signed ÷ (trunc toward zero)     2 signed %        3 signed <
#   4-6 compound assignment on a local 7 Float64 +=      8 compound on an element
#   9 compound on a signed struct field 10 float argument + return
#  11 Float32 compound + promotion
cat > "$OUT/semantics.ae" <<'AE'
struct FpT {
    x: Int64
    y: Double
}

var g/t: FpT

func half(v: Double) : Double {
    return v ÷ 2.0
}

@entry
func app/start() : Int32 {
    var a: Int64 = -7
    var b: Int64 = 2
    if a ÷ b != -3 { return 1 }
    if a % b != -1 { return 2 }
    if !(a < b) { return 3 }
    var x: UInt64 = 100
    x += 3
    if x != 103 { return 4 }
    x *= 2
    if x != 206 { return 5 }
    x -= 6
    x ÷= 4
    if x != 50 { return 6 }
    var f: Double = 1.5
    f += 2.25
    if f != 3.75 { return 7 }
    var arr: [4]UInt64
    arr[2] = 5
    arr[2] += 7
    if arr[2] != 12 { return 8 }
    g/t\x = -5
    g/t\x += 2
    if g/t\x != -3 { return 9 }
    if half(3.5) != 1.75 { return 10 }
    var ff: Float = 1.5
    ff += 0.25
    if ff != 1.75 { return 11 }
    print(f)
    print(a % b)
    print(x)
    print(ff)
    return 0
}
AE
if "$AETHELC" "$OUT/semantics.ae" --format macos -o "$OUT/semantics" >"$OUT/semantics.log" 2>&1; then
    ACTUAL="$("$OUT/semantics")"
    RC=$?
    WANT="$(printf '3.75\n-1\n50\n1.75')"
    if [ "$RC" -ne 0 ]; then
        bad "semantics: exit $RC (first failing rule, see the case list in the script)"
    elif [ "$ACTUAL" != "$WANT" ]; then
        bad "semantics: stdout '$ACTUAL' (expected '$WANT')"
    else
        ok "semantics: signed ÷/%/<, compound assignment (local/field/element), Float64/Float32 and float print"
    fi
else
    bad "semantics: compile failed: $(tail -3 "$OUT/semantics.log" | tr '\n' ' ')"
fi

# 7. AE-style iterator loops at RUNTIME: inclusive/exclusive ranges, signed
# ranges, break/continue (continue runs the increment), shadowing, nested
# same-name loops, and once-only bound evaluation.
cat > "$OUT/forloop.ae" <<'AE'
@entry
func app/start() : Int32 {
    var s: UInt64 = 0
    for i in 0..5 {
        s = s + i
    }
    for j in 0..<5 {
        s = s + j
    }
    if s != 25 { return 1 }
    var c: UInt64 = 0
    for k in 1..10 {
        if k == 3 { continue }
        if k == 6 { break }
        c = c + 1
    }
    if c != 4 { return 2 }
    var si: Int64 = 0
    for d in -3..2 {
        si = si + d
    }
    if si != -3 { return 3 }
    var n: UInt64 = 7
    for n in 0..2 {
    }
    if n != 7 { return 4 }
    var acc: UInt64 = 0
    for i in 0..3 {
        for i in 0..2 {
            acc = acc + 1
        }
    }
    if acc != 12 { return 5 }
    var m: UInt64 = 3
    for b in 0..m {
        m = m - 1
    }
    if m != -1 { return 6 }
    print(s)
    print(c)
    print(si)
    print(acc)
    return 0
}
AE
if "$AETHELC" "$OUT/forloop.ae" --format macos -o "$OUT/forloop" >"$OUT/forloop.log" 2>&1; then
    ACTUAL="$("$OUT/forloop")"
    RC=$?
    WANT="$(printf '25\n4\n-3\n12')"
    if [ "$RC" -ne 0 ]; then
        bad "forloop: exit $RC (first failing rule, see the case list in the script)"
    elif [ "$ACTUAL" != "$WANT" ]; then
        bad "forloop: stdout '$ACTUAL' (expected '$WANT')"
    else
        ok "forloop: inclusive/exclusive/signed ranges, break/continue, shadowing, nested loops, once-only bounds"
    fi
else
    bad "forloop: compile failed: $(tail -3 "$OUT/forloop.log" | tr '\n' ' ')"
fi

# 8. `match` / `case ... =>` / `default =>` at RUNTIME: numeric multi-patterns,
# enum ordinals (including an explicit `= 7`), `break` exiting only the match,
# the subject evaluated exactly once, no-default fallthrough, and float equality.
cat > "$OUT/match.ae" <<'AE'
enum Color {
    case Red
    case Green
    case Blue = 7
    case Alpha
}

@entry
func app/start() : Int32 {
    var x: UInt64 = 2
    match x {
        case 0 => { x = 1 }
        case 1, 2 => { x = 30 }
        default => { x = 50 }
    }
    if x != 30 { return 1 }
    var st: UInt64 = \Alpha
    match st {
        case \Red => { st = 1 }
        case \Green => { st = 2 }
        case \Blue => { st = 3 }
        case \Alpha => { st = 4 }
        default => { st = 5 }
    }
    if st != 4 { return 2 }
    var y: UInt64 = 0
    for i in 0..4 {
        match i {
            case 1 => { break }
            default => { y = y + 1 }
        }
    }
    if y != 4 { return 3 }
    var calls: UInt64 = 0
    match bump(4) {
        case 4 => { calls = 1 }
        case 5 => { calls = 2 }
        default => { calls = 3 }
    }
    if calls != 2 { return 4 }
    match 9 {
        case 1 => { y = 0 }
    }
    var f: Double = 2.5
    match f {
        case 2.5 => { y = y + 10 }
        default => { y = 0 }
    }
    if y != 14 { return 5 }
    print(x)
    print(st)
    print(y)
    print(calls)
    return 0
}

func bump(n: UInt64) : UInt64 {
    return n + 1
}
AE
if "$AETHELC" "$OUT/match.ae" --format macos -o "$OUT/match" >"$OUT/match.log" 2>&1; then
    ACTUAL="$("$OUT/match")"
    RC=$?
    WANT="$(printf '30\n4\n14\n2')"
    if [ "$RC" -ne 0 ]; then
        bad "match: exit $RC (first failing rule, see the case list in the script)"
    elif [ "$ACTUAL" != "$WANT" ]; then
        bad "match: stdout '$ACTUAL' (expected '$WANT')"
    else
        ok "match: numeric/enum/float arms, multi-patterns, break scope, once-only subject, default fallthrough"
    fi
else
    bad "match: compile failed: $(tail -3 "$OUT/match.log" | tr '\n' ' ')"
fi

echo "RESULT: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
