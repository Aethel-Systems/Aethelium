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
"""gen_abi_table.py -- the single generator for Aethelium's ICC/EightCC ABI surface.

WHAT THIS IS
------------
The authoritative inputs are two TAB-separated tables shipped in this repository:

  * `eightcc/eightcc.tsv`  -- the 200 callable ICC intents, byte-identical to
                              AethelOS `eightcc/eightcc.tsv` (the ABI source of
                              truth; see AethelOS docs/ICC.md header).
  * `eightcc/icc_status.tsv` -- the non-callable ABI constants (status words,
                              slice control word, the 6-byte ICC slot, and the
                              `Sys/Info` / `Sys/MemT` receive layouts).

From those two tables this script generates three artifacts, all committed:

  1. `core/toolsC/compiler/src/frontend/abi_table.h`
  2. `core/toolsC/compiler/src/frontend/abi_table.c`
        the C lookup table the compiler consults for (a) named ICC calls,
        (b) built-in ABI constants, (c) "closest legal item" diagnostics,
        (d) the reserved-name guard.  The ABI prelude *text* is embedded in
        this translation unit, so the compiler binary is self-contained: a
        copied `aethelc` still sees the ABI constants.
  3. `core/abi/AethelABI.ae`
        the human-readable / explicitly-importable Aethelium mirror of exactly
        the same constants.  Its text is byte-identical to the embedded prelude
        by construction.

VALIDATION (a transcription slip must never ship)
-------------------------------------------------
Every 8-character name whose value is declared in the tables is checked against
the little-endian ASCII fold of that name (`docs/ICC.md` section 2 topology:
[Byte0..2 domain]['/'][Byte4..6 verb][Byte7 attr]).  A wrong hex value in either
table is a hard generator error.  Names must be 8 bytes, byte 3 must be '/', and
names must be unique across both tables.

USAGE
-----
  tools/gen_abi_table.py [--root DIR] [--write] [--check]
    --write (default)  (re)generate the three artifacts
    --check            fail if the committed artifacts differ from a fresh
                       generation (this is what `tests/e0_assert.py abi-fresh`
                       runs, so a hand-edited generated file, or a table edit
                       without regeneration, fails the gate)
"""

from __future__ import annotations

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_ROOT = os.path.dirname(HERE)

TABLE_C_PATH = "core/toolsC/compiler/src/frontend/abi_table.c"
TABLE_H_PATH = "core/toolsC/compiler/src/frontend/abi_table.h"
PRELUDE_PATH = "core/abi/AethelABI.ae"

KIND_ORDER = ["status", "layout", "ctrl", "slot"]
KIND_ENUM = {"status": "ABI_KIND_STATUS", "layout": "ABI_KIND_LAYOUT",
             "ctrl": "ABI_KIND_CTRL", "slot": "ABI_KIND_SLOT"}


def fold(name: str) -> int:
    """Little-endian ASCII fold of an 8-character name into a u64 immediate."""
    if len(name) != 8:
        raise ValueError(f"{name!r}: expected exactly 8 characters, got {len(name)}")
    value = 0
    for i, ch in enumerate(name):
        value |= ord(ch) << (8 * i)
    return value


def parse_table(path: str) -> list[dict[str, str]]:
    rows: list[dict[str, str]] = []
    with open(path, encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            line = raw.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) < 3:
                raise SystemExit(f"{path}:{lineno}: expected >=3 tab columns")
            name = parts[0].strip()
            value_text = parts[1].strip()
            kind = parts[2].strip() if len(parts) > 2 else ""
            note = parts[3].strip() if len(parts) > 3 else ""
            try:
                value = int(value_text, 0)
            except ValueError:
                raise SystemExit(f"{path}:{lineno}: bad integer {value_text!r}")
            rows.append({"name": name, "value": value, "kind": kind,
                         "note": note, "where": f"{os.path.basename(path)}:{lineno}"})
    return rows


