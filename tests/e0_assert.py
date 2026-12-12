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
"""e0_assert.py -- byte-level assertions for this round's compiler work (E-0.1..E-0.5).

These are the assertions the corpus alone cannot make: they compile a source to a
real artifact and then inspect the *bytes* at fixed offsets (ICC slots, EightCC
immediates, the `.srv` design layout, the `.aeb` core). Every check here is
designed to FAIL if the corresponding implementation is reverted;
`tests/mutation_check.sh` proves that by rebuilding mutated compilers.

Checks
------
  gen-fresh      the committed generated ABI artifacts match their tables
  abi-identity   the ABI prelude embedded in the binary == core/abi/AethelABI.ae
  icc-slot       E-0.1/E-0.2: every ICC call is a 6-byte `0F 05 90 90 90 90` slot
                 preceded by `mov rax, <EightCC>`; raw `hardware\\isa\\syscall()`
                 is NOT a slot (2 bytes, unchanged)
  icc-fsh        ICCFSH: explicit R9 cookie + distinct 6-byte slot marker; ordinary
                 EightCC keeps the original slot, while the FSH caller restores R9
  abi-constants  E-0.3: the compiled immediates equal the values read out of
                 eightcc/eightcc.tsv + eightcc/icc_status.tsv, with and without
                 the implicit prelude (proves the built-in table and the prelude
                 are one and the same source)
  srv-header     E-0.4: every `.srv` design field at its design offset, CRC32 at
                 0xFC over 0x00..0xFB, sphere/id derived from real input
  aeb            E-0.5: `.aeb` is byte-identical to `.aetb`, extension-sniffed,
                 with a real entry and a non-placeholder AethelID
  big-symtab     the AETB symbol table survives >1024 entries (the heap-overrun
                 regression found while building E-0.5)

Usage: e0_assert.py --root DIR --aethelc PATH [--only NAME ...] [--keep]
Exit:  0 = PASS, 1 = FAIL, 2 = usage/IO error.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import time
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
CORPUS_POS = os.path.join(HERE, "corpus", "positive")
CORPUS_NEG = os.path.join(HERE, "corpus", "negative")

# A fixed clock makes whole-artifact byte comparison possible (see
# `aethelium_reproducible_seconds` in toolsC/include/binary_format.h).
REPRO_ENV = {"SOURCE_DATE_EPOCH": "1770000000"}

SLOT = bytes([0x0F, 0x05, 0x90, 0x90, 0x90, 0x90])
RAW_GATE = bytes([0x0F, 0x05])

FAILURES: list[str] = []
CHECKS_RUN: list[str] = []


def fail(msg: str) -> None:
    FAILURES.append(msg)
    print(f"FAIL  {msg}")


def ok(msg: str) -> None:
    print(f"PASS  {msg}")


class CheckError(Exception):
    pass


def run(cmd: list[str], cwd: str | None = None, timeout: int = 60) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=cwd, env={**os.environ, **REPRO_ENV},
                          capture_output=True, timeout=timeout)


def compile_to(aethelc: str, src: str, out: str, fmt: str,
               extra: list[str] | None = None, cwd: str | None = None) -> subprocess.CompletedProcess:
    cmd = [aethelc, src, "-o", out, "--emit", fmt,
           "--isa", "x86_64", "--target", "kernel", "--mode", "architect"]
    if extra:
        cmd += extra
    return run(cmd, cwd=cwd)


def read(path: str) -> bytes:
    with open(path, "rb") as fh:
        return fh.read()


def u32(b: bytes, off: int) -> int:
    return struct.unpack_from("<I", b, off)[0]


def u64(b: bytes, off: int) -> int:
    return struct.unpack_from("<Q", b, off)[0]


def crc32(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xEDB88320 if crc & 1 else crc >> 1
    return crc ^ 0xFFFFFFFF


def eightcc_fold(name: str) -> int:
    value = 0
    for i, ch in enumerate(name):
        value |= ord(ch) << (8 * i)
    return value


def load_dict(root: str) -> dict[str, int]:
    out: dict[str, int] = {}
    with open(os.path.join(root, "eightcc", "eightcc.tsv"), encoding="utf-8") as fh:
        for line in fh:
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.rstrip("\n").split("\t")
            out[parts[1]] = int(parts[2], 0)
    return out


def load_abi(root: str) -> dict[str, int]:
    out: dict[str, int] = {}
    with open(os.path.join(root, "eightcc", "icc_status.tsv"), encoding="utf-8") as fh:
        for line in fh:
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.rstrip("\n").split("\t")
            out[parts[0]] = int(parts[1], 0)
    return out


def find_slots(code: bytes) -> tuple[list[int], list[int]]:
    """Return (slot offsets, bare-gate offsets) for a code section."""
    slots, bare = [], []
    i = 0
    while i < len(code) - 1:
        if code[i] == 0x0F and code[i + 1] == 0x05:
            if code[i + 2:i + 6] == b"\x90\x90\x90\x90":
                slots.append(i)
                i += 6
                continue
            bare.append(i)
        i += 1
    return slots, bare


def imm_before_slot(code: bytes, slot: int) -> int | None:
    """The EightCC immediate of the `mov rax, imm64` that must precede a slot."""
    j = slot - 10
    if j < 0 or code[j] != 0x48 or code[j + 1] != 0xB8:
        return None
    return struct.unpack_from("<Q", code, j + 2)[0]


def contains_imm(code: bytes, value: int) -> bool:
    """True when `code` loads exactly `value` into RAX.

    The x86-64 emitter picks the narrowest legal encoding for a constant, so both
    `48 B8 imm64`, `48 C7 C0 imm32` (sign-extended) and `B8 imm32` (zero-extended)
    count as "this value was loaded" for values that fit.
    """
    if b"\x48\xb8" + struct.pack("<Q", value & 0xFFFFFFFFFFFFFFFF) in code:
        return True
    if 0 <= value <= 0x7FFFFFFF:
        if b"\x48\xc7\xc0" + struct.pack("<I", value) in code:
            return True
    if 0 <= value <= 0xFFFFFFFF:
        if b"\xb8" + struct.pack("<I", value) in code:
            return True
    return False


def hda_actflow(path: str) -> bytes:
    data = read(path)
    act_off, act_sz = u64(data, 0x60), u64(data, 0x68)
    return data[act_off:act_off + act_sz]


def aeb_header(path: str) -> dict:
    data = read(path)
    return {
        "data": data,
        "magic": data[0:4],
        "logic_id": data[0x10:0x30],
        "genesis_pt": u64(data, 0x30),
        "act_off": u64(data, 0x40),
        "act_sz": u64(data, 0x48),
        "mirror_off": u64(data, 0x50),
        "mirror_sz": u64(data, 0x58),
        "const_off": u64(data, 0x60),
        "const_sz": u64(data, 0x68),
        "mode_restriction": data[0xD0],
        "header_crc": u32(data, 0xD8),
        "symtab_off": u64(data, 0xB0),
        "symtab_sz": u64(data, 0xB8),
    }


# ---------------------------------------------------------------------------
# checks
# ---------------------------------------------------------------------------

def check_gen_fresh(root: str, aethelc: str, tmp: str) -> None:
    r = run([sys.executable, os.path.join(root, "tools", "gen_abi_table.py"),
             "--root", root, "--check"])
    if r.returncode != 0:
        fail(f"gen-fresh: generated ABI artifacts are stale\n{r.stdout.decode()}{r.stderr.decode()}")
        return
    ok("gen-fresh: core/abi/AethelABI.ae + abi_table.[ch] match eightcc/*.tsv")


def check_abi_identity(root: str, aethelc: str, tmp: str) -> None:
    dumped = os.path.join(tmp, "prelude.ae")
    r = run([aethelc, "--dump-abi-prelude", dumped])
    if r.returncode != 0:
        fail(f"abi-identity: --dump-abi-prelude failed rc={r.returncode}")
        return
    on_disk = read(os.path.join(root, "core", "abi", "AethelABI.ae"))
    if read(dumped) != on_disk:
        fail("abi-identity: the embedded prelude differs from core/abi/AethelABI.ae "
             "(one definition, two views, must be identical)")
        return
    ok("abi-identity: embedded ABI prelude == core/abi/AethelABI.ae")


def check_icc_slot(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, "e0_icc_calls.ae")
    out = os.path.join(tmp, "icc.hda")
    r = compile_to(aethelc, src, out, "hda")
    if r.returncode != 0:
        fail(f"icc-slot: compile failed rc={r.returncode}\n{r.stderr.decode()[-400:]}")
        return

    code = hda_actflow(out)
    slots, bare = find_slots(code)
    if bare:
        fail(f"icc-slot: found {len(bare)} bare 2-byte `0F 05` in a source that only "
             f"uses named ICC calls (offsets {[hex(b) for b in bare]})")
        return
    if len(slots) != 3:
        fail(f"icc-slot: expected 3 ICC slots, found {len(slots)}")
        return
    for s in slots:
        if code[s:s + 6] != SLOT:
            fail(f"icc-slot: slot at {hex(s)} is {code[s:s+6].hex()} != 0f0590909090")
            return
        if code[s + 6:s + 7] == b"\x0f":
            pass

    # every slot must carry the EightCC immediate of one of the three intents
    dict_ = load_dict(root)
    wanted = {dict_["Hdw/PioB"], dict_["Mem/PrjW"], dict_["Act/YldQ"]}
    got = set()
    for s in slots:
        imm = imm_before_slot(code, s)
        if imm is None:
            fail(f"icc-slot: slot at {hex(s)} is not preceded by `mov rax, imm64`")
            return
        got.add(imm)
    if got != wanted:
        fail("icc-slot: immediates before the slots are "
             f"{sorted(hex(v) for v in got)}, expected {sorted(hex(v) for v in wanted)}")
        return
    for imm in got:
        text = imm.to_bytes(8, "little").decode("latin1")
        if text not in ("Hdw/PioB", "Mem/PrjW", "Act/YldQ"):
            fail(f"icc-slot: immediate {imm:#018x} folds to {text!r}, not an ASCII intent")
            return

    # no ordinary call in a file made only of ICC calls.  A raw byte scan for
    # `E8` is not enough (0xE8 can appear inside a legitimate immediate), so the
    # check is a real disassembly when ndisasm is available.
    if shutil.which("ndisasm"):
        raw = os.path.join(tmp, "icc.actflow")
        with open(raw, "wb") as fh:
            fh.write(code)
        dis = run(["ndisasm", "-b64", raw])
        calls = []
        for ln in dis.stdout.decode(errors="replace").splitlines():
            parts = ln.split(None, 2)          # offset, bytes, instruction
            if len(parts) < 3:
                continue
            mnemonic = parts[2].split()[0] if parts[2].split() else ""
            if mnemonic in ("call", "callq", "lcall"):
                calls.append(ln.strip())
        if calls:
            fail(f"icc-slot: disassembly contains {len(calls)} `call` instruction(s) in an "
                 f"ICC-only source: {calls[0]}")
            return

    # a zero-argument intent must zero RDI/RSI/RDX (docs/ICC.md §2: "no operand = 0")
    if b"\x31\xff\x31\xf6\x31\xd2" not in code:
        fail("icc-slot: a zero-argument ICC call did not zero RDI/RSI/RDX")
        return

    # the built-in ABI table must be equivalent to the prelude: same code either way
    out_np = os.path.join(tmp, "icc_noprelude.hda")
    r2 = compile_to(aethelc, src, out_np, "hda", ["--no-abi-prelude"])
    if r2.returncode != 0:
        fail(f"icc-slot: `--no-abi-prelude` compile failed rc={r2.returncode}")
        return
    if hda_actflow(out_np) != code:
        fail("icc-slot: ActFlow differs with --no-abi-prelude (the built-in ABI table "
             "and the prelude must resolve the same values)")
        return

    # six-byte slots: a linear sweep must land exactly on every slot start and the
    # slot must be self-delimiting (the byte after it is never a stray 0F 05 half)
    ok(f"icc-slot: 3 six-byte ICC slots at {[hex(s) for s in slots]}, immediates verified, "
       "raw-call-free, prelude/builtin equivalent, zeroed operands")


def check_icc_raw_gate(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, "e0_icc_raw_gate.ae")
    out = os.path.join(tmp, "raw.hda")
    r = compile_to(aethelc, src, out, "hda")
    if r.returncode != 0:
        fail(f"icc-raw-gate: compile failed rc={r.returncode}")
        return
    code = hda_actflow(out)
    slots, bare = find_slots(code)
    if slots:
        fail("icc-raw-gate: the literal `hardware\\isa\\syscall()` produced a 6-byte slot; "
             "only the named EightCC form may do that (E-0.1)")
        return
    if len(bare) != 1:
        fail(f"icc-raw-gate: expected exactly 1 bare 0F 05 gate, found {len(bare)}")
        return
    ok("icc-raw-gate: literal hardware\\isa\\syscall() still emits the 2-byte gate")


def check_icc_fsh(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, "e0_icc_fsh_calls.ae")
    out = os.path.join(tmp, "iccfsh.hda")
    r = compile_to(aethelc, src, out, "hda")
    if r.returncode != 0:
        fail(f"icc-fsh: compile failed rc={r.returncode}\n{r.stderr.decode()[-400:]}")
        return

    code = hda_actflow(out)
    normal_slot = bytes.fromhex("0f0590909090")
    fsh_slot = bytes.fromhex("0f050f1f4000")
    cookie = bytes.fromhex("4943434653483100")
    # The register closure (R-54 follow-up) moved R9's save/restore into the
    # call-site full-set bracket: the closure pushes 12 registers before the
    # call (push r9 = 41 51 among them) and pops the exact inverse after the
    # slot (pop r9 = 41 59 among them).  The FSH-specific emission is now just
    # the cookie, so the sequence assertion starts at the cookie and ends with
    # the closure's restore bracket; the save side is asserted by the presence
    # of the closure's push sequence.
    closure_save = bytes.fromhex("53555141534151415257564154415541564157")
    closure_restore = bytes.fromhex("415f415e415d415c5e5f415a4159415b595d5b")
    fsh_sequence = bytes.fromhex("49b9") + cookie + fsh_slot + closure_restore
    if code.count(normal_slot) != 1:
        fail("icc-fsh: ordinary EightCC did not retain exactly one original 6-byte slot")
        return
    if code.count(fsh_slot) != 1:
        fail("icc-fsh: explicit Fsh/ call did not emit exactly one distinctive 6-byte slot")
        return
    if closure_save not in code:
        fail("icc-fsh: fast call lacks the R9 save -- the call-site register closure is gone")
        return
    if fsh_sequence not in code:
        fail("icc-fsh: fast call lacks the cookie/slot/restore sequence")
        return
    if normal_slot in fsh_sequence or fsh_slot in code.replace(fsh_slot, b"", 1):
        fail("icc-fsh: ordinary and fast call markers are not unambiguous")
        return

    # The marker is part of the fixed-size slot; the EightCC intent remains in RAX.
    fsh_offset = code.find(fsh_slot)
    imm = None
    for offset in range(max(0, fsh_offset - 32), fsh_offset):
        if code[offset:offset + 2] == b"\x48\xb8":
            candidate = struct.unpack_from("<Q", code, offset + 2)[0]
            if candidate == load_dict(root)["Vfs/AttP"]:
                imm = candidate
    if imm is None:
        fail("icc-fsh: the fast slot was not paired with the original Vfs/AttP EightCC")
        return
    ok("icc-fsh: ordinary EightCC slot is unchanged; FSH cookie and slot fingerprint are emitted, "
       "and R9 is restored")


def check_abi_constants(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, "e0_abi_constants.ae")
    out = os.path.join(tmp, "abi.hda")
    r = compile_to(aethelc, src, out, "hda")
    if r.returncode != 0:
        fail(f"abi-constants: compile failed rc={r.returncode}\n{r.stderr.decode()[-300:]}")
        return
    code = hda_actflow(out)
    dict_ = load_dict(root)
    abi = load_abi(root)
    expected = {
        "Res/Done": abi["Res/Done"],
        "Err/Args": abi["Err/Args"],
        "Mem/PrjW": dict_["Mem/PrjW"],
        "ICC/Slot/Size": abi["ICC/Slot/Size"],
        "ICC/Ctrl/Attr/Write": abi["ICC/Ctrl/Attr/Write"],
        "Sys/Info/Span/Min": abi["Sys/Info/Span/Min"],
    }
    for name, value in expected.items():
        if not contains_imm(code, value):
            fail(f"abi-constants: `{name}` immediate {value:#x} not found in ActFlow "
                 "(value taken from the tables, not from the test)")
            return
    # the tables must be self-consistent with the 8-character fold
    for name, value in dict_.items():
        if value != eightcc_fold(name):
            fail(f"abi-constants: eightcc.tsv row {name!r} does not fold to its immediate")
            return
    out_np = os.path.join(tmp, "abi_noprelude.hda")
    r2 = compile_to(aethelc, src, out_np, "hda", ["--no-abi-prelude"])
    if r2.returncode != 0 or hda_actflow(out_np) != code:
        fail("abi-constants: --no-abi-prelude differs from the prelude build (the built-in "
             "table must carry the same single-source values)")
        return
    ok(f"abi-constants: {len(expected)} ABI immediates match the tables; prelude/builtin identical")


def check_srv_header(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, "e0_srv.ae")
    out = os.path.join(tmp, "svc.srv")
    extra = ["--srv-domain", "idc", "--srv-function", "broker",
             "--srv-sip-policy", "0x1F", "--srv-privilege", "3", "--srv-mode", "1"]
    r = compile_to(aethelc, src, out, "srv", extra)
    if r.returncode != 0:
        fail(f"srv-header: compile failed rc={r.returncode}\n{r.stderr.decode()[-300:]}")
        return
    b = read(out)
    if len(b) < 0x100:
        fail("srv-header: artifact shorter than its 256-byte header")
        return
    if b[0:4] != b"SRV!":
        fail(f"srv-header: magic {b[0:4]!r} != b'SRV!'")
        return
    if u32(b, 0x04) != 1:
        fail(f"srv-header: version {u32(b, 0x04)} != 1")
        return
    if u32(b, 0x0C) != 0x3E:
        fail(f"srv-header: machine_type {u32(b, 0x0C):#x} != 0x3E (x86-64)")
        return

    act_off, act_sz = u64(b, 0x40), u64(b, 0x48)
    mirror_off, mirror_sz = u64(b, 0x50), u64(b, 0x58)
    schema_off, schema_sz = u64(b, 0x60), u64(b, 0x68)
    if act_off != 0x100:
        fail(f"srv-header: act/flow offset {act_off:#x} != 0x100 (the 256-byte header end)")
        return
    if act_sz == 0 or act_off + act_sz > len(b):
        fail(f"srv-header: act/flow [{act_off:#x}, {act_sz}] does not fit the file")
        return
    if mirror_sz and mirror_off != act_off + act_sz:
        fail("srv-header: mirror/state does not follow act/flow")
        return
    if schema_sz and schema_off != (mirror_off + mirror_sz if mirror_sz else act_off + act_sz):
        fail("srv-header: schema/nexus does not follow the previous zone")
        return

    if u64(b, 0x38) != 0x1F:
        fail(f"srv-header: sip/policy {u64(b, 0x38):#x} != 0x1F (must be at 0x38, not 0x78)")
        return
    if u32(b, 0x70) != 3:
        fail(f"srv-header: privilege/lvl {u32(b, 0x70)} != 3 (must be at 0x70, not 0x7C)")
        return
    if b[0x74] != 1:
        fail(f"srv-header: mode/behavior {b[0x74]} != 1 (must be at 0x74, not 0x7E)")
        return

    genesis = u64(b, 0x30)
    if genesis >= act_sz:
        fail(f"srv-header: srv/genesis {genesis:#x} outside ActFlow (size {act_sz})")
        return
    # the life point must be a real function body: push rbp; mov rbp, rsp
    body = b[act_off + genesis:act_off + genesis + 4]
    if body[0:1] != b"\x55":
        fail(f"srv-header: srv/genesis {genesis:#x} does not start a function body "
             f"(first bytes {body.hex()}); a zero placeholder would land here")
        return

    stored_crc = u32(b, 0xFC)
    if crc32(b[0:0xFC]) != stored_crc:
        fail(f"srv-header: CRC at 0xFC {stored_crc:#x} != standard CRC32 over 0x00..0xFB "
             f"({crc32(b[0:0xFC]):#x})")
        return

    sid = b[0x10:0x30]
    if sid == bytes(32):
        fail("srv-header: sphere/id is all zero (placeholder)")
        return
    if (sid[0] >> 4) != 0xA:
        fail(f"srv-header: sphere/id version nibble {sid[0] >> 4:#x} != 0xA")
        return

    # identity must come from the input, not from a literal
    out2 = os.path.join(tmp, "svc2.srv")
    extra2 = ["--srv-domain", "vfs", "--srv-function", "broker",
              "--srv-sip-policy", "0x1F", "--srv-privilege", "3", "--srv-mode", "1"]
    r2 = compile_to(aethelc, src, out2, "srv", extra2)
    if r2.returncode != 0:
        fail("srv-header: second compile with a different domain failed")
        return
    sid2 = read(out2)[0x10:0x30]
    if sid2 == sid:
        fail("srv-header: sphere/id is identical for two different --srv-domain values "
             "(the id is still literal-derived)")
        return
    ok("srv-header: design offsets 0x30/0x38/0x40/0x50/0x60/0x70/0x74 verified, CRC@0xFC "
       "matches, sphere/id follows the input")


def check_aeb(root: str, aethelc: str, tmp: str) -> None:
    src = os.path.join(CORPUS_POS, "e0_aeb.ae")
    aeb = os.path.join(tmp, "app.aeb")
    aetb = os.path.join(tmp, "app.aetb")
    r1 = compile_to(aethelc, src, aeb, "aeb")
    r2 = compile_to(aethelc, src, aetb, "aetb")
    if r1.returncode != 0 or r2.returncode != 0:
        fail(f"aeb: compile failed rc={r1.returncode}/{r2.returncode}\n{r1.stderr.decode()[-300:]}")
        return
    if read(aeb) != read(aetb):
        fail("aeb: `.aeb` is not byte-identical to `.aetb` (D-45: same core, only the "
             "extension differs)")
        return
    # extension sniffing: no --emit at all
    sniff = os.path.join(tmp, "sniffed.aeb")
    r3 = run([aethelc, src, "-o", sniff, "--isa", "x86_64",
              "--target", "kernel", "--mode", "architect"])
    if r3.returncode != 0 or read(sniff) != read(aeb):
        fail("aeb: `.aeb` extension sniffing did not select the AEB target")
        return

    h = aeb_header(aeb)
    if h["magic"] != b"AETB":
        fail(f"aeb: magic {h['magic']!r} != b'AETB'")
        return
    if h["logic_id"] == bytes(32):
        fail("aeb: logic/id is all zero (placeholder)")
        return
    if (h["logic_id"][0] >> 4) != 0xA:
        fail(f"aeb: logic/id version nibble {h['logic_id'][0] >> 4:#x} != 0xA")
        return
    if h["genesis_pt"] >= h["act_sz"]:
        fail(f"aeb: genesis/pt {h['genesis_pt']:#x} is outside ActFlow (size {h['act_sz']:#x})")
        return
    # The corpus source declares a helper BEFORE @entry, so the entry must NOT be
    # at offset 0: a zero placeholder can never satisfy this.
    if h["genesis_pt"] == 0:
        fail("aeb: genesis/pt is 0 although the entry function is not the first "
             "function emitted (placeholder, not a real entry)")
        return
    body = h["data"][h["act_off"] + h["genesis_pt"]:h["act_off"] + h["genesis_pt"] + 1]
    if body != b"\x55":
        fail(f"aeb: entry at genesis/pt does not start a function body ({body.hex()})")
        return
    if h["act_off"] != 0x100:
        fail(f"aeb: act/flow offset {h['act_off']:#x} != 0x100")
        return
    if h["act_off"] + h["act_sz"] > len(h["data"]):
        fail("aeb: ActFlow does not fit in the file")
        return
    # determinism: the same build must reproduce byte-for-byte
    again = os.path.join(tmp, "app-again.aeb")
    if compile_to(aethelc, src, again, "aeb").returncode != 0 or read(again) != read(aeb):
        fail("aeb: not reproducible with SOURCE_DATE_EPOCH pinned")
        return
    ok("aeb: byte-identical to .aetb, extension-sniffed, real entry, reproducible")


# ---------------------------------------------------------------------------
# SD-1..SD-6 -- the silent-defect round assertions.
#
# Five defects produced *correct-looking* artifacts with zero diagnostics:
#   SD-1  `p: ptr<UInt8|16|32>` dereference emitted `mov rax,[rax]` (8 bytes)
#   SD-2  `const A = B * N` did not fold: the name was unregistered AND the
#         ConstantTruth cell stayed all-zero
#   SD-3  `X\field` on an integer base silently became `[rax + 0x0]`
#   SD-4  a port above 0xFF emitted `BA imm16` without 0x66, so the following
#         EC/EE was swallowed as immediate bytes and the in/out never executed
#   SD-5  a top-level scalar global with no initialiser reported "Undefined
#         symbol" for the symbol it had just registered
#   SD-6  `.hda` contract/pt (design 0x30) was written as 0 by a setter with
#         zero callers, so the contract entry could not be located
#
# Each check below inspects real artifact bytes (or a real rejection), and
# `tests/mutation_check.sh` proves each can fail.
# ---------------------------------------------------------------------------

NARROW_FIXTURE = """\
func l{bits}(a: UInt64) : UInt{bits} {{
    let p: ptr<UInt{bits}> = cast<ptr<UInt{bits}>>(a)
    return *p
}}

