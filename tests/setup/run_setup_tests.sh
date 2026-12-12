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
# tests/setup/run_setup_tests.sh
#
# The portable scripts must be self-contained, English-only, and must refuse
# to pretend a missing Library/binary was installed.
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
AETHELC="${1:-$ROOT/build/output/aethelc}"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-setup-tests.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT

# setup.sh persists its PATH block in the login-shell profile.  Point HOME (and
# ZDOTDIR) at the throwaway tree so the test never edits the developer's real
# profile, and so a read-only home cannot masquerade as a setup failure.
export HOME="$OUT/home"
export ZDOTDIR="$HOME"
mkdir -p "$HOME"

PASS=0
FAIL=0
ok()  { PASS=$((PASS + 1)); printf 'ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL %s\n' "$1"; }

[ -x "$ROOT/setup.sh" ] || { echo "FAIL: setup.sh is not executable" >&2; exit 1; }
[ -f "$ROOT/setup.bat" ] || { echo "FAIL: setup.bat is missing" >&2; exit 1; }
bash -n "$ROOT/setup.sh" || { bad "setup.sh: bash syntax"; }
ok "setup.sh: bash syntax"

if LC_ALL=C grep -q '[^ -~	]' "$ROOT/setup.sh"; then
    bad "setup.sh: non-ASCII content (English-only requirement)"
else
    ok "setup.sh: English-only ASCII"
fi
if LC_ALL=C grep -q '[^ -~	]' "$ROOT/setup.bat"; then
    bad "setup.bat: non-ASCII content (English-only requirement)"
else
    ok "setup.bat: English-only ASCII"
fi

# Offline failure when the core library is missing.
mkdir -p "$OUT/missing"
cp "$ROOT/setup.sh" "$OUT/missing/setup.sh"
chmod +x "$OUT/missing/setup.sh"
if "$OUT/missing/setup.sh" --offline >"$OUT/missing.log" 2>&1; then
    bad "setup.sh: --offline succeeded with no Library"
else
    if grep -q "Library is missing" "$OUT/missing.log"; then
        ok "setup.sh: --offline fails closed when Library is missing"
    else
        bad "setup.sh: wrong offline diagnostic"
    fi
fi

# Offline success when Library and a compiler binary already exist.
mkdir -p "$OUT/ready/build/output"
cp "$ROOT/setup.sh" "$OUT/ready/setup.sh"
chmod +x "$OUT/ready/setup.sh"
ln -s "$ROOT/Library" "$OUT/ready/Library"
cp "$AETHELC" "$OUT/ready/build/output/aethelc"
chmod +x "$OUT/ready/build/output/aethelc"
if "$OUT/ready/setup.sh" --offline >"$OUT/ready.log" 2>&1; then
    if grep -q "Aethelium is ready" "$OUT/ready.log"; then
        ok "setup.sh: --offline reuses an existing Library and compiler"
    else
        bad "setup.sh: missing readiness message"
    fi
else
    bad "setup.sh: --offline failed with a complete layout: $(tail -2 "$OUT/ready.log" | tr '\n' ' ')"
fi

# The batch file must carry the release/core URLs and the two Windows advice
# paths required by the portable contract.
for needle in \
    "releases/latest/download" \
    "aethelc.exe" \
    "AELibrary" \
    "Library.aecf" \
    "Smart App Control" \
    "antivirus"; do
    if grep -q "$needle" "$ROOT/setup.bat"; then
        :
    else
        bad "setup.bat: missing '$needle'"
        continue
    fi
done
ok "setup.bat: release URLs, Library install and Windows guidance present"

# Local mirror download path: verifies the real clone/download flow without
# touching the network.  Both assets must be real: setup.sh finishes by
# compiling a CORE-importing probe from an unrelated directory, so a one-line
# fake Library or a stub aethelc would exercise the clone/download and then
# fail the portable contract it is meant to prove.
if command -v git >/dev/null 2>&1; then
    mkdir -p "$OUT/mirror/release"
    cp -R "$ROOT/Library" "$OUT/mirror/AELibrary"
    rm -rf "$OUT/mirror/AELibrary/.git" "$OUT/mirror/AELibrary/.DS_Store"
    (cd "$OUT/mirror/AELibrary" && git init -q && git add -A &&         git -c user.name=test -c user.email=test@example.invalid commit -qm init)
    cp "$AETHELC" "$OUT/mirror/release/aethelc"
    chmod +x "$OUT/mirror/release/aethelc"
    mkdir -p "$OUT/fresh"
    cp "$ROOT/setup.sh" "$OUT/fresh/setup.sh"
    chmod +x "$OUT/fresh/setup.sh"
    if AETHELIUM_AELIB_URL="file://$OUT/mirror/AELibrary"        AETHELIUM_RELEASE_BASE="file://$OUT/mirror/release"        "$OUT/fresh/setup.sh" --force >"$OUT/fresh.log" 2>&1; then
        if [ -f "$OUT/fresh/Library/Library.aecf" ] &&            [ -x "$OUT/fresh/build/output/aethelc" ] &&            grep -q "Aethelium is ready" "$OUT/fresh.log"; then
            ok "setup.sh: local-mirror clone + release download completes"
        else
            bad "setup.sh: local-mirror layout is incomplete"
        fi
    else
        bad "setup.sh: local-mirror setup failed: $(tail -3 "$OUT/fresh.log" | tr '\n' ' ')"
    fi
else
    echo "SKIP: local-mirror setup test requires git"
fi

echo "RESULT: PASS=$PASS FAIL=$FAIL"
[ "$FAIL" -eq 0 ]
