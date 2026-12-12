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
# Aethelium portable setup
#
# Turns this source checkout into a usable toolchain:
#   1. installs the AELibrary core checkout at <repo>/Library
#   2. downloads the latest aethelc release binary into build/output
#   3. on macOS removes the quarantine flag and ad-hoc signs the binary
#
# The script is English-only and does not build the compiler by default.
# =============================================================================
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
AELIB_URL="${AETHELIUM_AELIB_URL:-https://github.com/Aethel-Systems/AELibrary.git}"
AELIB_ZIP="https://codeload.github.com/Aethel-Systems/AELibrary/zip"
RELEASE_BASE="${AETHELIUM_RELEASE_BASE:-https://github.com/Aethel-Systems/Aethelium/releases/latest/download}"
BIN_DIR="$ROOT/build/output"
BIN="$BIN_DIR/aethelc"

FORCE=0
OFFLINE=0
NO_PATH=0
REF="main"

usage() {
    cat <<'USAGE'
Aethelium portable setup

Usage: ./setup.sh [options]

Options:
  --force       Reinstall Library and the aethelc binary even if present
  --offline     Do not touch the network; require existing Library and binary
  --no-path     Do not add the compiler directory to the login shell PATH
  --ref <ref>   AELibrary git ref to clone (default: main)
  -h, --help    Show this help

The compiler and core library are installed into this repository only.
After the install the compiler directory is appended to PATH (and to the
login shell profile), so `aethelc` works from any working directory and
still resolves <install-root>/Library.
USAGE
}

while [ $# -gt 0 ]; do
    case "$1" in
        --force) FORCE=1 ;;
        --offline) OFFLINE=1 ;;
        --no-path) NO_PATH=1 ;;
        --ref)
            shift
            [ $# -gt 0 ] || { echo "error: --ref needs a value" >&2; exit 2; }
            REF="$1"
            ;;
        -h|--help) usage; exit 0 ;;
        *) echo "error: unknown option '$1'" >&2; usage >&2; exit 2 ;;
    esac
    shift
done

AELIB_ZIP="$AELIB_ZIP/$REF"

have() { command -v "$1" >/dev/null 2>&1; }

download() {
    url="$1"
    out="$2"
    if have curl; then
        curl -fL --retry 3 --connect-timeout 20 -o "$out" "$url"
    elif have wget; then
        wget -q -O "$out" "$url"
    else
        echo "error: neither curl nor wget is available" >&2
        return 1
    fi
}

install_library() {
    if [ -f "$ROOT/Library/Library.aecf" ] && [ "$FORCE" -eq 0 ]; then
        echo "Core library already installed: $ROOT/Library"
        return 0
    fi
    if [ "$OFFLINE" -eq 1 ]; then
        echo "error: --offline was given but $ROOT/Library is missing or incomplete" >&2
        return 1
    fi

    tmp="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-library.XXXXXX")"
    trap 'rm -rf "$tmp"' EXIT

    if have git; then
        echo "Installing AELibrary ($REF) with git..."
        if ! GIT_TERMINAL_PROMPT=0 git -c http.lowSpeedLimit=1000 -c http.lowSpeedTime=30 \
                clone --depth 1 --single-branch --branch "$REF" "$AELIB_URL" "$tmp/AELibrary"; then
            echo "error: git clone failed; trying the GitHub zip fallback..." >&2
            rm -rf "$tmp/AELibrary"
            if ! have unzip; then
                echo "error: unzip is required for the zip fallback" >&2
                return 1
            fi
            download "$AELIB_ZIP" "$tmp/aethelibrary.zip"
            unzip -q "$tmp/aethelibrary.zip" -d "$tmp/unzip"
            src="$(find "$tmp/unzip" -mindepth 1 -maxdepth 1 -type d -print -quit)"
            [ -n "$src" ] || { echo "error: the zip did not contain a directory" >&2; return 1; }
            mv "$src" "$tmp/AELibrary"
        fi
    else
        echo "git is not installed; using the GitHub zip fallback..."
        if ! have unzip; then
            echo "error: unzip is required for the zip fallback" >&2
            return 1
        fi
        download "$AELIB_ZIP" "$tmp/aethelibrary.zip"
        unzip -q "$tmp/aethelibrary.zip" -d "$tmp/unzip"
        src="$(find "$tmp/unzip" -mindepth 1 -maxdepth 1 -type d -print -quit)"
        [ -n "$src" ] || { echo "error: the zip did not contain a directory" >&2; return 1; }
        mv "$src" "$tmp/AELibrary"
    fi

    if [ ! -f "$tmp/AELibrary/Library.aecf" ]; then
        echo "error: the downloaded AELibrary has no Library.aecf" >&2
        return 1
    fi
    rm -rf "$ROOT/Library"
    mv "$tmp/AELibrary" "$ROOT/Library"
    echo "Core library installed: $ROOT/Library"
}

install_compiler() {
    mkdir -p "$BIN_DIR"
    if [ -x "$BIN" ] && [ "$FORCE" -eq 0 ]; then
        echo "Compiler already installed: $BIN"
    else
        if [ "$OFFLINE" -eq 1 ]; then
            echo "error: --offline was given but $BIN is missing" >&2
            return 1
        fi
        echo "Downloading the latest aethelc release..."
        tmp_bin="$BIN.tmp.$$"
        if ! download "$RELEASE_BASE/aethelc" "$tmp_bin"; then
            rm -f "$tmp_bin"
            echo "error: could not download $RELEASE_BASE/aethelc" >&2
            echo "       Check the network or the release asset name." >&2
            return 1
        fi
        chmod +x "$tmp_bin"
        mv "$tmp_bin" "$BIN"
        echo "Compiler installed: $BIN"
    fi

    if [ "$(uname -s)" = "Darwin" ]; then
        if have xattr; then
            xattr -dr com.apple.quarantine "$BIN" 2>/dev/null || true
        fi
        if have codesign; then
            if ! codesign --force --sign - "$BIN" >/dev/null 2>&1; then
                echo "warning: ad-hoc codesign failed; the binary may still run" >&2
            fi
            codesign --verify --strict "$BIN" >/dev/null 2>&1 || \
                echo "warning: codesign verification failed" >&2
        fi
    fi
}

