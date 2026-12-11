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
"""scan_silent_defects.py -- one repo-wide scan per silent-defect class.

Six classes of defect produced a *successful* compile with wrong bytes and no
diagnostic between them.  The compiler now refuses the wrong forms (see
`tests/e0_assert.py` and `docs/COMPILER-SILENT-DEFECTS.md`); this scanner is the
other half: it walks the **real** sources of this repository and of its consumer
and reports whether any occurrence of each class is still present in the tree.

  SD-1  narrow-return    a narrow return that relied on the missing truncation
  SD-2  const-arith      `const A = B * N` (the shape that did not fold)
  SD-3  field-base       `X\\field` where X is an integer/scalar base, or a field
                         that does not exist on a known struct
  SD-4  port-imm16       `inport`/`outport` with a port above 0xFF
  SD-5  scalar-global    a top-level scalar global without an initialiser
  SD-6  dead-setter      a `*_header_set_*` setter with zero call sites -- the
                         exact form that let `.hda` contract/pt stay 0

Findings are classified:

  HARD      the tree cannot be correct without a change (SD-3 integer base;
            SD-6 dead emit-path setter in formats/**).  `--gate` fails on these.
  EXPECTED  the same finding inside a *negative corpus* file or a handover
            evidence repro -- the file exists to trigger it.
  WARN      a reported hazard: the compiler already prints a complete diagnostic
            for it (SD-3 unknown/partial field).
  INFO      a census of a shape the compiler now handles (SD-1/2/4/5).

SD-3 analysis is *function-scoped*: parameters, annotated locals and locals whose
initialiser carries an explicit `as ptr<T>` / `cast<ptr<T>>` / `&x` are all
resolved, with the file's top-level declarations as the fallback.  A name that
resolves to more than one type inside the same scope is skipped rather than
guessed -- the compiler's own scoped check is the authority, and it rejects the
integer-base form outright.

Usage:
  scan_silent_defects.py --root <Aethelium> [--consumer <AethelOS>] [--gate]
Exit: 0 = no HARD finding (or not --gate), 1 = HARD finding under --gate, 2 = usage.
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import sys

SCALARS = {
    "UInt8", "UInt16", "UInt32", "UInt64",
    "Int8", "Int16", "Int32", "Int64",
    "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64",
    "Bool", "bool", "Char", "Float32", "Float64",
}

HARD: list[str] = []
WARN: list[str] = []
INFO: list[str] = []
EXPECTED: list[str] = []
_SEEN: set[tuple] = set()

# Members the compiler resolves itself, not struct fields.
BUILTIN_MEMBERS = {"[index]", "vector/read", "vector/write", "snapshot", "read", "write"}
# Files that exist to *trigger* a defect (negative corpus + handover evidence).
REPRO_MARKERS = (os.sep + "corpus" + os.sep + "negative" + os.sep,
                 os.sep + "evidence" + os.sep, "defect-")


def _is_repro(path: str) -> bool:
    return any(m in path for m in REPRO_MARKERS)


def record(bucket: list[str], path: str, msg: str) -> None:
    key = (path, msg)
    if key in _SEEN:
        return
    _SEEN.add(key)
    if bucket is HARD and _is_repro(path):
        EXPECTED.append(msg)
    else:
        bucket.append(msg)


def rel(path: str, root: str) -> str:
    try:
        return os.path.relpath(path, root)
    except ValueError:
        return path


def ae_files(root: str):
    for p in sorted(glob.glob(os.path.join(root, "**", "*.ae"), recursive=True)):
        if set(p.split(os.sep)) & {"build", ".git", "node_modules", ".work-hdw"}:
            continue
        yield p


def strip_comments(src: str) -> str:
    src = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), src, flags=re.S)
    return re.sub(r"//[^\n]*", "", src)


# ---------------------------------------------------------------------------
# structure
# ---------------------------------------------------------------------------

STRUCT_RE = re.compile(r"\bstruct\s+([A-Za-z_][\w/]*)\s*\{", re.M)
FUNC_RE = re.compile(r"^[ \t]*(?:hardware\s+)?func\s+([A-Za-z_][\w/]*)\s*\(([^)]*)\)", re.M)
DECL_RE = re.compile(
    r"^\s*(?:var|let|const)\s+([A-Za-z_][\w/]*)\s*:\s*([^=\n]+?)\s*(?:=.*)?$", re.M)
ASSIGN_DECL_RE = re.compile(r"^\s*(?:var|let)\s+([A-Za-z_][\w/]*)\s*=\s*([^\n]*)$", re.M)
GLOBAL_RE = re.compile(
    r"^(?:var|let|const)\s+([A-Za-z_][\w/]*)\s*(?::\s*([^=\n]+?))?\s*(=.*)?$", re.M)
ACCESS_RE = re.compile(r"\b([A-Za-z_][\w/]*)\\([A-Za-z_][\w/]*)")
PORT_CALL_RE = re.compile(
    r"\b(inport|outport|inport16|outport16|inport32|outport32)\s*\(\s*(0x[0-9A-Fa-f]+|\d+)")
NARROW_FUNC_RE = re.compile(
    r"\bfunc\s+([A-Za-z_][\w/]*)\s*\([^)]*\)\s*:\s*(UInt8|UInt16|UInt32|Int8|Int16|Int32)\b")
RETURN_DEREF_RE = re.compile(r"return\s+\*")
CONST_BINOP_RE = re.compile(
    r"^\s*const\s+([A-Za-z_][\w/]*)\s*(?::\s*([^=\n]+?))?\s*=\s*([^\n]*)$", re.M)
AS_TYPE_RE = re.compile(
    r"\bas\s+(ptr<[^<>]*>|view<[^<>]*>|\*[A-Za-z_][\w/]*|[A-Za-z_][\w/]*)")
CAST_PTR_RE = re.compile(r"\bcast<\s*(ptr<[^<>]*>|view<[^<>]*>)\s*>")
FUNC_CAST_RE = re.compile(r"\b(ptr<[^<>]*>|view<[^<>]*>)\s*\(")
REF_INIT_RE = re.compile(r"^&\s*([A-Za-z_][\w/]*)\s*$")


def match_brace(src: str, open_idx: int) -> int:
    depth = 0
    i = open_idx
    while i < len(src):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return len(src) - 1


def parse_structs(src: str) -> dict[str, set[str]]:
    out: dict[str, set[str]] = {}
    for m in STRUCT_RE.finditer(src):
        body = src[m.end():match_brace(src, m.end() - 1)]
        fields: set[str] = set()
        for line in body.splitlines():
            line = line.strip()
            if not line or line.startswith("func") or line == "mutating":
                continue
            fm = re.match(r"([A-Za-z_][\w/]*)\s*:\s*(.+)$", line)
            if fm:
                fields.add(fm.group(1))
        out.setdefault(m.group(1), set()).update(fields)
    return out


def func_spans(src: str) -> list[tuple[int, int, str, str]]:
    """(header_start, body_end, params, body) for every function."""
    out = []
    for m in FUNC_RE.finditer(src):
        brace = src.find("{", m.end())
        if brace < 0:
            continue
        end = match_brace(src, brace)
        out.append((m.start(), end, m.group(2), src[brace:end]))
    return out


# ---------------------------------------------------------------------------
# typing
# ---------------------------------------------------------------------------

def normalize(t: str) -> str:
    t = re.sub(r"^@volatile\s*", "", t.strip())
    return t[len("cast<"):] if t.startswith("cast<") else t


def is_scalar(t: str) -> bool:
    return normalize(t) in SCALARS


def pointee(t: str) -> str | None:
    t = normalize(t)
    for pre in ("ptr<", "view<"):
        if t.startswith(pre):
            end = t.rfind(">")
            return t[len(pre):end] if end > len(pre) else None
    if t.startswith("[*]"):
        return t[3:]
    if t.startswith("*"):
        return t[1:]
    return None


def infer_expr(expr: str, syms: dict[str, set[str]]) -> str | None:
    m = REF_INIT_RE.match(expr.strip())
    if m:
        inner = syms.get(m.group(1))
        if inner and len(inner) == 1:
            return f"ptr<{next(iter(inner))}>"
        return None
    last = None
    for m in AS_TYPE_RE.finditer(expr):
        last = m.group(1)
    if last and not last.startswith("port<"):
        return last
    m = CAST_PTR_RE.search(expr)
    if m:
        return m.group(1)
    m = FUNC_CAST_RE.search(expr)
    if m:
        return m.group(1)
    return None


def scope_symbols(src: str, start: int, end: int, params: str,
                  globals_: dict[str, set[str]]) -> dict[str, set[str]]:
    syms: dict[str, set[str]] = {k: set(v) for k, v in globals_.items()}

    def add(name: str, typ: str | None) -> None:
        if name and typ:
            syms.setdefault(name, set()).add(typ.strip())

    for part in params.split(","):
        if ":" in part:
            n, t = part.split(":", 1)
            n = n.strip().split()[-1] if n.strip() else ""
            add(n, t)
    body = src[start:end]
    for m in DECL_RE.finditer(body):
        add(m.group(1), m.group(2))
    for m in ASSIGN_DECL_RE.finditer(body):
        add(m.group(1), infer_expr(m.group(2), syms))
    return syms


def analyze_accesses(src: str, path: str, rp: str, syms: dict[str, set[str]], structs) -> None:
    for m in ACCESS_RE.finditer(src):
        base, field = m.group(1), m.group(2)
        if field in BUILTIN_MEMBERS:
            continue
        types = syms.get(base)
        if not types or len(types) != 1:
            continue
        t = normalize(next(iter(types)))
        if is_scalar(t):
            record(HARD, path,
                   f"SD-3 field-base {rp}: `{base}\\{field}` with `{base}: {t}` -- an "
                   f"integer base is not a struct pointer (the compiler rejects this; "
                   f"the tree cannot currently compile)")
            continue
        pt = pointee(t)
        if pt and is_scalar(pt):
            record(HARD, path,
                   f"SD-3 field-base {rp}: `{base}\\{field}` with `{base}: {t}` -- the "
                   f"pointer's element type '{pt}' is not a declared struct (the "
                   f"compiler rejects this)")
            continue
        sname = pt if pt else (t if t in structs else None)
        if not sname:
            continue
        fields = structs.get(sname)
        if fields is None:
            record(WARN, path,
                   f"SD-3 field-base {rp}: `{base}\\{field}` -- struct '{sname}' is not "
                   f"declared anywhere in the scanned tree (layout unknown; the compiler "
                   f"emits a loud SD-3 diagnostic and uses offset 0)")
            continue
        if field in fields:
            continue
        partial = sorted(f for f in fields if f.startswith(field + "/"))
        if partial:
            record(WARN, path,
                   f"SD-3 field-base {rp}: `{base}\\{field}` is a PARTIAL field name -- "
                   f"'{sname}' declares {partial}; the compiler reports it and uses "
                   f"offset 0 (silent-wrong-code hazard)")
        else:
            record(WARN, path,
                   f"SD-3 field-base {rp}: `{base}\\{field}` is not a member of "
                   f"'{sname}' (fields: {sorted(fields)[:8]}); the compiler reports it "
                   f"and uses offset 0")


# ---------------------------------------------------------------------------
# scans
# ---------------------------------------------------------------------------

def scan_tree(root: str, label: str) -> None:
    structs: dict[str, set[str]] = {}
    texts: dict[str, str] = {}
    for p in ae_files(root):
        try:
            raw = open(p, encoding="utf-8", errors="replace").read()
        except OSError:
            continue
        texts[p] = strip_comments(raw)
        structs.update(parse_structs(texts[p]))

    for p, src in texts.items():
        rp = f"{label}:{rel(p, root)}"

        # --- global (top level) symbols ---
        funcs = func_spans(src)
        spans = sorted((a, b) for a, b, _pa, _bo in funcs)
        toplevel = []
        pos = 0
        for a, b in spans:
            if a > pos:
                toplevel.append(src[pos:a])
            pos = max(pos, b + 1)
        toplevel.append(src[pos:])
        top_src = "\n".join(toplevel)
        globals_: dict[str, set[str]] = {}
        for m in DECL_RE.finditer(top_src):
            globals_.setdefault(m.group(1), set()).add(m.group(2).strip())
        for m in ASSIGN_DECL_RE.finditer(top_src):
            t = infer_expr(m.group(2), globals_)
            if t:
                globals_.setdefault(m.group(1), set()).add(t)

        # --- SD-1: narrow returns that relied on truncation ---
        for m in NARROW_FUNC_RE.finditer(src):
            nxt = re.search(r"^(?:func|struct|var|let|const)\b", src[m.end():], re.M)
            body = src[m.end(): m.end() + (nxt.start() if nxt else 4000)]
            if RETURN_DEREF_RE.search(body) or re.search(r"return\s+[A-Za-z_][\w/]*\s*\[", body):
                record(WARN, p,
                       f"SD-1 narrow-return {rp}: `func {m.group(1)}(...) : {m.group(2)}` "
                       f"returns a dereference -- it depends on the narrow-width "
                       f"truncation (now emitted; asserted by e0_assert narrow-load)")

        # --- SD-2: `const A = <expr with * / %>` ---
        for m in CONST_BINOP_RE.finditer(src):
            expr = m.group(3)
            if re.search(r"[*/%]", expr) and "cast<" not in expr:
                record(INFO, p,
                       f"SD-2 const-arith {rp}: `const {m.group(1)} = {expr.strip()[:60]}` "
                       f"contains */% -- the shape that used to be silently zero")

        # --- SD-4: ports above 0xFF ---
        for m in PORT_CALL_RE.finditer(src):
            try:
                port = int(m.group(2), 0)
            except ValueError:
                continue
            if port > 0xFF:
                record(INFO, p,
                       f"SD-4 port-imm16 {rp}: `{m.group(1)}({m.group(2)})` -- port above "
                       f"0xFF; must be emitted as `66 BA imm16` (asserted by e0_assert "
                       f"port-imm16)")

        # --- SD-5: top-level scalar global with no initialiser ---
        for m in GLOBAL_RE.finditer(top_src):
            name, typ, init = m.group(1), m.group(2), m.group(3)
            if init or not typ:
                continue
            typ = typ.strip()
            if typ.startswith("[") or typ in structs or typ.startswith(("ptr<", "port<")):
                continue
            if is_scalar(typ):
                record(INFO, p,
                       f"SD-5 scalar-global {rp}: `{name}: {typ}` has no initialiser -- "
                       f"PulseMemory (BSS) scalar (registered and readable; asserted by "
                       f"e0_assert scalar-global)")

        # --- SD-3: function-scoped ---
        for a, b, params, _body in funcs:
            syms = scope_symbols(src, a, b, params, globals_)
            analyze_accesses(src[a:b], p, rp, syms, structs)
        # top-level accesses (map/blueprint-style declarations)
        analyze_accesses(top_src, p, rp, globals_, structs)


def _setter_body(src: str, start: int) -> str:
    brace = src.find("{", start)
    if brace < 0:
        return ""
    return src[brace:match_brace(src, brace)]


def scan_dead_setters(root: str) -> None:
    """SD-6: a `*_header_set_*` setter with zero call sites.

    These functions *look* like the way a header field is filled in but nobody
    calls them.  `.hda`'s `contract/pt@0x30` stayed 0 through exactly this shape
    (two setters for the same field, neither invoked -- and one of them wrote
    `format_specific[8]` = 0x78 instead of the design 0x58).

    A zero-caller setter is only a HARD finding when the field it targets has no
    other writer.  When the design offsets are emitted by another mechanism (the
    assembly weaver for `.aki`) or when the whole format is not dispatched from
    `aethelc_main.c` (`.ax`), the dead setter is *registered* as WARN: the trap is
    real (stale struct-relative offsets, two names for one field) but the artifact
    is not wrong.
    """
    src_root = os.path.join(root, "core", "toolsC", "compiler", "src")
    asm_root = os.path.join(root, "core", "toolsASM")
    main_c = os.path.join(src_root, "main", "aethelc_main.c")

    # layout authority: (format-dir, offset) -> macro name
    layout_macro: dict[tuple[str, int], str] = {}
    for p in glob.glob(os.path.join(src_root, "formats", "**", "*_layout.h"), recursive=True):
        fmt = os.path.basename(os.path.dirname(p))
        for m in re.finditer(r"#define\s+(\w+_OFF_\w+)\s+(0x[0-9A-Fa-f]+)u?\b",
                             open(p, encoding="utf-8", errors="replace").read()):
            layout_macro[(fmt, int(m.group(2), 16))] = m.group(1)

    weaver = ""
    for pat in ("**/*.asm", "**/*.inc"):
        for p in sorted(set(glob.glob(os.path.join(asm_root, "**", pat), recursive=True))):
            weaver += open(p, encoding="utf-8", errors="replace").read()

    dispatched = open(main_c, encoding="utf-8", errors="replace").read() if os.path.exists(main_c) else ""

    defs: dict[str, list[tuple[str, str]]] = {}
    for p in sorted(set(glob.glob(os.path.join(src_root, "**", "*.c"), recursive=True))):
        src = open(p, encoding="utf-8", errors="replace").read()
        for m in re.finditer(
                r"^[A-Za-z_][A-Za-z0-9_ \*]*?\b(\w*header_set_\w*|\w*_set_\w*|\w*_setup_\w*)\s*\(",
                src, re.M):
            defs.setdefault(m.group(1), []).append((p, _setter_body(src, m.start())))

    # Count references from `.c` files only: a prototype in a header would make a
    # zero-caller setter look alive.  De-duplicate (a `**/**` glob can repeat).
    blob = ""
    for p in sorted(set(glob.glob(os.path.join(root, "core", "**", "*.c"),
                                  recursive=True))):
        blob += open(p, encoding="utf-8", errors="replace").read()

    for name, entries in sorted(defs.items()):
        if len(re.findall(r"\b" + re.escape(name) + r"\s*\(", blob)) > 1:
            continue
        path, body = entries[0]
        emit_path = any(os.sep + "formats" + os.sep in p for p in (path,))
        fmt = os.path.basename(os.path.dirname(path))
        msg = (f"SD-6 dead-setter {rel(path, root)}: `{name}()` has zero call "
               f"sites -- a declared way to fill a field that nothing invokes")

        # Which design offsets does the body write?
        offs = {int(o, 16) for o in re.findall(r"poke_\w+\s*\([^,]+,\s*(0x[0-9A-Fa-f]+)", body)}
        stale = ("format_specific" in body) or ("extended_metadata" in body)
        weaver_hit = None
        for off in sorted(offs):
            macro = layout_macro.get((fmt, off))
            if macro and macro in weaver:
                weaver_hit = f"0x{off:02X} ({macro})"
                break
        fmt_dispatched = f"FORMAT_{fmt.upper()}" in dispatched

        if not emit_path:
            record(WARN, path, msg)
        elif weaver_hit:
            record(WARN, path, msg + f"; the design offset {weaver_hit} IS written by "
                                       "the assembly weaver, so this setter is dead code "
                                       "(and its struct-relative offsets are stale)")
        elif stale and not fmt_dispatched:
            record(WARN, path, msg + "; the whole format is not dispatched from "
                                       "aethelc_main.c, so this module is dead code")
        elif stale:
            record(WARN, path, msg + "; it writes struct-relative offsets "
                                       "(format_specific/extended_metadata) instead of "
                                       "the design offsets")
        else:
            record(HARD, path, msg + " (emit path: the field it targets keeps "
                                     "whatever the header init wrote)")


# ---------------------------------------------------------------------------
# SD-7 (D-79) -- every container that *declares* a zero tail must *write* it.
#
# The `.hda` `contract/pt` defect was exactly this shape: a declared field with no
# writer.  `pulse/memory [offset,size]` at 0xF0/0xF8 (see aetb_layout.h) is the
# zero tail the loader must zero before entry; a layout header that defines
# `<FMT>_OFF_PULSE` while no emitter for that format references it is the same trap
# again, so it is a HARD finding.
# ---------------------------------------------------------------------------

def scan_zero_tail_declared(root: str) -> None:
    src_root = os.path.join(root, "core", "toolsC", "compiler", "src")
    asm_root = os.path.join(root, "core", "toolsASM")
    for p in sorted(glob.glob(os.path.join(src_root, "formats", "**", "*_layout.h"),
                              recursive=True)):
        fmt = os.path.basename(os.path.dirname(p))
        src = open(p, encoding="utf-8", errors="replace").read()
        macro = re.search(r"#define\s+(\w+_OFF_PULSE)\s+0x([0-9A-Fa-f]+)u?\b", src)
        if not macro:
            continue
        name, off = macro.group(1), int(macro.group(2), 16)
        # The generated assembly view (`aethel_layout.inc`) is a mirror, not a
        # writer.  A C emitter may legitimately write the struct field instead of
        # the macro (the `_Static_assert` in the layout header binds the two), so
        # both spellings count.
        field = "pulse_memory_offset"
        pattern = re.compile(r"\b(" + re.escape(name) + r"|" + field + r")\b")
        writers = []
        # `.c` search covers all of `core/toolsC` (the AETB generator lives in
        # `core/toolsC/aetb/src`, outside the compiler subtree).
        c_root = os.path.join(root, "core", "toolsC")
        for pat, base in (("**/*.c", c_root), ("**/*.asm", asm_root)):
            for q in sorted(set(glob.glob(os.path.join(base, pat), recursive=True))):
                if q.endswith("_layout.h") or q.endswith("aethel_layout.inc"):
                    continue
                if pattern.search(open(q, encoding="utf-8", errors="replace").read()):
                    writers.append(q)
        if not writers:
            record(HARD, p,
                   f"SD-7 zero-tail {rel(p, root)}: `{name}` (0x{off:02X}) is declared "
                   f"but no emitter references it -- the zero tail would be declared "
                   f"and never written (this is the `.hda` contract/pt shape again)")
        else:
            record(INFO, p,
                   f"SD-7 zero-tail {rel(p, root)}: `{name}` (0x{off:02X}) is written by "
                   + ", ".join(rel(w, root) for w in writers[:4]))


# ---------------------------------------------------------------------------
# SD-8 -- control-flow keywords the binary backend cannot emit must be *absent*
# from the tree, because they are now compile errors rather than silent no-ops.
#
# The backend's statement dispatcher used to end in `default: return 0`, so a
# `continue` (and a whole `for`/`switch`/`match`/`guard`/`defer`/`asm`/`bytes`/
# `sys` construct) simply disappeared from the artifact.  The AE-style iterator
# loop is now emitted (counted below), so only the still-unimplemented forms and
# the removed C-style `for(;;)` are HARD; `continue`/`break` are emitted.
# ---------------------------------------------------------------------------

# keyword -> (regex, human name).  `continue`/`break` are emitted now (census only).
# `(?![-\w/])` keeps `match/ok` or `for/x` (identifiers with a slash) out of the
# census: only the standalone keywords count.
CF_UNEMITTED = (
    (r"^\s*for\s*\(", "C-style for(;;)"),
    (r"^\s*switch(?![-\w/])", "switch statement"),
    (r"^\s*guard(?![-\w/])", "guard statement"),
    (r"^\s*defer(?![-\w/])", "defer block"),
    (r"^\s*asm\s*\{", "inline asm block"),
    (r"^\s*bytes\s*\{", "inline bytes block"),
)
CF_TRANSFER = ((r"^\s*continue\b", "continue"), (r"^\s*break\b", "break"))
# Emitted control flow is a census: AE-style iterator loops and `match`
# (asserted by e0 for-loop / e0 match).
CF_ITERATOR = ((r"^\s*for\s+[A-Za-z][^\n]*\bin\b", "for loop"),)
CF_MATCH = ((r"^\s*match(?![-\w/])", "match statement"),)


def scan_control_flow(root: str, label: str) -> None:
    for p in ae_files(root):
        try:
            src = strip_comments(open(p, encoding="utf-8", errors="replace").read())
        except OSError:
            continue
        rp = f"{label}:{rel(p, root)}"
        for rx, what in CF_UNEMITTED:
            n = len(re.findall(rx, src, re.M))
            if n:
                record(HARD, p,
                       f"SD-8 control-flow {rp}: {n}x {what} -- this backend does not "
                       f"emit it (compile error), so the tree cannot build; rewrite or "
                       f"register explicitly")
        for rx, what in CF_TRANSFER:
            n = len(re.findall(rx, src, re.M))
            if n:
                record(INFO, p,
                       f"SD-8 control-flow {rp}: {n}x `{what}` -- emitted as a real jump "
                       f"(asserted by e0_assert continue-loop)")
        for rx, what in CF_ITERATOR:
            n = len(re.findall(rx, src, re.M))
            if n:
                record(INFO, p,
                       f"SD-8 control-flow {rp}: {n}x integer `{what}` -- emitted as a "
                       f"counted loop (asserted by e0_assert for-loop)")
        for rx, what in CF_MATCH:
            n = len(re.findall(rx, src, re.M))
            if n:
                record(INFO, p,
                       f"SD-8 control-flow {rp}: {n}x `{what}` -- emitted as a `=>` "
                       f"dispatch (asserted by e0_assert match)")


# ---------------------------------------------------------------------------
# SD-9 -- control flow inside `hardware { }` blocks.
#
# Reported as a sixth silent degradation and FALSIFIED by experiment: the block
# body is dispatched through the ordinary statement emitter, so a block-internal
# `return`/`break`/`continue`/`goto` is emitted.  This scan is the census the
# report needs (which real sites depend on it), plus a guard: if a block-internal
# control transfer ever stops being emittable, the construct drops out of the
# emitter's case matrix and shows up here as a site to re-examine.
# ---------------------------------------------------------------------------

HW_BLOCK_RE = re.compile(r"\bhardware\s*\{")
HW_CF_RE = re.compile(r"^\s*(return\b|break\b|continue\b|goto\b|morph\b)", re.M)


def scan_hardware_block_control(root: str, label: str) -> None:
    for p in ae_files(root):
        try:
            src = strip_comments(open(p, encoding="utf-8", errors="replace").read())
        except OSError:
            continue
        rp = f"{label}:{rel(p, root)}"
        for m in HW_BLOCK_RE.finditer(src):
            depth = 0
            i = m.end() - 1
            while i < len(src):
                if src[i] == "{":
                    depth += 1
                elif src[i] == "}":
                    depth -= 1
                    if depth == 0:
                        break
                i += 1
            body = src[m.end():i]
            kinds = sorted({k for k in HW_CF_RE.findall(body)})
            if not kinds:
                continue
            record(INFO, p,
                   f"SD-9 hardware-block {rp}: `hardware{{}}` body at line "
                   f"{src.count(chr(10), 0, m.start()) + 1} uses control flow "
                   f"{kinds} -- emitted through the ordinary statement dispatcher "
                   f"(asserted by e0_assert hardware-return)")


# ---------------------------------------------------------------------------
# SD-10 -- `as` cast precedence.
#
# Fixed defect: `&EXPR as T + K` used to parse as `(&EXPR as T)`, and the `+ K`
# tokens were abandoned to the statement parser, which emitted them as a separate
# dead statement after the function's `ret`.  `as` now binds tighter than
# `+ - * / % << >>`, so:
#   * `as T <op>` is the CORRECT writing (no longer a defect) -- not flagged;
#   * `A <op> B as T` now means `A <op> (B as T)` whereas it used to mean
#     `(A <op> B) as T` -- a silent semantic change for any surviving site, so
#     each one is reported for its owner to confirm the intent.
# ---------------------------------------------------------------------------

SD10_TIGHTER = r"(?:\+|-|\*|/|%|<<|>>)"


def scan_cast_precedence(root: str, label: str) -> None:
    for p in ae_files(root):
        try:
            src = strip_comments(open(p, encoding="utf-8", errors="replace").read())
        except OSError:
            continue
        rp = f"{label}:{rel(p, root)}"
        for lineno, line in enumerate(src.splitlines(), 1):
            depth = 0
            last_op = None
            i = 0
            while i < len(line):
                ch = line[i]
                if ch in "([{":
                    depth += 1
                elif ch in ")]}":
                    depth -= 1
                elif depth == 0 and ch == ";":
                    last_op = None
                elif depth == 0 and ch in "+-*/%":
                    prev = line[i - 1] if i else " "
                    nxt = line[i + 1] if i + 1 < len(line) else " "
                    if (prev.isspace() or prev in "=,") and (nxt.isspace() or nxt == "("):
                        last_op = ch
                if (depth == 0 and line.startswith("as", i)
                        and (i == 0 or not (line[i - 1].isalnum() or line[i - 1] == "_"))
                        and (i + 2 >= len(line) or not (line[i + 2].isalnum() or line[i + 2] == "_"))):
                    if last_op:
                        record(INFO, p,
                               f"SD-10 cast-precedence {rp}:{lineno}: depth-0 `{last_op} ... as T` "
                               f"-- the cast now binds tighter than `{last_op}` (was `(A {last_op} B) as T`, "
                               f"is now `A {last_op} (B as T)`); confirm the intent")
                        last_op = None
                i += 1


# ---------------------------------------------------------------------------
# SD-11 -- `&(E as ptr<S>)\field[...]` and the struct-object cast.
#
# Fixed defect: the INDEXED form used to evaluate the object (the field's
# CONTENT) instead of taking its address.  The unindexed and bound-local forms
# were always correct.  Two censuses:
#   * every `&(<expr> as ptr<T>)\field[...]` site -- the shape the fix locks
#     (0 real sites today, because the affected line rewrote to a bound local);
#   * `(<name> as ptr<T>)\field` where the cast operand is a declared STRUCT
#     OBJECT rather than an address: that still materialises the object's first
#     word as the "pointer" (SD-11b).  The compiler now names it on stderr; this
#     scan lists the sites so the owner can rule on the intended meaning.
# ---------------------------------------------------------------------------

SD11_CAST_FIELD = re.compile(r"(?<![&])&(?![&=])\s*\(\s*(.*?)\s+as\s+"
                             r"((?:ptr|view)<[^;]*?>)\s*\)\s*\\\s*([A-Za-z_][\w/]*)\s*(\[[^\]]*\])?")
def scan_cast_field_addr(root: str, label: str) -> None:
    """SD-11: `&(E as ptr<S>)\\field[...]` is emitted as the field ADDRESS.

    Fixed defect: the indexed form evaluated the object (the field's CONTENT).
    The census below lists every site so the shape stays exercised.
    """
    for p in ae_files(root):
        try:
            src = strip_comments(open(p, encoding="utf-8", errors="replace").read())
        except OSError:
            continue
        rp = f"{label}:{rel(p, root)}"
        for lineno, line in enumerate(src.splitlines(), 1):
            for m in SD11_CAST_FIELD.finditer(line):
                record(INFO, p,
                       f"SD-11 cast-field-address {rp}:{lineno}: "
                       f"`&({m.group(1).strip()} as {m.group(2)})\\{m.group(3)}"
                       f"{m.group(4) or ''}` -- address-of a field of a cast expression; "
                       f"emitted as the field ADDRESS (asserted by e0_assert cast-field-addr)")


def scan_struct_object_cast(root: str, label: str) -> None:
    """SD-11b (owner ruling): casting a struct OBJECT to a pointer is a hard error.

    The compiler refuses it (e0_assert struct-object-cast); this scan is the
    tree-level tripwire: a name declared with a struct type in the same file that
    is then cast to `ptr<...>`/`view<...>` is a site that cannot build.  Structs
    declared in another file are caught by the compiler instead (which is the
    exact gate); this scan is the early, file-local warning.
    """
    for p in ae_files(root):
        try:
            src = strip_comments(open(p, encoding="utf-8", errors="replace").read())
        except OSError:
            continue
        structs = set(re.findall(r"\bstruct\s+([A-Za-z_][\w/]*)", src))
        if not structs:
            continue
        obj_names = set()
        for m in re.finditer(r"\b(?:var|let)\s+([A-Za-z_][\w/]*)\s*:\s*([A-Za-z_][\w/]*)", src):
            if m.group(2) in structs:
                obj_names.add(m.group(1))
        for m in re.finditer(r"([A-Za-z_][\w/]*)\s*:\s*([A-Za-z_][\w/]*)", src):
            if m.group(2) in structs:
                obj_names.add(m.group(1))
        if not obj_names:
            continue
        rp = f"{label}:{rel(p, root)}"
        for lineno, line in enumerate(src.splitlines(), 1):
            for m in re.finditer(r"\(\s*([A-Za-z_][\w/]*)\s+as\s+(?:ptr|view)<", line):
                if m.group(1) in obj_names:
                    record(HARD, p,
                           f"SD-11b struct-object cast {rp}:{lineno}: `{m.group(1)}` is "
                           f"declared with a struct type in this file and is cast to a "
                           f"pointer -- the pointer value would be the object's first word; "
                           f"the compiler refuses this (write `&{m.group(1)}`)")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--consumer", default=None,
                    help="consumer tree to scan as well (default: ../AethelOS if present)")
    ap.add_argument("--gate", action="store_true",
                    help="exit non-zero when a HARD finding is present")
    ap.add_argument("--no-consumer", action="store_true",
                    help="scan only --root (used by the compiler gate: the consumer "
                         "tree is owned by another line and is scanned by the report run)")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    consumer = args.consumer
    if args.no_consumer:
        consumer = None
    elif consumer is None:
        cand = os.path.abspath(os.path.join(root, os.pardir, "AethelOS"))
        consumer = cand if os.path.isdir(cand) else None

    print(f"== silent-defect scan: {root}")
    scan_tree(root, "Aethelium")
    scan_dead_setters(root)
    scan_zero_tail_declared(root)
    scan_control_flow(root, "Aethelium")
    scan_hardware_block_control(root, "Aethelium")
    scan_cast_precedence(root, "Aethelium")
    scan_cast_field_addr(root, "Aethelium")
    scan_struct_object_cast(root, "Aethelium")
    if consumer and os.path.isdir(consumer):
        print(f"== silent-defect scan: {consumer}")
        scan_tree(consumer, "AethelOS")
        scan_control_flow(consumer, "AethelOS")
        scan_hardware_block_control(consumer, "AethelOS")
        scan_cast_precedence(consumer, "AethelOS")
        scan_cast_field_addr(consumer, "AethelOS")
        scan_struct_object_cast(consumer, "AethelOS")
    else:
        print("== consumer tree not present; scanned the compiler tree only")

    for kind, items in (("EXPECTED", EXPECTED), ("HARD", HARD), ("WARN", WARN), ("INFO", INFO)):
        for it in items:
            print(f"{kind}  {it}")
    print(f"scan_silent_defects: hard={len(HARD)} expected={len(EXPECTED)} "
          f"warn={len(WARN)} info={len(INFO)}")
    if HARD and args.gate:
        print("RESULT: FAIL")
        return 1
    print("RESULT: PASS" + ("" if not HARD else " (hard findings reported, not gated)"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