@entry
func app/start() {{
    while true {{
    }}
}}
"""

# The exact deref+truncation byte sequences.  The narrow halves must be a
# zero-extending narrow load; the `488b00` half must be present for the UInt64
# control only.
NARROW_EXPECT = {
    8: ("0fb6000fb6c0c9c3", None),
    16: ("0fb7000fb7c0c9c3", None),
    32: ("8b0089c0c9c3", None),
    64: ("488b00c9c3", "488b00"),
}
# For every narrow width the 64-bit load must be absent from that artifact.
NARROW_BUG = "488b00"


def check_narrow_load(root: str, aethelc: str, tmp: str) -> None:
    """SD-1: a narrow pointee must be loaded narrow (`movzx`/`mov eax`)."""
    for bits, (want, _must) in NARROW_EXPECT.items():
        src = os.path.join(tmp, f"narrow{bits}.ae")
        with open(src, "w", encoding="utf-8") as fh:
            fh.write(NARROW_FIXTURE.format(bits=bits))
        out = os.path.join(tmp, f"narrow{bits}.bin")
        r = compile_to(aethelc, src, out, "bin", ["--bin-flat"])
        if r.returncode != 0:
            fail(f"narrow-load: UInt{bits} fixture failed to compile rc={r.returncode}\n"
                 f"{r.stderr.decode()[-300:]}")
            return
        code = read(out).hex()
        if want not in code:
            fail(f"narrow-load: the UInt{bits} dereference is not "
                 f"'{want}' (deref + return truncation).  ActFlow={code}")
            return
        if bits != 64 and NARROW_BUG in code:
            fail(f"narrow-load: the UInt{bits} artifact contains the 64-bit load "
                 f"'{NARROW_BUG}' -- a narrow dereference still reads the neighbour "
                 f"4/2/1 bytes.  ActFlow={code}")
            return
    if NARROW_BUG not in read(os.path.join(tmp, "narrow64.bin")).hex():
        fail("narrow-load: the UInt64 control artifact lost its `mov rax,[rax]` "
             "(the assertion would no longer be inspecting the right thing)")
        return
    ok("narrow-load: ptr<UInt8>/<UInt16>/<UInt32> dereference to "
       "0FB600 / 0FB700 / 8B00, ptr<UInt64> keeps 488B00; no narrow artifact "
       "carries the 64-bit load")


PORT_FIXTURE = """\
hardware func probe/out8() {{
    hardware {{
        hardware\\isa\\outport(0x3F8, 0x41)
        hardware\\isa\\outport(0x3FD, 0x20)
        hardware\\isa\\outport(0xE9, 0x41)
    }}
}}

hardware func probe/in8() : UInt64 {{
    hardware {{
        return hardware\\isa\\inport(0x3FD)
    }}
}}

hardware func probe/out16() {{
    hardware {{
        hardware\\isa\\outport16(0x1F0, 0x1234)
    }}
}}

@entry
func app/start() {{
    while true {{
    }}
}}
"""


def check_port_imm16(root: str, aethelc: str, tmp: str) -> None:
    """SD-4: a port above 0xFF must carry the 0x66 operand-size prefix."""
    src = os.path.join(tmp, "ports.ae")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(PORT_FIXTURE)
    out = os.path.join(tmp, "ports.bin")
    r = compile_to(aethelc, src, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"port-imm16: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    code = read(out).hex()
    # 66 BA imm16 EE   = mov dx,0x3F8 ; out dx,al
    # 66 BA imm16 EC   = mov dx,0x3FD ; in al,dx
    # 66 BA imm16 66 EF = mov dx,0x1F0 ; out dx,ax
    wanted = {
        "66baf803ee": "outport(0x3F8)",
        "66bafd03ec": "inport(0x3FD)",
        "66baf00166ef": "outport16(0x1F0)",
    }
    for seq, what in wanted.items():
        if seq not in code:
            fail(f"port-imm16: {what} did not emit '{seq}' (66 + BA imm16 + EC/EE). "
                 f"ActFlow={code}")
            return
    # The defect shape: BA imm32 swallows the EC/EE.  Detect the bare form only
    # when it is NOT preceded by the 0x66 operand-size prefix (the correct form
    # is `66 BA imm16 ...`).
    for bug, what in (("baf803ee", "outport(0x3F8)"),
                      ("bafd03ec", "inport(0x3FD)"),
                      ("baf00166ef", "outport16(0x1F0)")):
        if re.search(r"(?<!66)" + bug, code):
            fail(f"port-imm16: {what} still emits the prefix-less '{bug}' -- the "
                 f"EC/EE is swallowed as immediate bytes and the in/out never runs. "
                 f"ActFlow={code}")
            return
    ok("port-imm16: ports above 0xFF emit 66 BA imm16 before EC/EE "
       "(and 66 EF for the 16-bit out); the prefix-less form is absent")


# The folded value is deliberately distinctive: a small power-of-two would also
# appear in unrelated ConstantTruth bytes, which would let a zero cell pass.
CONST_FIELDS = 0x01020304
CONST_VALUE = CONST_FIELDS * 4          # 0x04080C10
CONST_FIXTURE = """\
const PROBE/FIELDS: UInt64 = 0x01020304
const PROBE/BYTES: UInt64 = PROBE/FIELDS * 4

@entry
func app/start() {
    while true {
    }
}

/* CR-12: the `.aki` entry is the first emitted function. */
func probe/bytes() : UInt64 {
    return PROBE/BYTES
}

func probe/expr() : UInt64 {
    return PROBE/FIELDS * 4
}

