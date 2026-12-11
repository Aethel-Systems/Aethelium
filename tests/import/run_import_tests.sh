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
# tests/import/run_import_tests.sh
#
# Project imports are part of the compilation unit:
#   import CORE\<module>          installed core library (Library.aecf [Module])
#   import <alias>[/module]       [External] package declared in config.aecf
#
# No relative imports and no AELibraryPATH for the core library.
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${1:-$ROOT/build/output/aethelc}"
AELIB="$ROOT/Library"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-import-tests.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

PASS=0
FAIL=0
ok()  { PASS=$((PASS + 1)); printf 'ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; }

[ -x "$AETHELC" ] || { echo "FAIL: no compiler at $AETHELC" >&2; exit 1; }
[ -f "$AELIB/Library.aecf" ] || {
    echo "FAIL: core library missing at $AELIB. Run ./setup.sh first." >&2
    exit 1
}
[ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ] || {
    echo "SKIP: import runtime gate requires Darwin arm64"
    exit 0
}

# 1. CORE modules are resolved through Library.aecf [Module] and compiled.
cat > "$OUT/core.ae" <<'AE'
import CORE\Error
import CORE\Memory
import CORE\String
import CORE\Collections\Ring

@entry
func app/start() : Int32 {
    var src: [8]UInt8
    var dst: [8]UInt8
    src[0] = 79 as UInt8
    src[1] = 75 as UInt8
    src[2] = 0 as UInt8
    Mem/Copy(&dst[0], &src[0], 3)
    if Str/Len(&dst[0]) != 2 { return 1 }
    if Err/IsError(Err/Ok) { return 2 }
    var ring: Core/Ring
    var storage: [4]UInt8
    Ring/Init(&ring, &storage[0], 4)
    if !Ring/Push(&ring, 65 as UInt8) { return 3 }
    var out: [1]UInt8
    if !Ring/Pop(&ring, &out[0]) { return 4 }
    print("core import ok")
    return 0
}
AE
if "$AETHELC" "$OUT/core.ae" --format macos -o "$OUT/core" >"$OUT/core.log" 2>&1; then
    ACTUAL="$("$OUT/core" 2>&1)"; RC=$?
    if [ "$RC" -eq 0 ] && [ "$ACTUAL" = "core import ok" ]; then
        ok "CORE imports: portable Error/Memory/String/Ring compiled and ran"
    else
        bad "CORE imports: rc=$RC stdout='$ACTUAL'"
    fi
else
    bad "CORE imports: compile failed: $(tail -3 "$OUT/core.log" | tr '\n' ' ')"
fi

# 2. External package: config.aecf [External] -> Package.aecf [Module].
mkdir -p "$OUT/project/vendor/pkglib/src"
cat > "$OUT/project/vendor/pkglib/Package.aecf" <<'AECF'
> [Package]
[Name]: [pkglib]
[Version]: [1.0]

> [Module]
[pkglib]: [src/pkglib.ae]
[pkglib\Math]: [src/math.ae]
AECF
cat > "$OUT/project/vendor/pkglib/src/pkglib.ae" <<'AE'
func Pkg/Value() : UInt64 {
    return 40
}
AE
cat > "$OUT/project/vendor/pkglib/src/math.ae" <<'AE'
func Pkg/Add(a: UInt64, b: UInt64) : UInt64 {
    return a + b
}
AE
cat > "$OUT/project/config.aecf" <<'AECF'
> [External]
[pkglib]: [>:vendor-pkglib]
AECF
cat > "$OUT/project/main.ae" <<'AE'
import pkglib
import pkglib\Math

@entry
func app/start() : Int32 {
    if Pkg/Value() != 40 { return 1 }
    if Pkg/Add(2, 3) != 5 { return 2 }
    print("external import ok")
    return 0
}
AE
if "$AETHELC" "$OUT/project/main.ae" --format macos -o "$OUT/project/main" >"$OUT/ext.log" 2>&1; then
    ACTUAL="$("$OUT/project/main" 2>&1)"; RC=$?
    if [ "$RC" -eq 0 ] && [ "$ACTUAL" = "external import ok" ]; then
        ok "External package: relative directory + Package.aecf [Module] imports"
    else
        bad "External package: rc=$RC stdout='$ACTUAL'"
    fi
else
    bad "External package: compile failed: $(tail -3 "$OUT/ext.log" | tr '\n' ' ')"
fi

# 3. Import cycles are a worklist, not a hang: A -> B -> A compiles once.
mkdir -p "$OUT/cycle/cyc"
cat > "$OUT/cycle/cyc/Package.aecf" <<'AECF'
> [Package]
[Name]: [cyc]
> [Module]
[cyc]: [entry.ae]
[cyc\A]: [A.ae]
[cyc\B]: [B.ae]
AECF
cat > "$OUT/cycle/cyc/A.ae" <<'AE'
import cyc\B
func Cyc/A() : UInt64 { return Cyc/B() + 1 }
AE
cat > "$OUT/cycle/cyc/B.ae" <<'AE'
import cyc\A
func Cyc/B() : UInt64 { return 41 }
AE
cat > "$OUT/cycle/cyc/entry.ae" <<'AE'
import cyc\A
@entry
func app/start() : Int32 {
    if Cyc/A() != 42 { return 1 }
    print("cycle ok")
    return 0
}
AE
cat > "$OUT/cycle/config.aecf" <<'AECF'
> [External]
[cyc]: [>:cyc]
AECF
if "$AETHELC" "$OUT/cycle/cyc/entry.ae" --config "$OUT/cycle/config.aecf" \
        --format macos -o "$OUT/cycle/entry" >"$OUT/cycle.log" 2>&1; then
    ACTUAL="$("$OUT/cycle/entry" 2>&1)"; RC=$?
    if [ "$RC" -eq 0 ] && [ "$ACTUAL" = "cycle ok" ]; then
        ok "Import cycle: A -> B -> A terminates and compiles once"
    else
        bad "Import cycle: rc=$RC stdout='$ACTUAL'"
    fi
else
    bad "Import cycle: compile failed: $(tail -3 "$OUT/cycle.log" | tr '\n' ' ')"
fi

# 4. A bare relative import is gone, not a warning.
cat > "$OUT/legacy.ae" <<'AE'
import localmod
@entry
func app/start() : Int32 { return 0 }
AE
cat > "$OUT/localmod.ae" <<'AE'
func Local/Value() : UInt64 { return 1 }
AE
if "$AETHELC" "$OUT/legacy.ae" --format macos -o "$OUT/legacy" >"$OUT/legacy.log" 2>&1; then
    bad "legacy relative import: unexpectedly compiled"
else
    if grep -q "unresolved import 'localmod'" "$OUT/legacy.log"; then
        ok "legacy relative import: rejected with an actionable error"
    else
        bad "legacy relative import: wrong diagnostic: $(tail -2 "$OUT/legacy.log" | tr '\n' ' ')"
    fi
fi

# 5. Unknown CORE modules fail closed.
cat > "$OUT/missing.ae" <<'AE'
import CORE\NoSuchModule
@entry
func app/start() : Int32 { return 0 }
AE
if "$AETHELC" "$OUT/missing.ae" --format macos -o "$OUT/missing" >"$OUT/missing.log" 2>&1; then
    bad "missing CORE module: unexpectedly compiled"
else
    if grep -q "not declared in Library.aecf" "$OUT/missing.log"; then
        ok "missing CORE module: rejected by the Library.aecf manifest"
    else
        bad "missing CORE module: wrong diagnostic: $(tail -2 "$OUT/missing.log" | tr '\n' ' ')"
    fi
fi

# 6. --lib remains as a deprecated compatibility path.
cat > "$OUT/legacy-lib.ae" <<'AE'
@entry
func app/start() : Int32 {
    var s: [2]UInt8
    s[0] = 65 as UInt8
    s[1] = 0 as UInt8
    if Str/Len(&s[0]) != 1 { return 1 }
    print("lib ok")
    return 0
}
AE
if AELibraryPATH="$AELIB" "$AETHELC" "$OUT/legacy-lib.ae" --format macos --lib Core \
        -o "$OUT/legacy-lib" >"$OUT/lib.log" 2>&1; then
    ACTUAL="$("$OUT/legacy-lib" 2>&1)"; RC=$?
    if [ "$RC" -eq 0 ] && [ "$ACTUAL" = "lib ok" ] && grep -q "deprecated" "$OUT/lib.log"; then
        ok "--lib: still works, prints a deprecation warning"
    else
        bad "--lib: rc=$RC stdout='$ACTUAL'"
    fi
else
    bad "--lib: compile failed: $(tail -3 "$OUT/lib.log" | tr '\n' ' ')"
fi

echo "RESULT: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
