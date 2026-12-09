#!/usr/bin/env bash
# AELibrary portable-core + Darwin IO gate.  Linux/Windows hosts skip the
# execution half (the same sources are still compiled by the AECB gate).
set -u
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${1:-$ROOT/build/output/aethelc}"
AELIB="${AELibraryPATH:-$ROOT/../AELibrary}"
[ -x "$AETHELC" ] || { echo "FAIL: no compiler at $AETHELC" >&2; exit 1; }
[ -f "$AELIB/Library.aecf" ] || { echo "FAIL: AELibrary not found at $AELIB" >&2; exit 1; }
[ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ] || {
    echo "SKIP: AELibrary runtime gate requires Darwin arm64"
    exit 0
}
OUT="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-core-tests.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT
cat > "$OUT/coretest.ae" <<'AE'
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
AELibraryPATH="$AELIB" "$AETHELC" "$OUT/coretest.ae" --format macos --lib Core -o "$OUT/coretest" >"$OUT/compile.log" 2>&1 || {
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
