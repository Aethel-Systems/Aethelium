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
# tests/aecb/run_aecb_tests.sh -- generic .aecb weaver gate.
#
# Compiles a real ELF64/AArch64 static executable from a .ae source plus
# AELibrary/Formats/elf-arm64.aecb (no per-format C in the pipeline), verifies
# the ELF headers, and runs it in an Apple `container` Linux guest when the
# container service is available.  Header verification always runs; the
# execution half is skipped (not failed) when `container` is not running.
#
# Usage: tests/aecb/run_aecb_tests.sh [path-to-aethelc]
# Exit:  0 PASS/SKIP-run, 1 FAIL.
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${1:-$ROOT/build/output/aethelc}"
AELIB="$ROOT/Library"
if [ ! -f "$AELIB/Library.aecf" ]; then
    echo "FAIL: core library not found at $AELIB; run ./setup.sh" >&2
    exit 1
fi
OUT="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-aecb-tests.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

PASS=0
FAIL=0
ok()  { PASS=$((PASS + 1)); printf 'ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; }

[ -x "$AETHELC" ] || { echo "FAIL: no compiler at $AETHELC" >&2; exit 1; }
echo "compiler fingerprint: sha256=$(shasum -a 256 "$AETHELC" | awk '{print $1}')"

cat > "$OUT/hello.ae" <<'AE'
@entry
func app/start() : Int32 {
    print("hello elf")
    return 0
}
AE

if "$AETHELC" "$OUT/hello.ae" --aecb "$AELIB/Formats/elf-arm64.aecb" \
        -o "$OUT/hello" >"$OUT/compile.log" 2>&1; then
    ok "aecb: ELF blueprint compiled without a format emitter"
else
    bad "aecb: compile failed: $(tail -3 "$OUT/compile.log" | tr '\n' ' ')"
fi

READELF="$(command -v llvm-readelf || true)"
[ -n "$READELF" ] || READELF="$(command -v greadelf || true)"
if [ -x "$OUT/hello" ] && file "$OUT/hello" | grep -q 'ELF 64-bit.*ARM aarch64'; then
    if [ -n "$READELF" ]; then
        H="$("$READELF" -h "$OUT/hello" 2>/dev/null)"
        L="$("$READELF" -l "$OUT/hello" 2>/dev/null)"
        if printf '%s' "$H" | grep -q 'Type:.*EXEC' &&
           printf '%s' "$H" | grep -q 'Machine:.*AArch64' &&
           printf '%s' "$H" | grep -q 'Entry point address:.*0x401' &&
           printf '%s' "$L" | grep -q 'LOAD.*R E' &&
           printf '%s' "$L" | grep -q 'LOAD.*RW'; then
            ok "aecb: ELF header/program headers are ET_EXEC/AArch64 with RX+RW PT_LOAD"
        else
            bad "aecb: unexpected ELF headers"
        fi
    else
        ok "aecb: ELF file recognised (no readelf available for field checks)"
    fi
else
    bad "aecb: output is not an ELF64/AArch64 executable"
fi

# 2. Table/Row: fixed stride, row index, table count and assertion.
cat > "$OUT/table.aecb" <<'AECB'
> [Blueprint] : \test/table
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
[Output]: [>:test-table]
> [Image] {
  [Base]: [0x400000]
  [File/Align]: [0x1000]
}
> [Segment/text] {
  [File]: [0x1000]
  [Vaddr]: [0x401000]
  [Zone/act/flow]: [align=0x10]
}
> [Segment/data] {
  [Vaddr]: [0x600000]
  [Zone/constant/truth]: [align=0x10]
}
> [Table/headers] {
  [At]: [0x40]
  [Stride]: [8]
  [Row]: [first] {
    [Field]: [0x00, u32, 0x11]
  }
  [Row]: [second] {
    [Field]: [0x00, u32, row\index]
  }
}
> [Assert] {
  [Expr]: [table/headers\count == 2]
  [Message]: ["table count"]
}
AECB
if "$AETHELC" "$OUT/hello.ae" --aecb "$OUT/table.aecb" -o "$OUT/table.bin" \
        >"$OUT/table.log" 2>&1; then
    if python3 - "$OUT/table.bin" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert struct.unpack_from('<I', b, 0x40)[0] == 0x11
assert struct.unpack_from('<I', b, 0x48)[0] == 1
PY
    then
        ok "aecb: Table/Row fixed stride + row index + table count"
    else
        bad "aecb: table bytes are wrong"
    fi
else
    bad "aecb: table blueprint failed: $(tail -3 "$OUT/table.log" | tr '\n' ' ')"
fi

# 2b. Compiler facts: [Strings]/[Symbols]/[Imports] auto tables.
cat > "$OUT/sym.aecb" <<'AECB'
> [Blueprint] : \test/symbols
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
[Output]: [>:test-symbols]
> [Image] {
  [Base]: [0x400000]
  [File/Align]: [0x1000]
}
> [Segment/text] {
  [File]: [0x1000]
  [Vaddr]: [0x401000]
  [Zone/act/flow]: [align=0x10]
}
> [Segment/data] {
  [Vaddr]: [0x600000]
  [Zone/constant/truth]: [align=0x10]
}
> [Strings] {
  [At]: [0x200]
}
> [Symbols] {
  [At]: [0x100]
  [Stride]: [16]
  [Field]: [0x00, u32, symbol\name/offset]
  [Field]: [0x08, u64, symbol\address]
}
AECB
if "$AETHELC" "$OUT/hello.ae" --aecb "$OUT/sym.aecb" -o "$OUT/sym.bin" \
        >"$OUT/sym.log" 2>&1; then
    if python3 - "$OUT/sym.bin" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert b[0x200:0x20a] == b'app/start\x00'
assert struct.unpack_from('<I', b, 0x100)[0] == 0
assert struct.unpack_from('<Q', b, 0x108)[0] == 0x401000
PY
    then
        ok "aecb: compiler symbol/string table (no AETB)"
    else
        bad "aecb: symbol/string bytes are wrong"
    fi
else
    bad "aecb: symbol blueprint failed: $(tail -3 "$OUT/sym.log" | tr '\\n' ' ')"
fi

# 2c. Repeat + bitfield + SHA-256 seal.
cat > "$OUT/repeat.aecb" <<'AECB'
> [Blueprint] : \test/repeat
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
[Output]: [>:test-repeat]
> [Image] {
  [Base]: [0x400000]
  [File/Align]: [0x1000]
}
> [Segment/text] {
  [File]: [0x1000]
  [Vaddr]: [0x401000]
  [Zone/act/flow]: [align=0x10]
}
> [Segment/data] {
  [Vaddr]: [0x600000]
  [Zone/constant/truth]: [align=0x10]
}
> [Repeat] {
  [At]: [0x300]
  [Count]: [4]
  [Stride]: [4]
  [Field]: [0x00, u32, loop\index]
}
[BitField]: [0x400, 1, 3, 5]
> [Seal] {
  [Kind]: [sha256]
  [At]: [0x500]
  [From]: [0x300]
  [To]: [0x310]
}
AECB
if "$AETHELC" "$OUT/hello.ae" --aecb "$OUT/repeat.aecb" -o "$OUT/repeat.bin" \
        >"$OUT/repeat.log" 2>&1; then
    if python3 - "$OUT/repeat.bin" <<'PY'
import hashlib, struct, sys
b = open(sys.argv[1], 'rb').read()
assert struct.unpack_from('<4I', b, 0x300) == (0, 1, 2, 3)
assert b[0x400] == 0x0A
assert b[0x500:0x520] == hashlib.sha256(b[0x300:0x310]).digest()
PY
    then
        ok "aecb: Repeat loop + bitfield + SHA-256 seal"
    else
        bad "aecb: repeat/bitfield/SHA bytes are wrong"
    fi
else
    bad "aecb: repeat blueprint failed: $(tail -3 "$OUT/repeat.log" | tr '\\n' ' ')"
fi

# 3. Include + Blob: compose the image skeleton, embed a binary payload.
printf '\xDE\xAD\xBE\xEF' > "$OUT/blob.bin"
cat > "$OUT/inc-common.aecb" <<'AECB'
> [Image] {
  [Base]: [0x400000]
  [File/Align]: [0x1000]
}
> [Segment/text] {
  [File]: [0x1000]
  [Vaddr]: [0x401000]
  [Zone/act/flow]: [align=0x10]
}
> [Segment/data] {
  [Vaddr]: [0x600000]
  [Zone/constant/truth]: [align=0x10]
}
AECB
cat > "$OUT/inc-main.aecb" <<AECB
> [Blueprint] : \test/include
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
[Output]: [>:test-include]
[Include]: [$OUT/inc-common.aecb]
[Blob]: [0x80, $OUT/blob.bin]
[Field]: [0x90, u32, 0xCAFEBABE]
AECB
if "$AETHELC" "$OUT/hello.ae" --aecb "$OUT/inc-main.aecb" -o "$OUT/inc.bin" \
        >"$OUT/inc.log" 2>&1; then
    if python3 - "$OUT/inc.bin" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert b[0x80:0x84] == b'\xDE\xAD\xBE\xEF'
assert struct.unpack_from('<I', b, 0x90)[0] == 0xCAFEBABE
PY
    then
        ok "aecb: Include composition + Blob embedding"
    else
        bad "aecb: Include/Blob bytes are wrong"
    fi
else
    bad "aecb: Include/Blob blueprint failed: $(tail -3 "$OUT/inc.log" | tr '\n' ' ')"
fi

# 4. use "artifact": external bytes enter AECB as a named zone, no linker.
printf 'PAYLOAD!' > "$OUT/artifact.bin"
cat > "$OUT/use.ae" <<'AE'
use "artifact.bin"
@entry
func app/start() : Int32 {
    print("use ok")
    return 0
}
AE
cat > "$OUT/use.aecb" <<'AECB'
> [Blueprint] : \test/use
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
[Output]: [>:test-use]
> [Image] {
  [Base]: [0x400000]
  [File/Align]: [0x1000]
}
> [Segment/text] {
  [File]: [0x1000]
  [Vaddr]: [0x401000]
  [Zone/act/flow]: [align=0x10]
}
> [Segment/data] {
  [Vaddr]: [0x600000]
  [Zone/constant/truth]: [align=0x10]
  [Zone/use/artifact]: [align=0x10]
}
AECB
if "$AETHELC" "$OUT/use.ae" --aecb "$OUT/use.aecb" -o "$OUT/use.bin" \
        >"$OUT/use.log" 2>&1; then
    if python3 - "$OUT/use.bin" <<'PY'
import sys
b = open(sys.argv[1], 'rb').read()
assert b.find(b'PAYLOAD!') >= 0
PY
    then
        ok "aecb: use \\"artifact\\" zone"
    else
        bad "aecb: use artifact bytes missing"
    fi
else
    bad "aecb: use blueprint failed: $(tail -3 "$OUT/use.log" | tr '\\n' ' ')"
fi

# 2d. Nested table: inner table placed relative to its parent row.
cat > "$OUT/nested.aecb" <<'AECB'
> [Blueprint] : \test/nested
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
[Output]: [>:test-nested]
> [Image] {
  [Base]: [0x400000]
  [File/Align]: [0x1000]
}
> [Segment/text] {
  [File]: [0x1000]
  [Vaddr]: [0x401000]
  [Zone/act/flow]: [align=0x10]
}
> [Segment/data] {
  [Vaddr]: [0x600000]
  [Zone/constant/truth]: [align=0x10]
}
> [Table/outer] {
  [At]: [0x100]
  [Stride]: [16]
  [Row]: [a] {
    [Field]: [0x00, u32, 0xAA]
    > [Table/inner] {
      [At]: [0x08]
      [Stride]: [4]
      [Row]: [x] {
        [Field]: [0x00, u32, 0xBB]
      }
    }
  }
}
AECB
if "$AETHELC" "$OUT/hello.ae" --aecb "$OUT/nested.aecb" -o "$OUT/nested.bin" \
        >"$OUT/nested.log" 2>&1; then
    if python3 - "$OUT/nested.bin" <<'PY'
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert struct.unpack_from('<I', b, 0x100)[0] == 0xAA
assert struct.unpack_from('<I', b, 0x108)[0] == 0xBB
PY
    then
        ok "aecb: nested table relative to parent row"
    else
        bad "aecb: nested table bytes are wrong"
    fi
else
    bad "aecb: nested blueprint failed: $(tail -3 "$OUT/nested.log" | tr '\\n' ' ')"
fi

# 5. Fail-closed validation: duplicate names and overlapping zones.
cat > "$OUT/dup.aecb" <<'AECB'
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
> [Segment/text] { [File]: [0x1000] [Vaddr]: [0x401000] }
> [Segment/text] { [File]: [0x2000] [Vaddr]: [0x402000] }
AECB
if "$AETHELC" "$OUT/hello.ae" --aecb "$OUT/dup.aecb" -o "$OUT/dup.bin" \
        >"$OUT/dup.log" 2>&1; then
    bad "aecb: duplicate segment accepted"
else
    ok "aecb: duplicate segment refused"
fi
cat > "$OUT/overlap.aecb" <<'AECB'
[Runtime]: [linux]
[Isa]: [arm64]
[Bits]: [64]
> [Segment/text] {
  [File]: [0x1000]
  [Vaddr]: [0x401000]
  [Zone/act/flow]: [file=0x1000, vaddr=0x401000, align=0x10]
  [Zone/constant/truth]: [file=0x1000, vaddr=0x401000, align=0x10]
}
AECB
if "$AETHELC" "$OUT/hello.ae" --aecb "$OUT/overlap.aecb" -o "$OUT/overlap.bin" \
        >"$OUT/overlap.log" 2>&1; then
    bad "aecb: overlapping zones accepted"
else
    ok "aecb: overlapping zones refused"
fi

# Execution: Apple container Linux guest (arm64).  Needs `container system start`.
if [ -x "$OUT/hello" ] && command -v container >/dev/null 2>&1; then
    IMAGE="${AECB_TEST_IMAGE:-ubuntu:latest}"
    if ! container image inspect "$IMAGE" >/dev/null 2>&1; then
        container image pull "$IMAGE" >"$OUT/pull.log" 2>&1 || true
    fi
    if container image inspect "$IMAGE" >/dev/null 2>&1; then
        RUN_OUT="$(container run --rm -v "$OUT:/work" "$IMAGE" /work/hello 2>"$OUT/run.err")"
        RC=$?
        if [ "$RC" -eq 0 ] && printf '%s' "$RUN_OUT" | grep -q 'hello elf'; then
            ok "aecb: ELF runs in Apple container ($IMAGE), stdout='hello elf'"
        else
            bad "aecb: container run rc=$RC stdout='$RUN_OUT' err=$(tail -2 "$OUT/run.err" | tr '\n' ' ')"
        fi
    else
        echo "SKIP: container image '$IMAGE' unavailable (set AECB_TEST_IMAGE or pull it)"
    fi
else
    echo "SKIP: no Apple container CLI on this host"
fi

echo "RESULT: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