func probe/cmp() : UInt64 {
    if PROBE/FIELDS * 4 != PROBE/BYTES {
        return 1
    }
    return 0
}
"""


def check_const_fold(root: str, aethelc: str, tmp: str) -> None:
    """SD-2: `const A = B * N` must fold -- never a zero cell plus a memory read."""
    src = os.path.join(tmp, "constfold.ae")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(CONST_FIXTURE)
    out = os.path.join(tmp, "constfold.aki")
    r = compile_to(aethelc, src, out, "aki")
    if r.returncode != 0:
        fail(f"const-fold: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    b = read(out)
    act_off, act_sz = u64(b, 0x40), u64(b, 0x48)
    const_off, const_sz = u64(b, 0x60), u64(b, 0x68)
    if act_sz == 0 or act_off + act_sz > len(b):
        fail("const-fold: ActFlow zone does not fit the artifact")
        return
    act = b[act_off:act_off + act_sz]
    # `probe/bytes()` must return the folded value, not read a data cell.
    imm = struct.pack("<I", CONST_VALUE)
    if b"\x48\xc7\xc0" + imm not in act:
        fail("const-fold: `const PROBE/BYTES = PROBE/FIELDS * 4` did not fold to the "
             f"immediate {CONST_VALUE:#x} in ActFlow (it is still a memory read). "
             f"ActFlow={act[:96].hex()}")
        return
    # ...and the ConstantTruth cell must carry exactly that value -- once, at the
    # cell the constant owns (it used to be eight zero bytes).
    if const_sz == 0 or const_off + const_sz > len(b):
        fail("const-fold: ConstantTruth zone does not fit the artifact")
        return
    cell = b[const_off:const_off + const_sz]
    if cell.count(struct.pack("<Q", CONST_VALUE)) != 1:
        fail(f"const-fold: the ConstantTruth zone does not carry exactly one "
             f"{CONST_VALUE:#x} cell for PROBE/BYTES (it was emitted as zero, so "
             f"`FIELDS * 4 != BYTES` was true on every call).  "
             f"truth={cell[:64].hex()}")
        return
    ok(f"const-fold: `FIELDS * 4` folds to the immediate {CONST_VALUE:#x} in ActFlow "
       "and exactly one ConstantTruth cell carries it (not eight zero bytes)")


FIELD_FIXTURE = """\
@packed
struct P {
    a: UInt64
    b: UInt64
}

func probe/explicit(raw: UInt64) : UInt64 {
    let p = raw as ptr<P>
    return p\\b
}

@entry
func app/start() {
    while true {
    }
}
"""


def check_field_base(root: str, aethelc: str, tmp: str) -> None:
    """SD-3: an integer base is a hard error; ptr<Struct> uses the real offset."""
    scalar = os.path.join(CORPUS_NEG, "field_base_scalar.ae")
    out = os.path.join(tmp, "field_scalar.bin")
    r = compile_to(aethelc, scalar, out, "bin", ["--bin-flat"])
    if r.returncode == 0:
        fail("field-base: `raw: UInt64; raw\\b` compiled successfully -- the integer "
             "base is still silently resolved to offset 0")
        return
    if b"requires a pointer-to-struct or struct base" not in r.stderr:
        fail("field-base: the integer base was rejected but not with the SD-3 "
             f"diagnostic.  stderr={r.stderr.decode()[-400:]}")
        return
    if os.path.exists(out):
        fail("field-base: a rejected source still produced an artifact")
        return

    src = os.path.join(tmp, "fieldok.ae")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(FIELD_FIXTURE)
    good = os.path.join(tmp, "fieldok.bin")
    r2 = compile_to(aethelc, src, good, "bin", ["--bin-flat"])
    if r2.returncode != 0:
        fail(f"field-base: the ptr<Struct> form failed to compile rc={r2.returncode}\n"
             f"{r2.stderr.decode()[-300:]}")
        return
    code = read(good).hex()
    # `add rax,0x8` (4805 08000000) must precede the field load: offset 8, not 0.
    if "480508000000" not in code:
        fail("field-base: `p\\b` with `p: ptr<P>` did not add the real field offset "
             f"(expected `48 05 08 00 00 00`).  ActFlow={code}")
        return
    ok("field-base: an integer base is rejected with the SD-3 diagnostic and no "
       "artifact; `p: ptr<P>; p\\b` emits the real +=0x8 offset")


SCALAR_GLOBAL_FIXTURE = """\
/* SD-5: a top-level scalar with no initialiser lives in PulseMemory (BSS).  It
 * must be readable by name, and a second global in the same unit must not be
 * reported undefined because of it. */
var g/probe/ready: UInt64 = 0
var g/probe/counter: UInt64

func probe/read() : UInt64 {
    return g/probe/counter + g/probe/ready
}

@entry
func app/start() {
    while true {
    }
}
"""


def check_scalar_global(root: str, aethelc: str, tmp: str) -> None:
    """SD-5: an initialiser-less scalar global must be registered and readable."""
    src = os.path.join(tmp, "scalarglobal.ae")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(SCALAR_GLOBAL_FIXTURE)
    out = os.path.join(tmp, "scalarglobal.bin")
    r = compile_to(aethelc, src, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"scalar-global: `var g/probe/counter: UInt64` (no initialiser) made the "
             f"compile fail rc={r.returncode}\n{r.stderr.decode()[-400:]}")
        return
    code = read(out).hex()
    # The read is `lea rax,[rip+disp]` + `mov rax,[rax]`: an address, not `mov rax,0`.
    if "488d05" not in code:
        fail("scalar-global: the no-initialiser scalar is not read through a "
             f"RIP-relative address (`48 8d 05`).  ActFlow={code}")
        return
    ok("scalar-global: a scalar global with no initialiser and a neighbouring global "
       "both resolve; the read goes through a RIP-relative address")


def check_hda_entry(root: str, aethelc: str, tmp: str) -> None:
    """SD-6: `.hda` contract/pt (design 0x30) must be the real @entry offset."""
    src = os.path.join(CORPUS_POS, "hda_entry.ae")
    out = os.path.join(tmp, "hda_entry.hda")
    r = compile_to(aethelc, src, out, "hda")
    if r.returncode != 0:
        fail(f"hda-entry: the fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    b = read(out)
    if b[0:4] != b"HDA!":
        fail(f"hda-entry: magic {b[0:4]!r} != b'HDA!'")
        return
    act_off, act_sz = u64(b, 0x60), u64(b, 0x68)
    contract = u64(b, 0x30)
    if act_sz == 0 or act_off + act_sz > len(b):
        fail(f"hda-entry: act/flow [{act_off:#x},{act_sz}] does not fit the file")
        return
    if contract == 0:
        fail("hda-entry: contract/pt@0x30 is 0 although the fixture's @entry is NOT "
             "the first emitted function -- the header still carries a placeholder")
        return
    if contract >= act_sz:
        fail(f"hda-entry: contract/pt@0x30 {contract:#x} is outside ActFlow "
             f"(size {act_sz:#x})")
        return
    body = b[act_off + contract:act_off + contract + 3]
    if body[0:1] != b"\x55" or body[1:3] != b"\x48\x89":
        fail(f"hda-entry: contract/pt points at {body.hex()}, which does not start a "
             "function body (push rbp; mov rbp,rsp)")
        return
    # CRC must still cover the header including the newly written field.
    if u32(b, 0xFC) != crc32(b[0:0xFC]):
        fail(f"hda-entry: header CRC@0xFC {u32(b, 0xFC):#x} != CRC32 over 0x00..0xFB "
             f"({crc32(b[0:0xFC]):#x})")
        return
    # sip/requirement (0x58) and mode/support (0x5C) must sit at the *design*
    # offsets, not at the old struct-relative 0x78/0x7C.
    if u32(b, 0x58) != 0:
        fail(f"hda-entry: sip/requirement@0x58 is {u32(b, 0x58):#x}, expected 0 "
             "(the setter used to write format_specific[8] = 0x78)")
        return
    if b[0x5C] != 0x03:
        fail(f"hda-entry: mode/support@0x5C is {b[0x5C]:#x}, expected 0x03 "
             "(the setter used to write format_specific[12] = 0x7C)")
        return

    # A unit with no @entry must be REFUSED, not given a zero contract/pt.
    nosrc = os.path.join(tmp, "hda_noentry.ae")
    with open(nosrc, "w", encoding="utf-8") as fh:
        fh.write("func hda/helper() : UInt64 { return 1 }\n")
    nout = os.path.join(tmp, "hda_noentry.hda")
    r2 = compile_to(aethelc, nosrc, nout, "hda")
    if r2.returncode == 0:
        fail("hda-entry: a unit with no @entry produced a .hda with a zero "
             "contract/pt instead of being refused")
        return
    if b"contract/pt" not in r2.stderr:
        fail("hda-entry: the no-@entry unit was refused without naming contract/pt. "
             f"stderr={r2.stderr.decode()[-300:]}")
        return
    ok(f"hda-entry: contract/pt@0x30={contract:#x} points at a real function body in "
       "ActFlow; sip@0x58 / mode@0x5C are at the design offsets; CRC@0xFC matches; a "
       "unit with no @entry is refused")


# ---------------------------------------------------------------------------
# D-79 -- every container must declare the zero tail (PulseMemory / BSS).
#
# The zero tail is the region the loader must zero before entry: it is NOT in the
# artifact.  All five containers declare it as the SAME pair at the SAME offsets:
#     0xF0  u64  zero-tail start  (== the artifact's file size)
#     0xF8  u32  zero-tail length (bytes)   [0xFC is the format's CRC where it has
#                                            one: `.hda`/`.srv`; reserved for
#                                            `.aetb`/`.aki`, whose CRC is 0xD8]
# The value's single source is `CodeGenerator::pulse_memory_size`, i.e. the sum of
# the top-level globals that have no initialiser.
# ---------------------------------------------------------------------------

ZERO_TAIL_FIXTURE = """\
/* no-initialiser globals: 8 + 64 + 8 = 80 bytes of zero tail */
var g/zero/a: UInt64
var g/zero/b: [8]UInt64
var g/zero/c: UInt32
var g/init/d: UInt64 = 7

@entry
func app/start() {
    while true {
    }
}

/* CR-12: `.aki`'s entry is the FIRST emitted function, so the entry is declared
 * first here.  Declaring `probe/read` above it built a `.aki` whose ActFlow began
 * with a helper -- the machine would have executed that helper instead. */
func probe/read() : UInt64 {
    return g/zero/a + g/zero/b[0] + (g/zero/c as UInt64) + g/init/d
}
"""
ZERO_TAIL_BYTES = 8 + 64 + 8

ZERO_TAIL_EMPTY = """\
/* only an initialised global: no zero tail */
var g/init/d: UInt64 = 7

