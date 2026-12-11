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
# tests/dynamic/run_dynamic_tests.sh
#
# Real binary-library contracts:
#   - macOS: an AECB [Dylib] + [Export] + use -> LC_LOAD_DYLIB, runs a custom
#     dylib (not just libSystem)
#   - Windows: an AECB [Dll] + use -> a real PE import directory + IAT call
#   - static: an AECB [Static] + [Export] blob -> appended to ActFlow, call
#     patched, runs on macOS
#   - AECB facts: [Dylib]/[Dll]/[Static]/[Export] and [Strings]
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${1:-$ROOT/build/output/aethelc}"
AELIB="$ROOT/Library"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-dynamic-tests.XXXXXX")"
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

HAVE_CLANG=0
command -v clang >/dev/null 2>&1 && HAVE_CLANG=1
IS_DARWIN=0
[ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ] && IS_DARWIN=1

# 1. macOS custom dylib: [Dylib/foo] supplies the real install path.
if [ "$IS_DARWIN" -eq 1 ] && [ "$HAVE_CLANG" -eq 1 ]; then
    cat > "$OUT/foo.c" <<'C'
int foo_add(int a, int b) { return a + b; }
int foo_mul(int a, int b) { return a * b; }
C
    if clang -dynamiclib -o "$OUT/libaefoo.dylib" "$OUT/foo.c" >"$OUT/dylib-build.log" 2>&1; then
        cat > "$OUT/foo.aecb" <<AECB
> [Blueprint] : \\test/foo
[Dylib/foo]: [$OUT/libaefoo.dylib]
[Export/foo/add]: [foo_add]
[Export/foo/mul]: [foo_mul]
AECB
        cat > "$OUT/foo.config.aecf" <<'AECF'
> [AECB]
[foo]: [>:foo.aecb]
AECF
        cat > "$OUT/foo.ae" <<'AE'
use "foo"

@link(dylib: \foo, symbol: "foo_add")
extern func foo/add(a: Int32, b: Int32) : Int32

@link(dylib: \foo, symbol: "foo_mul")
extern func foo/mul(a: Int32, b: Int32) : Int32

@entry
func app/start() : Int32 {
    if foo/add(2, 3) != 5 { return 1 }
    if foo/mul(2, 3) != 6 { return 2 }
    print("dylib ok")
    return 0
}
AE
        if "$AETHELC" "$OUT/foo.ae" --config "$OUT/foo.config.aecf" \
                --format macos -o "$OUT/foo" >"$OUT/foo.log" 2>&1; then
            ACTUAL="$("$OUT/foo" 2>&1)"; RC=$?
            LINKS="$(otool -L "$OUT/foo" 2>/dev/null || true)"
            if [ "$RC" -eq 0 ] && [ "$ACTUAL" = "dylib ok" ] && \
               printf '%s' "$LINKS" | grep -q 'libaefoo.dylib'; then
                ok "macOS dylib: AECB [Dylib] path becomes LC_LOAD_DYLIB and runs"
            else
                bad "macOS dylib: rc=$RC stdout='$ACTUAL' links='$LINKS'"
            fi
        else
            bad "macOS dylib: compile failed: $(tail -3 "$OUT/foo.log" | tr '\n' ' ')"
        fi
    else
        bad "macOS dylib: clang could not build the test dylib"
    fi
else
    echo "SKIP: macOS dylib runtime test requires Darwin arm64 + clang"
fi

# 2. Windows PE import directory: [Dll/user32] + use.
if command -v python3 >/dev/null 2>&1; then
    cat > "$OUT/user32.aecb" <<'AECB'
> [Blueprint] : \test/user32
[Dll/user32]: [user32.dll]
[Export/user32/messageBox]: [MessageBoxA]
AECB
    cat > "$OUT/win.config.aecf" <<'AECF'
> [AECB]
[user32]: [>:user32.aecb]
AECF
    cat > "$OUT/win.ae" <<'AE'
use "user32"

@link(dll: \user32, symbol: "MessageBoxA")
extern func win/messageBox(h: UInt64, text: ptr<UInt8>, caption: ptr<UInt8>, typ: UInt32) : Int32

@entry
func app/start() : Int32 {
    var text: [6]UInt8
    var caption: [3]UInt8
    text[0] = 72 as UInt8
    text[1] = 101 as UInt8
    text[2] = 108 as UInt8
    text[3] = 108 as UInt8
    text[4] = 111 as UInt8
    text[5] = 0 as UInt8
    caption[0] = 65 as UInt8
    caption[1] = 69 as UInt8
    caption[2] = 0 as UInt8
    return win/messageBox(0, &text[0], &caption[0], 0)
}
AE
    if "$AETHELC" "$OUT/win.ae" --config "$OUT/win.config.aecf" \
            --format exe -o "$OUT/win.exe" >"$OUT/win.log" 2>&1; then
        if python3 - "$OUT/win.exe" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
assert d[pe:pe+4] == b'PE\0\0'
nsec = struct.unpack_from('<H', d, pe+6)[0]
optsz = struct.unpack_from('<H', d, pe+20)[0]
opt = pe + 24
imp_rva, imp_size = struct.unpack_from('<II', d, opt + 120)   # dir 1
iat_rva, iat_size = struct.unpack_from('<II', d, opt + 208)   # dir 12
assert imp_rva and imp_size, 'no import directory'
sec = opt + optsz
secs = []
for i in range(nsec):
    off = sec + i * 40
    vs, va, rs, rp = struct.unpack_from('<IIII', d, off + 8)
    secs.append((va, vs, rp, rs))
def r2o(rva):
    for va, vs, rp, rs in secs:
        if va <= rva < va + max(vs, rs):
            return rp + (rva - va)
    raise AssertionError('rva not mapped')
