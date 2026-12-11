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
    echo "RESULT: PASS"
else
    echo "FAIL: core run rc=$RC stdout='$OUTPUT'"
    exit 1
fi
