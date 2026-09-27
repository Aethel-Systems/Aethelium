#!/usr/bin/env bash
# =============================================================================
# toolchainFingerprint.sh -- reproducible fingerprint of the compiler sources.
#
# WHY THIS EXISTS
# ---------------
# `docs/BUILD.md` (AethelOS side) recorded a "source fingerprint" value for the
# compiler and required every "the compiler is fixed" claim to quote it -- but the
# aggregation method was never pinned down, so the recorded value could not be
# reproduced from the tree. A fingerprint you cannot recompute is not evidence.
#
# This script pins the method so the number means something:
#
#   1. file set : every `.c`/`.h`/`.asm` under `core/toolsC`, found with `find`
#                 (so it is stable across shells), then sorted by path;
#   2. per file : SHA-256 of its bytes;
#   3. aggregate: SHA-256 over the text `"<hex>  <path>\n"` for each file in that
#                 order (the same shape `shasum -a 256` prints), so both the
#                 contents AND the file names are covered.
#
# The compiler BINARY is deliberately not fingerprinted: it carries a random
# Mach-O LC_UUID and is not byte-reproducible, so it must never be used as a
# regression criterion (HANDOVER 7.3, docs/BUILD.md 1.3). Quote this source
# fingerprint plus the behavioural tests instead.
#
# Usage: tests/toolchainFingerprint.sh [repo-root]
# Exit:  0 = printed, 1 = repository layout not found.
# =============================================================================
set -u

ROOT="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
cd "$ROOT" || exit 1

[ -d core/toolsC ] || { echo "toolchainFingerprint: ERROR: no core/toolsC under $ROOT" >&2; exit 1; }

LIST="$(mktemp)"
trap 'rm -f "$LIST"' EXIT

find core/toolsC -type f \( -name '*.c' -o -name '*.h' -o -name '*.asm' \) | LC_ALL=C sort > "$LIST"

COUNT="$(wc -l < "$LIST" | tr -d ' ')"
AGG="$(while IFS= read -r f; do
          printf '%s  %s\n' "$(shasum -a 256 "$f" | awk '{print $1}')" "$f"
        done < "$LIST" | shasum -a 256 | awk '{print $1}')"

echo "toolchainFingerprint: files=$COUNT"
echo "toolchainFingerprint: method=sort(paths) -> sha256(sha256(bytes) + 2 spaces + path + LF)"
echo "toolchainFingerprint: source=$AGG"