def parse_eightcc(path: str) -> list[dict[str, object]]:
    rows: list[dict[str, object]] = []
    with open(path, encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            line = raw.rstrip("\n")
            if not line.strip() or line.lstrip().startswith("#"):
                continue
            parts = line.split("\t")
            if len(parts) != 4:
                raise SystemExit(f"{path}:{lineno}: expected 4 tab columns, got {len(parts)}")
            index, name, value_text, domain = (p.strip() for p in parts)
            try:
                value = int(value_text, 0)
            except ValueError:
                raise SystemExit(f"{path}:{lineno}: bad integer {value_text!r}")
            rows.append({"index": index, "name": name, "value": value,
                         "domain": domain, "where": f"{path}:{lineno}"})
    return rows


def validate(eightcc: list[dict[str, object]], consts: list[dict[str, str]]) -> None:
    problems: list[str] = []

    if len(eightcc) != 200:
        problems.append(f"eightcc.tsv: expected 200 intents, found {len(eightcc)}")
    seen: dict[str, str] = {}
    for row in eightcc:
        name = str(row["name"])
        where = str(row["where"])
        if len(name) != 8:
            problems.append(f"{where}: intent {name!r} is not 8 characters")
            continue
        if name[3] != "/":
            problems.append(f"{where}: intent {name!r} byte 3 is not '/'")
        want = fold(name)
        if row["value"] != want:
            problems.append(
                f"{where}: intent {name!r} immediate {row['value']:#018x} != ASCII fold {want:#018x}")
        if name in seen:
            problems.append(f"{where}: duplicate intent {name!r} (also {seen[name]})")
        seen[name] = where

    for row in consts:
        name, where = row["name"], row["where"]
        if row["kind"] not in KIND_ORDER:
            problems.append(f"{where}: unknown kind {row['kind']!r} for {name!r}")
        if row["kind"] == "status":
            # A status word IS an EightCC: exactly 8 characters whose value must
            # equal the little-endian ASCII fold of the name itself.
            if len(name) != 8:
                problems.append(f"{where}: status name {name!r} is not 8 characters")
                continue
            if name[3] != "/":
                problems.append(f"{where}: status name {name!r} byte 3 is not '/'")
            want = fold(name)
            if row["value"] != want:
                problems.append(
                    f"{where}: status {name!r} value {row['value']:#018x} != ASCII fold {want:#018x}")
        else:
            # Layout/ctrl/slot names are ordinary Slash-Tower identifiers: every
            # '/' must sit between non-empty segments and '_' is forbidden.
            if not name or name.startswith("/") or name.endswith("/") or "//" in name:
                problems.append(f"{where}: ABI name {name!r} is not a valid Slash-Tower name")
            if "_" in name or any(ch.isspace() for ch in name):
                problems.append(f"{where}: ABI name {name!r} contains a forbidden character")
        if name in seen:
            problems.append(f"{where}: ABI name {name!r} also declared at {seen[name]}")
        seen[name] = where

    if problems:
        sys.stderr.write("gen_abi_table: INPUT TABLE VALIDATION FAILED\n")
        for p in problems:
            sys.stderr.write(f"  - {p}\n")
        raise SystemExit(2)


GPL_LINES = [
    "Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.",
    "",
    "This program is free software: you can redistribute it and/or modify",
    "it under the terms of the GNU General Public License as published by",
    "the Free Software Foundation, either version 3 of the License, or",
    "(at your option) any later version.",
    "",
    "This program is distributed in the hope that it will be useful,",
    "but WITHOUT ANY WARRANTY; without even the implied warranty of",
    "MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the",
    "GNU General Public License for more details.",
    "",
    "You should have received a copy of the GNU General Public License",
    "along with this program. If not, see <https://www.gnu.org/licenses/>.",
]
GPL_AE = "\n".join("// " + line if line else "//" for line in GPL_LINES) + "\n"
GPL_C = ("/*\n" + "\n".join(" * " + line if line else " *" for line in GPL_LINES)
         + "\n */\n")

def c_string_literal(text: str, indent: str = "    ") -> str:
    """Render `text` as one C string literal per line (portable, readable)."""
    chunks: list[str] = []
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines = lines[:-1]          # a trailing newline would otherwise double
    for line in lines:
        escaped = (line.replace("\\", "\\\\").replace('"', '\\"')
                       .replace("\t", "\\t"))
        chunks.append(f'{indent}"{escaped}\\n"')
    return "\n".join(chunks)


def render_prelude(eightcc: list[dict[str, object]], consts: list[dict[str, str]]) -> str:
    out: list[str] = []
    out.extend(GPL_AE.rstrip("\n").split("\n"))
    out.append("")
    out.append("/* GENERATED by Aethelium tools/gen_abi_table.py -- do NOT edit.")
    out.append(" *")
    out.append(" * Aethelium ABI prelude (the single definition point of the ICC/EightCC ABI")
    out.append(" * constants).  The compiler embeds this exact text and parses it as the first")
    out.append(" * input of every compilation, so every name below is automatically visible.")
    out.append(" *")
    out.append(" * Sources of truth (regenerate with `tools/gen_abi_table.py --write`):")
    out.append(" *   eightcc/eightcc.tsv      -- the 200 callable ICC intents (200 rows)")
    out.append(" *   eightcc/icc_status.tsv   -- status words / control word / slot / layouts")
    out.append(" *")
    out.append(" * Status words and intents whose name is exactly 8 ASCII characters are also")
    out.append(" * checked against the little-endian ASCII fold of that name by the generator.")
    out.append(" */")
    out.append("")
    out.append("/* ---- ICC intents (callable: `Mem/PrjW(args)` compiles to one ICC call) ---- */")
    for row in eightcc:
        out.append(f"const {row['name']}: UInt64 = 0x{int(row['value']):016X}   /* {row['index']} {row['domain']} */")
    out.append("")
    out.append("/* ---- ABI constants (status words, slice control word, slot, layouts) ---- */")
    for kind in KIND_ORDER:
        rows = [r for r in consts if r["kind"] == kind]
        if not rows:
            continue
        out.append(f"/* {kind} */")
        for row in rows:
            note = f"   /* {row['note']} */" if row["note"] else ""
            out.append(f"const {row['name']}: UInt64 = 0x{row['value']:016X}{note}")
    out.append("")
    out.append("/* NOTE: `Err/Sip!` (docs/ICC.md section 4) is in the compiler's ABI table but")
    out.append(" * cannot appear here: '!' is not an Aethelium identifier character.  It is still")
    out.append(" * offered as a spelling suggestion by the compiler's diagnostics. */")
    out.append("")
    return "\n".join(out) + "\n"


def render_header() -> str:
    return f"""{GPL_C}/* GENERATED by Aethelium tools/gen_abi_table.py -- do NOT edit.
 *
 * The ABI symbol surface consulted by the compiler frontend and code generator:
 *   * named ICC calls (`Hdw/PioB(0x60)`) are resolved against `g_eightcc_table`;
 *   * the ABI constants (status words, slice control word, ICC slot, Sys/Info and
 *     Sys/MemT layouts) are resolved against `g_abi_constants`;
 *   * `abi_nearest_name()` backs the "closest legal item" diagnostics;
 *   * `g_abi_prelude_source` is the Aethelium-source prelude the compiler parses
 *     as its first input, so the constants are automatically visible.
 */

#ifndef AETHELIUM_ABI_TABLE_H
#define AETHELIUM_ABI_TABLE_H

#include <stddef.h>
#include <stdint.h>

typedef enum {{
    ABI_KIND_STATUS = 0,
    ABI_KIND_LAYOUT = 1,
    ABI_KIND_CTRL   = 2,
    ABI_KIND_SLOT   = 3
}} AbiConstKind;

typedef struct {{
    const char *name;
    uint64_t    value;
    uint8_t     kind;
    const char *note;
}} AbiConstant;

typedef struct {{
    const char *name;      /* the 8-character EightCC intent, e.g. "Hdw/PioB" */
    uint64_t    immediate; /* little-endian ASCII fold, carried in RAX        */
    unsigned    index;     /* dictionary ordinal from eightcc.tsv (1..200)    */
    const char *domain;    /* leading 3-character domain                      */
}} AbiEightCC;

extern const AbiConstant g_abi_constants[];
extern const size_t      g_abi_constant_count;
extern const AbiEightCC  g_eightcc_table[];
extern const size_t      g_eightcc_count;

/* The Aethelium-source ABI prelude, embedded verbatim (newline-terminated). */
extern const char g_abi_prelude_source[];

/* Synthetic source name under which the embedded prelude is compiled.  The
 * reserved-name guard is suppressed for this name (the prelude is the one place
 * where the ABI constants are legitimately declared). */
#define ABI_PRELUDE_SOURCE_NAME "<abi-prelude:AethelABI.ae>"

/* Exact-name lookups; NULL when absent. */
const AbiConstant *abi_constant_lookup(const char *name);
const AbiEightCC  *abi_eightcc_lookup(const char *name);

/* Levenshtein edit distance of two NUL-terminated ASCII strings. */
int abi_edit_distance(const char *a, const char *b);

/* Nearest legal ABI name (constants + intents) for a misspelling.  Returns NULL
 * when nothing is close enough to be a useful suggestion.  When `out_distance` is
 * non-NULL it receives the edit distance of the returned name. */
const char *abi_nearest_name(const char *name, int *out_distance);

/* 1 when `name` is a reserved ABI constant name (declaring it in user source is
 * a hard error: the ABI has exactly one definition point). */
int abi_name_is_reserved(const char *name);

#endif /* AETHELIUM_ABI_TABLE_H */
"""


def render_source(eightcc: list[dict[str, object]], consts: list[dict[str, str]],
                  prelude: str) -> str:
    lines: list[str] = []
    lines.append(GPL_C.rstrip("\n"))
    lines.append("")
    lines.append("/* GENERATED by Aethelium tools/gen_abi_table.py -- do NOT edit. */")
    lines.append("")
    lines.append('#include "abi_table.h"')
    lines.append("#include <string.h>")
    lines.append("")
    lines.append("const AbiConstant g_abi_constants[] = {")
    for row in consts:
        note = row["note"].replace('"', "'")
        lines.append(f'    {{ "{row["name"]}", 0x{row["value"]:016X}ULL, {KIND_ENUM[row["kind"]]}, "{note}" }},')
    lines.append("};")
    lines.append("const size_t g_abi_constant_count = sizeof(g_abi_constants) / sizeof(g_abi_constants[0]);")
    lines.append("")
    lines.append("const AbiEightCC g_eightcc_table[] = {")
    for row in eightcc:
        lines.append(f'    {{ "{row["name"]}", 0x{int(row["value"]):016X}ULL, {int(row["index"])}u, "{row["domain"]}" }},')
    lines.append("};")
    lines.append("const size_t g_eightcc_count = sizeof(g_eightcc_table) / sizeof(g_eightcc_table[0]);")
    lines.append("")
    lines.append("const char g_abi_prelude_source[] =")
    lines.append(c_string_literal(prelude))
    lines.append("    ;")
    lines.append("")
    lines.append("""const AbiConstant *abi_constant_lookup(const char *name) {
    size_t i;
    if (!name) return NULL;
    for (i = 0; i < g_abi_constant_count; i++) {
        if (strcmp(g_abi_constants[i].name, name) == 0) return &g_abi_constants[i];
    }
    return NULL;
}

const AbiEightCC *abi_eightcc_lookup(const char *name) {
    size_t i;
    if (!name) return NULL;
    for (i = 0; i < g_eightcc_count; i++) {
        if (strcmp(g_eightcc_table[i].name, name) == 0) return &g_eightcc_table[i];
    }
    return NULL;
}

int abi_edit_distance(const char *a, const char *b) {
    /* Levenshtein distance; two rolling rows, bounded by the shorter name. */
    size_t la, lb, i, j;
    int prev[64];
    int cur[64];
    if (!a || !b) return 1 << 20;
    la = strlen(a);
    lb = strlen(b);
    if (la >= 64 || lb >= 64) return 1 << 20;
    for (j = 0; j <= lb; j++) prev[j] = (int)j;
    for (i = 1; i <= la; i++) {
        cur[0] = (int)i;
        for (j = 1; j <= lb; j++) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int del = prev[j] + 1;
            int ins = cur[j - 1] + 1;
            int sub = prev[j - 1] + cost;
            int best = del < ins ? del : ins;
            if (sub < best) best = sub;
            cur[j] = best;
        }
        for (j = 0; j <= lb; j++) prev[j] = cur[j];
    }
    return prev[lb];
}

const char *abi_nearest_name(const char *name, int *out_distance) {
    /* The suggestion must be a *legal item in the same domain*: suggesting
     * `Sys/Info` for a broken `Hdw/PioB` would be noise.  A candidate is only
     * considered when its 3-character domain prefix equals the query's. */
    const char *best = NULL;
    int best_distance = 1 << 20;
    int threshold;
    size_t i;
    char query_domain[4];
    size_t qlen;

    if (!name || !name[0]) return NULL;
    qlen = strlen(name);
    threshold = (qlen <= 8) ? 2 : 3;

    if (qlen >= 3) {
        query_domain[0] = name[0];
        query_domain[1] = name[1];
        query_domain[2] = name[2];
        query_domain[3] = '\\0';
    } else {
        query_domain[0] = '\\0';
    }

    for (i = 0; i < g_eightcc_count; i++) {
        const char *cand = g_eightcc_table[i].name;
        int d;
        if (query_domain[0] && strncmp(cand, query_domain, 3) != 0) continue;
        d = abi_edit_distance(name, cand);
        if (d < best_distance) { best_distance = d; best = cand; }
    }
    for (i = 0; i < g_abi_constant_count; i++) {
        const char *cand = g_abi_constants[i].name;
        int d;
        if (query_domain[0] && strncmp(cand, query_domain, 3) != 0) continue;
        d = abi_edit_distance(name, cand);
        if (d < best_distance) { best_distance = d; best = cand; }
    }

    if (best && best_distance <= threshold) {
        if (out_distance) *out_distance = best_distance;
        return best;
    }
    return NULL;
}

int abi_name_is_reserved(const char *name) {
    return abi_constant_lookup(name) != NULL;
}
""")
    return "\n".join(lines)


def build(root: str) -> dict[str, str]:
    eightcc_rows = parse_eightcc(os.path.join(root, "eightcc", "eightcc.tsv"))
    const_rows = parse_table(os.path.join(root, "eightcc", "icc_status.tsv"))
    validate(eightcc_rows, const_rows)
    prelude = render_prelude(eightcc_rows, const_rows)
    return {
        TABLE_H_PATH: render_header(),
        TABLE_C_PATH: render_source(eightcc_rows, const_rows, prelude),
        PRELUDE_PATH: prelude,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=DEFAULT_ROOT)
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    artifacts = build(root)

    if args.check:
        drift = []
        for rel, text in artifacts.items():
            path = os.path.join(root, rel)
            try:
                with open(path, encoding="utf-8") as fh:
                    on_disk = fh.read()
            except OSError as exc:
                drift.append(f"{rel}: cannot read ({exc})")
                continue
            if on_disk != text:
                drift.append(f"{rel}: stale (regenerate with tools/gen_abi_table.py --write)")
        if drift:
            sys.stderr.write("gen_abi_table --check: GENERATED ARTIFACTS OUT OF DATE\n")
            for d in drift:
                sys.stderr.write(f"  - {d}\n")
            return 1
        print(f"gen_abi_table --check: OK ({len(artifacts)} artifacts match the tables)")
        return 0

    for rel, text in artifacts.items():
        path = os.path.join(root, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text)
        print(f"wrote {rel} ({len(text)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
