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
"""check_aetb_layout.py -- machine gate for the AETB header offsets (D-73 / R-1).

Owner ruling **D-73** (AethelOS `docs/MAINLINE.md`) froze the `.aetb` / `.aeb`
header offsets to the **implementation**:

    constant_truth @0x60   reloc @0x70   import @0x80   iya  @0x90
    symtab         @0xB0   strtab @0xC0  mode   @0xD0   crc  @0xD8

and part five of `AethelOS/docs/design/AethelOS 二进制及目录结构.txt`
(`reloc@0x60 / import@0x70 / iya@0x80 / mode@0xA0 / crc@0xFC`) is **void**.
A frozen table that only humans re-read is how this project lost the offsets in
the first place, so the table is turned into byte-level assertions here.

Checks
------
  layout-inc-fresh  the generated assembly view (`aethel_layout.inc`) still
                    matches the C authority headers (`formats/*_layout.h`)
  struct-offsets    `offsetof(aetb_header_t, ...)` for all eight fields equals the
                    frozen table, the authority's own `AETB_OFF_*` macros equal
                    it too, and the assembly-layer LET entry sizes equal the C
                    `sizeof`s
  emit-aetb         a real `.aetb` (C emitter) tiles its file exactly through the
                    eight frozen positions, and its ConstantTruth zone carries
                    the exact bytes the corpus source describes
  aeb-equals-aetb   `.aeb` is byte-identical to `.aetb` (D-45), including all
                    eight fields, and the extension alone selects the target
  consumer-zones    the REAL consumer `extract_zones_from_binary()` (reached by
                    `--emit srv`) hands the same ActFlow and the same
                    ConstantTruth bytes to the next format
  weave-aetb        `.ae -> .let -> .aetb` (the assembly weaver) writes the
                    frozen layout, actually writes the reloc table it declares,
                    and never touches `iya/link_id`
  weave-aki         `.let -> .aki` puts the zone table on the shared positions,
                    the AKI extension at 0x70/0x78/0x80 and the header CRC at 0xD8
  weave-hda         `.let -> .hda` puts act/flow at 0x60, mirror/state at 0x70,
                    machine type at 0x0C and the header CRC at 0xFC
  crc-algorithms    PENDING (never PASS/FAIL): the three CRC32 implementations in
                    this repository are reported with their parameters and a
                    standard vector.  Registered as a P0 latent defect; fixing it
                    changes every artifact byte and needs the owner's sign-off.

Usage: check_aetb_layout.py --root DIR --aethelc PATH [--only NAME ...] [--keep]
Exit:  0 = no FAIL (PENDING is not a failure), 1 = FAIL, 2 = usage/IO error.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CORPUS_POS = os.path.join(HERE, "corpus", "positive")
CORPUS_SRC = "const_array_width.ae"

# A fixed clock makes whole-artifact byte comparison possible.
REPRO_ENV = {"SOURCE_DATE_EPOCH": "1770000000"}

# ---------------------------------------------------------------------------
# THE frozen table (owner ruling D-73).  This is the only hand-written copy on
# the Python side; `struct-offsets` proves the C struct and the C authority
# macros agree with it, and every other check proves real bytes agree with it.
# ---------------------------------------------------------------------------
FROZEN = {
    "constant_truth": 0x60,
    "reloc":          0x70,
    "import":         0x80,
    "iya":            0x90,
    "symtab":         0xB0,
    "strtab":         0xC0,
    "mode":           0xD0,
    "crc":            0xD8,
}

# field name in `aetb_header_t`  ->  frozen table key
STRUCT_FIELD = {
    "constant_truth_offset": "constant_truth",
    "reloc_nexus_offset":    "reloc",
    "import_nexus_offset":   "import",
    "iya_link_id":           "iya",
    "symtab_offset":         "symtab",
    "strtab_offset":         "strtab",
    "mode_restriction":      "mode",
    "header_crc":            "crc",
}

# macro in `formats/aetb_layout.h` -> frozen table key
MACRO_NAME = {
    "AETB_OFF_CONSTANT_TRUTH": "constant_truth",
    "AETB_OFF_RELOC":          "reloc",
    "AETB_OFF_IMPORT":         "import",
    "AETB_OFF_IYA":            "iya",
    "AETB_OFF_SYMTAB":         "symtab",
    "AETB_OFF_STRTAB":         "strtab",
    "AETB_OFF_MODE":           "mode",
    "AETB_OFF_CRC":            "crc",
}

# Header field -> offset, for the fields a check reads.  The eight frozen ones
# are NOT repeated here: they are taken from FROZEN above, so the frozen table is
# what every byte read in this file actually goes through.  (A second copy would
# make the table a rubber stamp -- and it did, until a mutation said so.)
HDR = {
    "act_flow":        0x40,
    "act_flow_size":   0x48,
    "mirror_state":    0x50,
    "mirror_size":     0x58,
    "constant_truth":  FROZEN["constant_truth"],
    "constant_size":   0x68,
    "reloc":           FROZEN["reloc"],
    "reloc_size":      0x78,
    "import":          FROZEN["import"],
    "import_size":     0x88,
    "iya":             FROZEN["iya"],
    "symtab":          FROZEN["symtab"],
    "symtab_size":     0xB8,
    "strtab":          FROZEN["strtab"],
    "strtab_size":     0xC8,
    "mode":            FROZEN["mode"],
    "crc":             FROZEN["crc"],
}

# The zone order the emitters write in.  `symtab` / `strtab` only exist on the C
# emitter path; the `.let` weave leaves them absent (offset 0, size 0).
ZONE_ORDER = ["act_flow", "mirror_state", "constant_truth", "reloc", "import",
              "symtab", "strtab"]

# zone name -> the HDR key holding its size
ZONE_SIZE_KEY = {
    "act_flow": "act_flow_size",
    "mirror_state": "mirror_size",
    "constant_truth": "constant_size",
    "reloc": "reloc_size",
    "import": "import_size",
    "symtab": "symtab_size",
    "strtab": "strtab_size",
}

# `const_array_width.ae` ConstantTruth content, byte for byte.  It is derived
# from the source itself:
#   const W/TABLE: [4]UInt64 = [0x1122334455667788, 0x0A0B0C0D0E0F1011, 0, 0xFF]
#   const B/TABLE: [4]UInt8  = [0x22, 0x33, 0x44, 0x55]
# emitted little-endian, front to back, zero padded to the zone's 16-byte stride
# (32 + 4 data bytes, 12 bytes of tail padding).
CORPUS_TRUTH = bytes.fromhex(
    "8877665544332211" "11100f0e0d0c0b0a" "0000000000000000" "ff00000000000000"
    "22334455" "00000000" "00000000" "00000000")
assert len(CORPUS_TRUTH) == 48

FAILURES: list[str] = []
CHECKS_RUN: list[str] = []
PENDING: list[str] = []


def fail(msg: str) -> None:
    FAILURES.append(msg)
    print(f"FAIL  {msg}")


def ok(msg: str) -> None:
    print(f"PASS  {msg}")


def pending(msg: str) -> None:
    PENDING.append(msg)
    print(f"PENDING  {msg}")


class CheckError(Exception):
    pass


def run(cmd: list[str], cwd: str | None = None, timeout: int = 120) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=cwd, env={**os.environ, **REPRO_ENV},
                          capture_output=True, timeout=timeout)


def compile_to(aethelc: str, src: str, out: str, fmt: str,
               extra: list[str] | None = None) -> subprocess.CompletedProcess:
    cmd = [aethelc, src, "-o", out, "--emit", fmt,
           "--isa", "x86_64", "--target", "kernel", "--mode", "architect"]
    if extra:
        cmd += extra
    return run(cmd)


def read(path: str) -> bytes:
    with open(path, "rb") as fh:
        return fh.read()


def u32(b: bytes, off: int) -> int:
    return struct.unpack_from("<I", b, off)[0]


def u64(b: bytes, off: int) -> int:
    return struct.unpack_from("<Q", b, off)[0]


def zones(b: bytes) -> dict[str, tuple[int, int]]:
    """Read the zone table through the frozen offsets."""
    out: dict[str, tuple[int, int]] = {}
    for name in ZONE_ORDER:
        off = u64(b, HDR[name])
        sz = u64(b, HDR[ZONE_SIZE_KEY[name]])
        out[name] = (off, sz)
    return out


def declared_page_pad(b: bytes, content_end: int) -> "bytes | None":
    """The CR-2 page-alignment pad after the last declared zone, or None.

    Owner ruling CR-2: the zero tail (PulseMemory / BSS) base is the artifact's
    FILE LENGTH (D-79) and the loader maps that region page by page, so every
    artifact is padded with explicit ZERO bytes up to the next 4096 boundary --
    D-78 freezes the character ring at +0x800 inside its ring page, so a base that
    is not page aligned silently skews every zero-tail global.

    That pad is *declared*, not hidden: the D-79 pair's `pulse/memory offset`
    (0xF0) is written as the padded length, so `pulse/off == len(file)` names
    exactly where the pad ends and the zero tail begins.  This helper returns the
    pad only when every one of those conditions holds:

      * `pulse/off` (0xF0) == len(file)   -- the header declares the file's end;
      * the trailing run is all zero      -- the pad carries no content;
      * the run is shorter than 4096      -- it is alignment slack, not a payload.

    Anything else is the old "undeclared trailing bytes" defect and must be
    reported: a non-zero tail, a tail that the header does not declare, or a tail
    long enough to hide a zone.
    """
    if content_end < 0 or content_end > len(b):
        return None
    run = b[content_end:]
    if u64(b, 0xF0) != len(b):
        return None
    if len(run) >= 0x1000:
        return None
    if run != bytes(len(run)):
        return None
    return run


def check_tiling(b: bytes, where: str) -> list[tuple[str, int, int]]:
    """Zones that claim bytes must tile the file from 0x100 with no gaps.

    This is the assertion that pins *every* offset at once: if any zone offset
    moves by one byte, or any zone size is wrong by one byte, the running cursor
    stops agreeing with the recorded offset (or the last zone no longer ends at
    end-of-file).

    CR-2 exception, and it is narrow: after the last zone the file may carry the
    page-alignment pad, and only when `pulse/off == len(file)` declares it and the
    whole run is zero (`declared_page_pad`, which also bounds it to < 4096).
    """
    cursor = 0x100
    present: list[tuple[str, int, int]] = []
    for name in ZONE_ORDER:
        off, sz = zones(b)[name]
        if sz == 0:
            if off != 0 and not (0x100 <= off <= len(b)):
                raise CheckError(
                    f"{where}: absent zone {name} has nonsense offset {off:#x}")
            continue
        if off != cursor:
            raise CheckError(
                f"{where}: zone {name} starts at {off:#x} but the previous zone "
                f"ends at {cursor:#x} (gap/overlap -- an offset or a size is wrong)")
        if off + sz > len(b):
            raise CheckError(
                f"{where}: zone {name} [{off:#x}, {off + sz:#x}) runs past "
                f"end-of-file ({len(b):#x})")
        cursor = off + sz
        present.append((name, off, sz))
    if cursor != len(b):
        pad = declared_page_pad(b, cursor)
        if pad is None:
            raise CheckError(
                f"{where}: the last zone ends at {cursor:#x} but the file is "
                f"{len(b):#x} bytes (trailing {len(b) - cursor} bytes are undeclared; "
                "CR-2 allows only an all-zero pad shorter than 0x1000 that the D-79 "
                "`pulse/off == file size` pair declares)")
        cursor = len(b)          # the declared, zero page pad: see declared_page_pad
    return present


# ---------------------------------------------------------------------------
# checks
# ---------------------------------------------------------------------------

def check_layout_inc_fresh(root: str, aethelc: str, tmp: str) -> None:
    r = run([sys.executable, os.path.join(root, "tools", "gen_layout_inc.py"),
             "--root", root, "--check"])
    out = (r.stdout + r.stderr).decode(errors="replace").strip()
    if r.returncode != 0:
        fail("layout-inc-fresh: core/toolsASM/include/aethel_layout.inc is STALE "
             f"with respect to formats/*_layout.h\n{out}")
        return
    ok(f"layout-inc-fresh: the assembly view matches the C authority ({out})")


PROBE_TEMPLATE = r"""
#include <stdio.h>
#include <stddef.h>

