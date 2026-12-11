#!/usr/bin/env python3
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
"""gen_layout_inc.py -- derive the assembly layer's binary-layout constants.

The C layout headers
    core/toolsC/compiler/src/formats/{aetb,aki,hda}_layout.h
are the ONE place where a `.aetb` / `.aki` / `.hda` header offset is written by
hand.  The assembly weaver (`core/toolsASM/src/core/binary_weaver.asm`) must not
repeat those numbers: it cannot `#include` a C header, so this script harvests
every

    #define <PREFIX>_OFF_<NAME>   0x<HEX>u

line out of them and emits

    core/toolsASM/include/aethel_layout.inc

as NASM `%define`s.  The result is a *derived* file: never edit it by hand, and
`--check` (wired into `make test` through `tests/check_aetb_layout.py`) fails
whenever it is stale.

Usage:
    tools/gen_layout_inc.py --root DIR --write
    tools/gen_layout_inc.py --root DIR --check
Exit: 0 = ok, 1 = stale/differs, 2 = usage or IO error.
"""

from __future__ import annotations

import argparse
import os
import re
import sys

LAYOUT_DIR = os.path.join("core", "toolsC", "compiler", "src", "formats")
LAYOUT_HEADERS = ("aetb_layout.h", "aki_layout.h", "hda_layout.h", "srv_layout.h")
OUT_REL = os.path.join("core", "toolsASM", "include", "aethel_layout.inc")

DEFINE_RE = re.compile(r"^#define\s+([A-Z][A-Z0-9_]*)\s+(0x[0-9A-Fa-f]+)u?\s*$")
ALIAS_RE = re.compile(r"^#define\s+([A-Z][A-Z0-9_]*)\s+([A-Z][A-Z0-9_]*)\s*$")
# one prefix per layout header, so a generic name from another domain can never
# be captured by accident
PREFIX_OF = {
    "aetb_layout.h": "AETB_",
    "aki_layout.h": "AKI_",
    "hda_layout.h": "HDA_",
    "srv_layout.h": "SRV_",
}

BANNER = """\
; Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
;
; This program is free software: you can redistribute it and/or modify
; it under the terms of the GNU General Public License as published by
; the Free Software Foundation, either version 3 of the License, or
; (at your option) any later version.
;
; This program is distributed in the hope that it will be useful,
; but WITHOUT ANY WARRANTY; without even the implied warranty of
; MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
; GNU General Public License for more details.
;
; You should have received a copy of the GNU General Public License
; along with this program. If not, see <https://www.gnu.org/licenses/>.
;
; =============================================================================
; aethel_layout.inc -- GENERATED FILE, DO NOT EDIT.
;
; Source of truth: core/toolsC/compiler/src/formats/{aetb,aki,hda}_layout.h
; Regenerate:      tools/gen_layout_inc.py --root <repo> --write
; Freshness gate:  tools/gen_layout_inc.py --root <repo> --check
;
; Every `%define` below is one header offset of one binary format.  The assembly
; weaver references these names instead of spelling out a hexadecimal offset, so
; an offset can only ever change in the C authority header.
; =============================================================================
"""


def harvest(root: str) -> tuple[list[tuple[str, int, str]], list[str]]:
    """Return ([(NAME, value, source)], [sources]) in header order."""
    values: dict[str, int] = {}
    aliases: dict[str, str] = {}
    order: list[tuple[str, str]] = []          # (name, source)
    sources: list[str] = []
    for name in LAYOUT_HEADERS:
        path = os.path.join(root, LAYOUT_DIR, name)
        if not os.path.isfile(path):
            continue
        prefix = PREFIX_OF[name]
        rel = os.path.join(LAYOUT_DIR, name)
        sources.append(rel)
        with open(path, encoding="utf-8") as fh:
            for line in fh:
                stripped = line.rstrip("\n")
                m = DEFINE_RE.match(stripped)
                if m and m.group(1).startswith(prefix):
                    key, raw = m.group(1), m.group(2)
                    if key in values and values[key] != int(raw, 16):
                        raise SystemExit(
                            f"gen_layout_inc: ERROR: {key} defined twice with different "
                            f"values ({values[key]:#x} vs {int(raw, 16):#x})")
                    values[key] = int(raw, 16)
                    order.append((key, rel))
                    continue
                a = ALIAS_RE.match(stripped)
                if a and a.group(1).startswith(prefix):
                    aliases[a.group(1)] = a.group(2)
                    order.append((a.group(1), rel))
    # resolve one level of `#define X Y` indirection so `AETB_CRC_COVERAGE`
    # (= AETB_OFF_CRC) reaches the assembly layer too
    resolved: list[tuple[str, int, str]] = []
    for key, rel in order:
        if key in values:
            resolved.append((key, values[key], rel))
        elif key in aliases and aliases[key] in values:
            resolved.append((key, values[aliases[key]], rel))
    return resolved, sources


def render(pairs: list[tuple[str, int, str]], sources: list[str]) -> str:
    out = [BANNER]
    for src in sources:
        out.append(f"; ---- from {src} " + "-" * max(0, 42 - len(src)) + "\n")
        for key, value, rel in pairs:
            if rel != src:
                continue
            out.append(f"%define {key:<26} 0x{value:X}\n")
        out.append("\n")
    return "".join(out)


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--root", required=True)
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--write", action="store_true")
    mode.add_argument("--check", action="store_true")
    args = ap.parse_args(argv)

    root = os.path.abspath(args.root)
    pairs, sources = harvest(root)
    if not pairs:
        print("gen_layout_inc: ERROR: no layout constants found; the layout "
              "headers are missing", file=sys.stderr)
        return 2

    text = render(pairs, sources)
    target = os.path.join(root, OUT_REL)

    if args.write:
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"gen_layout_inc: wrote {OUT_REL} ({len(pairs)} constants "
              f"from {len(sources)} layout header(s))")
        return 0

    if not os.path.isfile(target):
        print(f"gen_layout_inc: STALE: {OUT_REL} does not exist "
              f"(run with --write)", file=sys.stderr)
        return 1
    with open(target, encoding="utf-8") as fh:
        current = fh.read()
    if current != text:
        print(f"gen_layout_inc: STALE: {OUT_REL} does not match the layout headers "
              f"(run `tools/gen_layout_inc.py --root . --write`)", file=sys.stderr)
        import difflib
        for ln in list(difflib.unified_diff(
                current.splitlines(), text.splitlines(),
                fromfile=OUT_REL, tofile=OUT_REL + " (expected)", lineterm=""))[:40]:
            print(ln, file=sys.stderr)
        return 1
    print(f"gen_layout_inc: fresh ({len(pairs)} constants from {len(sources)} "
          f"layout header(s))")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