o = r2o(imp_rva)
desc = d[o:o+20]
ilt, ts, fc, name_rva, first_iat = struct.unpack('<IIIII', desc)
name = d[r2o(name_rva):].split(b'\0')[0].decode()
assert name == 'user32.dll', name
ilt_off = r2o(ilt)
names = []
j = 0
while True:
    v = struct.unpack_from('<Q', d, ilt_off + j * 8)[0]
    if not v: break
    names.append(d[r2o(v & 0x7fffffff) + 2:].split(b'\0')[0].decode())
    j += 1
assert 'MessageBoxA' in names, names
# The call must be FF 15 and target the IAT slot.
text = next(s for s in secs if s[0] == 0x1000)
data = d[text[2]:text[2]+text[3]]
found = False
for i in range(len(data) - 6):
    if data[i] == 0xff and data[i+1] == 0x15:
        disp = struct.unpack_from('<i', data, i + 2)[0]
        target = text[0] + i + 6 + disp
        if iat_rva <= target < iat_rva + iat_size:
            found = True
assert found, 'no FF 15 call into the IAT'
print('pe-import-ok')
PY
        then
            ok "Windows PE: [Dll] + use emits user32.dll!MessageBoxA and an IAT call"
        else
            bad "Windows PE: import directory/IAT check failed"
        fi
    else
        bad "Windows PE: compile failed: $(tail -3 "$OUT/win.log" | tr '\n' ' ')"
    fi
else
    echo "SKIP: Windows PE structure test requires python3"
fi

# 3. Static blob: ELF object appended to ActFlow, macOS run.
if [ "$IS_DARWIN" -eq 1 ] && [ "$HAVE_CLANG" -eq 1 ]; then
    cat > "$OUT/add.c" <<'C'
int add(int a, int b) { return a + b; }
C
    if clang -target aarch64-unknown-linux-gnu -fno-asynchronous-unwind-tables \
            -fno-unwind-tables -c -o "$OUT/add.o" "$OUT/add.c" >"$OUT/static-build.log" 2>&1; then
        cat > "$OUT/blob.aecb" <<AECB
> [Blueprint] : \\test/blob
[Static/blob]: [$OUT/add.o]
[Export/blob/add]: [add]
AECB
        cat > "$OUT/blob.config.aecf" <<'AECF'
> [AECB]
[blob]: [>:blob.aecb]
AECF
        cat > "$OUT/blob.ae" <<'AE'
use "blob"

@link(static: \blob, symbol: "add")
extern func blob/add(a: Int32, b: Int32) : Int32

@entry
func app/start() : Int32 {
    if blob/add(2, 3) != 5 { return 1 }
    print("static ok")
    return 0
}
AE
        if "$AETHELC" "$OUT/blob.ae" --config "$OUT/blob.config.aecf" \
                --format macos -o "$OUT/blob" >"$OUT/blob.log" 2>&1; then
            ACTUAL="$("$OUT/blob" 2>&1)"; RC=$?
            if [ "$RC" -eq 0 ] && [ "$ACTUAL" = "static ok" ]; then
                ok "static blob: [Static] + auto symbol offset, BL patched, runs"
            else
                bad "static blob: rc=$RC stdout='$ACTUAL'"
            fi
        else
            bad "static blob: compile failed: $(tail -3 "$OUT/blob.log" | tr '\n' ' ')"
        fi
    else
        bad "static blob: clang could not build the test object"
    fi
else
    echo "SKIP: static blob runtime test requires Darwin arm64 + clang"
fi

# 4. AECB facts: [Dylib]/[Dll]/[Static]/[Export]/[Strings] are data.
cat > "$OUT/facts.lib.aecb" <<'AECB'
> [Blueprint] : \test/facts
[Dylib/system]: [/usr/lib/libSystem.B.dylib]
[Dll/user32]: [user32.dll]
[Static/blob]: [/tmp/aethelium-facts-blob.o]
[Export/system/write]: [write]
[Export/user32/messageBox]: [MessageBoxA]
[Export/blob/add]: [add]
[StaticOffset/blob/add]: [0x40]
[Field]: [0xC0, u64, libraries\count]
[Field]: [0xC8, u64, exports\count]
[Field]: [0xD0, u64, library\system\kind]
[Field]: [0xD8, u64, export\blob/add\offset]
AECB
cat "$AELIB/Formats/elf-arm64.aecb" >> "$OUT/facts.lib.aecb"
cat >> "$OUT/facts.lib.aecb" <<'AECB'
> [Strings] {
    [At]: [0x3000]
    [Align]: [0x10]
}
AECB
cat > "$OUT/facts.ae" <<'AE'
@entry
func app/start() : Int32 { return 0 }
AE
if "$AETHELC" "$OUT/facts.ae" --aecb "$OUT/facts.lib.aecb" -o "$OUT/facts.elf" \
        >"$OUT/facts.log" 2>&1; then
    if python3 - "$OUT/facts.elf" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
libs, exports = struct.unpack_from('<QQ', d, 0xC0)
kind, off = struct.unpack_from('<QQ', d, 0xD0)
assert (libs, exports, kind, off) == (3, 3, 1, 0x40), (libs, exports, kind, off)
assert b'/usr/lib/libSystem.B.dylib' in d
assert b'user32.dll' in d
assert b'MessageBoxA' in d
print('facts-ok')
PY
    then
        ok "AECB facts: libraries/exports/kind/offset and [Strings] are visible"
    else
        bad "AECB facts: field values or strings are wrong"
    fi
else
    bad "AECB facts: compile failed: $(tail -3 "$OUT/facts.log" | tr '\n' ' ')"
fi

echo "RESULT: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