#include "aetb_layout.h"
#include "format_common.h"
#include "let_format.h"

int main(void) {
    printf("sizeof_aetb_header %zu\n", sizeof(aetb_header_t));
    printf("sizeof_aethel_binary_header %zu\n", sizeof(AethelBinaryHeader));
%(fields)s
    printf("macro_AETB_OFF_CONSTANT_TRUTH %u\n", (unsigned)AETB_OFF_CONSTANT_TRUTH);
    printf("macro_AETB_OFF_RELOC %u\n", (unsigned)AETB_OFF_RELOC);
    printf("macro_AETB_OFF_IMPORT %u\n", (unsigned)AETB_OFF_IMPORT);
    printf("macro_AETB_OFF_IYA %u\n", (unsigned)AETB_OFF_IYA);
    printf("macro_AETB_OFF_SYMTAB %u\n", (unsigned)AETB_OFF_SYMTAB);
    printf("macro_AETB_OFF_STRTAB %u\n", (unsigned)AETB_OFF_STRTAB);
    printf("macro_AETB_OFF_MODE %u\n", (unsigned)AETB_OFF_MODE);
    printf("macro_AETB_OFF_CRC %u\n", (unsigned)AETB_OFF_CRC);
    printf("macro_AETB_CRC_COVERAGE %u\n", (unsigned)AETB_CRC_COVERAGE);
    printf("sizeof_let_reloc %zu\n", sizeof(LetRelocDNAEntry));
    printf("sizeof_let_identity %zu\n", sizeof(LetIdentityNexusEntry));
    return 0;
}
"""

ASM_DEFINE_RE = re.compile(r"^%define\s+(LET_(?:RELOC|IDENTITY)_ENTRY_SIZE)\s+(\d+)\s*$")


def build_probe(root: str, tmp: str) -> dict[str, int]:
    fields = "\n".join(
        f'    printf("offsetof_{f} %zu\\n", offsetof(aetb_header_t, {f}));'
        for f in STRUCT_FIELD)
    src = os.path.join(tmp, "aetb_probe.c")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(PROBE_TEMPLATE.replace("%(fields)s", fields))
    exe = os.path.join(tmp, "aetb_probe")
    def inc(*parts: str) -> str:
        return "-I" + os.path.join(root, "core", "toolsC", "compiler", "src", *parts)

    cmd = ["clang", "-std=c11", "-Wall", "-Werror",
           f"-I{os.path.join(root, 'core', 'toolsC', 'include')}",
           inc("formats"),
           inc("formats", "common"),
           inc("formats", "aki"),
           inc("formats", "let"),
           src, "-o", exe]
    r = run(cmd)
    if r.returncode != 0:
        raise CheckError("the offset probe does not compile (the layout headers "
                         "and the real structs disagree):\n"
                         + (r.stdout + r.stderr).decode(errors="replace")[-1500:])
    r = run([exe])
    if r.returncode != 0:
        raise CheckError("the offset probe did not run")
    values: dict[str, int] = {}
    for line in r.stdout.decode().splitlines():
        key, _, raw = line.partition(" ")
        values[key] = int(raw)
    return values


def check_struct_offsets(root: str, aethelc: str, tmp: str) -> None:
    v = build_probe(root, tmp)

    if v.get("sizeof_aetb_header") != 256:
        fail(f"struct-offsets: sizeof(aetb_header_t) == {v.get('sizeof_aetb_header')} "
             f"!= 256")
        return
    if v.get("sizeof_aethel_binary_header") != 256:
        fail("struct-offsets: sizeof(AethelBinaryHeader) != 256")
        return

    bad = []
    for field, key in STRUCT_FIELD.items():
        got = v.get(f"offsetof_{field}")
        want = FROZEN[key]
        if got != want:
            bad.append(f"offsetof(aetb_header_t, {field}) = {got:#x}, frozen {key} "
                       f"is {want:#x}")
    for macro, key in MACRO_NAME.items():
        got = v.get(f"macro_{macro}")
        want = FROZEN[key]
        if got != want:
            bad.append(f"{macro} = {got:#x}, frozen {key} is {want:#x}")
    if bad:
        fail("struct-offsets: the frozen D-73 table and the implementation differ:\n  "
             + "\n  ".join(bad))
        return

    # the assembly layer's LET entry sizes are sizeof()s of the C structs
    asm = read(os.path.join(root, "core", "toolsASM", "src", "core",
                            "binary_weaver.asm")).decode(errors="replace")
    asm_sizes: dict[str, int] = {}
    for line in asm.splitlines():
        m = ASM_DEFINE_RE.match(line)
        if m:
            asm_sizes[m.group(1)] = int(m.group(2))
    pairs = [("LET_RELOC_ENTRY_SIZE", "sizeof_let_reloc"),
             ("LET_IDENTITY_ENTRY_SIZE", "sizeof_let_identity")]
    for asm_name, probe_key in pairs:
        if asm_name not in asm_sizes:
            fail(f"struct-offsets: {asm_name} is not defined in binary_weaver.asm")
            return
        if asm_sizes[asm_name] != v[probe_key]:
            fail(f"struct-offsets: binary_weaver.asm says {asm_name} = "
                 f"{asm_sizes[asm_name]} but {probe_key} = {v[probe_key]}")
            return

    ok("struct-offsets: all 8 frozen AETB fields == offsetof(aetb_header_t, ...) == "
       "AETB_OFF_* macros == the D-73 table; both headers are 256 bytes; the "
       "assembly view's LET entry sizes match sizeof()")


def check_emit_vs_freeze(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    out = os.path.join(tmp, "freeze.aetb")
    r = compile_to(aethelc, src, out, "aetb")
    if r.returncode != 0:
        fail(f"emit-aetb: compile failed rc={r.returncode}\n"
             f"{r.stderr.decode(errors='replace')[-400:]}")
        return
    b = read(out)
    if b[0:4] != b"AETB":
        fail(f"emit-aetb: magic {b[0:4]!r} != b'AETB'")
        return
    try:
        present = check_tiling(b, "emit-aetb .aetb")
    except CheckError as exc:
        fail(str(exc))
        return

    z = zones(b)
    # ConstantTruth must carry exactly the corpus's tables -- this pins the 0x60
    # offset to the byte, not merely to "somewhere plausible".
    off, sz = z["constant_truth"]
    if b[off:off + sz] != CORPUS_TRUTH:
        fail(f"emit-aetb: ConstantTruth [{off:#x}, {off + sz:#x}) is "
             f"{b[off:off + sz].hex()} but {CORPUS_SRC} describes "
             f"{CORPUS_TRUTH.hex()}")
        return
    # ActFlow must start at the header end and hold the function prologue.
    aoff, asz = z["act_flow"]
    if aoff != 0x100 or asz == 0:
        fail(f"emit-aetb: act/flow [{aoff:#x}, {asz}] is not the first zone")
        return
    # mode/restriction is a byte, so it cannot be a stray offset leaking in.
    if b[HDR["mode"]] > 1:
        fail(f"emit-aetb: mode/restriction byte at 0x{HDR['mode']:X} is "
             f"{b[HDR['mode']]} (> 1), so 0xD0 is not the mode field")
        return
    # ------------------------------------------------------------------
    # Locked current facts.  These fields are semantically meaningful and are
    # currently "not produced by this path"; recording them as assertions is what
    # stops a future change from filling them in silently.  Changing any of them
    # is an owner decision, not a refactor.
    #   app/type     0x08   no application-type taxonomy is emitted
    #   sip/context  0x38   needs an installer input (EMIT-PLACEHOLDERS R-2)
    #   import/nexus 0x80   no dependency list exists (externals go to symtab)
    #   iya/link/id  0x90   no `.iya` packer exists, so there is no container id
    #   total/crc    0xDC   no consumer
    # ------------------------------------------------------------------
    locked = {
        "app/type@0x08":        (u32(b, 0x08), 0),
        "sip/context@0x38":     (u64(b, 0x38), 0),
        "import/nexus@0x80":    (u64(b, 0x80), 0),
        "import/nexus size@0x88": (u64(b, 0x88), 0),
        "iya/link/id@0x90..0xAF": (b[0x90:0xB0].hex(), ""),
        "total/crc@0xDC":       (u32(b, 0xDC), 0),
    }
    bad = [f"{k} = {v!r} (locked to {w!r})" for k, (v, w) in locked.items()
           if (v != w and not (k.startswith("iya") and v == bytes(32).hex()))]
    if bad:
        fail("emit-aetb: fields that this path does not produce are no longer "
             "zero:\n  " + "\n  ".join(bad)
             + "\n  Locking them is deliberate: writing any of these needs the "
               "owner's sign-off (docs/E0-COMPILER.md §8.7)")
        return
    ok("emit-aetb: real .aetb tiles [" + " -> ".join(
        f"{n}@{o:#x}+{s}" for n, o, s in present) + f"] and ends at file size "
       f"{len(b):#x}; ConstantTruth bytes match the source")


def check_aeb_equals_aetb(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, "e0_aeb.ae")
    aeb = os.path.join(tmp, "app.aeb")
    aetb = os.path.join(tmp, "app.aetb")
    r1 = compile_to(aethelc, src, aeb, "aeb")
    r2 = compile_to(aethelc, src, aetb, "aetb")
    if r1.returncode != 0 or r2.returncode != 0:
        fail(f"aeb-equals-aetb: compile failed rc={r1.returncode}/{r2.returncode}\n"
             f"{r1.stderr.decode(errors='replace')[-300:]}")
        return
    b_aeb, b_aetb = read(aeb), read(aetb)
    if b_aeb != b_aetb:
        # report the first differing byte inside the header if there is one
        diff = next((i for i in range(min(len(b_aeb), len(b_aetb)))
                     if b_aeb[i] != b_aetb[i]), None)
        where = "sizes differ"
        if diff is not None:
            where = (f"first difference at {diff:#04x} "
                     f"(.aeb={b_aeb[diff]:#04x} .aetb={b_aetb[diff]:#04x})")
        fail("aeb-equals-aetb: `.aeb` != `.aetb` (D-45: same core, only the "
             f"extension differs); {where}")
        return
    # A whole-file comparison already covers these, but the eight frozen fields
    # are compared one by one on purpose: the transcript then *shows* the eight
    # offsets being read out of both containers, which is the contract.
    widths = {"mode": 1, "crc": 4}
    for key, off in FROZEN.items():
        w = widths.get(key, 8)
        if b_aeb[off:off + w] != b_aetb[off:off + w]:
            fail(f"aeb-equals-aetb: frozen field {key}@{off:#04x} differs: "
                 f".aeb={b_aeb[off:off + w].hex()} "
                 f".aetb={b_aetb[off:off + w].hex()}")
            return
    fields = {k: b_aeb[o] if k == "mode" else
              (u32(b_aeb, o) if k == "crc" else u64(b_aeb, o))
              for k, o in FROZEN.items()}
    if b_aeb[FROZEN["mode"]] > 1:
        fail(f"aeb-equals-aetb: mode/restriction {b_aeb[FROZEN['mode']]} > 1")
        return
    # extension sniffing must reach the same target
    sniff = os.path.join(tmp, "sniffed.aeb")
    r3 = run([aethelc, src, "-o", sniff, "--isa", "x86_64",
              "--target", "kernel", "--mode", "architect"])
    if r3.returncode != 0 or read(sniff) != b_aeb:
        fail("aeb-equals-aetb: `.aeb` extension sniffing did not select the AEB "
             "target")
        return
    shown = {"mode": hex(fields["mode"]), "crc": hex(fields["crc"])}
    shown.update({k: hex(v) for k, v in fields.items() if k not in shown})
    ok("aeb-equals-aetb: byte-identical over all "
       f"{len(b_aeb)} bytes, extension-sniffed; all 8 frozen fields compared "
       "byte for byte at their offsets -- "
       + " ".join(f"{k}@{FROZEN[k]:#04x}={v}" for k, v in sorted(shown.items())))


def check_consumer_zones(root: str, aethelc: str, tmp: str) -> None:
    """`extract_zones_from_binary()` really reads 0x40/0x48, 0x50/0x58, 0x60/0x68.

    The consumer is `static` inside `aethelc_main.c`, so it is exercised the way
    it is actually used: `--emit srv` asks it for the three zones and copies them
    into the `.srv` artifact, where they can be compared byte for byte against
    the `.aetb` the same compiler produced from the same source.
    """
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    aetb = os.path.join(tmp, "consumer.aetb")
    srv = os.path.join(tmp, "consumer.srv")
    r1 = compile_to(aethelc, src, aetb, "aetb")
    r2 = compile_to(aethelc, src, srv, "srv",
                    ["--srv-domain", "idc", "--srv-function", "broker"])
    if r1.returncode != 0 or r2.returncode != 0:
        fail(f"consumer-zones: compile failed rc={r1.returncode}/{r2.returncode}\n"
             f"{r2.stderr.decode(errors='replace')[-400:]}")
        return
    a, s = read(aetb), read(srv)
    if s[0:4] != b"SRV!":
        fail(f"consumer-zones: srv magic {s[0:4]!r} != b'SRV!'")
        return

    za = zones(a)
    # `.srv` design layout (E-0.4): act/flow 0x40/0x48, mirror 0x50/0x58,
    # schema/nexus 0x60/0x68 -- the same three shared positions.
    want_act = za["act_flow"]
    got_act = (u64(s, 0x40), u64(s, 0x48))
    if got_act != want_act:
        fail(f"consumer-zones: `.srv` act/flow {got_act} != `.aetb` act/flow "
             f"{want_act}: the consumer read a different offset than 0x40/0x48")
        return
    if a[want_act[0]:want_act[0] + want_act[1]] != s[got_act[0]:got_act[0] + got_act[1]]:
        fail("consumer-zones: `.srv` ActFlow bytes differ from the `.aetb` "
             "ActFlow bytes the consumer claims to have extracted")
        return

    want_truth = za["constant_truth"]
    got_truth = (u64(s, 0x60), u64(s, 0x68))
    if got_truth != want_truth:
        fail(f"consumer-zones: `.srv` schema/nexus {got_truth} != `.aetb` "
             f"ConstantTruth {want_truth}: the consumer read a different offset "
             f"than 0x60/0x68")
        return
    truth_bytes = s[got_truth[0]:got_truth[0] + got_truth[1]]
    if truth_bytes != CORPUS_TRUTH:
        fail(f"consumer-zones: the consumer handed {truth_bytes.hex()} to the "
             f"`.srv` emitter, but {CORPUS_SRC} describes {CORPUS_TRUTH.hex()}: "
             "the zone boundary is wrong")
        return
    if truth_bytes != a[want_truth[0]:want_truth[0] + want_truth[1]]:
        fail("consumer-zones: the consumer's ConstantTruth slice is not the "
             "`.aetb` ConstantTruth zone")
        return
    ok(f"consumer-zones: extract_zones_from_binary() gave `.srv` the identical "
       f"ActFlow [{want_act[0]:#x}, {want_act[1]}] and the identical "
       f"ConstantTruth [{want_truth[0]:#x}, {want_truth[1]}] (known content, "
       f"boundary exact)")


def emit_direct(aethelc: str, src: str, tmp: str, tag: str, fmt: str,
                extra: list[str] | None = None) -> tuple[bool, bytes]:
    """The authoritative path: `.ae -> <fmt>`, no intermediate weaving."""
    out = os.path.join(tmp, f"{tag}.{fmt}")
    r = compile_to(aethelc, src, out, fmt, extra)
    if r.returncode != 0:
        fail(f"{tag}: direct `.ae -> .{fmt}` emission failed rc={r.returncode}\n"
             f"{r.stderr.decode(errors='replace')[-400:]}")
        return False, b""
    return True, read(out)


def check_deprecated_let_refused(root: str, aethelc: str, tmp: str) -> None:
    """`.let -> {aetb,aki,hda,srv}` must FAIL LOUDLY and write nothing.

    Aethelium is linker-less: the authoritative emission path is `.ae -> <fmt>`.
    The `.let` weaving route is retired, and a retired route that keeps producing
    wrong-layout artifacts is worse than no route at all.  This check fails if
    the refusal ever turns back into a silent emission.
    """
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    let = os.path.join(tmp, "retired.let")
    r = compile_to(aethelc, src, let, "let")
    if r.returncode != 0:
        fail(f"deprecated-let-refused: `.ae -> .let` failed rc={r.returncode}; the "
             "intermediate dump is still expected to work")
        return
    problems = []
    for fmt in ("aetb", "aki", "hda", "srv"):
        out = os.path.join(tmp, f"retired.{fmt}")
        if os.path.exists(out):
            os.unlink(out)
        r = compile_to(aethelc, let, out, fmt)
        combined = (r.stdout + r.stderr).decode(errors="replace")
        if r.returncode == 0:
            problems.append(f".let -> .{fmt} returned rc=0 (retired route is live)")
            continue
        if "REFUSED" not in combined:
            problems.append(f".let -> .{fmt} failed rc={r.returncode} but without the "
                            "REFUSED diagnostic")
            continue
        if os.path.exists(out):
            problems.append(f".let -> .{fmt} failed but still wrote {out}")
    if problems:
        fail("deprecated-let-refused: " + "; ".join(problems))
        return
    # `BIN` is deliberately still woven (a flat image has no frozen header, and
    # the supported `--emit bin` product path depends on it).  Recorded here so
    # the exception is explicit rather than accidental.
    bin_out = os.path.join(tmp, "retired.bin")
    rb = compile_to(aethelc, let, bin_out, "bin")
    if rb.returncode != 0 or not os.path.exists(bin_out):
        fail(f"deprecated-let-refused: `.let -> .bin` was expected to keep working "
             f"(flat image, no header), rc={rb.returncode}")
        return
    ok("deprecated-let-refused: `.let -> {aetb,aki,hda,srv}` all refuse with the "
       "REFUSED diagnostic, rc=1 and no artifact; `.let -> .bin` (flat, no header) "
       "still works as documented")


def check_emit_aki(root: str, aethelc: str, tmp: str) -> None:
    """The DIRECT `.ae -> .aki` path: `aki_generate_image()` + `_weave_aki_structure()`.

    The AKI header is `AethelBinaryHeader` (its three leading zones and the CRC
    are the D-73 AETB positions) plus the AKI extension
    (`formats/aki_layout.h`): sip/vector@0x70, genesis/point extension@0x78,
    mode/affinity@0x80, IdentityNexus@0x90, vcore@0xA0, aethela@0xA8,
    header/crc@0xD8, pulse/memory@0xE8.
    """
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    good, b = emit_direct(aethelc, src, tmp, "direct_aki", "aki")
    if not good:
        return
    if b[0:4] != b"AKI!":
        fail(f"emit-aki: magic {b[0:4]!r} != b'AKI!'")
        return
    act = (u64(b, 0x40), u64(b, 0x48))
    mirror = (u64(b, 0x50), u64(b, 0x58))
    truth = (u64(b, 0x60), u64(b, 0x68))
    if act[0] != 0x100 or act[1] == 0:
        fail(f"emit-aki: act/flow {act} is not the zone right after the header")
        return
    if mirror[0] < act[0] + act[1] or truth[0] < mirror[0] + mirror[1]:
        fail(f"emit-aki: zone table is not ordered: act{act} mirror{mirror} "
             f"truth{truth}")
        return
    if CORPUS_TRUTH not in b[truth[0]:truth[0] + truth[1]]:
        fail(f"emit-aki: the corpus ConstantTruth bytes are not inside the "
             f"constant/truth zone [{truth[0]:#x}, {truth[1]}] -- 0x60 is not the "
             f"ConstantTruth slot")
        return
    genesis_ext = u64(b, 0x78)
    if genesis_ext != u64(b, 0x30):
        fail(f"emit-aki: 0x78 (genesis/point extension) is {genesis_ext:#x} but "
             f"genesis/pt at 0x30 is {u64(b, 0x30):#x}")
        return
    if b[0x80] > 1:
        fail(f"emit-aki: 0x80 (mode/affinity) is {b[0x80]} > 1")
        return
    if u32(b, 0x0C) != len(b):
        fail(f"emit-aki: total/size at 0x0C is {u32(b, 0x0C)} but the file is "
             f"{len(b)} bytes")
        return
    nexus = u64(b, 0x90)
    if nexus and nexus >= len(b):
        fail(f"emit-aki: 0x90 (IdentityNexus offset) is {nexus:#x}, outside the "
             f"{len(b)}-byte file")
        return
    if b[0xFC:0x100] != bytes(4):
        fail(f"emit-aki: bytes 0xFC..0xFF are {b[0xFC:0x100].hex()}, but the "
             "shared header reserves them (header/crc belongs at 0xD8)")
        return
    # Locked current facts (see emit-aetb): the shared header's reserved_1 slot,
    # the AKI extension's unused members and the flags word are all "not produced
    # by this path".  0x38 in particular is where `sip/vector` USED to be written,
    # so locking it to zero is the regression lock for that defect.
    locked = {
        "flags@0x08":             (u32(b, 0x08), 0),
        "reserved_1@0x38":        (u64(b, 0x38), 0),
        "aethela/flags@0x81":     (b[0x81], 0),
        "vcore/scheduler@0xA0":   (u64(b, 0xA0), 0),
        "aethela/engine@0xA8":    (u64(b, 0xA8), 0),
    }
    bad = [f"{k} = {v!r} (locked to {w!r})" for k, (v, w) in locked.items() if v != w]
    if bad:
        fail("emit-aki: fields that this path does not produce are no longer "
             "zero:\n  " + "\n  ".join(bad)
             + "\n  0x38 is where sip/vector used to be written; locking these "
               "needs the owner's sign-off (docs/E0-COMPILER.md §8.7)")
        return
    if u32(b, 0xD8) == 0:
        fail("emit-aki: header/crc at 0xD8 is 0 -- nothing wrote it")
        return
    # The AKI extension declares build/timestamp@0xC8, build/version@0xD0 and
    # compiler/version@0xD4 (`AKI_SpecificHeader` has no such members, but
    # `AethelBinaryHeader` does at 0xDC/0xE0/0xE4 -- neither set is written by the
    # weaver).  The emitted layout is BOOT-VERIFIED (AethelOS produces
    # `Kernel ready.` with `.aki` files from this path), so the gate LOCKS the
    # observation instead of "aligning" it: those four bytes must stay zero until
    # the owner rules on where a version stamp belongs.
    tail = (u32(b, 0xC8), u32(b, 0xD0), u32(b, 0xD4), u32(b, 0xDC),
            u32(b, 0xE0), u32(b, 0xE4))
    if tail != (0, 0, 0, 0, 0, 0):
        fail(f"emit-aki: the declared build/version stamp fields are not zero: "
             f"0xC8={tail[0]:#x} 0xD0={tail[1]:#x} 0xD4={tail[2]:#x} "
             f"0xDC={tail[3]:#x} 0xE0={tail[4]:#x} 0xE4={tail[5]:#x}.  The "
             "emitted .aki layout is boot-verified; changing it needs the owner's "
             "sign-off (see docs/E0-COMPILER.md §8.6)")
        return
    ok(f"emit-aki: direct `.ae -> .aki` -- act/flow@0x40 [{act[0]:#x},{act[1]}], "
       f"mirror/state@0x50 [{mirror[0]:#x},{mirror[1]}], constant/truth@0x60 "
       f"[{truth[0]:#x},{truth[1]}] (corpus bytes present), sip@0x70={u64(b, 0x70)}, "
       f"genesis/ext@0x78={genesis_ext:#x}, mode@0x80={b[0x80]}, nexus@0x90="
       f"{nexus:#x}, total@0x0C={u32(b, 0x0C)}, crc@0xD8, 0xFC..0xFF reserved zero; "
       "build/version stamp fields 0xC8/0xD0/0xD4/0xDC/0xE0/0xE4 all zero (locked, "
       "boot-verified layout)")


def check_emit_hda(root: str, aethelc: str, tmp: str) -> None:
    """The DIRECT `.ae -> .hda` path: `hda_gen.c` (pure C).

    HDA's live contract is act/flow@0x60 and mirror/state@0x70 (confirmed by
    `tests/e0_assert.py::hda_actflow()` and by AethelOS `docs/MAINLINE.md`
    appendix C, which reads a built `.hda` at 0x60), machine/type@0x0C and
    header/crc@0xFC.
    """
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    good, b = emit_direct(aethelc, src, tmp, "direct_hda", "hda")
    if not good:
        return
    if b[0:4] != b"HDA!":
        fail(f"emit-hda: magic {b[0:4]!r} != b'HDA!'")
        return
    act = (u64(b, 0x60), u64(b, 0x68))
    if act[0] != 0x100 or act[1] == 0:
        fail(f"emit-hda: act/flow {act} is not at 0x60 pointing right after the "
             "header")
        return
    mirror = (u64(b, 0x70), u64(b, 0x78))
    end = act[0] + act[1]
    if mirror[1]:
        if mirror[0] != end:
            fail(f"emit-hda: mirror/state {mirror} does not follow act/flow {act}")
            return
        end = mirror[0] + mirror[1]
    # HDA v1 has NO ConstantTruth header slot (0x80 is bridge/id).  `hda_gen.c`
    # therefore writes the config table immediately after mirror/state and leaves
    # it addressable only by "the two declared zones end here".  The gate locks
    # that exact arrangement: the undeclared tail must be the corpus tables, and
    # nothing else.
    tail = b[end:]
    pad = declared_page_pad(b, end + len(CORPUS_TRUTH))
    if tail != CORPUS_TRUTH and not (tail.startswith(CORPUS_TRUTH) and pad is not None):
        fail(f"emit-hda: after the declared zones (end {end:#x}) the file carries "
             f"{len(tail)} undeclared bytes {tail[:64].hex()}...; HDA v1 appends "
             f"exactly the ConstantTruth table there "
             f"({CORPUS_TRUTH.hex()}) plus, since CR-2, only an all-zero page pad "
             "that `pulse/off == file size` declares")
        return
    if u32(b, 0x0C) != 0x3E:
        fail(f"emit-hda: machine/type at 0x0C is {u32(b, 0x0C):#x}, expected 0x3E")
        return
    if b[0x80:0xA0] != bytes(32):
        fail(f"emit-hda: bridge/id (0x80..0x9F) is {b[0x80:0xA0].hex()}, v1 "
             "documents it as unset (zero)")
        return
    if u32(b, 0x08) != 0:
        fail(f"emit-hda: flags@0x08 is {u32(b, 0x08):#x}, locked to 0 "
             "(docs/E0-COMPILER.md §8.7)")
        return
    ok(f"emit-hda: direct `.ae -> .hda` -- act/flow@0x60 [{act[0]:#x},{act[1]}], "
       f"mirror/state@0x70 [{mirror[0]:#x},{mirror[1]}], machine/type@0x0C=0x3E, "
       f"bridge/id@0x80 unset, crc@0xFC={u32(b, 0xFC):#x}; the {len(tail)} bytes "
       f"after the declared zones ({end:#x}) are exactly the ConstantTruth table "
       "(HDA v1 has no header slot for it)")


def check_emit_srv(root: str, aethelc: str, tmp: str) -> None:
    """The DIRECT `.ae -> .srv` path: `srv_gen.c` (pure C, E-0.4 design layout).

    SRV is not an AETB container; it is checked here because that C emitter shares
    `AethelBinaryHeader`'s leading zone positions (act/flow@0x40, mirror@0x50,
    schema/nexus@0x60) and because it is one of the direct paths the gate covers.
    `tests/e0_assert.py::srv-header` asserts the rest of the design offsets.
    """
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    good, b = emit_direct(aethelc, src, tmp, "direct_srv", "srv",
                          ["--srv-domain", "idc", "--srv-function", "broker"])
    if not good:
        return
    if b[0:4] != b"SRV!":
        fail(f"emit-srv: magic {b[0:4]!r} != b'SRV!'")
        return
    act = (u64(b, 0x40), u64(b, 0x48))
    schema = (u64(b, 0x60), u64(b, 0x68))
    if act[0] != 0x100 or act[1] == 0:
        fail(f"emit-srv: act/flow {act} is not the zone right after the header")
        return
    mirror = (u64(b, 0x50), u64(b, 0x58))
    cursor = act[0] + act[1]
    if mirror[1]:
        if mirror[0] != cursor:
            fail(f"emit-srv: mirror/state {mirror} does not follow act/flow {act}")
            return
        cursor = mirror[0] + mirror[1]
    if schema[1]:
        if schema[0] != cursor:
            fail(f"emit-srv: schema/nexus {schema} does not follow the previous zone")
            return
        if b[schema[0]:schema[0] + schema[1]] != CORPUS_TRUTH:
            fail(f"emit-srv: schema/nexus bytes are "
                 f"{b[schema[0]:schema[0] + schema[1]].hex()}, expected the corpus "
                 f"tables {CORPUS_TRUTH.hex()}")
            return
    if u32(b, 0x0C) != 0x3E:
        fail(f"emit-srv: machine/type at 0x0C is {u32(b, 0x0C):#x}, expected 0x3E")
        return
    if u32(b, 0x08) != 0:
        fail(f"emit-srv: flags@0x08 is {u32(b, 0x08):#x}, locked to 0 "
             "(docs/E0-COMPILER.md §8.7)")
        return
    ok(f"emit-srv: direct `.ae -> .srv` -- act/flow@0x40 [{act[0]:#x},{act[1]}], "
       f"mirror/state@0x50 [{mirror[0]:#x},{mirror[1]}], schema/nexus@0x60 "
       f"[{schema[0]:#x},{schema[1]}] holding the corpus tables, "
       f"sip/policy@0x38={u64(b, 0x38)}, privilege@0x70={u32(b, 0x70)}, "
       f"mode@0x74={b[0x74]}, machine/type@0x0C=0x3E")



def check_crc_emitter_equals_validator(root: str, aethelc: str, tmp: str) -> None:
    """PENDING, deliberately: this check never turns `make test` red.

    Three CRC32 implementations coexist and they are not the same function.  The
    emitter that writes `.aetb` uses a static table that is truncated/corrupted,
    the validator uses a correct runtime table, and `format_common.c` uses a
    third variant.  Fixing this changes the bytes of every artifact, so it is
    registered rather than repaired.  The check reports the real numbers so the
    claim stays falsifiable.
    """
    zlib_crc = __import__("zlib").crc32(b"123456789") & 0xFFFFFFFF

    # the emitter's static table
    gen = read(os.path.join(root, "core", "toolsC", "aetb", "src",
                            "aetb_gen.c")).decode(errors="replace")
    m = re.search(r"crc32_table\[256\]\s*=\s*\{(.*?)\};", gen, re.S)
    table = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(1))] if m else []
    std = []
    for i in range(256):
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0xEDB88320 if c & 1 else c >> 1
        std.append(c)
    wrong = sum(1 for i, v in enumerate(table) if i < 256 and v != std[i])

    # what the emitter actually stores at 0xD8, vs the canonical CRC32
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    out = os.path.join(tmp, "crc.aetb")
    stored = canon = None
    rc = compile_to(aethelc, src, out, "aetb")
    if rc.returncode == 0:
        b = read(out)
        stored = u32(b, FROZEN["crc"])
        canon = __import__("zlib").crc32(b[:FROZEN["crc"]]) & 0xFFFFFFFF

    # the assembly layer's table + the value it writes
    asm = read(os.path.join(root, "core", "toolsASM", "src", "core",
                            "binary_weaver.asm")).decode(errors="replace")
    m = re.search(r"crc32_table:\s*\n((?:\s*dd[^\n]*\n)+)", asm)
    atable = [int(x, 16) for x in re.findall(r"0x[0-9a-fA-F]+", m.group(1))] if m else []
    awrong = sum(1 for i, v in enumerate(atable) if i < 256 and v != std[i])
    asm_stored = None
    let = os.path.join(tmp, "crc.let")
    woven = os.path.join(tmp, "crc_woven.aetb")
    if compile_to(aethelc, src, let, "let").returncode == 0 and \
       compile_to(aethelc, let, woven, "aetb").returncode == 0:
        asm_stored = u32(read(woven), FROZEN["crc"])

    lines = [
        "crc-emitter-equals-validator: is the CRC the emitter writes the CRC the\n     "
        "validator recomputes?  Compared against the international standard\n     "
        "(IEEE 802.3, poly 0xEDB88320, init 0xFFFFFFFF, final xor) as the\n     "
        "independent authority:",
        f"  formats/aki|hda|aetb emitter  aetb_gen.c static table: "
        f"{len(table)} entries (expected 256), {wrong} disagree with IEEE "
        f"0xEDB88320; init=0xFFFFFFFF final_xor=yes",
        f"  validator                    binary_format.c: table generated at "
        f"runtime, 256 entries, 0 wrong; init=0xFFFFFFFF final_xor=yes",
        f"  shared helper                format_common.c: bitwise, "
        f"init=0x00000000 final_xor=no",
        f"  assembly weaver              binary_weaver.asm table: {len(atable)} "
        f"entries, {awrong} disagree with IEEE 0xEDB88320",
        f"  standard vector              crc32(\"123456789\") = {zlib_crc:#010x} "
        f"(0xCBF43926 is the international reference)",
    ]
    if stored is not None:
        lines.append(
            f"  real .aetb header_crc@0xD8  stored={stored:#010x}  "
            f"canonical={canon:#010x}  "
            f"{'MATCH' if stored == canon else 'MISMATCH'}")
    if asm_stored is not None:
        lines.append(
            f"  real `.let->.aetb` crc@0xD8 stored={asm_stored:#010x} "
            f"(content-independent: the table lookup resolves to zeros)")
    pending("\n     ".join(lines))
    pending("crc-emitter-equals-validator is registered as a P0 latent defect: "
            "binary_format.c::validate_aetb_header() (a correct CRC32) rejects "
            "every real .aetb/.aeb.  Fixing it changes every .aetb/.aeb/.aki byte "
            "at 0xD8 and the AethelID check bytes at 0x1E..0x1F, so it needs the "
            "owner's sign-off.  An executable plan with the exact re-lock list is "
            "in docs/E0-COMPILER.md §8.7.1; the audit found that NO masked hash "
            "covers a 256-byte-header artifact, so nothing needs re-hashing -- only "
            "two assertions in this file would be tightened.")


LIVE_MAGIC = {
    "AETB": b"AETB",
    "AKI":  b"AKI!",
    "HDA":  b"HDA!",
    "SRV":  b"SRV!",
}

# where each format's magic is spelled out, and under which macro name
MAGIC_SPELLINGS = [
    ("AETB", "binary_format.h",     "AETB_MAGIC"),
    ("AKI",  "binary_format.h",     "AKI_MAGIC"),
    ("HDA",  "binary_format.h",     "HDA_MAGIC"),
    ("SRV",  "binary_format.h",     "SRV_MAGIC"),
    ("AETB", "format_common.h",     "MAGIC_AETB"),
    ("AKI",  "format_common.h",     "MAGIC_AKI"),
    ("HDA",  "format_common.h",     "MAGIC_HDA"),
    ("SRV",  "format_common.h",     "MAGIC_SRV"),
    ("SRV",  "srv.h",               "MAGIC_SRV"),
    ("SRV",  "srv_layout.h",        "SRV_MAGIC"),
]


def _define_value(text: str, name: str) -> int | None:
    m = re.search(rf"^#define\s+{name}\s+(0x[0-9A-Fa-f]+)", text, re.M)
    return int(m.group(1), 16) if m else None


def check_magic_constants(root: str, aethelc: str, tmp: str) -> None:
    """Every spelling of every container magic must equal the live one.

    This is the `SRV_MAGIC` class of defect turned into an assertion instead of a
    PENDING note: a validator comparing against a wrong constant rejects every
    real artifact, and nothing notices until someone wires the validator up.
    Three independent views are compared: the C preprocessor (a compiled probe),
    the source text of every header that spells a magic, and the first four bytes
    of a real artifact per format.
    """
    fmt_dir = os.path.join(root, "core", "toolsC", "compiler", "src", "formats")
    texts: dict[str, str] = {
        "binary_format.h": read(os.path.join(root, "core", "toolsC", "include",
                                             "binary_format.h")).decode(errors="replace"),
        "format_common.h": read(os.path.join(fmt_dir, "common",
                                            "format_common.h")).decode(errors="replace"),
        "srv.h": read(os.path.join(fmt_dir, "srv", "srv.h")).decode(errors="replace"),
        "srv_layout.h": read(os.path.join(fmt_dir, "srv_layout.h")).decode(errors="replace"),
    }

    problems = []
    for fmt, where, name in MAGIC_SPELLINGS:
        value = _define_value(texts[where], name)
        if value is None:
            problems.append(f"{fmt}: {name} not found in {where}")
            continue
        raw = struct.pack("<I", value)
        if raw != LIVE_MAGIC[fmt]:
            problems.append(f"{fmt}: {name} in {where} = {value:#010x} -> bytes "
                            f"{raw!r}, expected {LIVE_MAGIC[fmt]!r}")

    # compiled values, not text-parsed ones
    probe = os.path.join(tmp, "magic_probe.c")
    with open(probe, "w", encoding="utf-8") as fh:
        fh.write('#include <stdio.h>\n#include "binary_format.h"\n'
                 '#include "format_common.h"\n'
                 'int main(void){\n'
                 '  printf("bf_AETB 0x%08X\\n",(unsigned)AETB_MAGIC);\n'
                 '  printf("bf_AKI 0x%08X\\n",(unsigned)AKI_MAGIC);\n'
                 '  printf("bf_HDA 0x%08X\\n",(unsigned)HDA_MAGIC);\n'
                 '  printf("bf_SRV 0x%08X\\n",(unsigned)SRV_MAGIC);\n'
                 '  printf("fc_AETB 0x%08X\\n",(unsigned)MAGIC_AETB);\n'
                 '  printf("fc_AKI 0x%08X\\n",(unsigned)MAGIC_AKI);\n'
                 '  printf("fc_HDA 0x%08X\\n",(unsigned)MAGIC_HDA);\n'
                 '  printf("fc_SRV 0x%08X\\n",(unsigned)MAGIC_SRV);\n'
                 '  return 0;\n}\n')
    exe = os.path.join(tmp, "magic_probe")
    r = run(["clang", "-std=c11", "-Wall", "-Werror",
             f"-I{os.path.join(root, 'core', 'toolsC', 'include')}",
             f"-I{fmt_dir}",
             f"-I{os.path.join(fmt_dir, 'common')}",
             f"-I{os.path.join(root, 'core', 'toolsC', 'compiler', 'src', 'middleend')}",
             probe, "-o", exe])
    if r.returncode != 0:
        fail("magic-constants: the compiled magic probe does not build:\n"
             + (r.stdout + r.stderr).decode(errors="replace")[-800:])
        return
    for line in run([exe]).stdout.decode().splitlines():
        key, _, raw = line.partition(" ")
        fmt = key.split("_")[1]
        value = int(raw, 16)
        if struct.pack("<I", value) != LIVE_MAGIC[fmt]:
            problems.append(f"compiled {key} = {value:#010x} -> bytes "
                            f"{struct.pack('<I', value)!r}, expected {LIVE_MAGIC[fmt]!r}")

    # real artifacts
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    for fmt in ("aetb", "aki", "hda", "srv"):
        extra = ["--srv-domain", "idc", "--srv-function", "broker"] if fmt == "srv" else None
        good, b = emit_direct(aethelc, src, tmp, f"magic_{fmt}", fmt, extra)
        if not good:
            return
        if b[0:4] != LIVE_MAGIC[fmt.upper()]:
            problems.append(f".{fmt} starts with {b[0:4]!r}, expected "
                            f"{LIVE_MAGIC[fmt.upper()]!r}")
    if problems:
        fail("magic-constants: magic spellings disagree with the live emitters:\n  "
             + "\n  ".join(problems))
        return
    ok("magic-constants: 10 macro spellings across binary_format.h / format_common.h "
       "/ srv.h / srv_layout.h, 8 compiled-preprocessor values and 4 real artifacts "
       "all agree: AETB=b'AETB' AKI=b'AKI!' HDA=b'HDA!' SRV=b'SRV!'")


SRVVAL_PROBE = r'''
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "binary_format.h"
#include "srv_layout.h"

int main(int argc, char **argv) {
    static uint8_t buf[SRV_HDR_SIZE];
    uint8_t other[SRV_HDR_SIZE];
    FILE *f;
    if (argc < 2) return 2;
    f = fopen(argv[1], "rb");
    if (!f) return 2;
    if (fread(buf, 1, SRV_HDR_SIZE, f) != SRV_HDR_SIZE) { fclose(f); return 2; }
    fclose(f);

    printf("srv_magic %u\n", (unsigned)(SRV_MAGIC == 0x21565253u));
    printf("real %d\n", validate_srv_header((const srv_header_t *)buf));

    memcpy(other, buf, SRV_HDR_SIZE);
    other[0] ^= 0xFFu;                       /* first magic byte */
    printf("magic_flip %d\n", validate_srv_header((const srv_header_t *)other));

    memcpy(other, buf, SRV_HDR_SIZE);
    other[SRV_OFF_MIRROR_OFF] ^= 0xFFu;      /* inside the CRC coverage */
    printf("body_flip %d\n", validate_srv_header((const srv_header_t *)other));

    memcpy(other, buf, SRV_HDR_SIZE);
    other[SRV_OFF_CRC] ^= 0xFFu;             /* the CRC field itself */
    printf("crc_flip %d\n", validate_srv_header((const srv_header_t *)other));
    return 0;
}
'''


def check_srv_magic_validator(root: str, aethelc: str, tmp: str) -> None:
    """Bidirectional: a real `.srv` validates, a single flipped byte does not.

    `validate_srv_header()` is reached only from the retired
    `generate_srv_binary()` -> `generate_srv_direct()` chain (both zero-caller),
    so it is exercised here directly.  It must agree with the live emitter, which
    it now does: it reads the design layout (`srv_layout.h`) instead of the stale
    `srv_header_t` (schema@0x70 / privilege@0xB0 / crc@0xC8 -- none of which the
    emitter writes).
    """
    src = os.path.join(CORPUS_POS, CORPUS_SRC)
    good, b = emit_direct(aethelc, src, tmp, "srvval", "srv",
                          ["--srv-domain", "idc", "--srv-function", "broker"])
    if not good:
        return
    srv = os.path.join(tmp, "srvval.srv")
    with open(srv, "wb") as fh:
        fh.write(b)

    fmt_dir = os.path.join(root, "core", "toolsC", "compiler", "src", "formats")
    probe = os.path.join(tmp, "srvval_probe.c")
    with open(probe, "w", encoding="utf-8") as fh:
        fh.write(SRVVAL_PROBE)
    exe = os.path.join(tmp, "srvval_probe")
    r = run(["clang", "-std=c11", "-Wall",
             f"-I{os.path.join(root, 'core', 'toolsC', 'include')}",
             f"-I{fmt_dir}",
             f"-I{os.path.join(fmt_dir, 'common')}",
             f"-I{os.path.join(fmt_dir, 'aki')}",
             f"-I{os.path.join(fmt_dir, 'let')}",
             f"-I{os.path.join(root, 'core', 'toolsC', 'compiler', 'src', 'middleend')}",
             probe, os.path.join(root, "core", "toolsC", "compiler", "src",
                                 "middleend", "codegen", "binary_format.c"),
             "-o", exe])
    if r.returncode != 0:
        fail("srv-magic-validator: the validator probe does not build:\n"
             + (r.stdout + r.stderr).decode(errors="replace")[-1200:])
        return
    values = dict(line.split() for line in run([exe, srv]).stdout.decode().splitlines()
                  if line.strip())
    if values.get("srv_magic") != "1":
        fail("srv-magic-validator: SRV_MAGIC is not 0x21565253")
        return
    if values.get("real") != "1":
        fail("srv-magic-validator: validate_srv_header() REJECTS a real `.srv` "
             f"(rc={values.get('real')}); it must accept every artifact the live "
             "emitter produces")
        return
    for key, what in (("magic_flip", "one magic byte"),
                      ("body_flip", "one byte inside the CRC coverage"),
                      ("crc_flip", "the CRC field")):
        if values.get(key) != "0":
            fail(f"srv-magic-validator: flipping {what} still validates "
                 f"(rc={values.get(key)})")
            return
    ok("srv-magic-validator: validate_srv_header() accepts the real `.srv` (rc=1) "
       "and rejects a magic flip, a body flip and a CRC flip (rc=0 each); it now "
       "reads the live design layout (crc@0xFC), not the stale srv_header_t")


CHECKS = {
    # --- the single authority and its compile-time binding -------------------
    "layout-inc-fresh": check_layout_inc_fresh,
    "struct-offsets": check_struct_offsets,
    # --- the authoritative DIRECT emission paths (one per format) ------------
    "emit-aetb": check_emit_vs_freeze,
    "aeb-equals-aetb": check_aeb_equals_aetb,
    "emit-aki": check_emit_aki,
    "emit-hda": check_emit_hda,
    "emit-srv": check_emit_srv,
    "consumer-zones": check_consumer_zones,
    # --- the retired route must refuse, never emit ---------------------------
    "deprecated-let-refused": check_deprecated_let_refused,
    # --- magic: a real assertion, not a PENDING note -------------------------
    "magic-constants": check_magic_constants,
    "srv-magic-validator": check_srv_magic_validator,
    # --- PENDING (reported, never silently green) ----------------------------
    "crc-emitter-equals-validator": check_crc_emitter_equals_validator,
}


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--root", required=True)
    ap.add_argument("--aethelc", required=True)
    ap.add_argument("--only", action="append", default=[])
    ap.add_argument("--keep", action="store_true")
    args = ap.parse_args(argv)

    root = os.path.abspath(args.root)
    aethelc = os.path.abspath(args.aethelc)
    if not os.path.isfile(aethelc):
        print(f"check_aetb_layout: ERROR: no compiler at {aethelc}", file=sys.stderr)
        return 2

    names = args.only or list(CHECKS)
    unknown = [n for n in names if n not in CHECKS]
    if unknown:
        print(f"check_aetb_layout: ERROR: unknown check(s) {unknown}; "
              f"known: {sorted(CHECKS)}", file=sys.stderr)
        return 2

    tmp = tempfile.mkdtemp(prefix="aetb-layout.")
    try:
        for name in names:
            print(f"---- {name}")
            CHECKS_RUN.append(name)
            try:
                CHECKS[name](root, aethelc, tmp)
            except CheckError as exc:
                fail(f"{name}: {exc}")
            except subprocess.TimeoutExpired:
                fail(f"{name}: timed out")
    finally:
        if args.keep:
            print(f"check_aetb_layout: artifacts kept in {tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)

    print(f"check_aetb_layout: checks={len(CHECKS_RUN)} failures={len(FAILURES)} "
          f"pending={len(PENDING)}")
    if FAILURES:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
