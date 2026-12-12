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
# AELibrary portable-core + Darwin IO gate.  Linux/Windows hosts skip the
# execution half (the same sources are still compiled by the AECB gate).
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${1:-$ROOT/build/output/aethelc}"
AELIB="$ROOT/Library"
[ -x "$AETHELC" ] || { echo "FAIL: no compiler at $AETHELC" >&2; exit 1; }
[ -f "$AELIB/Library.aecf" ] || { echo "FAIL: core library not found at $AELIB; run ./setup.sh" >&2; exit 1; }
[ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ] || {
    echo "SKIP: AELibrary runtime gate requires Darwin arm64"
    exit 0
}
OUT="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-core-tests.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT
cat > "$OUT/coretest.ae" <<'AE'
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
    if Str/Len(&dst[0]) != 2 {
        return 1
    }
    if Err/IsError(Err/Ok) {
        return 5
    }
    var ring: Core/Ring
    var storage: [4]UInt8
    Ring/Init(&ring, &storage[0], 4)
    if !Ring/Push(&ring, 65 as UInt8) {
        return 2
    }
    var out: [1]UInt8
    if !Ring/Pop(&ring, &out[0]) {
        return 3
    }
    print("core ok")
    return 0
}
AE
"$AETHELC" "$OUT/coretest.ae" --format macos -o "$OUT/coretest" >"$OUT/compile.log" 2>&1 || {
    echo "FAIL: core compile: $(tail -3 "$OUT/compile.log" | tr '\n' ' ')"; exit 1;
}
OUTPUT="$("$OUT/coretest" 2>&1)"; RC=$?
if [ "$RC" -eq 0 ] && printf '%s' "$OUTPUT" | grep -q 'core ok'; then
    echo "ok   AELibrary: portable Memory/String/Ring + Darwin runtime"
else
    echo "FAIL: core run rc=$RC stdout='$OUTPUT'"
    exit 1
fi

# Regression: an array/pointer field reached through a struct pointer must be
# indexed from the field's value (`b\data[i]` == b->data[i]), never from the
# struct base.  This used to read the first byte of the pointer itself.
cat > "$OUT/ptrfield.ae" <<'AE'
struct PtrFieldBox {
    data: ptr<UInt8>
}

@packed
struct PtrFieldWide {
    pad: UInt8
    text: ptr<UInt16>
}

func PtrField/pick(box: ptr<PtrFieldBox>) : UInt8 {
    return box\data[2]
}

func PtrField/pick/wide(box: ptr<PtrFieldWide>) : UInt16 {
    return box\text[1]
}

@entry
func app/start() : Int32 {
    var box: PtrFieldBox
    box\data = cast<ptr<UInt8>>("abcdef")
    if PtrField/pick(&box) != 99 {
        return 1
    }
    var units: [4]UInt16
    units[0] = 65
    units[1] = 66
    units[2] = 67
    units[3] = 0
    var wide: PtrFieldWide
    wide\pad = 0
    wide\text = &units[0]
    if PtrField/pick/wide(&wide) != 66 {
        return 2
    }
    print("ptrfield ok")
    return 0
}
AE
"$AETHELC" "$OUT/ptrfield.ae" --format macos -o "$OUT/ptrfield" >"$OUT/ptrfield.log" 2>&1 || {
    echo "FAIL: ptrfield compile: $(tail -3 "$OUT/ptrfield.log" | tr '\n' ' ')"; exit 1;
}
PF_OUTPUT="$("$OUT/ptrfield" 2>&1)"; PF_RC=$?
if [ "$PF_RC" -eq 0 ] && printf '%s' "$PF_OUTPUT" | grep -q 'ptrfield ok'; then
    echo "ok   compiler: pointer-typed struct field is indexed from its value"
    echo "RESULT: PASS"
else
    echo "FAIL: ptrfield run rc=$PF_RC stdout='$PF_OUTPUT'"
    exit 1
fi
