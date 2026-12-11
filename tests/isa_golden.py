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
"""T2.5 ISA byte-level golden test (HANDOVER §4.5 acceptance).

For every operation in `tests/compiler/isa_expected.tsv`:

  1. compile `tests/compiler/corpus/isa/<name>.ae` to a flat binary;
  2. assemble the **NASM reference** for that operation independently and require
     its canonical bytes to appear verbatim in the compiler output -- this is the
     part that stops the test from comparing the compiler against itself (it caught
     two real bugs on first run: RDGSBASE/WRGSBASE wrong extension digit + missing
     REX.W, and `str` emitted in its 32-bit form);
  3. require ndisasm to decode those bytes to the expected mnemonic, so the
     reference itself is not a typo;
  4. compare the full compiled artifact against the masked hash recorded in
     `tests/compiler/hashes.sha256` (HANDOVER §7.3), giving a regression lock on
     everything around the instruction (prologue/epilogue, operand setup).

`--update` refreshes the hash table for the operations whose expectation changed.

Usage: isa_golden.py [--root DIR] [--aethelc PATH] [--update] [--bound-secs N]
Exit:  0 = PASS, 1 = FAIL, 2 = usage/IO error.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def read_table(path: str) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    with open(path, encoding="utf-8") as fh:
        for raw in fh:
            line = raw.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) < 5:
                raise SystemExit(f"isa_golden: {path}: expected 5 columns, got {len(parts)}")
            rows.append({"name": parts[0], "op": parts[1], "args": parts[2],
                         "nasm": parts[3], "mnemonic": parts[4]})
    return rows


def load_hashes(path: str) -> dict[str, str]:
    out: dict[str, str] = {}
    if not os.path.exists(path):
        return out
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) >= 2:
                out[parts[1]] = parts[0]
    return out


def write_hashes(path: str, hashes: dict[str, str]) -> None:
    lines = [
        "# Masked hash table for the T2.5 ISA golden corpus (HANDOVER §7.3/§4.5).",
        "# Format: <sha256>  isa/<name>.bin",
        "# The compiled artifact is deterministic for identical sources, so a change",
        "# here means either an intended encoding change or a real regression.",
    ]
    for key in sorted(hashes):
        lines.append(f"{hashes[key]}  {key}")
    with open(path, "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")


def run(cmd: list[str], timeout: int, **kw) -> subprocess.CompletedProcess:
    try:
        return subprocess.run(cmd, timeout=timeout, capture_output=True, **kw)
    except subprocess.TimeoutExpired:
        raise SystemExit(f"isa_golden: TIMEOUT after {timeout}s: {' '.join(cmd[:3])}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--root", default=os.path.abspath(os.path.join(HERE, "..")),
                    help="Aethelium repository root (default: parent of tests/)")
    ap.add_argument("--aethelc", default=None)
    ap.add_argument("--table", default=os.path.join(HERE, "isa_expected.tsv"))
    ap.add_argument("--hashes", default=os.path.join(HERE, "hashes.sha256"))
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--bound-secs", type=int, default=20)
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    aethelc = args.aethelc or os.path.join(root, "build", "output", "aethelc")
    if not os.access(aethelc, os.X_OK):
        print(f"isa_golden: ERROR: compiler not executable: {aethelc}", file=sys.stderr)
        return 2
    for tool in ("nasm", "ndisasm"):
        if not shutil.which(tool):
            print(f"isa_golden: ERROR: {tool} not on PATH (independent reference required)",
                  file=sys.stderr)
            return 2

    rows = read_table(args.table)
    hashes = load_hashes(args.hashes)
    new_hashes: dict[str, str] = {}
    failures: list[str] = []
    tmp = tempfile.mkdtemp(prefix="isa-golden.")
    passed = 0

    for row in rows:
        name = row["name"]
        src = os.path.join(HERE, "corpus", "isa", f"{name}.ae")
        if not os.path.exists(src):
            failures.append(f"{name}: missing corpus file {os.path.relpath(src, root)}")
            continue
        out = os.path.join(tmp, f"{name}.bin")
        proc = run([aethelc, src, "-o", out, "--emit", "bin", "--bin-flat",
                    "--isa", "x86_64", "--target", "kernel", "--mode", "architect"],
                   timeout=args.bound_secs)
        if proc.returncode != 0:
            failures.append(f"{name}: compile failed rc={proc.returncode}: "
                            f"{proc.stderr.decode('utf-8', 'replace').strip()[:160]}")
            continue
        with open(out, "rb") as fh:
            compiled = fh.read()
        if not compiled:
            failures.append(f"{name}: compiler produced an empty artifact")
            continue

        # (2) independent NASM reference must appear verbatim in the output.
        asm = os.path.join(tmp, f"{name}.asm")
        ref = os.path.join(tmp, f"{name}.ref.bin")
        with open(asm, "w", encoding="utf-8") as fh:
            fh.write("bits 64\n" + row["nasm"] + "\n")
        nproc = run(["nasm", "-f", "bin", asm, "-o", ref], timeout=args.bound_secs)
        if nproc.returncode != 0:
            failures.append(f"{name}: nasm rejected the reference {row['nasm']!r}: "
                            f"{nproc.stderr.decode('utf-8', 'replace').strip()[:160]}")
            continue
        with open(ref, "rb") as fh:
            canonical = fh.read()
        if canonical not in compiled:
            failures.append(
                f"{name}: canonical bytes {canonical.hex(' ')} for {row['nasm']!r} "
                f"are NOT a contiguous subsequence of the compiled output "
                f"({compiled.hex(' ')})")
            continue

        # (3) ndisasm must agree that those bytes are the expected mnemonic.
        # ndisasm prints `<offset>  <hex>  <mnemonic...>` with no header line.
        dproc = run(["ndisasm", "-b64", ref], timeout=args.bound_secs)
        dlines = [l for l in dproc.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        if not dlines:
            failures.append(f"{name}: ndisasm produced no output for {row['nasm']!r}")
            continue
        dparts = dlines[0].split(None, 2)
        decoded = dparts[2] if len(dparts) >= 3 else ""
        norm = lambda s: "".join(s.split()).lower()  # noqa: E731
        if norm(row["mnemonic"]) not in norm(decoded):
            failures.append(f"{name}: ndisasm decoded {row['nasm']!r} as {decoded!r}, "
                            f"expected to contain {row['mnemonic']!r}")
            continue

        digest = hashlib.sha256(compiled).hexdigest()
        key = f"isa/{name}.bin"
        new_hashes[key] = digest
        if not args.update:
            recorded = hashes.get(key)
            if recorded is None:
                failures.append(f"{name}: no hash recorded for {key} "
                                f"(run isa_golden.py --update)")
                continue
            if recorded != digest:
                failures.append(f"{name}: artifact hash {digest[:16]}… != recorded "
                                f"{recorded[:16]}… (intended encoding change? "
                                f"rerun with --update)")
                continue
        passed += 1
        print(f"PASS  isa/{name}: {row['nasm']:<20} = {canonical.hex(' ')}")

    if args.update:
        merged = dict(hashes)
        merged.update(new_hashes)
        write_hashes(args.hashes, merged)
        print(f"isa_golden: updated {args.hashes} ({len(new_hashes)} entries)")

    for f in failures:
        print(f"isa_golden: FAIL: {f}", file=sys.stderr)
    print(f"isa_golden: {passed}/{len(rows)} operations passed"
          + (" (hash table updated)" if args.update else ""))
    if failures:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