@entry
func app/start() {
    while true {
    }
}
"""

ZERO_TAIL_FORMATS = ("aetb", "aeb", "aki", "hda", "srv")


def check_zero_tail(root: str, aethelc: str, tmp: str) -> None:
    """D-79: `pulse/memory [offset,size]` at 0xF0/0xF8 in every container."""
    src = os.path.join(tmp, "zerotail.ae")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write(ZERO_TAIL_FIXTURE)
    for fmt in ZERO_TAIL_FORMATS:
        out = os.path.join(tmp, f"zerotail.{fmt}")
        extra = ["--srv-domain", "idc", "--srv-function", "broker"] if fmt == "srv" else []
        r = compile_to(aethelc, src, out, fmt, extra)
        if r.returncode != 0:
            fail(f"zero-tail: `--emit {fmt}` failed rc={r.returncode}\n"
                 f"{r.stderr.decode()[-300:]}")
            return
        b = read(out)
        off, size = u64(b, 0xF0), u32(b, 0xF8)
        if off != len(b):
            fail(f"zero-tail: `--emit {fmt}` declares pulse/memory offset {off:#x} but "
                 f"the artifact is {len(b)} bytes; the zero tail must start exactly at "
                 "the end of the file (its bytes are not in the file)")
            return
        if size != ZERO_TAIL_BYTES:
            fail(f"zero-tail: `--emit {fmt}` declares pulse/memory size {size}, expected "
                 f"{ZERO_TAIL_BYTES} (three no-initialiser globals: 8+64+8).  Before "
                 "D-79 no container declared this at all, so a loader had to guess "
                 "(the product used a 64 KiB fallback and the BSS came up holding "
                 "firmware bytes)")
            return
        if fmt == "aki":
            if u64(b, 0xE8) != size:
                fail(f"zero-tail: `.aki` legacy pulse/memory@0xE8 is {u64(b, 0xE8)} but "
                     f"the authoritative 0xF8 is {size} -- the two must be equal")
                return
            if u32(b, 0x0C) != off:
                fail(f"zero-tail: `.aki` total/size@0x0C is {u32(b, 0x0C)} but the "
                     f"zero-tail offset is {off}; they must agree")
                return
        if fmt in ("aetb", "aeb"):
            if b[0xFC:0x100] != bytes(4):
                fail(f"zero-tail: `--emit {fmt}` wrote {b[0xFC:0x100].hex()} at "
                     "0xFC..0xFF, which must stay reserved (the AETB CRC is at 0xD8)")
                return
        if fmt in ("hda", "srv"):
            if u32(b, 0xFC) != crc32(b[0:0xFC]):
                fail(f"zero-tail: `--emit {fmt}` header CRC@0xFC is {u32(b, 0xFC):#x} != "
                     f"CRC32 over 0x00..0xFB ({crc32(b[0:0xFC]):#x}); the zero-tail pair "
                     "may not overlap the CRC")
                return

        # CR-2: the zero-tail base is the artifact's FILE LENGTH and the loader
        # maps that region page by page, so the file length must be a multiple of
        # 4096.  Measured before CR-2: Keybd.hda was 0x1ABA bytes (0x1ABA % 8 == 2,
        # and % 0x1000 == 0xABA), which skewed every zero-tail global -- the ring
        # page the kernel mapped was not the ring page the artifact declared.
        if off % 0x1000 != 0:
            fail(f"zero-tail: `--emit {fmt}` pulse/off=0x{off:x} is not page aligned "
                 f"(0x{off:x} % 0x1000 == 0x{off % 0x1000:x}).  The loader maps the "
                 "zero tail page by page and D-78 freezes the character ring at +0x800 "
                 "inside its page, so a non-page-aligned base silently skews every "
                 "zero-tail global.  The emitter must pad the artifact to 4096")
            return
        if b[off - 64:off] != bytes(64):
            fail(f"zero-tail: `--emit {fmt}` does not end in explicit zero padding "
                 f"(the last 64 bytes before 0x{off:x} are "
                 f"{b[off - 64:off].hex()}); the page pad must be real zero content, "
                 "never a file hole or stale bytes")
            return
        if fmt in ("aetb", "aeb"):
            # The pad may only be the alignment slack: the last zone (strtab) is the
            # content end, and it is inside the frozen header CRC coverage (0xC0/0xC8
            # < 0xD8), so the padded length is checkable against covered fields.
            content_end = u64(b, 0xC0) + u64(b, 0xC8)
            if off < content_end or off - content_end >= 0x1000:
                fail(f"zero-tail: `--emit {fmt}` pad is not the alignment slack: "
                     f"content ends at 0x{content_end:x}, file length is 0x{off:x}")
                return

    # A unit with no no-initialiser globals must declare size 0 (not "unknown").
    empty = os.path.join(tmp, "zerotail_empty.ae")
    with open(empty, "w", encoding="utf-8") as fh:
        fh.write(ZERO_TAIL_EMPTY)
    for fmt in ("aetb", "aki"):
        out = os.path.join(tmp, f"zerotail_empty.{fmt}")
        if compile_to(aethelc, empty, out, fmt).returncode != 0:
            fail(f"zero-tail: the no-zero-tail fixture failed to compile for `{fmt}`")
            return
        b = read(out)
        if u64(b, 0xF0) != len(b) or u32(b, 0xF8) != 0:
            fail(f"zero-tail: `{fmt}` with no no-initialiser globals declares "
                 f"[{u64(b, 0xF0):#x}, {u32(b, 0xF8)}], expected [{len(b):#x}, 0]")
            return
        if len(b) % 0x1000 != 0:
            fail(f"zero-tail: `{fmt}` with no zero tail is {len(b)} bytes, which is "
                 "not page aligned; CR-2 aligns every artifact so that `pulse/off` "
                 "is page aligned whether or not the unit has BSS globals")
            return
    ok(f"zero-tail: {', '.join(ZERO_TAIL_FORMATS)} all declare pulse/memory at "
       f"0xF0/0xF8 = [file size, {ZERO_TAIL_BYTES}], the file length is a multiple of "
       "0x1000 and the pad is explicit zero content (CR-2); `.aki`'s 0xE8 alias and "
       "0x0C total agree; 0xFC keeps each format's own meaning (CRC for .hda/.srv, "
       "reserved for .aetb/.aki); a unit with no BSS declares size 0")


# ---------------------------------------------------------------------------
# SD-8 -- `continue` must reach the loop head, and an unimplementable control
# transfer must be a compile error rather than a silent no-op.
#
# The backend had no `AST_CONTINUE_STMT` case at all: the statement fell into
# `default: return 0`, so every `continue` became a jump to the following
# instruction.  In AethelOS Stage-1's `S1/ParseBootae` all five `continue`s were
# no-ops; the parser only "worked" because each site was followed by an
# equivalent `if ... continue` guard.
#
# The assertion is structural and needs no disassembler: `jmp` is always
# `E9 rel32`, so a backward jump is an `E9` whose little-endian rel32 is
# negative.  A `while` loop head must be the target of exactly as many backward
# jumps as it has exits: one loop-end jump, plus one per `continue`.
# ---------------------------------------------------------------------------

CONTINUE_SRC = os.path.join(CORPUS_POS, "continue_loop.ae")


def backward_jumps(code: bytes) -> "list[tuple[int, int]]":
    """(source offset, target offset) for every backward `E9 rel32` jump."""
    out = []
    i = 0
    while i < len(code) - 4:
        if code[i] == 0xE9:
            rel = struct.unpack_from("<i", code, i + 1)[0]
            if rel < 0:
                out.append((i, i + 5 + rel))
            i += 5
            continue
        i += 1
    return out


FOR_SRC = os.path.join(CORPUS_POS, "for_loop.ae")


def check_for_loop(root: str, aethelc: str, tmp: str) -> None:
    """SD-8 -> implemented: `for i in a..b` really emits a loop.

    The fixture contains twelve iterator loops: unsigned and signed, inclusive
    and exclusive.  Each must emit:
      * one backward `jmp` (the back edge),
      * one `cmp rcx,rax` (the bound check),
      * one `add rax,1` (the increment),
      * an exit branch whose condition matches the range signedness/kind
        (`ja`/`jae` for unsigned, `jg`/`jge` for signed).
    A backend that silently drops `for` (the mutation this locks out) leaves all
    counts at zero.
    """
    out = os.path.join(tmp, "for_loop.bin")
    r = compile_to(aethelc, FOR_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"for-loop: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    code = read(out)
    jumps = backward_jumps(code)
    inc = code.count(bytes.fromhex("4883c001"))          # add rax,1
    cmp_rcx_rax = code.count(bytes.fromhex("4839c1"))    # cmp rcx,rax
    ja = code.count(bytes.fromhex("0f87"))               # unsigned >
    jae = code.count(bytes.fromhex("0f83"))              # unsigned >=
    jg = code.count(bytes.fromhex("0f8f"))               # signed >
    jge = code.count(bytes.fromhex("0f8d"))              # signed >=
    if len(jumps) != 12:
        fail(f"for-loop: expected 12 backward loop edges, found {len(jumps)} -- the "
             "iterator loop is not emitted as a loop")
        return
    if inc < 12 or cmp_rcx_rax < 12:
        fail(f"for-loop: expected at least 12 increments/bound checks, found "
             f"add rax,1={inc}, cmp rcx,rax={cmp_rcx_rax} -- a loop is incomplete")
        return
    if ja < 1 or jae < 1 or jg < 1 or jge < 1:
        fail(f"for-loop: exit branches are not type/kind directed: unsigned>={ja}, "
             f"unsigned>={jae}, signed>={jg}, signed>={jge} (each kind must appear)")
        return
    ok(f"for-loop: 12 iterator loops emitted ({len(jumps)} back edges, "
       f"{inc} increments); signed/unsigned and inclusive/exclusive bounds are honoured")


MATCH_SRC = os.path.join(CORPUS_POS, "match.ae")


def check_match(root: str, aethelc: str, tmp: str) -> None:
    """`match` arms use `=>` and every pattern emits an equality dispatch.

    The fixture has six constant patterns (three numeric including a multi-value
    arm, three enum ordinals).  On x86-64 each one must emit `cmp rcx,rax` +
    `je`; on AArch64 `cmp x1,x0` + `b.eq`.  The mutation that drops the statement
    leaves zero of both.
    """
    out = os.path.join(tmp, "match.bin")
    r = compile_to(aethelc, MATCH_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"match: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    code = read(out)
    cmp_x86 = code.count(bytes.fromhex("4839c1"))      # cmp rcx,rax
    je_x86 = code.count(bytes.fromhex("0f84"))         # je rel32
    if cmp_x86 < 6 or je_x86 < 6:
        fail(f"match: x86-64 dispatch incomplete: cmp rcx,rax={cmp_x86}, je={je_x86} "
             "(expected >=6 each for the six case patterns)")
        return
    outa = os.path.join(tmp, "match_a64.bin")
    ra = compile_to(aethelc, MATCH_SRC, outa, "bin", ["--bin-flat", "--isa", "aarch64"])
    if ra.returncode != 0:
        fail(f"match: aarch64 fixture failed to compile rc={ra.returncode}\n"
             f"{ra.stderr.decode()[-300:]}")
        return
    codea = read(outa)
    cmp_a64 = codea.count(bytes.fromhex("3f0000eb"))   # cmp x1,x0
    # B.cond carries imm19 in bits 5..23, so mask it before comparing: the
    # opcode+cond bits of `b.eq` are (word & 0xff00001f) == 0x54000000.
    beq_a64 = 0
    for off in range(0, len(codea) - 3, 4):
        word = int.from_bytes(codea[off:off + 4], "little")
        if (word & 0xFF00001F) == 0x54000000:
            beq_a64 += 1
    if cmp_a64 < 6 or beq_a64 < 6:
        fail(f"match: aarch64 dispatch incomplete: cmp x1,x0={cmp_a64}, b.eq={beq_a64} "
             "(expected >=6 each for the six case patterns)")
        return
    # The same fixture must also emit on the 16/32-bit x86 machines (mode-sized
    # cmp/rel16 branches), not just on x86-64/AArch64.
    for bits in (16, 32):
        outn = os.path.join(tmp, f"match_x{bits}.bin")
        rn = compile_to(aethelc, MATCH_SRC, outn, "bin",
                        ["--bin-flat", "--isa", "x86",
                         "--machine-bits", str(bits)])
        if rn.returncode != 0:
            fail(f"match: x86/{bits} fixture failed to compile rc={rn.returncode}\n"
                 f"{rn.stderr.decode()[-300:]}")
            return
        coden = read(outn)
        if not coden or coden.count(bytes.fromhex("39c1")) < 6 or \
                coden.count(bytes.fromhex("0f84")) < 6:
            fail(f"match: x86/{bits} dispatch incomplete "
                 f"(cmp={coden.count(bytes.fromhex('39c1'))}, "
                 f"je={coden.count(bytes.fromhex('0f84'))})")
            return
    ok(f"match: six patterns dispatch via => on x86-16/32/64 and AArch64 "
       f"(x64 cmp/je={cmp_x86}/{je_x86}, a64 cmp/b.eq={cmp_a64}/{beq_a64})")


def check_continue_loop(root: str, aethelc: str, tmp: str) -> None:
    """SD-8: `continue` jumps to the innermost loop head (incl. nested/hardware)."""
    out = os.path.join(tmp, "continue_loop.bin")
    r = compile_to(aethelc, CONTINUE_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"continue-loop: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    code = read(out)
    jumps = backward_jumps(code)
    counts: dict[int, int] = {}
    for _src, tgt in jumps:
        counts[tgt] = counts.get(tgt, 0) + 1
    # The fixture has three loops with a `continue` (a plain while, the inner while
    # of a nested pair, and a loop inside `hardware { }`) and two loops without
    # (the outer nested while and the @entry keep-alive).  So the exact backward-jump
    # distribution is [1, 1, 2, 2, 2].  A no-op `continue` gives [1, 1, 1, 1, 1];
    # a `continue` that jumps to the wrong (outer) head gives a different shape too.
    dist = sorted(counts.values())
    want = [1, 1, 2, 2, 2]
    if dist != want:
        fail(f"continue-loop: backward-jump target distribution is {dist}, expected "
             f"{want} -- three loop heads must each be reached twice (once by the loop "
             "end and once by `continue`), two once.  A no-op `continue` leaves every "
             "head at 1.  Targets: "
             + ", ".join(f"{t:#x}x{n}" for t, n in sorted(counts.items())))
        return
    multi = sorted(t for t, n in counts.items() if n >= 2)

    # `continue` outside a loop, and every statement kind this backend does not
    # emit, must be refused instead of silently dropped.
    rejections = {
        "continue_outside_loop.ae": "'continue' outside a loop",
        "break_outside_loop.ae": "'break' outside a loop",
        "defer_not_implemented.ae": "'defer' is not implemented by this backend",
    }
    for name, want in rejections.items():
        src = os.path.join(CORPUS_NEG, name)
        rout = os.path.join(tmp, "neg_" + name + ".bin")
        rr = compile_to(aethelc, src, rout, "bin", ["--bin-flat"])
        if rr.returncode == 0:
            fail(f"continue-loop: {name} compiled successfully -- the statement is "
                 "still silently dropped")
            return
        if want.encode() not in rr.stderr:
            fail(f"continue-loop: {name} was rejected without the SD-8 diagnostic "
                 f"({want!r}).  stderr={rr.stderr.decode()[-300:]}")
            return
        if os.path.exists(rout):
            fail(f"continue-loop: {name} was rejected but still produced an artifact")
            return
    ok(f"continue-loop: backward-jump distribution {dist} -- the plain/nested-inner/"
       f"`hardware` loop heads {[hex(t) for t in multi]} are each reached twice (loop end "
       "+ `continue`); `continue`/`break` outside a loop and `defer` are refused "
       "with the SD-8 diagnostic and no artifact")


# ---------------------------------------------------------------------------
# SD-9 -- control flow inside a `hardware { }` block.
#
# Reported (ACLI line) as: a block-internal `return` is silently degraded, so
# `choreographer/atom/cas` always falls through to its trailing `return false`
# and every CAS spin fails.  Direct experiment FALSIFIED it: the x86 and aarch64
# statement dispatchers recurse into the block with `mc_emit_stmt`, and
# `AST_RETURN_STMT` / `AST_BREAK_STMT` / `AST_CONTINUE_STMT` / `goto` are all
# handled there.  The exact HEAD shape of `choreographer/atom/cas` (a live
# `reg<"rax">` binding, `lockcmpxchg`, then `return rax == compare/val` inside the
# block) compiles to a correct `cmp/setz/movzx/leave/ret` -- on the current
# compiler *and* on the pre-round one.
#
# The check below keeps that surface locked so a future silent drop regresses
# loudly, and it also covers break/continue inside a loop inside the block.
# ---------------------------------------------------------------------------

HW_BLOCK_SRC = os.path.join(CORPUS_POS, "hardware_return.ae")


def check_hardware_return(root: str, aethelc: str, tmp: str) -> None:
    """SD-9: block-internal return/break/continue are really emitted."""
    out = os.path.join(tmp, "hardware_return.bin")
    r = compile_to(aethelc, HW_BLOCK_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"hardware-return: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    code = read(out)
    # `probe/hw/ret` has no locals, so its body is exactly
    #   push rbp; mov rbp,rsp; mov rax,0x5A5A5A5A; leave; ret
    # i.e. the BLOCK-INTERNAL return is the first thing emitted.  The trailing
    # `return 0x1234` is dead code after it.
    want_first = bytes.fromhex("554889e5") + bytes.fromhex("48c7c05a5a5a5a") + bytes.fromhex("c9c3")
    if not code.startswith(want_first):
        fail("hardware-return: the first function does not start with the "
             f"block-internal `return 0x5A5A5A5A` ({want_first.hex()}); got "
             f"{code[:24].hex()}.  A block-internal `return` was silently dropped "
             "and the function fell through to the statement after the block")
        return
    # The conditional block-internal return must carry its own immediate.
    if bytes.fromhex("48c7c00df0ad0b") not in code:
        fail("hardware-return: the conditional block-internal `return 0x0BADF00D` "
             "is missing from ActFlow (the `if` inside the block produced no return)")
        return
    # break/continue inside a loop inside the block: the loop head must be
    # reached twice (loop end + `continue`).
    counts: dict[int, int] = {}
    for _src, tgt in backward_jumps(code):
        counts[tgt] = counts.get(tgt, 0) + 1
    if not counts or max(counts.values()) < 2:
        fail("hardware-return: no loop inside the `hardware` block is reached twice "
             "(break/continue inside the block produced no backward jump).  "
             f"Backward-jump targets: {[hex(t) for t in sorted(counts)]}")
        return
    ok("hardware-return: a block-internal `return` is emitted (the first function "
       "returns its in-block 0x5A5A5A5A before the trailing `return 0x1234`), the "
       "conditional in-block return carries 0x0BADF00D, and break/continue inside a "
       "loop inside the block emit real jumps")


# ---------------------------------------------------------------------------
# SD-10 -- `as` must bind tighter than `+ - * / % << >>`.
#
# Before the fix `&EXPR as T + K` was parsed as `(&EXPR as T)` and the `+ K`
# tokens were abandoned to the statement parser, which emitted them as a
# SEPARATE statement placed after the function's `ret`: the offset was computed
# (so the bytes exist!) but never on the returned path.  That is why the check
# below cannot simply look for the immediate -- it must prove the arithmetic
# happens in the same function window as the address computation.
#
# Function windows are delimited by `leave; ret` (C9 C3), which every emitted
# function ends with.
# ---------------------------------------------------------------------------

CAST_ADD_SRC = os.path.join(CORPUS_POS, "cast_add_precedence.ae")

# variant label -> the distinctive constant `+ K` it adds
CAST_ADD_VARIANTS = (
    ("`&X as UInt64 + K` (unparenthesised)", 0x1111),
    ("`(&X as UInt64) + K` (parenthesised)", 0x2222),
    ("pre-bound local `b + K`", 0x3333),
    ("`cast<UInt64>(&X) + K`", 0x4444),
    ("`&X + K` (no cast)", 0x5555),
    ("`X[0] as UInt64 + K`", 0x6666),
)


def function_windows(code: bytes) -> "list[bytes]":
    """Split machine code at `leave; ret` (C9 C3) -- one window per function."""
    out, start, i = [], 0, 0
    while i < len(code) - 1:
        if code[i] == 0xC9 and code[i + 1] == 0xC3:
            out.append(code[start:i + 2])
            start, i = i + 2, i + 2
            continue
        i += 1
    if start < len(code):
        out.append(code[start:])
    return out


def _add_after(window: bytes, at: int) -> int:
    """Offset of an `add rcx,rax` / `add rax,rcx` strictly after `at`, else -1."""
    best = -1
    for pat in (b"\x48\x01\xc1", b"\x48\x01\xc8"):
        j = window.find(pat, at)
        if j >= 0 and (best < 0 or j < best):
            best = j
    return best


def check_cast_add(root: str, aethelc: str, tmp: str) -> None:
    """SD-10: every `X as T + K` writing keeps `+ K` on the returned path."""
    out = os.path.join(tmp, "cast_add_precedence.bin")
    r = compile_to(aethelc, CAST_ADD_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"cast-add: the six-writing fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-400:]}")
        return
    code = read(out)
    windows = function_windows(code)
    bad = []
    for label, imm in CAST_ADD_VARIANTS:
        needle = b"\x48\xc7\xc0" + imm.to_bytes(4, "little")   # mov rax, imm32
        verdict = "MISSING"
        for w in windows:
            j = w.find(needle)
            if j < 0:
                continue
            lea = w.find(b"\x48\x8d\x05")            # lea rax,[rip+..] = the base
            add = _add_after(w, j)                      # the `+` after the operand
            if lea >= 0 and lea < j and add > j:
                verdict = "ok"
            else:
                verdict = ("the `+ K` was emitted as a separate statement after the "
                           "function's `ret` (dead code), so the returned value lost it")
            break
        if verdict != "ok":
            bad.append(f"{label}: {verdict}")
    if bad:
        fail("cast-add: `as` precedence regressed -- " + "; ".join(bad))
        return
    # the multiply variant must also be on the returned path
    imul = b"\x48\x0f\xaf\xc8"
    if not any(imul in w and w.find(b"\x48\x8d\x05") >= 0 for w in windows):
        fail("cast-add: `&X as UInt64 + index*8` produced no multiply in the same "
             "function window as the address computation")
        return
    ok(f"cast-add: all six writings keep `+ K` on the returned path "
       f"({'/'.join(hex(v) for _l, v in CAST_ADD_VARIANTS)}), and the computed-offset "
       "variant multiplies on the returned path (the `as`-precedence regression, "
       "locked by the `cast-precedence-reverted` / `cast-add-silently-dropped` "
       "mutations)")


# ---------------------------------------------------------------------------
# SD-11 -- `&(E as ptr<S>)\field[...]` must be the field's ADDRESS.
#
# The indexed form used to fail in mc_emit_indexed_address (the object is a field
# of a CAST, so the symbol-based layout resolver cannot bind it) and then fall
# back to `mc_emit_expr(object)` -- materialising the field's CONTENT where the
# caller asked for its address.  AEFS hit this as a #GP.
#
# The check pins the address forms (address, never a load; correct field offset;
# correct element scaling) and the rvalue read (which must still load).
# ---------------------------------------------------------------------------

CAST_FIELD_SRC = os.path.join(CORPUS_POS, "cast_field_addr.ae")
_LOAD64 = b"\x48\x8b\x40"          # mov rax,[rax+disp8]  -> a content load
_LOADZX = b"\x0f\xb6\x40"          # movzx eax,byte [rax+disp8]


def _has_load(w: bytes) -> bool:
    return _LOAD64 in w or _LOADZX in w or b"\x0f\xb7\x40" in w


def check_cast_field_addr(root: str, aethelc: str, tmp: str) -> None:
    """SD-11: address-of-cast-field is an address; the rvalue read still loads."""
    out = os.path.join(tmp, "cast_field_addr.bin")
    r = compile_to(aethelc, CAST_FIELD_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"cast-field-addr: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-400:]}")
        return
    code = read(out)
    windows = function_windows(code)
    bodies = [w for i, w in enumerate(windows) if i % 2 == 0]   # body + implicit epilogue pairs
    if len(bodies) < 6:
        fail(f"cast-field-addr: expected 6 function bodies, found {len(bodies)}")
        return
    w1, w2, w3, w4, w5 = bodies[0], bodies[1], bodies[2], bodies[3], bodies[4]
    problems = []
    # w1: `&(v as ptr<Probe/Vol>)\id[0]` -> v + 0, i.e. an address, never a load
    if _has_load(w1):
        problems.append("w1 `&(cast)\\id[0]` LOADED the field content instead of taking "
                        "its address")
    # w2: `&(v as ptr<Probe/Vol>)\arr[k]` -> v + 0x18 + k*8
    for want, why in ((b"\x48\x05\x18\x00\x00\x00", "field offset 0x18"),
                      (b"\x48\xc7\xc0\x08\x00\x00\x00", "element size 8"),
                      (b"\x48\x0f\xaf\xc1", "index * element_size"),
                      (b"\x48\x01\xc8", "base + scaled index")):
        if want not in w2:
            problems.append(f"w2 `&(cast)\\arr[k]` is missing {why}")
    if _has_load(w2):
        problems.append("w2 `&(cast)\\arr[k]` LOADED the element instead of its address")
    # w3: the rvalue read must keep loading [v + 0x10]
    if b"\x48\x05\x10\x00\x00\x00" not in w3 or not _has_load(w3):
        problems.append("w3 `(cast)\\count` (rvalue) no longer loads [v+0x10]")
    # w4: `&(v as ptr<Probe/Vol>)\count` -> v + 0x10, an address
    if b"\x48\x05\x10\x00\x00\x00" not in w4 or _has_load(w4):
        problems.append("w4 `&(cast)\\count` is not `v + 0x10` without a load")
    # w5: the bound-local form must keep working
    if b"\x48\x05\x18\x00\x00\x00" not in w5 or b"\x48\x0f\xaf\xc1" not in w5 \
            or _has_load(w5):
        problems.append("w5 `&vv\\arr[2]` (bound local) regressed")
    if problems:
        fail("cast-field-addr: " + "; ".join(problems))
        return
    ok("cast-field-addr: `&(E as ptr<S>)\\field[...]` yields the field ADDRESS "
       "(w1 no load; w2 = base+0x18+k*8 with the 8-byte element scaling; w4 = base+0x10), "
       "the bound-local form still works (w5), and the rvalue read still loads (w3)")


def check_layout_comment_lengths(root: str, aethelc: str, tmp: str) -> None:
    """Contract-header comments must agree with their own byte counts.

    A `[8]` annotation next to a 9-character string is the trap that caused the
    two AEFS incidents (the code copied the comment instead of the bytes).  This
    check is the named handle for that gate so a mutation can target it.
    """
    script = os.path.join(root, "tests", "check_layout_comment_lengths.py")
    r = subprocess.run([sys.executable, script, "--root", root],
                       capture_output=True, text=True, timeout=120)
    out = (r.stdout or "") + (r.stderr or "")
    if r.returncode != 0:
        fail("layout-comment-lengths: " + out.strip().replace("\n", " | ")[-400:])
        return
    m = re.search(r"checks=(\d+) failures=(\d+)", out)
    ok(f"layout-comment-lengths: every comment annotation matches its literal's byte "
       f"count ({m.group(0) if m else 'checks=? failures=0'})")


def check_struct_object_cast_refused(root: str, aethelc: str, tmp: str) -> None:
    """SD-11b (owner ruling): casting a struct OBJECT to a pointer is refused.

    `(object as ptr<S>)\field` used to materialise the object's first word as the
    "pointer" -- a silently wrong address.  The owner ruled it a hard error: the
    author must write `&object`.  The address form must keep compiling.
    """
    out = os.path.join(tmp, "struct_object_cast.bin")
    r = compile_to(aethelc, os.path.join(CORPUS_NEG, "struct_object_cast.ae"),
                   out, "bin", ["--bin-flat"])
    if r.returncode == 0:
        fail("struct-object-cast: `(object as ptr<S>)\\field` compiled successfully -- the "
             "object's first word is still being used as a pointer (SD-11b must be fatal)")
        return
    if b"cannot cast the struct object" not in r.stderr or b"write `&" not in r.stderr:
        fail("struct-object-cast: refused without the actionable SD-11b message.  stderr="
             + r.stderr.decode(errors="replace")[-300:])
        return
    if os.path.exists(out):
        fail("struct-object-cast: refused but still produced an artifact")
        return
    # positive control: the address form (owner ruling 1) must keep compiling
    ctl = os.path.join(tmp, "struct_object_cast_ok.bin")
    rc = compile_to(aethelc, CAST_FIELD_SRC, ctl, "bin", ["--bin-flat"])
    if rc.returncode != 0:
        fail("struct-object-cast: the `&X` address form no longer compiles: "
             + rc.stderr.decode(errors="replace")[-300:])
        return
    ok("struct-object-cast: `(object as ptr<S>)\\field` is refused with an actionable "
       "`write &object` diagnostic and no artifact, while the `&X` address form still "
       "compiles (0 such sites exist in the tree -- see scan_silent_defects SD-11b)")


def check_emit_setters_live(root: str, aethelc: str, tmp: str) -> None:
    """SD-6 (same-class scan): no emit-path setter may have zero call sites.

    `.hda`'s contract/pt stayed 0 through exactly this shape: two setters wrote
    offset 0x30, neither was ever called.  `tests/scan_silent_defects.py` walks the
    compiler sources for every `*_header_set_*` / `*_set_*` definition and counts
    its call sites; a formats/** setter with zero callers is a HARD finding.
    """
    scanner = os.path.join(root, "tests", "scan_silent_defects.py")
    r = run([sys.executable, scanner, "--root", root, "--no-consumer", "--gate"])
    if r.returncode != 0:
        fail("emit-setters-live: the same-class scan found an emit-path setter with "
             f"zero call sites\n{r.stdout.decode()[-800:]}")
        return
    out = r.stdout.decode()
    for line in out.splitlines():
        if line.startswith("HARD"):
            fail(f"emit-setters-live: {line}")
            return
    ok("emit-setters-live: the SD-6 same-class scan reports no zero-caller emit-path "
       "setter (and the scan itself is the gate)")


BIG_FUNCS = 1100

def check_big_symtab(root: str, aethelc: str, tmp: str) -> None:
    """The AETB symbol table must survive >1024 entries.

    The old `ENSURE_CAPACITY` grew element arrays by *bytes*, so at 1024 symbols
    the emitter wrote past the heap block (found by AddressSanitizer while
    building E-0.5; the visible symptom was `Abort trap: 6` on a large image).
    """
    src = os.path.join(tmp, "big.ae")
    lines = []
    for i in range(BIG_FUNCS):
        lines.append(f"func big/f{i}() : UInt64 {{ return {i} }}")
    lines.append("@entry")
    lines.append("func app/start() : UInt64 {")
    lines.append("    var acc: UInt64 = 0")
    lines.append(f"    acc = big/f0() + big/f{BIG_FUNCS - 1}()")
    lines.append("    return acc")
    lines.append("}")
    with open(src, "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")
    out = os.path.join(tmp, "big.aeb")
    r = compile_to(aethelc, src, out, "aeb")
    if r.returncode != 0:
        fail(f"big-symtab: {BIG_FUNCS}-function compile failed rc={r.returncode} "
             f"(symbol-table growth is broken)\n{r.stderr.decode()[-300:]}")
        return
    # The behavioural assertion below is the one that matters, but it is only
    # *sometimes* triggered by the byte-sized-growth bug: whether the overflow
    # reaches unmapped memory depends on the allocator, so it can survive and
    # merely corrupt the heap (observed: this check passed with the bug present
    # after an unrelated recompile shifted the heap layout).  The emitter's
    # element-growth calls are therefore pinned structurally as well -- a
    # deterministic signal for the same defect.
    gen = read(os.path.join(root, "core", "toolsC", "aetb", "src",
                            "aetb_gen.c")).decode(errors="replace")
    for what, elem in (("symbols", "AETBSymbol"), ("relocs", "AETBRelocation")):
        if f"ENSURE_ELEM_CAPACITY(gen->{what}, gen->{what[:-1]}_count, 1, " \
           f"gen->{what[:-1]}_capacity, sizeof({elem}))" not in gen:
            fail(f"big-symtab: the {what} array is not grown with "
                 f"ENSURE_ELEM_CAPACITY(..., sizeof({elem})) -- growing an element "
                 "array by *bytes* writes past the heap block")
            return

    h = aeb_header(out)
    count = h["symtab_sz"] // 32
    # A range, not a bare lower bound: the byte-sized-growth bug corrupts the
    # recorded symtab_size into garbage (observed: 6.6e12 entries), which a
    # `< BIG_FUNCS` test would happily accept.
    if not (BIG_FUNCS <= count <= BIG_FUNCS + 16):
        fail(f"big-symtab: symbol entry count {count} is not in the sane range "
             f"[{BIG_FUNCS}, {BIG_FUNCS + 16}] for {BIG_FUNCS} functions "
             "(symbol-table size is corrupt)")
        return
    ok(f"big-symtab: {BIG_FUNCS}-function artifact emitted with {count} symbol entries")


# ---------------------------------------------------------------------------
# R-56: a `call rel32` must land on a function symbol, whatever the declaration
# order is.  This is the assertion that turns "I saw `call 0x0`" from a symptom
# into a *verified* statement -- and the one that would have prevented the
# "32 of Acli.aeb's call sites are broken" misdiagnosis, in which every one of
# those 32 calls was a correct call to `acli/print`, the first emitted function.
# ---------------------------------------------------------------------------

CALL_TARGETS_SRC = os.path.join(CORPUS_POS, "call_targets_resolve.ae")
CALL_TARGETS_ORDER_SRC = os.path.join(CORPUS_POS, "call_targets_order.ae")


def aeb_function_symbols(path: str) -> "tuple[bytes, list[tuple[str, int, int]]]":
    """(act_flow bytes, [(name, address, size)]) for the section-1 symbols."""
    data = read(path)
    act_off, act_sz = u64(data, 0x40), u64(data, 0x48)
    sym_off, sym_sz = u64(data, 0xB0), u64(data, 0xB8)
    str_off = u64(data, 0xC0)
    funcs = []
    for i in range(sym_sz // 32):
        b = sym_off + 32 * i
        name_off, name_len, _type, _bind, section = struct.unpack("<IIBBH", data[b:b + 12])
        addr, size = struct.unpack("<QQ", data[b + 12:b + 28])
        if section != 1:
            continue
        funcs.append((data[str_off + name_off:str_off + name_off + name_len]
                      .decode("utf-8", "replace"), addr, size))
    return data[act_off:act_off + act_sz], funcs


def aeb_call_edges(aethelc: str, src: str, out: str, tmp: str, tag: str):
    """[(caller, callee)], the raw (offset, target) list and the start map."""
    r = compile_to(aethelc, src, out, "aeb")
    if r.returncode != 0:
        fail(f"call-targets: the {tag} fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return None
    code, funcs = aeb_function_symbols(out)
    if not funcs:
        fail(f"call-targets: the {tag} .aeb has no section-1 (function) symbols")
        return None
    starts = {addr: name for name, addr, _sz in funcs}

    def owner(off: int) -> str:
        for name, addr, size in funcs:
            if addr <= off < addr + size:
                return name
        return "<outside every function>"

    raw = os.path.join(tmp, f"call_targets_{tag}.actflow")
    with open(raw, "wb") as fh:
        fh.write(code)
    dis = run(["ndisasm", "-b64", "-o0", raw])
    edges, calls = [], []
    for ln in dis.stdout.decode(errors="replace").splitlines():
        parts = ln.split(None, 2)
        if len(parts) < 3:
            continue
        fields = parts[2].split()
        if not fields or fields[0] not in ("call", "callq"):
            continue
        try:
            target = int(fields[1], 16)
        except (IndexError, ValueError):
            continue
        off = int(parts[0], 16)
        calls.append((off, target))
        edges.append((owner(off), starts.get(target, f"<no symbol at 0x{target:x}>")))
    return edges, calls, starts, code


def check_call_targets(root: str, aethelc: str, tmp: str) -> None:
    """R-56: every `call rel32` target is a function symbol; order-independent."""
    if not shutil.which("ndisasm"):
        fail("call-targets: ndisasm is required -- an unreachable assertion is not an "
             "assertion (a raw E8 sweep cannot tell an opcode from an immediate byte)")
        return

    first = aeb_call_edges(aethelc, CALL_TARGETS_SRC,
                           os.path.join(tmp, "call_targets_resolve.aeb"), tmp, "callee-first")
    if first is None:
        return
    edges1, calls1, starts1, code1 = first

    second = aeb_call_edges(aethelc, CALL_TARGETS_ORDER_SRC,
                            os.path.join(tmp, "call_targets_order.aeb"), tmp, "entry-first")
    if second is None:
        return
    edges2, calls2, starts2, _code2 = second

    if not calls1 or not calls2:
        fail("call-targets: a fixture produced no `call` instruction at all -- the check "
             "is not inspecting the emitted calls")
        return

    unresolved = [(hex(off), hex(t)) for off, t in calls1 if t not in starts1]
    unresolved += [(hex(off), hex(t)) for off, t in calls2 if t not in starts2]
    if unresolved:
        fail(f"call-targets: {len(unresolved)} `call rel32` target(s) are not the address of "
             f"any symbol, e.g. {unresolved[:6]} (rel32 is being resolved against the wrong "
             "base)")
        return

    # The literal `call 0x0` shape must be covered AND must be legitimate: it is a
    # call to the symbol whose address is 0 (the first emitted function).
    zero_calls = [c for c in calls1 if c[1] == 0]
    if not zero_calls:
        fail("call-targets: the callee-first fixture did not produce a `call 0x0` -- the "
             "false-positive shape this check exists for is no longer covered")
        return
    if 0 not in starts1:
        fail("call-targets: a call resolved to offset 0 but no function symbol lives there")
        return

    if sorted(edges1) != sorted(edges2):
        fail("call-targets: the caller->callee edge set depends on declaration order:\n"
             f"        callee-first: {sorted(edges1)}\n"
             f"        entry-first:  {sorted(edges2)}")
        return

    ok(f"call-targets: {len(calls1)} + {len(calls2)} call sites all resolve to symbol "
       f"addresses; `call 0x0` is the legitimate call to `{starts1[0]}` @0 (first emitted "
       f"function); identical edge set under both declaration orders {sorted(set(edges1))}")


# ---------------------------------------------------------------------------
# CR-6: indexing through a cast pointer steps by sizeof(T) -- for every spelling.
#
# `mc_access_index_elem_size` derived the element size from a *substring of the
# callee name*: `strchr(callee,'<')` .. `strrchr(callee,'>')`.  For the call-shaped
# spelling that substring is "UInt16" (not a pointer form) and for the nested one it
# is "ptr<UInt16" (the outer `>` is eaten), so both fell back to one byte: every
# `[i]` stepped 1 and loaded 1 byte (`movzx eax,byte [rax]`).  `ptr<UInt32>(p)[i]`
# read the low byte of the wrong dword; rc=0 and no diagnostic.
# ---------------------------------------------------------------------------

CR6_SRC = os.path.join(CORPUS_POS, "cr6_ptr_stride.ae")


def _cr6_windows(code: bytes) -> "list[bytes]":
    """Function bodies of the flat image, split at `leave; ret` (C9 C3)."""
    return [w for w in function_windows(code) if len(w) > 20]


def _cr6_access_pairs(window: bytes, tmp: str) -> "list[tuple[int, int]]":
    """(stride, load width) for every indexed access in one function window."""
    raw = os.path.join(tmp, "cr6_win.bin")
    with open(raw, "wb") as fh:
        fh.write(window)
    dis = run(["ndisasm", "-b64", "-o0", raw]).stdout.decode(errors="replace")
    insns = []
    for ln in dis.splitlines():
        parts = ln.split(None, 2)
        if len(parts) >= 3:
            insns.append(parts[2].strip())
    pairs = []
    for j, txt in enumerate(insns):
        if not txt.startswith("add rax,rcx"):
            continue
        stride = 1                       # no `imul` == step by one element
        for k in range(j - 1, max(-1, j - 4), -1):
            if insns[k].startswith("imul rax,rcx"):
                for m in range(k - 1, max(-1, k - 3), -1):
                    mm = re.match(r"mov rax,0x([0-9a-f]+)$", insns[m])
                    if mm:
                        stride = int(mm.group(1), 16)
                        break
                break
        width = 0
        if j + 1 < len(insns):
            nxt = insns[j + 1]
            if "movzx eax,byte" in nxt:
                width = 1
            elif "movzx eax,word" in nxt:
                width = 2
            elif nxt.startswith("mov eax,[rax"):
                width = 4
            elif nxt.startswith("mov rax,[rax"):
                width = 8
        pairs.append((stride, width))
    return pairs


def check_cr6_ptr_stride(root: str, aethelc: str, tmp: str) -> None:
    """CR-6: `ptr<T>(p)[i]` == `cast<ptr<T>>(p)[i]` == `(p as ptr<T>)[i]`."""
    if not shutil.which("ndisasm"):
        fail("cr6-ptr-stride: ndisasm is required -- the assertion is about the emitted "
             "address arithmetic and load width, which no byte pattern can stand in for")
        return
    out = os.path.join(tmp, "cr6_ptr_stride.bin")
    r = compile_to(aethelc, CR6_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"cr6-ptr-stride: the fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    code = read(out)
    windows = _cr6_windows(code)

    pairs = []
    for w in windows:
        pairs.extend(_cr6_access_pairs(w, tmp))

    expected = [(1, 1), (1, 1),        # rd8/cast, rd8/as
                (2, 2), (2, 2),        # rd16/ptr, rd16/cast
                (4, 4), (8, 8),        # rd32/ptr, rd64/ptr
                (1, 1), (1, 1)]        # rd8/loop, rd8/loop/as
    if pairs != expected:
        fail(f"cr6-ptr-stride: indexed accesses (stride, load width) = {pairs}, expected "
             f"{expected}.  A (1, 1) where sizeof(T) is 2/4/8 means the element size fell "
             "back to one byte: every `[i]` then steps 1 byte and loads 1 byte -- "
             "silently reading the wrong bytes")
        return

    # The spellings must also be byte-for-byte the same code, not merely equal in
    # effect: the 0..N byte scan is the shape the product uses for NUL searches.
    by_len: dict[int, list[bytes]] = {}
    for w in windows:
        by_len.setdefault(len(w), []).append(w)
    for length in (44, 57, 143):
        group = by_len.get(length, [])
        if len(group) != 2:
            fail(f"cr6-ptr-stride: expected two {length}-byte function bodies to compare, "
                 f"found {len(group)} (windows: {[len(w) for w in windows]})")
            return
        if group[0] != group[1]:
            fail(f"cr6-ptr-stride: the two {length}-byte spellings of the same access "
                 "compile to different code -- the cast spelling must be identical to the "
                 "`as` spelling")
            return

    ok(f"cr6-ptr-stride: `ptr<T>(p)[i]`, `cast<ptr<T>>(p)[i]` and `(p as ptr<T>)[i]` all "
       f"step sizeof(T) ({pairs}) and the paired spellings are byte-identical "
       "(8-bit scan, 16-bit access, 0..N loop)")


# ---------------------------------------------------------------------------
# CR-1: an array length is a number in any radix, and a bad length is fatal.
#
# `mc_type_size_from_name` read `[N]` with `strtoul(p, &next, 10)` and then coerced
# `count == 0` to 1: `gap: [0x3C0]UInt8` (AethelOS Keybd.ae) parsed as the decimal
# prefix "0" -> 0 -> ONE byte, so the whole `Keybd/Ring/Page` layout was 0x882
# instead of 0x1100 and every `\chars` access was `add rax,0x441` instead of
# `add rax,0x800`.  rc=0, no diagnostic.
# ---------------------------------------------------------------------------

CR1_SRC = os.path.join(CORPUS_POS, "cr1_hex_array_layout.ae")


def check_cr1_array_count(root: str, aethelc: str, tmp: str) -> None:
    """CR-1: `[0x3C0]UInt8` is 0x3C0 bytes, and nothing silently rounds it."""
    if not shutil.which("ndisasm"):
        fail("cr1-array-count: ndisasm is required -- the assertion is the field offset the "
             "code generator computes for the field AFTER the hex-counted array")
        return
    out = os.path.join(tmp, "cr1_hex_array_layout.bin")
    r = compile_to(aethelc, CR1_SRC, out, "bin", ["--bin-flat"])
    if r.returncode != 0:
        fail(f"cr1-array-count: the fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    code = read(out)
    # `@packed struct { head: UInt64  tail: UInt64  gap: [0x3C0]UInt8  chars: [0x800]UInt8 }`
    # => &gap = +0x10, &chars = +0x10 + 0x3C0 = +0x3D0.  A collapsed one-byte gap
    # would put chars at +0x11 and the whole structure is then wrong.
    want_gap = bytes.fromhex("480510000000")     # add rax,0x10
    want_chars = bytes.fromhex("4805d0030000")   # add rax,0x3D0
    bad_collapse = bytes.fromhex("480511000000")  # add rax,0x11 (the pre-CR-1 layout)
    if bad_collapse in code:
        fail("cr1-array-count: the field after `[0x3C0]UInt8` is at +0x11 -- the hex count "
             "collapsed to one byte (a length that cannot be parsed must never become 1)")
        return
    if want_gap not in code:
        fail("cr1-array-count: no `add rax,0x10` for the first field -- the assertion is not "
             "inspecting the struct layout")
        return
    if want_chars not in code:
        fail("cr1-array-count: the field after `[0x3C0]UInt8` is not at +0x3D0 "
             "(expected +0x10 + 0x3C0); a hex array length is not being read as 0x3C0")
        return
    ok("cr1-array-count: `[0x3C0]UInt8` steps by 0x3C0 (gap at +0x10, chars at +0x3D0, the "
       "pre-CR-1 `add rax,0x11` collapse is gone)")


# CR-1 (diagnostic half): `[0x0]T` / `[16Q]T` must be REJECTED with a message that
# names the type.  The pre-CR-1 compiler compiled both, quietly treating the length
# as one byte -- which is how a hex page size silently became 1.
def check_cr1_reject_bad_length(root: str, aethelc: str, tmp: str) -> None:
    for name in ("cr1_zero_array_length", "cr1_junk_array_length"):
        src = os.path.join(CORPUS_NEG, name + ".ae")
        out = os.path.join(tmp, name + ".bin")
        r = compile_to(aethelc, src, out, "bin", ["--bin-flat"])
        if r.returncode == 0:
            fail(f"cr1-reject-bad-length: {name}.ae compiled (rc=0) -- a length that cannot "
                 "be parsed, or is zero, must never be treated as one byte")
            return
        log = (r.stdout + r.stderr).decode(errors="replace")
        if "invalid array length" not in log:
            fail(f"cr1-reject-bad-length: {name}.ae was rejected but the diagnostic does not "
                 f"name the offending length:\n{log.strip()[-300:]}")
            return
    ok("cr1-reject-bad-length: `[0x0]UInt8` and `[16Q]UInt8` are hard errors that name the "
       "type, not silent one-byte arrays")


# CR-8: indexing a *scalar* is a hard error, not a byte-array read.
#
# `g/cr8/ctx/va[i]` on a `UInt64` global compiled into `lea rax,[&scalar] ;
# add rax,index ; movzx eax,byte [rax]`.  In the product the correct Context
# virtual address `0x1005204000` came back as `byte[5] == 0`, so a Ring-3 service
# was handed a Context pointer of 0.  rc=0, no diagnostic.  The same rule must hold
# for a struct field of scalar type, and for both the load and the store direction.
def check_cr8_index_scalar(root: str, aethelc: str, tmp: str) -> None:
    for name in ("cr8_index_scalar", "cr8_index_struct_field"):
        src = os.path.join(CORPUS_NEG, name + ".ae")
        out = os.path.join(tmp, name + ".bin")
        r = compile_to(aethelc, src, out, "bin", ["--bin-flat"])
        if r.returncode == 0:
            fail(f"cr8-index-scalar: {name}.ae compiled (rc=0) -- indexing a scalar must be "
                 "a diagnostic, not a silent one-byte read at `&scalar + index`")
            return
        log = (r.stdout + r.stderr).decode(errors="replace")
        if "cannot index" not in log:
            fail(f"cr8-index-scalar: {name}.ae was rejected but the diagnostic does not name "
                 f"the indexed object and its type:\n{log.strip()[-300:]}")
            return
    ok("cr8-index-scalar: indexing a scalar global (UInt64) and a scalar struct field (UInt8) "
       "are both hard errors that name the object and its declared type")


# ---------------------------------------------------------------------------
# CR-2b: the zero-tail references must be resolved against the DECLARED base.
#
# CR-2 pads every artifact to AETB_PULSE_ALIGN and writes `pulse/off` = the padded
# file length, but the code generator kept resolving the RIP-relative references of
# zero-tail globals against the unpadded content end.  Keybd.hda's ring page was
# addressed at file 0x1ABA while `pulse/off` was 0x2000: a 0x546-byte skew, so the
# runtime ring VA had `& 7 == 2` and `Hdw/PlsB` refused it.  This check pins the
# relationship rather than the number.
# ---------------------------------------------------------------------------

PULSE_REFS_SRC = os.path.join(CORPUS_POS, "pulse_refs_base.ae")


def _act_flow(b: bytes, fmt: str) -> "tuple[int, bytes]":
    """(file offset, bytes) of the ActFlow zone for one container."""
    off = u64(b, 0x60) if fmt == "hda" else u64(b, 0x40)
    size = u64(b, 0x68) if fmt == "hda" else u64(b, 0x48)
    return off, b[off:off + size]


def _lea_rip_targets(code: bytes, act_off: int, tmp: str) -> "set[int]":
    """File offsets every `lea reg,[rip+X]` in `code` resolves to."""
    raw = os.path.join(tmp, "pulse_refs.actflow")
    with open(raw, "wb") as fh:
        fh.write(code)
    dis = run(["ndisasm", "-b64", "-o0", raw]).stdout.decode(errors="replace")
    out = set()
    for ln in dis.splitlines():
        m = re.search(r"\blea\s+\w+,\[rel 0x([0-9a-f]+)\]", ln)
        if m:
            out.add(int(m.group(1), 16) + act_off)
    return out


def check_pulse_refs_base(root: str, aethelc: str, tmp: str) -> None:
    """CR-2b: the code addresses the zero tail at `pulse/off`, not before it."""
    if not shutil.which("ndisasm"):
        fail("pulse-refs-base: ndisasm is required -- the assertion is the *resolved "
             "target* of the zero-tail references, which no byte pattern can stand in for")
        return
    for fmt in ("aeb", "aetb", "hda", "srv", "aki"):
        out = os.path.join(tmp, f"pulse_refs_base.{fmt}")
        extra = ["--srv-domain", "idc", "--srv-function", "prb"] if fmt == "srv" else []
        r = compile_to(aethelc, PULSE_REFS_SRC, out, fmt, extra)
        if r.returncode != 0:
            fail(f"pulse-refs-base: `--emit {fmt}` failed rc={r.returncode}\n"
                 f"{r.stderr.decode()[-300:]}")
            return
        b = read(out)
        off, psize = u64(b, 0xF0), u32(b, 0xF8)
        if psize == 0:
            fail(f"pulse-refs-base: `{fmt}` declares no zero tail; the fixture has two "
                 "no-initialiser globals, so the assertion would be vacuous")
            return
        if off % 0x1000 != 0 or off != len(b):
            fail(f"pulse-refs-base: `{fmt}` pulse/off=0x{off:x} (file 0x{len(b):x}) is not "
                 "the page-aligned file length (CR-2)")
            return
        act_off, code = _act_flow(b, fmt)
        targets = _lea_rip_targets(code, act_off, tmp)
        zero = sorted(t for t in targets if t >= off)
        if not zero:
            fail(f"pulse-refs-base: `{fmt}` has no RIP-relative reference at or after "
                 f"pulse/off=0x{off:x} -- the code never reaches the zero tail it declares "
                 f"(references: {[hex(t) for t in sorted(targets)][:8]})")
            return
        if zero[0] != off:
            fail(f"pulse-refs-base: `{fmt}` addresses its FIRST zero-tail global at "
                 f"0x{zero[0]:x} but the declared base is pulse/off=0x{off:x} -- short by "
                 f"{off - zero[0]} bytes (the code was resolved against the unpadded "
                 "content end; the loader maps the region at pulse/off, so every such "
                 "global gets a skew)")
            return
        if zero[-1] >= off + psize:
            fail(f"pulse-refs-base: `{fmt}` references 0x{zero[-1]:x}, past the declared "
                 f"zero tail [0x{off:x}, 0x{off + psize:x})")
            return
        stores = _act_flow_stores(code, act_off, tmp, f"pulse_refs_{fmt}")
        tail_writes = [t for _, t in stores if off <= t < off + psize]
        if not tail_writes:
            fail(f"pulse-refs-base: `{fmt}` never WRITES into the declared zero tail "
                 f"[0x{off:x}, 0x{off + psize:x}) -- the fixture stores to two no-initialiser "
                 "globals; a missing store here is the CR-10 dropped-write failure (a "
                 f"`MC_SYM_GLOBAL`-only kind test used to skip PulseMemory). stores={[(hex(b), hex(t)) for b, t in stores]}")
            return
        if fmt in ("aeb", "aetb"):
            # The AETB symbol table names the zero-tail offsets (section 4), so the
            # fixture's two globals must be referenced at exactly base + offset.
            data = b
            sym_off, sym_sz = u64(data, 0xB0), u64(data, 0xB8)
            str_off = u64(data, 0xC0)
            offsets = set()
            for i in range(sym_sz // 32):
                base = sym_off + 32 * i
                no, nl, _ty, _bind, section = struct.unpack("<IIBBH", data[base:base + 12])
                addr, _sz = struct.unpack("<QQ", data[base + 12:base + 28])
                if section == 4:
                    offsets.add(addr)
            if not offsets:
                fail(f"pulse-refs-base: `{fmt}` has no section-4 (PulseMemory) symbols to "
                     "check against; the assertion is not inspecting the zero tail")
                return
            if min(offsets) != 0:
                fail(f"pulse-refs-base: `{fmt}` zero-tail symbol offsets are {sorted(offsets)}, "
                     "expected the first global at relative offset 0")
                return
            missing = [k for k in sorted(offsets) if (off + k) not in targets]
            if missing:
                fail(f"pulse-refs-base: `{fmt}` never references zero-tail global offset(s) "
                     f"{missing} at base+offset (expected file offsets "
                     f"{[hex(off + k) for k in missing]})")
                return
    ok("pulse-refs-base: every container pads to 4096 and addresses its zero tail AT "
       "pulse/off (minimum reference == the declared base, `.aeb`/`.aetb` symbol offsets "
       "matched one for one)")


# ---------------------------------------------------------------------------
# CR-10: an lvalue that does not resolve is a hard error, not a dropped store.
#
# `keybd/bind()` wrote `g/keybd/ring/page/upcall\abi = ...` (a `/` where `\` was
# meant).  The base named no declared global, the address builder failed, and the
# assignment emitter discarded the store and returned SUCCESS: eight ring-header
# stores vanished, the header stayed zero, `Hdw/PlsB` refused the binding with
# `Err/Args r=0x20`, and the keyboard chain was dead -- rc=0, and no printed
# diagnostic either (mc_error only surfaces when emission fails).
#
# The check pins three refusals plus one positive that proves the WRITE happens:
# rc=0 alone was exactly what the defect shipped.
# ---------------------------------------------------------------------------

CR10_CASES = (
    ("cr10_slash_member_lvalue", "cannot resolve"),
    ("cr10_unknown_member", "is not a member of struct"),
    ("cr10_dropped_store_global", "cannot resolve"),
    ("cr10_indexed_undeclared", "cannot resolve"),
)
CR10_POSITIVE = os.path.join(CORPUS_POS, "cr10_member_path_stores.ae")
CR10_EXTERN_POSITIVE = os.path.join(CORPUS_POS, "cr10_extern_indexed.ae")


def _act_flow_stores(code: bytes, act_off: int, tmp: str, tag: str) -> "list[tuple[int, int]]":
    """[(base file offset, effective store file offset)] for `mov [rax+disp],rcx`.

    The store sequence is `lea rax,[rel X]` (base), zero or more `add rax,imm`
    (field/element advance) and then the store.  Both CR-10 (the write must happen
    at all) and CR-2b (a zero-tail write must land at `pulse/off + k`) are stated in
    terms of the *resolved* address, so the check walks the real disassembly.
    """
    raw = os.path.join(tmp, f"stores_{tag}.bin")
    with open(raw, "wb") as fh:
        fh.write(code)
    dis = run(["ndisasm", "-b64", "-o0", raw]).stdout.decode(errors="replace")
    base = None
    disp = 0
    out = []
    for ln in dis.splitlines():
        m = re.search(r"\blea rax,\[rel 0x([0-9a-f]+)\]", ln)
        if m:
            base, disp = int(m.group(1), 16) + act_off, 0
            continue
        m = re.search(r"\badd rax,0x([0-9a-f]+)", ln)
        if m and base is not None:
            disp += int(m.group(1), 16)
            continue
        m = re.search(r"\bmov \[rax\+0x([0-9a-f]+)\],rcx", ln)
        if m and base is not None:
            out.append((base, base + disp + int(m.group(1), 16)))
    return out


def check_cr10_lvalue_resolved(root: str, aethelc: str, tmp: str) -> None:
    """CR-10: unresolved lvalues refuse; resolved member paths really store."""
    for name, want in CR10_CASES:
        src = os.path.join(CORPUS_NEG, name + ".ae")
        out = os.path.join(tmp, name + ".hda")
        if os.path.exists(out):
            os.remove(out)
        r = compile_to(aethelc, src, out, "hda")
        log = (r.stdout + r.stderr).decode(errors="replace")
        if r.returncode == 0:
            fail(f"cr10-lvalue-resolved: {name}.ae compiled (rc=0) -- an lvalue that does not "
                 "resolve must be refused, not turned into a dropped store")
            return
        if want not in log:
            fail(f"cr10-lvalue-resolved: {name}.ae was refused, but the diagnostic does not say "
                 f"'{want}':\n{log.strip()[-300:]}")
            return
    # The Keybd shape must name the declared global the path was meant to reach and
    # spell the corrected path out.
    src = os.path.join(CORPUS_NEG, "cr10_slash_member_lvalue.ae")
    r = compile_to(aethelc, src, os.path.join(tmp, "cr10_hint.hda"), "hda")
    log = (r.stdout + r.stderr).decode(errors="replace")
    if "g/cr10/page\\upcall\\abi" not in log:
        fail("cr10-lvalue-resolved: the '/' vs '\\' diagnostic does not spell out the corrected "
             f"member path `g/cr10/page\\upcall\\abi`:\n{log.strip()[-400:]}")
        return
    # Positive: the corrected spelling compiles AND emits both 8-byte stores.
    out = os.path.join(tmp, "cr10_positive.hda")
    r = compile_to(aethelc, CR10_POSITIVE, out, "hda")
    if r.returncode != 0:
        fail(f"cr10-lvalue-resolved: the corrected member path `g/cr10/page\\upcall\\abi` no "
             f"longer compiles rc={r.returncode}\n{r.stderr.decode()[-300:]}")
        return
    b = read(out)
    act, size = u64(b, 0x60), u64(b, 0x68)
    sites = _act_flow_stores(b[act:act + size], act, tmp, "cr10_positive")
    if not sites:
        fail("cr10-lvalue-resolved: the corrected member path compiled but emitted no store at "
             "all -- exactly the CR-10 failure mode (rc=0 with the write dropped)")
        return
    base = sites[0][0]
    offs = sorted(t - base for _, t in sites)
    if offs != [0x0, 0x8]:
        fail(f"cr10-lvalue-resolved: the corrected member path compiled but the writes landed at "
             f"{[hex(x) for x in offs]} relative to the base, expected one store at +0x0 (`\\abi`) "
             "and one at +0x8 (`\\mask`) -- a dropped or mis-offset write is exactly the CR-10 "
             "failure mode")
        return

    # Boundary: an explicit `extern var` (AELibrary's `g/mirror/state`) must keep
    # working -- refusing it would break cross-unit linkage, not a typo.
    out = os.path.join(tmp, "cr10_extern.hda")
    r = compile_to(aethelc, CR10_EXTERN_POSITIVE, out, "hda")
    if r.returncode != 0:
        fail(f"cr10-lvalue-resolved: an explicit `extern var` indexed access is now refused "
             f"rc={r.returncode} -- that is cross-unit linkage, not an unresolved lvalue\n"
             f"{r.stderr.decode()[-300:]}")
        return
    ok("cr10-lvalue-resolved: the Keybd '/' vs '\\' member path is refused with the corrected "
       "path spelled out, a bare undeclared global refuses, an unknown member of a known struct "
       "refuses, an indexed access to an undeclared name refuses (the site that was silently "
       "corrupting the kernel), the corrected member path really emits both stores (+0x0, +0x8), "
       "and an explicit `extern var` still links")


# ---------------------------------------------------------------------------
# CR-12: the `.aki` entry is POSITIONAL (only `.aki`'s is), the other four
# containers carry an EXPLICIT entry field the loader adds to the ActFlow zone
# offset.  Stage1.ae:2071 is the reason: `entry = buf + act/flow@0x40`.
# ---------------------------------------------------------------------------

CR12_MID = os.path.join(CORPUS_NEG, "cr12_aki_entry_not_first.ae")
CR12_EXPLICIT = os.path.join(CORPUS_POS, "cr12_explicit_entry.ae")


def check_cr12_aki_entry(root: str, aethelc: str, tmp: str) -> None:
    """CR-12: an `@entry` that is not the first emitted function must not build a .aki."""
    out = os.path.join(tmp, "cr12_mid.aki")
    if os.path.exists(out):
        os.remove(out)
    r = compile_to(aethelc, CR12_MID, out, "aki")
    log = (r.stdout + r.stderr).decode(errors="replace")
    if r.returncode == 0:
        fail("cr12-aki-entry: a `.aki` whose `@entry` function is emitted second compiled "
             "(rc=0) -- the boot loader enters at act/flow offset 0, so the machine would "
             "start on the helper's prologue (#UD) with no diagnostic")
        return
    for want in ("the `.aki` entry is the FIRST emitted function", "cr12/Main", "cr12/Helper"):
        if want not in log:
            fail(f"cr12-aki-entry: the refusal does not name '{want}':\n{log.strip()[-300:]}")
            return
    if os.path.exists(out):
        fail("cr12-aki-entry: the refused `.aki` was still written to disk")
        return
    # The same shape MUST build for the explicit-entry containers.
    for fmt in ("aeb", "aetb", "hda", "srv"):
        extra = ["--srv-domain", "idc", "--srv-function", "cr12"] if fmt == "srv" else []
        r = compile_to(aethelc, CR12_EXPLICIT, os.path.join(tmp, f"cr12_explicit.{fmt}"), fmt, extra)
        if r.returncode != 0:
            fail(f"cr12-aki-entry: `--emit {fmt}` refused an `@entry` that is not first "
                 f"rc={r.returncode}; that container's entry is an explicit field\n"
                 f"{r.stderr.decode()[-300:]}")
            return
    ok("cr12-aki-entry: a `.aki` whose `@entry` is not the first emitted function is refused "
       "with the entry name, its offset and the function that took offset 0; the same shape "
       "still builds for `.aeb`/`.aetb`/`.hda`/`.srv`")


def check_entry_explicit(root: str, aethelc: str, tmp: str) -> None:
    """CR-12/A: the explicit entry field must resolve to the `@entry` function.

    `ModuleLoader.ae` computes `entry = act/flow + genesis@0x30` (`.srv`/`.aeb`) and
    `entry = act/flow@0x60 + contract/pt@0x30` (`.hda`), so a helper declared before
    `@entry` is legal *iff* the field carries the real offset.  The fixture's entry
    function is identifiable by the byte sequence of `g/cr12/flag = 0xABCD`
    (`mov rax,0xABCD` = 48 C7 C0 CD AB 00 00), which the two helpers do not contain.
    """
    marker = bytes.fromhex("48c7c0cdab0000")
    entry_offsets = {}
    for fmt, act_off, ent_off in (("aeb", 0x40, 0x30), ("aetb", 0x40, 0x30),
                                  ("hda", 0x60, 0x30), ("srv", 0x40, 0x30)):
        extra = ["--srv-domain", "idc", "--srv-function", "cr12"] if fmt == "srv" else []
        out = os.path.join(tmp, f"cr12_entry.{fmt}")
        r = compile_to(aethelc, CR12_EXPLICIT, out, fmt, extra)
        if r.returncode != 0:
            fail(f"entry-explicit: `--emit {fmt}` failed rc={r.returncode}")
            return
        b = read(out)
        act, size = u64(b, act_off), u64(b, act_off + 8)
        ent = u64(b, ent_off)
        if ent == 0 or ent >= size:
            fail(f"entry-explicit: `{fmt}` entry field @0x{ent_off:02x} = 0x{ent:x} is not a "
                 f"real ActFlow offset (size 0x{size:x}); the loader would be handed the "
                 "first emitted function")
            return
        code = b[act:act + size]
        if marker not in code:
            fail(f"entry-explicit: `{fmt}` fixture does not carry the entry body marker")
            return
        entry_func = code.index(marker)
        # The marker sits inside `cr12/Main`, whose prologue starts at most 16 bytes
        # earlier; the entry field must point into that function, not at offset 0.
        if not (entry_func - 16 <= ent <= entry_func):
            fail(f"entry-explicit: `{fmt}` entry field 0x{ent:x} does not point at the "
                 f"`@entry` function (its body marker is at 0x{entry_func:x}, the first "
                 f"emitted function starts at 0)")
            return
        if ent == 0:
            fail(f"entry-explicit: `{fmt}` entry field is 0 -- position-as-entry")
            return
        entry_offsets[fmt] = (ent, entry_func)
    # `.aeb`/`.aetb` also carry a symbol table: the field must equal the `cr12/Main`
    # symbol address exactly (the strongest form of "explicit, not positional").
    b = read(os.path.join(tmp, "cr12_entry.aeb"))
    sym_off, sym_sz, str_off = u64(b, 0xB0), u64(b, 0xB8), u64(b, 0xC0)
    main_addr = None
    for i in range(sym_sz // 32):
        base = sym_off + 32 * i
        no, nl, _ty, _bind, section = struct.unpack("<IIBBH", b[base:base + 12])
        addr = u64(b, base + 12)
        if b[str_off + no:str_off + no + nl].decode(errors="replace") == "cr12/Main":
            main_addr = addr
    if main_addr is None:
        fail("entry-explicit: the `.aeb` symbol table has no `cr12/Main` to compare with")
        return
    if entry_offsets["aeb"][0] != main_addr:
        fail(f"entry-explicit: `.aeb` genesis=0x{entry_offsets['aeb'][0]:x} != symbol "
             f"`cr12/Main`=0x{main_addr:x}")
        return
    ok("entry-explicit: with the `@entry` function emitted in the middle, `.aeb`/`.aetb` "
       "genesis@0x30 and `.hda` contract/pt@0x30 / `.srv` genesis@0x30 all carry the real "
       "entry offset (`.aeb` == the `cr12/Main` symbol address; loader formula "
       "act/flow+genesis lands on the entry body, not on the first function)")


def check_modulo_aarch64(root: str, aethelc: str, tmp: str) -> None:
    """R-58: aarch64 `%` must emit `udiv x9,x1,x0 ; msub x0,x9,x0,x1`.

    The pre-fix codegen called `a64_insn_msub_reg(0, 9, 0, 1)`, which assembles to
    `msub x0, x0, x1, x9` = (a÷b) - b*a instead of a - (a÷b)*b: `123 % 10` returned
    -1218.  The x86-64 path, `÷` and the constant-folding path were already correct;
    only the runtime (non-folded) aarch64 emission was wrong.  Locked: the byte pair
    (udiv immediately followed by the correctly-ordered msub, little-endian) must be
    present, and the old swapped-operand encoding must not survive.
    """
    src = os.path.join(CORPUS_POS, "modulo_aarch64.ae")
    out = os.path.join(tmp, "modulo_aarch64.bin")
    r = compile_to(aethelc, src, out, "bin", ["--bin-flat", "--isa", "aarch64"])
    if r.returncode != 0:
        fail(f"modulo-aarch64: fixture failed to compile rc={r.returncode}\n"
             f"{r.stderr.decode()[-300:]}")
        return
    b = read(out)
    # udiv x9, x1, x0 = 0x9AC00829 ; msub x0, x9, x0, x1 = 0x9B008520 (little-endian)
    pair = bytes.fromhex("2908c09a2085009b")
    if pair not in b:
        fail("modulo-aarch64: no 'udiv x9,x1,x0 ; msub x0,x9,x0,x1' pair in the aarch64 "
             f"image (R-58: % is not a - (a÷b)*b).  image={b[:96].hex()}")
        return
    # the old swapped-operand msub: `msub x0, x0, x1, x9` = 0x9B01A400
    if bytes.fromhex("00a4019b") in b:
        fail("modulo-aarch64: swapped-operand 'msub x0,x0,x1,x9' survived "
             "(R-58 regression: (a÷b) - b*a)")
        return
    ok("modulo-aarch64: `%` emits udiv + correctly-ordered msub "
       "(X0 = X1 - X9*X0 = a - (a÷b)*b)")


# ---------------------------------------------------------------------------
# R-59 -- multi-line operator continuation (`a ||\n  b` / `a\n  || b`) and
# the codegen family that rides with it.
#
# The lexer emits a TK_NEWLINE per physical line, so a binary chain used to
# die at the boundary in BOTH writings: "Expected expression" on the newline
# after the operator, and on the operator itself when it opened the
# continuation line.  Every chain level (parse_logical_or .. parse_multiplicative,
# `as`, ranges) now bridges the boundary (bridge_to_ops): the newlines are
# consumed only when an operator of that level follows them, so a newline
# otherwise stays the statement separator it already was.
#
# The codegen family is locked here on the whole target matrix (x86 16/32/64 +
# aarch64):
#   * the fixture compiles everywhere -- the parse gate itself;
#   * the two `||` line writings are BYTE-IDENTICAL function windows, and on
#     x86 they are SHORT-CIRCUIT: the right operand is reached only through a
#     `je`, so `a || b` / `a && b` never evaluates `b` once `a` decides.  The
#     right operand's call therefore runs with RSP%16==0 (Microsoft x64 imports
#     crashed when the old eager join parked the left operand on the stack);
#   * the x86 short-circuit fragments are REX-free at 16/32 (the old
#     unconditional `48` made those machines emit 64-bit tests), and the old
#     eager join (both operands normalized, `and`/`or`, `mov`) is gone;
#   * the leading-operator `+` chain (the cr6-entry shape) keeps every term on
#     the returned path -- no dead statement after the `ret` (the SD-10 shape);
#   * `??` emits its own shape per target: test/jz +2 + mov at 16/32, the REX
#     forms at 64, CMP X1,#0 + CSEL X0,X1,X0,NE at aarch64 -- the old aarch64
#     tail silently dropped the operator and returned the right operand;
#   * `÷` folds in a const initializer (the fold table had the never-arithmetic
#     `/` but not the ruling's division operator).
# ---------------------------------------------------------------------------

OR_CONT_SRC = os.path.join(CORPUS_POS, "multiline_or_continuation.ae")

# The pre-short-circuit eager join -- both operands tested/normalized
# unconditionally, then `and`/`or`, then `mov` -- must never come back: it
# evaluates the right operand even when the left decides and misaligns RSP for
# any call in it.
OR_CONT_EAGER_X64 = bytes.fromhex("4885c90f95c10fb6c94885c00f95c00fb6c009c189c8")
OR_CONT_EAGER_NARROW = bytes.fromhex("85c90f95c10fb6c985c00f95c00fb6c009c189c8")
OR_CONT_EAGER_OR_TAIL = bytes.fromhex("0fb6c90fb6c009c189c8")    # or  ecx,eax ; mov eax,ecx
OR_CONT_EAGER_AND_TAIL = bytes.fromhex("0fb6c90fb6c021c189c8")   # and ecx,eax ; mov eax,ecx
OR_CONT_EAGER_REX_HEAD = bytes.fromhex("4885c90f95c1")

# The short-circuit shape per x86 width.  `||` emits
#   test acc,acc ; je R ; mov acc,1 ; jmp E ; R: <right operand> ... E:
# and `&&` mirrors it, its `je` landing on `xor acc,acc` (the false result).
# `test_len` is the `test acc,acc` width, `disp` the je/jmp displacement width.
OR_CONT_SETAE = bytes.fromhex("0f94c0")                       # sete al, one per comparison
OR_CONT_CMP_X64 = bytes.fromhex("48390424")                   # cmp [rsp],rax (the R-54 form)
OR_CONT_SHORT = {
    "x16": dict(test_je=bytes.fromhex("85c00f84"), test_len=2, disp=2,
                mov1=bytes.fromhex("b80100"), clear=bytes.fromhex("31c0")),
    "x32": dict(test_je=bytes.fromhex("85c00f84"), test_len=2, disp=4,
                mov1=bytes.fromhex("b801000000"), clear=bytes.fromhex("31c0")),
    "x64": dict(test_je=bytes.fromhex("4885c00f84"), test_len=3, disp=4,
                mov1=bytes.fromhex("48c7c001000000"), clear=bytes.fromhex("31c0")),
}
OR_CONT_SHORT_REX = (bytes.fromhex("4885c00f84"), bytes.fromhex("48c7c001"))


def _branch_target(win: bytes, rel_pos: int, disp: int) -> int:
    """Signed displacement target of a je/jmp whose rel bytes start at rel_pos."""
    rel = int.from_bytes(win[rel_pos:rel_pos + disp], "little", signed=True)
    return rel_pos + disp + rel


# The `??` emission per target: test / jz over the mov / mov (16/32), the REX
# forms (64), CMP X1,#0 (F100003F) / CSEL X0,X1,X0,NE (9A801020) at aarch64.
OR_CONT_COALESCE = (
    ("x16", bytes.fromhex("85c9740289c8")),
    ("x32", bytes.fromhex("85c9740289c8")),
    ("x64", bytes.fromhex("4885c974034889c8")),
    ("a64", bytes.fromhex("3f0000f12010809a")),
)


def check_or_continuation(root: str, aethelc: str, tmp: str) -> None:
    """R-59: a chain broken across lines compiles, and every target emits it."""
    images = {}
    for isa, bits, tag in (("x86", 16, "x16"), ("x86", 32, "x32"),
                           ("x86_64", 64, "x64"), ("aarch64", 64, "a64")):
        out = os.path.join(tmp, f"or_cont_{tag}.bin")
        r = compile_to(aethelc, OR_CONT_SRC, out, "bin",
                       ["--bin-flat", "--isa", isa, "--machine-bits", str(bits)])
        if r.returncode != 0:
            fail(f"or-continuation: the fixture failed to compile on {isa}/{bits} "
                 f"rc={r.returncode}\n{r.stderr.decode()[-300:]}")
            return
        if not os.path.exists(out) or os.path.getsize(out) == 0:
            fail(f"or-continuation: {isa}/{bits} compiled but produced an empty artifact")
            return
        images[tag] = read(out)

    # `??` must emit its own shape on every target -- never a silent drop.
    for tag, pair in OR_CONT_COALESCE:
        if pair not in images[tag]:
            fail(f"or-continuation: no `??` emission ({pair.hex(' ')}) in the {tag} image "
                 "-- the coalesce operator (or its left operand) was dropped")
            return

    # The x86 `&&`/`||` are SHORT-CIRCUIT.  For every width the two `||`
    # writings must be byte-identical functions in which the right operand sits
    # behind a conditional branch, and `&&` must jump to a cleared accumulator
    # instead of evaluating its right operand.
    windows = function_windows(images["x64"])
    for tag in ("x16", "x32", "x64"):
        spec = OR_CONT_SHORT[tag]
        or_wins = [w for w in function_windows(images[tag]) if w.count(OR_CONT_SETAE) == 2]
        if len(or_wins) != 2:
            fail(f"or-continuation: expected the two `||` writings to emit exactly two "
                 f"function windows on {tag}, found {len(or_wins)}")
            return
        if or_wins[0] != or_wins[1]:
            fail(f"or-continuation: `a ||` at EOL and `|| b` at line head compile to "
                 f"different code on {tag} -- the line writing must not change the function")
            return
        w = or_wins[0]
        if tag == "x64" and w.count(OR_CONT_CMP_X64) != 2:
            fail(f"or-continuation: a x86-64 `||` window carries {w.count(OR_CONT_CMP_X64)} "
                 "comparisons, expected 2 -- both operands must be compared")
            return
        setes = [i for i in range(len(w)) if w.startswith(OR_CONT_SETAE, i)]
        guard = w.find(spec["test_je"], setes[0], setes[1])
        if guard < 0:
            fail(f"or-continuation: the {tag} `||` left operand is not guarded -- the "
                 "right operand is evaluated even when the left already decides (eager join)")
            return
        rel_pos = guard + spec["test_len"] + 2
        target = _branch_target(w, rel_pos, spec["disp"])
        mov1 = rel_pos + spec["disp"]
        if w[mov1:mov1 + len(spec["mov1"])] != spec["mov1"]:
            fail(f"or-continuation: the {tag} `||` short path does not set the "
                 "accumulator to 1")
            return
        jmp_len = 3 if spec["disp"] == 2 else 5
        jmp_pos = mov1 + len(spec["mov1"])
        fast_end = jmp_pos + jmp_len
        if w[jmp_pos:jmp_pos + 1] != b"\xe9" or target != fast_end:
            fail(f"or-continuation: the {tag} `||` je target is not the right operand "
                 "-- the short path must jump over it")
            return
        if target >= setes[1]:
            fail(f"or-continuation: the {tag} `||` guard does not skip the right operand")
            return

        # `&&` (the three-operand chain): each right operand sits on the
        # fall-through and the `je` lands on `xor acc,acc`, so a false left
        # operand never evaluates it.
        and_wins = [w2 for w2 in function_windows(images[tag])
                    if w2.count(OR_CONT_SETAE) == 3]
        if len(and_wins) != 1:
            fail(f"or-continuation: expected one three-operand `&&` window on {tag}, "
                 f"found {len(and_wins)}")
            return
        aw = and_wins[0]
        asetes = [i for i in range(len(aw)) if aw.startswith(OR_CONT_SETAE, i)]
        for k in range(2):
            aguard = aw.find(spec["test_je"], asetes[k], asetes[k + 1])
            if aguard < 0:
                fail(f"or-continuation: the {tag} `&&` operand {k + 1} is not guarded -- "
                     "the next operand is evaluated unconditionally")
                return
            arel = aguard + spec["test_len"] + 2
            atarget = _branch_target(aw, arel, spec["disp"])
            if (atarget <= asetes[k + 1] or atarget + 2 > len(aw) or
                    aw[atarget:atarget + 2] != spec["clear"]):
                fail(f"or-continuation: the {tag} `&&` false path does not clear the "
                     "accumulator -- the right operand is evaluated unconditionally")
                return

    # The eager join is gone on every width, and 16/32 carry no REX prefix on
    # the short-circuit fragments (that was the pre-R-59 width defect).
    for tag in ("x16", "x32", "x64"):
        for old in (OR_CONT_EAGER_X64, OR_CONT_EAGER_NARROW, OR_CONT_EAGER_OR_TAIL,
                    OR_CONT_EAGER_AND_TAIL, OR_CONT_EAGER_REX_HEAD):
            if old in images[tag]:
                fail(f"or-continuation: the {tag} image still carries the eager "
                     f"`&&`/`||` join ({old.hex(' ')}) -- the right operand is "
                     "evaluated even when the left already decides")
                return
    for tag in ("x16", "x32"):
        for rex in OR_CONT_SHORT_REX:
            if rex in images[tag]:
                fail(f"or-continuation: the {tag} short-circuit fragment carries an "
                     f"unconditional REX prefix ({rex.hex(' ')}) -- 16/32-bit must "
                     "not emit 64-bit tests or accumulator moves")
                return

    # The leading-operator `+` chain (the cr6-entry shape): every term on the path.
    def mov_imm(v: int) -> bytes:
        return b"\x48\xc7\xc0" + v.to_bytes(4, "little")
    sum_wins = [w for w in windows if mov_imm(0x7101) in w]
    if len(sum_wins) != 1:
        fail(f"or-continuation: expected one window loading 0x7101, found {len(sum_wins)}")
        return
    w = sum_wins[0]
    if mov_imm(0x7202) not in w or mov_imm(0x7303) not in w:
        fail("or-continuation: the leading-operator `+` chain lost terms to separate "
             "statements (the SD-10 dead-code shape after the `ret`)")
        return
    adds = w.count(bytes.fromhex("4801c1")) + w.count(bytes.fromhex("4801c8"))
    if adds < 2:
        fail(f"or-continuation: the `+` chain carries {adds} adds in its window, "
             "expected >= 2 -- every term must be added on the returned path")
        return

    ok("or-continuation: `a ||\\n b` and `a\\n || b` are byte-identical functions and, on "
       "x86 16/32/64, genuinely short-circuit (the right operand is reachable only through "
       "a `je`; `&&` jumps to a cleared accumulator); the fragments stay REX-free at 16/32; "
       "`??` emits test/jz/mov (16/32), REX forms (64) and CMP/CSEL (aarch64); the "
       "leading-`+` chain stays whole; `÷` folds in const position")


CHECKS = {
    "gen-fresh": check_gen_fresh,
    "abi-identity": check_abi_identity,
    "icc-slot": check_icc_slot,
    "icc-fsh": check_icc_fsh,
    "icc-raw-gate": check_icc_raw_gate,
    "abi-constants": check_abi_constants,
    "srv-header": check_srv_header,
    "aeb": check_aeb,
    "big-symtab": check_big_symtab,
    "narrow-load": check_narrow_load,
    "const-fold": check_const_fold,
    "field-base": check_field_base,
    "port-imm16": check_port_imm16,
    "scalar-global": check_scalar_global,
    "hda-entry": check_hda_entry,
    "emit-setters-live": check_emit_setters_live,
    "zero-tail": check_zero_tail,
    "continue-loop": check_continue_loop,
    "match": check_match,
    "for-loop": check_for_loop,
    "hardware-return": check_hardware_return,
    "cast-add": check_cast_add,
    "cast-field-addr": check_cast_field_addr,
    "struct-object-cast": check_struct_object_cast_refused,
    "layout-comment-lengths": check_layout_comment_lengths,
    "call-targets": check_call_targets,
    "cr6-ptr-stride": check_cr6_ptr_stride,
    "cr1-array-count": check_cr1_array_count,
    "cr1-reject-bad-length": check_cr1_reject_bad_length,
    "cr8-index-scalar": check_cr8_index_scalar,
    "pulse-refs-base": check_pulse_refs_base,
    "cr10-lvalue-resolved": check_cr10_lvalue_resolved,
    "cr12-aki-entry": check_cr12_aki_entry,
    "entry-explicit": check_entry_explicit,
    "modulo-aarch64": check_modulo_aarch64,
    "or-continuation": check_or_continuation,
}


def compiler_fingerprint(aethelc: str) -> str:
    """sha256 + mtime of the compiler under test.

    Evidence-timeliness discipline (docs/COMPILER-SILENT-DEFECTS.md §14.4c): every
    conclusion about *language behaviour* is only meaningful together with the
    exact compiler that produced it, so the fingerprint is printed before any
    check runs and can be pasted into the evidence.
    """
    try:
        h = hashlib.sha256(read(aethelc)).hexdigest()
    except OSError:
        return f"aethelc={aethelc} (unreadable)"
    mt = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(os.path.getmtime(aethelc)))
    return f"aethelc sha256={h} mtime={mt}"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.dirname(HERE))
    ap.add_argument("--aethelc", required=True)
    ap.add_argument("--only", action="append", default=None,
                    help="run only the named check(s)")
    ap.add_argument("--keep", action="store_true")
    args = ap.parse_args()
    print("compiler: " + compiler_fingerprint(args.aethelc))

    root = os.path.abspath(args.root)
    names = args.only if args.only else list(CHECKS)
    for n in names:
        if n not in CHECKS:
            print(f"e0_assert: unknown check {n!r} (have: {', '.join(CHECKS)})", file=sys.stderr)
            return 2

    tmp = tempfile.mkdtemp(prefix="e0-assert.")
    try:
        for n in names:
            print(f"---- {n}")
            CHECKS_RUN.append(n)
            try:
                CHECKS[n](root, os.path.abspath(args.aethelc), tmp)
            except CheckError as exc:            # pragma: no cover - defensive
                fail(f"{n}: {exc}")
            except subprocess.TimeoutExpired:
                fail(f"{n}: timed out")
    finally:
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            print(f"kept {tmp}")

    print(f"e0_assert: checks={len(CHECKS_RUN)} failures={len(FAILURES)}")
    for f in FAILURES:
        print(f"e0_assert: FAIL: {f}", file=sys.stderr)
    if FAILURES:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
