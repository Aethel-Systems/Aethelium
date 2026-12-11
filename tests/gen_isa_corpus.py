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
"""T2.5 ISA golden corpus: one `.ae` file per intrinsic, plus the expectation table.

HANDOVER §4.5 T2.5 requires that every newly added `hardware\\isa\\*` operation name
be covered by a **byte-level golden test**, and Q3 option (a) requires the whole
suggested batch. This script is the single source of truth for that corpus: it
writes `tests/compiler/corpus/isa/<name>.ae` and `tests/compiler/isa_expected.tsv`.

The expectation table carries an independent **NASM** reference for each operation.
`tests/compiler/isa_golden.py` assembles it with NASM and requires the canonical
bytes to appear verbatim in the compiler's output, so the test does not merely
compare the compiler against itself. (That cross-check already caught two real
encoding bugs: RDGSBASE/WRGSBASE used the wrong ModRM extension digit and omitted
REX.W, and `str` was emitted as the 32-bit form.)

Usage: gen_isa_corpus.py [--write]
  without --write it prints what would be written and exits non-zero on drift.
"""

from __future__ import annotations

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CORPUS = os.path.join(HERE, "corpus", "isa")
TABLE = os.path.join(HERE, "isa_expected.tsv")

# name | isa_op | args | nasm reference | expected disassembly mnemonic
OPS = [
    ("swapgs",     "swapgs",   "",            "swapgs",              "swapgs"),
    ("rdmsr",      "rdmsr",    "",            "rdmsr",               "rdmsr"),
    ("wrmsr",      "wrmsr",    "",            "wrmsr",               "wrmsr"),
    ("xgetbv",     "xgetbv",   "",            "xgetbv",              "xgetbv"),
    ("xsetbv",     "xsetbv",   "",            "xsetbv",              "xsetbv"),
    ("rdpkru",     "rdpkru",   "",            "rdpkru",              "rdpkru"),
    ("rdtscp",     "rdtscp",   "",            "rdtscp",              "rdtscp"),
    ("clac",       "clac",     "",            "clac",                "clac"),
    ("stac",       "stac",     "",            "stac",                "stac"),
    ("ud2",        "ud2",      "",            "ud2",                 "ud2"),
    ("wrmsr_operand", "wrmsr", "0xC0000081, 0x0018000000000008", "wrmsr", "wrmsr"),
    # NOTE: `jmp rax` (FF E0) is intentionally NOT a golden entry: ndisasm 3.01
    # fails to decode a bare FF E0 in 64-bit mode (it prints `db 0xff`), so the
    # capstone/ndisasm cross-check cannot agree on it. The `jmp` intrinsic is
    # instead covered functionally by the T2.6 SYSCALL round-trip, which executes
    # it as its return path.
    ("str",        "str",      "",            "str ax",              "str ax"),
    ("rdgsbase",   "rdgsbase", "",            "rdgsbase rax",        "rdgsbase rax"),
    ("wrgsbase",   "wrgsbase", "",            "wrgsbase rax",        "wrgsbase rax"),
    ("ltr",        "ltr",      "0x30",        "ltr ax",              "ltr eax"),
    ("movcr_read", "movcr",    "3",           "mov rax, cr3",        "mov rax,cr3"),
    ("movcr_write","movcr",    "3, 0x1000",   "mov cr3, rax",        "mov cr3,rax"),
    ("invpcid",    "invpcid",  "0, 0x1000",   "invpcid rax, [rax]",  "invpcid rax,oword [rax]"),
]

TEMPLATE = """\
// Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//
// T2.5 ISA golden corpus -- {name} ({isa_op}{argnote})
// Expected bytes are cross-checked against NASM by tests/compiler/isa_golden.py.
// Do not hand-edit the expected encoding; change gen_isa_corpus.py instead.
@entry
func kernel/entry() {{
    hardware {{
        hardware\\isa\\{isa_op}({args})
        hardware\\isa\\hlt()
    }}
}}
"""


def rendered() -> dict[str, str]:
    out: dict[str, str] = {}
    for name, isa_op, args, _nasm, _mn in OPS:
        argnote = f", {args}" if args else ""
        out[f"{name}.ae"] = TEMPLATE.format(name=name, isa_op=isa_op, args=args,
                                            argnote=argnote)
    return out


def table_text() -> str:
    lines = [
        "# Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.",
        "#",
        "# This program is free software: you can redistribute it and/or modify",
        "# it under the terms of the GNU General Public License as published by",
        "# the Free Software Foundation, either version 3 of the License, or",
        "# (at your option) any later version.",
        "#",
        "# This program is distributed in the hope that it will be useful,",
        "# but WITHOUT ANY WARRANTY; without even the implied warranty of",
        "# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the",
        "# GNU General Public License for more details.",
        "#",
        "# You should have received a copy of the GNU General Public License",
        "# along with this program. If not, see <https://www.gnu.org/licenses/>.",
        "#",
        "# T2.5 ISA golden expectation table (HANDOVER §4.5).",
        "# Format: <corpus-name>\\t<isa-op>\\t<args>\\t<nasm-reference>\\t<expected-mnemonic>",
        "#   * `nasm-reference` is assembled independently by isa_golden.py; its bytes",
        "#     must appear verbatim in the compiler output for that corpus file.",
        "#   * `expected-mnemonic` is what ndisasm must decode those bytes to",
        "#     (whitespace-insensitive).",
        "# Generated by tests/compiler/gen_isa_corpus.py; edit that file, not this one.",
    ]
    for name, isa_op, args, nasm, mn in OPS:
        lines.append(f"{name}\t{isa_op}\t{args}\t{nasm}\t{mn}")
    return "\n".join(lines) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--write", action="store_true", help="write the corpus and table")
    args = ap.parse_args()

    if not args.write:
        drift = False
        for fname, text in rendered().items():
            path = os.path.join(CORPUS, fname)
            current = open(path, encoding="utf-8").read() if os.path.exists(path) else None
            if current != text:
                print(f"DRIFT {path}")
                drift = True
        current = open(TABLE, encoding="utf-8").read() if os.path.exists(TABLE) else None
        if current != table_text():
            print(f"DRIFT {TABLE}")
            drift = True
        if drift:
            print("gen_isa_corpus: corpus is out of date; rerun with --write")
            return 1
        print(f"gen_isa_corpus: {len(OPS)} operations, corpus and table up to date")
        return 0

    os.makedirs(CORPUS, exist_ok=True)
    for fname, text in rendered().items():
        with open(os.path.join(CORPUS, fname), "w", encoding="utf-8") as fh:
            fh.write(text)
    with open(TABLE, "w", encoding="utf-8") as fh:
        fh.write(table_text())
    print(f"gen_isa_corpus: wrote {len(OPS)} corpus files + {os.path.relpath(TABLE, HERE)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