# POSIX single-quote the path for the shell profile block.
shell_sq() {
    printf '%s' "$1" | sed "s/'/'\\''/g"
}

# Add <repo>/build/output to the login shell PATH.  The compiler resolves the
# core library relative to its own executable, so a PATH entry is all that is
# needed for `aethelc` to work from any directory.  The block is rewritten on
# every run, so a moved checkout does not leave a stale entry behind.
install_path() {
    if [ "$NO_PATH" -eq 1 ]; then
        echo "Skipping PATH setup (--no-path)."
        return 0
    fi
    case ":$PATH:" in
        *":$BIN_DIR:"*)
            echo "aethelc is already on PATH: $BIN_DIR"
            return 0
            ;;
    esac

    login_shell="$(basename "${SHELL:-sh}")"
    case "$login_shell" in
        zsh)  profile="${ZDOTDIR:-$HOME}/.zshrc" ;;
        bash) profile="$HOME/.bashrc" ;;
        *)    profile="$HOME/.profile" ;;
    esac

    marker_begin="# >>> Aethelium toolchain >>>"
    marker_end="# <<< Aethelium toolchain <<<"
    quoted="$(shell_sq "$BIN_DIR")"

    if [ -f "$profile" ]; then
        tmp_profile="$(mktemp "${TMPDIR:-/tmp}/aethelium-profile.XXXXXX")"
        awk -v begin="$marker_begin" -v end="$marker_end" '
            $0 == begin { skip = 1; next }
            $0 == end   { skip = 0; next }
            !skip       { print }
        ' "$profile" > "$tmp_profile"
        cat "$tmp_profile" > "$profile"
        rm -f "$tmp_profile"
    else
        mkdir -p "$(dirname "$profile")"
        : > "$profile"
    fi

    {
        printf '\n%s\n' "$marker_begin"
        printf '# Added by Aethelium setup.sh. Remove this block to uninstall.\n'
        printf 'PATH=%s:%s\n' "'$quoted'" '$PATH'
        printf 'export PATH\n'
        printf '%s\n' "$marker_end"
    } >> "$profile"

    # Export it for this script's own probe; a child process cannot change the
    # parent shell, so the profile block is what makes it persist.
    PATH="$BIN_DIR:$PATH"
    export PATH
    echo "Added aethelc to PATH in $profile"
    echo "  Open a new terminal, or run: export PATH=\"$BIN_DIR:\$PATH\""
}

# Prove the installed binary works from an unrelated directory AND still finds
# <install-root>/Library through its own location.  A help-only smoke test
# cannot prove either property.
verify_portable() {
    probe_dir="$(mktemp -d "${TMPDIR:-/tmp}/aethelium-probe.XXXXXX")"
    cat > "$probe_dir/probe.ae" <<'PROBE'
import CORE\String
@entry
func start() : UInt64 {
    var b: [4]UInt8
    b[0] = 65 as UInt8
    b[1] = 66 as UInt8
    b[2] = 67 as UInt8
    b[3] = 0 as UInt8
    return Str/Len(&b[0])
}
PROBE
    if ! ( cd "$probe_dir" && PATH="$BIN_DIR:$PATH" aethelc probe.ae --format aetb -o probe.aetb ) \
            > "$probe_dir/probe.log" 2>&1; then
        echo "error: the installed compiler could not build a CORE-importing source" >&2
        echo "       from an unrelated directory. Log:" >&2
        sed 's/^/       /' "$probe_dir/probe.log" >&2 || true
        rm -rf "$probe_dir"
        return 1
    fi
    if [ ! -s "$probe_dir/probe.aetb" ]; then
        echo "error: the probe compilation produced no artifact" >&2
        rm -rf "$probe_dir"
        return 1
    fi
    rm -rf "$probe_dir"
    echo "Portable probe passed: aethelc resolves CORE from an unrelated directory."
}

smoke_test() {
    set +e
    out="$("$BIN" --help 2>&1)"
    rc=$?
    set -e
    if [ "$rc" -ne 0 ] && [ "$rc" -ne 1 ]; then
        echo "error: the installed compiler could not start (exit $rc)." >&2
        echo "       On Windows, antivirus or Smart App Control may have blocked it." >&2
        echo "       Either install a C toolchain (clang/gcc, make, nasm) and build" >&2
        echo "       from source, or temporarily disable the antivirus real-time scan" >&2
        echo "       and Smart App Control, then run setup again." >&2
        return 1
    fi
    case "$out" in
        *"Aethelium Compiler"*) : ;;
        *)
            echo "error: the installed compiler does not look like aethelc." >&2
            echo "       Re-run with --force or download the release manually." >&2
            return 1
            ;;
    esac
}

install_library
install_compiler
smoke_test
install_path
verify_portable

echo
echo "Aethelium is ready."
echo "  compiler: $BIN"
echo "  library:  $ROOT/Library"
echo
echo "Next:"
echo "  $BIN your.ae --format macos -o your-app"
echo "  import CORE\\String            # core module"
echo "  # [External] packages are declared in config.aecf"
