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
"""Contract-header comment/width consistency gate.

Why this exists
---------------
Two separate AEFS incidents (`Stage1.ae`'s `/AEFS/ANC` and `AEFS.ae`'s
`/AEFS/CKP`) had the same root cause: somebody copied the **comment text** out of
a frozen contract header instead of the **byte sequence**.  The header said

    #define AEFS_ANCHOR_OFF_MAGIC 0u  /* [8]  "/AEFS/ANC" 小端 0x434E412F53464541 */

i.e. an annotation of `[8]` next to a **9**-character string: the comment
contradicted its own `[8]`, and the value it annotated was right all along
(`0x434E412F53464541` is exactly 8 bytes = "AEFS/ANC").  A comment that
disagrees with the byte count is an actively misleading trap, so this gate makes
it impossible to keep one.

What it checks
--------------
Inside comments of the contract surfaces (Aethelium headers/asm/py/docs), every
annotation immediately followed by a quoted literal must agree with that
literal's **byte** length:

  * `[N]  "TEXT"`         -> byte_length(TEXT) == N
  * `u8|u16|u32|u64 "TEXT"` -> byte_length(TEXT) == 1|2|4|8
  * `[N] ... 0xHEX 小端/大端` -> byte_width(HEX) == N

`\\xNN` escapes count as one byte each.  Only *adjacent* pairs count, so an
example value in prose (`char name[64]; /* 例如 "home" */`) is not a finding.

Usage: python3 tests/check_layout_comment_lengths.py [--root DIR]
Exit code 0 = PASS, 1 = FAIL.
"""

import argparse
import glob
import os
import re
import sys

WIDTH = {"u8": 1, "u16": 2, "u32": 4, "u64": 8}
ANN = re.compile(r'(?:\[(\d+)\]|\b(u8|u16|u32|u64)\b)[ \t]*"((?:[^"\\]|\\.)*)"')
HEX = re.compile(r"0x([0-9A-Fa-f]+)")
BIGENDIAN = ("小端", "大端")


def literal_bytes(text: str) -> int:
    """Byte length of a C string literal body (escapes count as one byte)."""
    n, i = 0, 0
    while i < len(text):
        if text[i] == "\\" and i + 3 < len(text) and text[i + 1] == "x":
            n += 1
            i += 4
            continue
        if text[i] == "\\" and i + 1 < len(text):
            n += 1
            i += 2
            continue
        n += 1
        i += 1
    return n


def comments_of(line: str):
    out = [m.group(1) for m in re.finditer(r"/\*(.*?)\*/", line, re.S)]
    m = re.search(r"//(.*)$", line)
    if m:
        out.append(m.group(1))
    return out


def surfaces(root: str):
    pats = ["core/**/*.h", "core/**/*.inc", "core/**/*.c", "core/**/*.asm",
            "core/**/*.py", "docs/*.md", "eightcc/*", "tools/*.py"]
    found = set()
    for pat in pats:
        for p in glob.glob(os.path.join(root, pat), recursive=True):
            if os.path.isfile(p):
                found.add(p)
    return sorted(found)


def main(argv) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    args = ap.parse_args(argv)

    failures = []
    checks = 0
    for p in surfaces(args.root):
        try:
            lines = open(p, encoding="utf-8", errors="replace").read().splitlines()
        except OSError:
            continue
        rel = os.path.relpath(p, args.root)
        for ln, line in enumerate(lines, 1):
            for c in comments_of(line):
                for m in ANN.finditer(c):
                    # `[[N]]` is a markdown link label, not a width annotation
                    if c[max(0, m.start() - 1):m.start()] == "[":
                        continue
                    n = int(m.group(1)) if m.group(1) else WIDTH[m.group(2)]
                    label = f"[{n}]" if m.group(1) else m.group(2)
                    have = literal_bytes(m.group(3))
                    checks += 1
                    if have != n:
                        failures.append(
                            f"{rel}:{ln}: annotation {label} next to \"{m.group(3)}\" "
                            f"({have} bytes) -- a comment that disagrees with its own byte "
                            f"count; write the real {n}-byte text (this trap already caused "
                            f"two AEFS incidents)")
                    # numeric side: [N] ... 0xHEX with an endianness word in between
                    h = HEX.search(c[m.end():])
                    if h and any(w in c[m.end():m.end() + h.start()] for w in BIGENDIAN):
                        nb = (len(h.group(1)) + 1) // 2
                        checks += 1
                        if nb != n:
                            failures.append(
                                f"{rel}:{ln}: annotation {label} next to 0x{h.group(1)} "
                                f"({nb} bytes) -- the annotated value is the wrong width")

    for f in failures:
        print(f"  FAIL  layout-comment-lengths: {f}")
    print(f"check_layout_comment_lengths: checks={checks} failures={len(failures)}")
    if failures:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
