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
# mutation_check.sh -- prove this round's assertions can fail (the R-25/R-31/R-41
# /R-47 discipline: an assertion that cannot fail is not an assertion).
#
# The whole check runs inside a PRIVATE COPY of the repository.  A shared working
# tree is unusable for this purpose: another `make` can replace the mutated
# compiler between the rebuild and the assertion, which shows up as a flaky
# "undetected" mutation.  The copy also means the working tree is never edited.
#
# For every mutation the script
#   1. restores the pristine compiler sources inside the copy,
#   2. edits the implementation back to (or towards) the wrong behaviour,
#   3. deletes the affected object files and rebuilds `aethelc` (so the rebuild
#      cannot be skipped by a timestamp comparison),
#   4. runs the specific `tests/e0_assert.py` check, which must now FAIL.
#
# A mutation "passes" only when the mutated compiler BUILDS and the targeted check
# FAILS.  A mutation whose compiler does not build is an error: a compile break
# proves nothing about the assertion.
#
# Usage: tests/mutation_check.sh        (the repository is located from this file;
#        the compiler under test is the copy's own build)
# Exit:  0 = every mutation was detected, 1 = at least one was not, 2 = setup error.
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PY="${PYTHON:-python3}"
WORK_ROOT="$(mktemp -d /tmp/aethelium-mutation.XXXXXX)"
WORK="$WORK_ROOT/repo"
PRISTINE="$WORK_ROOT/pristine"
export MUT_ROOT="$WORK"

cleanup() { rm -rf "$WORK_ROOT"; }
trap cleanup EXIT INT TERM

echo "== mutation check (isolated copy): $WORK"
mkdir -p "$WORK"
# Copy only what a compiler build needs.  A whole-tree copy is not an option
# (this repository carries a large `.git`, vendor payloads and unrelated host
# tools; `rsync` also intermittently fails here with "mkstempsock: Invalid
# argument", and `tar --exclude` does not match the `./`-prefixed names).
for item in core Makefile tests eightcc tools docs; do
  cp -R "$ROOT/$item" "$WORK/" || {
    echo "mutation_check: ERROR: could not copy $item" >&2; exit 2; }
done
AETHELC="$WORK/build/output/aethelc"

# The snapshot MUST cover every tree a mutation can touch, otherwise mutations
# accumulate across runs: the C sources live under core/toolsC, the assembly
# weaver under core/toolsASM, and the checkers under tests/.
mkdir -p "$PRISTINE"
cp -R "$WORK/core/toolsC" "$WORK/core/toolsASM" "$PRISTINE/" \
  || { echo "mutation_check: ERROR: could not snapshot the compiler sources" >&2; exit 2; }
cp -R "$WORK/tests" "$PRISTINE/" \
  || { echo "mutation_check: ERROR: could not snapshot tests/" >&2; exit 2; }

restore_sources() {
  rm -rf "$WORK/core/toolsC" "$WORK/core/toolsASM" "$WORK/tests"
  # -p preserves the pristine mtimes.  Without it every restore gives every
  # source a fresh timestamp, and with the `-MMD` header dependencies that the
  # compiler Makefile now emits every object looks out of date -- a full rebuild
  # per mutation instead of one object.
  cp -Rp "$PRISTINE/toolsC" "$PRISTINE/toolsASM" "$WORK/core/" || return 1
  cp -Rp "$PRISTINE/tests" "$WORK/tests" || return 1
}

# Object file that a source path compiles to, or nothing for a file that is not
# compiled on its own (a header, or the Python checker).  Sources are mapped by
# dropping the extension, matching $(OUTPUT_DIR)/<relpath>.o in the Makefile.
obj_of() {   # <relpath>
  case "$1" in
    *.c|*.asm) printf '%s\n' "$WORK/build/output/${1%.*}.o" ;;
    *)         return 1 ;;
  esac
}

rebuild() {   # <relpaths...>: drop their objects, then rebuild the compiler
  local rel obj
  for rel in "$@"; do
    if obj=$(obj_of "$rel"); then
      rm -f "$obj"
    fi
  done
  # Drop the compiler itself as well: GNU make 3.81 (the macOS one) compares
  # mtimes with 1-second granularity, so a rebuild that finishes inside the same
  # second as the previous link leaves the OLD binary in place -- which shows up
  # here as "mutation applied, rebuilt, but the check passes" (observed for real).
  rm -f "$AETHELC"
  make -C "$WORK" -j4 compilerCore >"$WORK_ROOT/build.log" 2>&1
}

MUTATIONS_PASS=0
MUTATIONS_FAIL=0
FAILED_NAMES=()

echo "-- baseline build"
if ! rebuild; then
  echo "mutation_check: ERROR: the pristine copy does not build" >&2
  tail -10 "$WORK_ROOT/build.log" >&2
  exit 2
fi
PRISTINE_SHA="$(shasum -a 256 "$AETHELC" | awk '{print $1}')"
echo "   baseline compiler: $PRISTINE_SHA"

# <script> defaults to tests/e0_assert.py; pass a 5th argument to drive another
# checker (tests/check_aetb_layout.py for the D-73 layout gate).  The checker must
# accept `--root DIR --aethelc PATH --only NAME` and exit non-zero on FAIL.
run_mutation() {   # <name> <check> <relpaths> <python-snippet> [<checker-script>]
  local name="$1" check="$2" paths="$3" snippet="$4" checker="${5:-tests/e0_assert.py}"
  local log="$WORK_ROOT/$name.log"
  local rel

  if [ -n "${MUT_ONLY:-}" ] && [ "$MUT_ONLY" != "$name" ]; then
    return
  fi
  echo "---- mutation: $name (expects '$check' to FAIL)"

  if ! restore_sources; then
    echo "mutation_check: ERROR: could not restore the pristine sources" >&2
    MUTATIONS_FAIL=$((MUTATIONS_FAIL + 1)); FAILED_NAMES+=("$name (restore)")
    return
  fi
  if ! "$PY" -c "$snippet" >"$log" 2>&1; then
    echo "mutation_check: FAIL: could not apply mutation '$name'" >&2
    cat "$log" >&2
    MUTATIONS_FAIL=$((MUTATIONS_FAIL + 1)); FAILED_NAMES+=("$name (apply)")
    return
  fi

  # shellcheck disable=SC2086
  if ! rebuild $paths; then
    echo "mutation_check: ERROR: the mutated compiler did not build for '$name'" >&2
    tail -8 "$WORK_ROOT/build.log" >&2
    MUTATIONS_FAIL=$((MUTATIONS_FAIL + 1)); FAILED_NAMES+=("$name (build)")
    return
  fi

  for rel in $paths; do
    if obj=$(obj_of "$rel"); then
      if [ ! -f "$obj" ]; then
        echo "mutation_check: ERROR: '$name' was not compiled" >&2
        MUTATIONS_FAIL=$((MUTATIONS_FAIL + 1)); FAILED_NAMES+=("$name (stale build)")
        return
      fi
    fi
  done

  if "$PY" "$WORK/$checker" --root "$WORK" --aethelc "$AETHELC" --only "$check" \
        >"$log" 2>&1; then
    echo "mutation_check: FAIL: '$name' was NOT detected by '$check'" >&2
    tail -6 "$log" >&2
    MUTATIONS_FAIL=$((MUTATIONS_FAIL + 1)); FAILED_NAMES+=("$name (undetected)")
  else
    echo "mutation_check: PASS: '$name' detected (as required)"
    # show WHICH assertion fired -- a detection whose message is never seen is
    # only half the evidence
    grep -m 1 -A 3 '^FAIL' "$log" | sed 's/^/    /' || true
    MUTATIONS_PASS=$((MUTATIONS_PASS + 1))
  fi
}

# =============================================================================
# Owner ruling D-73 / R-1 -- the frozen header offsets, checked on the
# AUTHORITATIVE DIRECT emission paths (`.ae -> <format>`).  Aethelium is
# linker-less, so there is exactly one authoritative emitter per format:
#   .aetb/.aeb -> aetb_gen.c          .aki -> aki_gen.c + _weave_aki_structure
#   .hda       -> hda_gen.c           .srv -> srv_gen.c
# The retired `.let -> container` route is asserted to REFUSE, not to emit.
# Driven by tests/check_aetb_layout.py (the 5th argument to run_mutation).
# =============================================================================

# --- the gate's own frozen table must be load-bearing ------------------------
run_mutation "aetb-frozen-table-drift" "emit-aetb" \
  "tests/check_aetb_layout.py" '
import os
q = chr(34)
p = os.path.join(os.environ["MUT_ROOT"], "tests/check_aetb_layout.py")
src = open(p, encoding="utf-8").read()
old = q + "constant_truth" + q + ": 0x60,"
new = q + "constant_truth" + q + ": 0x61,"
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- D-73 (1): the emitter writes ConstantTruth one byte late ----------------
# Behaviour-only (the struct is untouched, so it builds): the zone the header
# points at is no longer the zone the file contains.
run_mutation "aetb-emit-truth-offset-plus-one" "emit-aetb" \
  "core/toolsC/aetb/src/aetb_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/aetb/src/aetb_gen.c")
src = open(p, encoding="utf-8").read()
old = """    hdr.constant_truth_offset = current_offset;"""
new = """    hdr.constant_truth_offset = current_offset + 1; /* MUTATION */"""
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- D-73 (2): a zone SIZE is written one byte too small --------------------
run_mutation "aetb-truth-size-minus-one" "consumer-zones" \
  "core/toolsC/aetb/src/aetb_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/aetb/src/aetb_gen.c")
src = open(p, encoding="utf-8").read()
old = """    hdr.constant_truth_size = gen->constant_truth_size;"""
new = """    hdr.constant_truth_size = (gen->constant_truth_size > 0)
        ? gen->constant_truth_size - 1 : 0; /* MUTATION */"""
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- D-45 / D-73 (3): `.aeb` publishes a different offset than `.aetb` -------
run_mutation "aeb-offset-diverges-from-aetb" "aeb-equals-aetb" \
  "core/toolsC/compiler/src/main/aethelc_main.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/main/aethelc_main.c")
src = open(p, encoding="utf-8").read()
old = """        FILE *out = fopen(output_file, "wb");
        if (!out) {"""
new = """        if (target_format == FORMAT_AEB && binary_size > 0x78) {
            binary_data[0x70] = (uint8_t)(binary_data[0x70] + 1u);  /* MUTATION */
        }
        FILE *out = fopen(output_file, "wb");
        if (!out) {"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- D-73 (4): the generated assembly view goes stale ------------------------
run_mutation "layout-inc-stale" "layout-inc-fresh" \
  "core/toolsASM/include/aethel_layout.inc" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsASM/include/aethel_layout.inc")
src = open(p, encoding="utf-8").read()
old = "%define AETB_OFF_MODE              0xD0"
new = "%define AETB_OFF_MODE              0xD1"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- DIRECT `.ae -> .aki`: the AKI extension's mode/affinity slot ------------
# `_weave_aki_structure` IS the direct AKI emitter (aki_gen.c builds the buffers
# and calls it).  Writing mode at 0x78 puts it on the genesis/point extension
# slot, which is what the retired design layout did.
run_mutation "aki-mode-affinity-back-to-0x78" "emit-aki" \
  "core/toolsASM/src/core/binary_weaver.asm" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsASM/src/core/binary_weaver.asm")
src = open(p, encoding="utf-8").read()
old = """    mov byte [rbx + AKI_OFF_MODE_AFFINITY], al"""
new = """    mov byte [rbx + AKI_OFF_GENESIS_EXT], al   ; MUTATION: mode back at 0x78"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- DIRECT `.ae -> .aki`: the header CRC must be at 0xD8, not 0xFC ----------
run_mutation "aki-crc-back-to-0xfc" "emit-aki" \
  "core/toolsASM/src/core/binary_weaver.asm" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsASM/src/core/binary_weaver.asm")
src = open(p, encoding="utf-8").read()
old = """        mov rdi, rbx
        mov rsi, AKI_OFF_CRC"""
new = """        mov rdi, rbx
        mov rsi, 0xFC                    ; MUTATION: void coverage length"""
assert src.count(old) == 1, "anchor missing"
src = src.replace(old, new, 1)
old2 = """        mov[rbx + AKI_OFF_CRC], eax"""
new2 = """        mov[rbx + 0xFC], eax             ; MUTATION: void crc offset"""
assert src.count(old2) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old2, new2, 1))
' "tests/check_aetb_layout.py"

# --- DIRECT `.ae -> .aki`: the build/version stamp fields must stay zero -----
# The emitted AKI layout is boot-verified; the gate locks the observation that
# 0xC8/0xD0/0xD4/0xDC/0xE0/0xE4 are unwritten, so a silent "alignment" cannot
# land in an artifact without someone deciding to.
run_mutation "aki-version-stamp-silently-written" "emit-aki" \
  "core/toolsASM/src/core/binary_weaver.asm" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsASM/src/core/binary_weaver.asm")
src = open(p, encoding="utf-8").read()
old = """    mov rax, [r12 + INPUT_PULSE_MEM_SIZE_OFF]
    mov [rbx + AKI_OFF_PULSE_MEMORY], rax"""
new = """    mov rax, [r12 + INPUT_PULSE_MEM_SIZE_OFF]
    mov [rbx + AKI_OFF_PULSE_MEMORY], rax
    mov dword [rbx + 0xD0], 1            ; MUTATION: write build/version"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- DIRECT `.ae -> .hda`: act/flow must stay at the confirmed 0x60 ---------
run_mutation "hda-direct-actflow-back-to-0x40" "emit-hda" \
  "core/toolsC/compiler/src/formats/hda/hda_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/hda/hda_gen.c")
src = open(p, encoding="utf-8").read()
old = """    hda_header_set_act_flow(&hdr, current_offset, (uint64_t)code_size);"""
new = """    hda_poke_u64((uint8_t *)&hdr, 0x40, current_offset);   /* MUTATION */
    hda_poke_u64((uint8_t *)&hdr, 0x48, (uint64_t)code_size);"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- DIRECT `.ae -> .srv`: schema/nexus must stay at the design 0x60 --------
run_mutation "srv-direct-schema-offset-plus-one" "emit-srv" \
  "core/toolsC/compiler/src/formats/srv/srv_gen.c" '
import os
# the offset lives in the single authority header; the `.c` path is listed only
# so the harness recompiles it against the mutated header
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/srv_layout.h")
src = open(p, encoding="utf-8").read()
old = "#define SRV_OFF_SCHEMA_OFF       0x60u"
new = "#define SRV_OFF_SCHEMA_OFF       0x61u"
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- the retired `.let -> container` route must NOT come back to life -------
run_mutation "deprecated-let-re-enabled" "deprecated-let-refused" \
  "core/toolsC/compiler/src/formats/let/let_weaver_bridge.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/let/let_weaver_bridge.c")
src = open(p, encoding="utf-8").read()
old = """        case LET_WEAVE_TARGET_AKI:
        case LET_WEAVE_TARGET_SRV:
        case LET_WEAVE_TARGET_HDA:
        case LET_WEAVE_TARGET_AETB:
            fprintf(stderr,"""
new = """        case LET_WEAVE_TARGET_AETB:
            ret = weave_aetb_structure(&input);   /* MUTATION */
            break;
        case LET_WEAVE_TARGET_AKI:
        case LET_WEAVE_TARGET_SRV:
        case LET_WEAVE_TARGET_HDA:
            fprintf(stderr,"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- magic: the SRV constant must agree with the live emitter ---------------
# This is the owner-authorised P0 magic fix turned into a lock: reverting it must
# be caught by the text-level cross-check immediately.
run_mutation "srv-magic-in-binary-format-reverted" "magic-constants" \
  "core/toolsC/include/binary_format.h" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/include/binary_format.h")
src = open(p, encoding="utf-8").read()
old = "#define SRV_MAGIC      0x21565253   /* \"SRV!\" in little-endian */"
new = "#define SRV_MAGIC      0x21525653   /* MUTATION: SVR! */"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- magic: the shared format header must agree too -------------------------
run_mutation "srv-magic-in-format-common-reverted" "magic-constants" \
  "core/toolsC/compiler/src/formats/common/format_common.h" '
import os
p = os.path.join(os.environ["MUT_ROOT"],
                 "core/toolsC/compiler/src/formats/common/format_common.h")
src = open(p, encoding="utf-8").read()
old = "#define MAGIC_SRV               0x21565253  /* \"SRV!\" */"
new = "#define MAGIC_SRV               0x21525653  /* MUTATION: SVR! */"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- the SRV validator must read the LIVE layout, not the stale struct ------
# `srv_header_t` puts header/crc at 0xC8 while the emitter writes it at 0xFC.
# Validating over the stale offset must make a real `.srv` fail.
run_mutation "srv-validator-stale-layout" "srv-magic-validator" \
  "core/toolsC/compiler/src/middleend/codegen/binary_format.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"],
                 "core/toolsC/compiler/src/middleend/codegen/binary_format.c")
src = open(p, encoding="utf-8").read()
old = "uint32_t calculated_crc = calculate_crc32(copy, SRV_OFF_CRC);"
new = ("uint32_t calculated_crc = calculate_crc32(copy, "
       "offsetof(srv_header_t, header_crc)); /* MUTATION: stale layout */")
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
' "tests/check_aetb_layout.py"

# --- E-0.1: the ICC slot must be exactly six bytes ---------------------------
run_mutation "icc-slot-two-nops" "icc-slot" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
# Re-anchored (R-59): the padding loop lives in mc_emit_icc_slot at 8/12-space
# indentation; the old 4/8-space anchor had gone stale and the mutation never
# applied.
old = """        for (int i = 0; i < 4; i++) {
            if (mc_emit_u8(&ctx->code, 0x90) != 0) return -1;
        }"""
new = """        for (int i = 0; i < 2; i++) {
            if (mc_emit_u8(&ctx->code, 0x90) != 0) return -1;
        }"""
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- E-0.2: the EightCC lookup is what makes a named call an ICC call --------
run_mutation "eightcc-lookup-disabled" "icc-slot" \
  "core/toolsC/compiler/src/frontend/abi_table.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/frontend/abi_table.c")
src = open(p, encoding="utf-8").read()
old = """const AbiEightCC *abi_eightcc_lookup(const char *name) {
    size_t i;"""
new = """const AbiEightCC *abi_eightcc_lookup(const char *name) {
    size_t i;
    (void)name; (void)i; return NULL;"""
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- E-0.1: the literal hardware\isa\syscall() gate must stay two bytes ------
run_mutation "raw-gate-becomes-slot" "icc-raw-gate" \
  "core/toolsC/compiler/src/middleend/hardware_codegen.c core/toolsC/compiler/src/frontend/hardware_layer.c core/toolsC/compiler/src/middleend/x86_encoder.c core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
root = os.environ["MUT_ROOT"]

# every place that can emit the literal gate is reverted at once, so the mutation
# really removes the "raw gate stays 2 bytes" property instead of moving it.
targets = [
    ("core/toolsC/compiler/src/middleend/hardware_codegen.c",
     """static int hw_codegen_syscall(HardwareCodeGen *gen) {
    hw_codegen_emit_byte(gen, 0x0F);
    hw_codegen_emit_byte(gen, 0x05);
    return 2;
}""",
     """static int hw_codegen_syscall(HardwareCodeGen *gen) {
    hw_codegen_emit_byte(gen, 0x0F);
    hw_codegen_emit_byte(gen, 0x05);
    hw_codegen_emit_byte(gen, 0x90);
    hw_codegen_emit_byte(gen, 0x90);
    hw_codegen_emit_byte(gen, 0x90);
    hw_codegen_emit_byte(gen, 0x90);
    return 6;
}"""),
    ("core/toolsC/compiler/src/frontend/hardware_layer.c",
     """        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x05;
        return 2;""",
     """        opcode_bytes[0] = 0x0F;
        opcode_bytes[1] = 0x05;
        opcode_bytes[2] = 0x90;
        opcode_bytes[3] = 0x90;
        opcode_bytes[4] = 0x90;
        opcode_bytes[5] = 0x90;
        return 6;"""),
    ("core/toolsC/compiler/src/middleend/x86_encoder.c",
     """static int hw_encode_syscall(unsigned char *output, int output_size) {
    if (output_size < 2) return -1;
    output[0] = 0x0F;
    output[1] = 0x05;
    return 2;
}""",
     """static int hw_encode_syscall(unsigned char *output, int output_size) {
    if (output_size < 6) return -1;
    output[0] = 0x0F;
    output[1] = 0x05;
    output[2] = 0x90;
    output[3] = 0x90;
    output[4] = 0x90;
    output[5] = 0x90;
    return 6;
}"""),
]
for rel, old, new in targets:
    p = os.path.join(root, rel)
    src = open(p, encoding="utf-8").read()
    assert old in src, f"anchor missing in {rel}"
    open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))

# and the two inline gate emitters inside the code generator
cg = os.path.join(root, "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(cg, encoding="utf-8").read()
old = "return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0x05)) ? -1 : 0;"
new = ("return (mc_emit_u8(&ctx->code, 0x0F) || mc_emit_u8(&ctx->code, 0x05) ||\n"
       "            mc_emit_u8(&ctx->code, 0x90) || mc_emit_u8(&ctx->code, 0x90) ||\n"
       "            mc_emit_u8(&ctx->code, 0x90) || mc_emit_u8(&ctx->code, 0x90)) ? -1 : 0;")
assert src.count(old) == 2, "inline gate anchors"
open(cg, "w", encoding="utf-8").write(src.replace(old, new))
'

# --- E-0.3: the built-in ABI table must agree with the generated prelude -----
run_mutation "abi-table-drift" "abi-constants" \
  "core/toolsC/compiler/src/frontend/abi_table.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/frontend/abi_table.c")
src = open(p, encoding="utf-8").read()
old = "{ \"Res/Done\", 0x656E6F442F736552ULL,"
new = "{ \"Res/Done\", 0x656E6F442F736553ULL,"
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- E-0.4: sip/policy must land at the design offset 0x38 ------------------
run_mutation "srv-sip-at-old-offset" "srv-header" \
  "core/toolsC/compiler/src/formats/srv/srv_gen.c" '
import os
# the offset now lives in the single authority header; the `.c` path is listed
# only so the harness recompiles it against the mutated header
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/srv_layout.h")
src = open(p, encoding="utf-8").read()
old = "#define SRV_OFF_SIP_POLICY       0x38u"
new = "#define SRV_OFF_SIP_POLICY       0x78u"
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- E-0.4: sphere/id must be derived from the input, not from a literal ----
run_mutation "srv-literal-id" "srv-header" \
  "core/toolsC/compiler/src/formats/srv/srv_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/srv/srv_gen.c")
src = open(p, encoding="utf-8").read()
# Revert BOTH halves of the old placeholder: the identity comes from the input
# (domain/function feed the 12-byte payload) and the sphere/id type string says
# where it came from.  Note that `aethel_id_generate` currently ignores its
# id_type argument (registered in docs/EMIT-PLACEHOLDERS.md), so only reverting
# the payload derivation is observable -- reverting both is the honest mutation.
old = "AethelID sphere = srv_generate_aethel_id(opts->domain, opts->function, payload);"
new = ("memset(payload, 0, 12); payload[0] = 0x53; payload[1] = 0x52; payload[2] = 0x56;\n"
       "    AethelID sphere = srv_generate_aethel_id(\"system\", \"service\", payload);")
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- E-0.5: --emit aeb must produce an AETB core, not some other format -----
run_mutation "aeb-routed-to-bin" "aeb" \
  "core/toolsC/compiler/src/main/aethelc_main.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/main/aethelc_main.c")
src = open(p, encoding="utf-8").read()
old = "else if (strcmp(opts->emit_format, \"aeb\") == 0) target_format = FORMAT_AEB;"
new = "else if (strcmp(opts->emit_format, \"aeb\") == 0) target_format = FORMAT_BIN;"
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- AETB symbol-table growth must scale by element size --------------------
run_mutation "symtab-bytes-not-elements" "big-symtab" \
  "core/toolsC/aetb/src/aetb_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/aetb/src/aetb_gen.c")
src = open(p, encoding="utf-8").read()
old = "ENSURE_ELEM_CAPACITY(gen->symbols, gen->symbol_count, 1, gen->symbol_capacity, sizeof(AETBSymbol));"
new = "ENSURE_CAPACITY(gen->symbols, gen->symbol_count, 1, gen->symbol_capacity);"
assert old in src, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# =============================================================================
# SD-1..SD-6 -- the silent-defect round.  Every one of these defects produced a
# *successful* compile with wrong bytes and no diagnostic, so each assertion above
# is paired with a mutation that restores the wrong behaviour.
# =============================================================================

# --- SD-1: a narrow dereference goes back to an 8-byte load ----------------
# `Mem/LoadU8/U16/U32/U64` become byte-identical again, which is exactly what
# made `Mem/LoadU32(mt + 0x08)` read `version || count` and Find/Module return 2.
run_mutation "narrow-deref-goes-64-bit" "narrow-load" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """    if (width == 1) {
        /* movzx eax, byte [rax] = 0F B6 00 */"""
new = """    if (width == 1 && 0) {   /* MUTATION: always the 64-bit load */
        /* movzx eax, byte [rax] = 0F B6 00 */"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-2: the constant folds, but its ConstantTruth cell is left zero -----
# This is the half of the defect the .aki reader actually saw: the cell at
# constant/truth held eight zero bytes while `FIELDS * 8` evaluated to 64.
run_mutation "const-cell-left-zero" "const-fold" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """                } else if (mc_eval_const_expr(&mc, decl->data.var_decl.init, &init_value) == 0 &&
                           storage_size <= 8) {
                    memcpy(mc.truth.data + mc.truth.size, &init_value, storage_size);"""
new = """                } else if (mc_eval_const_expr(&mc, decl->data.var_decl.init, &init_value) == 0 &&
                           storage_size > 8) {   /* MUTATION: never materialise */
                    memcpy(mc.truth.data + mc.truth.size, &init_value, storage_size);"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-3: the integer base silently goes back to offset 0 ----------------
run_mutation "field-base-offset-zero" "field-base" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """                    if (!is_ptr && !is_struct_value) {
                        mc_error(ctx, access,"""
new = """                    if (!is_ptr && !is_struct_value && 0) {   /* MUTATION */
                        mc_error(ctx, access,"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-4: the port prefix is dropped again --------------------------------
run_mutation "port-prefix-dropped" "port-imm16" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """static int mc_emit_mov_dx_imm_prefixed(McCtx *ctx, uint16_t port) {
    if (!ctx) return -1;
    if (ctx->machine_bits != 16) {"""
new = """static int mc_emit_mov_dx_imm_prefixed(McCtx *ctx, uint16_t port) {
    if (!ctx) return -1;
    if (ctx->machine_bits != 16 && 0) {   /* MUTATION: no 0x66 */"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-5: a no-initialiser scalar global is no longer readable ------------
run_mutation "scalar-global-unreadable" "scalar-global" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
# CR-10 made the same kind test appear in the store paths too, so the anchor now
# carries the load body with it to stay unique.
# Re-anchored (R-59): the load body now lives in BOTH emitters (the aarch64 and
# the x86 symbol-resolution paths), so the anchor matches twice by design -- the
# mutation drops the PULSE_MEM acceptance at both sites together.
old = """            if (sym && (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM)) {
                uint32_t width = mc_type_size_from_name(ctx, sym->type_name);
                if (width == 0 || width > 8) width = 8;
                if (mc_emit_global_addr(ctx, sym, 0) != 0) return -1;
                return mc_emit_load_acc_from_rax_disp(ctx, 0, width);"""
new = """            if (sym && sym->kind == MC_SYM_GLOBAL) {   /* MUTATION */
                uint32_t width = mc_type_size_from_name(ctx, sym->type_name);
                if (width == 0 || width > 8) width = 8;
                if (mc_emit_global_addr(ctx, sym, 0) != 0) return -1;
                return mc_emit_load_acc_from_rax_disp(ctx, 0, width);"""
assert src.count(old) == 2, "expected the a64 and the x86 site, found %d" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new))
'

# --- SD-6: `.hda` contract/pt goes back to the zero placeholder ------------
run_mutation "hda-contract-entry-zero" "hda-entry" \
  "core/toolsC/compiler/src/formats/hda/hda_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/hda/hda_gen.c")
src = open(p, encoding="utf-8").read()
old = "    hda_header_set_contract_entry(&hdr, opts->contract_entry);   /* 0x30 */"
new = "    hda_header_set_contract_entry(&hdr, 0);   /* MUTATION: placeholder */"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-6b: the setter keeps working but loses its only caller ------------
# The field stays correct (a direct poke), so `hda-entry` still passes; only the
# zero-caller same-class gate may catch it.  This is the shape that hid the
# defect: a declared setter nobody invokes.
run_mutation "hda-setter-loses-its-caller" "emit-setters-live" \
  "core/toolsC/compiler/src/formats/hda/hda_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/hda/hda_gen.c")
src = open(p, encoding="utf-8").read()
old = "    hda_header_set_contract_entry(&hdr, opts->contract_entry);   /* 0x30 */"
new = ("    hda_poke_u64((uint8_t *)&hdr, 0x30, opts->contract_entry);   "
       "/* MUTATION: setter loses its only caller */")
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- D-79: the zero tail stops being declared (size) -----------------------
run_mutation "zero-tail-size-zero" "zero-tail" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = "    aetb_gen_set_pulse_memory_size(aetb, mc.pulse_memory_size);"
new = "    aetb_gen_set_pulse_memory_size(aetb, 0);   /* MUTATION: undeclare the zero tail */"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- D-79: the zero-tail start is wrong by one byte ------------------------
run_mutation "zero-tail-offset-plus-one" "zero-tail" \
  "core/toolsC/compiler/src/formats/hda/hda_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/hda/hda_gen.c")
src = open(p, encoding="utf-8").read()
# CR-2 moved this write onto the page-aligned `padded_end`; the drift is now
# "declared offset != the padded length the file actually ends at".
old = "    hda_poke_u64((uint8_t *)&hdr, HDA_OFF_PULSE, padded_end);                /* 0xF0 */"
new = "    hda_poke_u64((uint8_t *)&hdr, HDA_OFF_PULSE, padded_end + 1);            /* MUTATION */"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- D-79: the `.aki` size and its legacy 0xE8 alias drift apart -----------
run_mutation "aki-pulse-alias-dropped" "zero-tail" \
  "core/toolsASM/src/core/binary_weaver.asm" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsASM/src/core/binary_weaver.asm")
src = open(p, encoding="utf-8").read()
old = "    mov [rbx + AKI_OFF_PULSE_SIZE], eax        ; 0xF8: bytes to zero (u32)"
new = "    mov dword [rbx + AKI_OFF_PULSE_SIZE], 0    ; MUTATION: 0xF8 disagrees with 0xE8"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-8: `continue` goes back to being a silent no-op --------------------
# This is the exact shape that made all five `continue`s in AethelOS Stage-1's
# `S1/ParseBootae` fall through to the next statement while the build stayed green.
run_mutation "continue-becomes-noop" "continue-loop" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """        case AST_CONTINUE_STMT:
            if (ctx->continue_label >= 0) {
                /* SD-8：回到最内层循环头（while 的 l_loop 就是条件求值处）。 */
                return mc_emit_jmp_label(ctx, ctx->continue_label);
            }"""
new = """        case AST_CONTINUE_STMT:
            if (0) {   /* MUTATION: silent no-op */
                return mc_emit_jmp_label(ctx, ctx->continue_label);
            }
            return 0;   /* MUTATION: the old `default: return 0` behaviour */"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-8b: `break` outside a loop goes back to being silent --------------
# Regex anchors are used so the snippet carries no single quote (the harness
# passes it to `python -c` inside a single-quoted shell word).
run_mutation "break-outside-loop-silent" "continue-loop" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os, re
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
pat = re.compile(r"            /\* SD-8\uff08\u4e0d\u8bb8\u9759\u9ed8\uff09\uff1a\u5faa\u73af\u5916\u7684 break.*?\n            return -1;", re.S)
out, n = pat.subn("            return 0;   /* MUTATION: silent no-op */", src)
assert n == 2, "expected the a64 and the x86 site, found %d" % n
open(p, "w", encoding="utf-8").write(out)
'

# --- SD-8c: `for` goes back to being silently dropped --------------------
run_mutation "for-loop-silently-dropped" "for-loop" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os, re
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
# Re-anchored (R-59): a third `case AST_FOR_STMT:` site exists now (the
# trace_calls reachability walker), so the loose pattern matched three spans and
# the assert never held.  Anchor on the SD-8 refusal itself -- exactly the a64
# and the x86 emitter site.
pat = re.compile(r"        case AST_FOR_STMT:\n            return mc_emit_for_stmt\(ctx, stmt\);")
out, n = pat.subn("        case AST_FOR_STMT:\n            return 0;   /* MUTATION: drop the loop silently */", src)
assert n == 2, "expected the a64 and the x86 site, found %d" % n
open(p, "w", encoding="utf-8").write(out)
'

# --- SD-8d: `match` goes back to being silently dropped -------------------
run_mutation "match-arms-dropped" "match" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os, re
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
pat = re.compile(r"        case AST_MATCH_STMT:\n            return mc_emit_match_stmt\(ctx, stmt\);")
out, n = pat.subn("        case AST_MATCH_STMT:\n            return 0;   /* MUTATION: drop the match silently */", src)
assert n == 2, "expected the a64 and the x86 site, found %d" % n
open(p, "w", encoding="utf-8").write(out)
'

# --- SD-9: a `hardware{...}` block stops emitting its body ----------------
# This is the shape the ACLI line suspected ("the block-internal return never
# runs"): the block is entered and its statements are simply not emitted.
run_mutation "hardware-block-body-dropped" "hardware-return" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = "for (int j = 0; j < stmt->data.hw_block.stmt_count; j++) {"
new = "for (int j = 0; j < 0; j++) {   /* MUTATION: drop the block body */"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- SD-10: `as` goes back to binding looser than `+ - * / % << >>` --------
# Two mutations, because the fix has two halves:
#   * cast-precedence-reverted  -- the precedence edits are undone but the new
#     dangling-operator guard stays: the fixture is now REJECTED by the parser
#     (loudly), so `cast-add` cannot compile it and reports FAIL => detected.
#   * cast-add-silently-dropped -- precedence undone AND the guard removed, i.e.
#     the exact historical defect: `+ K` becomes a dead statement after `ret`.
run_mutation "cast-precedence-reverted" "cast-add" \
  "core/toolsC/compiler/src/frontend/parser/aec_parser.c" '
import os, re
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/frontend/parser/aec_parser.c")
src = open(p, encoding="utf-8").read()
subs = [
  (r"    ASTNode \*left = parse_cast\(parser\);", "    ASTNode *left = parse_unary(parser);"),
  (r"        node->data\.binary_op\.right = parse_cast\(parser\);", "        node->data.binary_op.right = parse_unary(parser);"),
  (r"static ASTNode\* parse_cast\(Parser \*parser\) \{\n    ASTNode \*left = parse_unary\(parser\);", "static ASTNode* parse_cast(Parser *parser) {\n    ASTNode *left = parse_shift(parser);"),
  (r"    ASTNode \*left = parse_shift\(parser\);", "    ASTNode *left = parse_cast(parser);"),
  (r"node->data\.range\.end = parse_shift\(parser\);", "node->data.range.end = parse_cast(parser);"),
  (r"        node->data\.binary_op\.right = parse_range\(parser\); /\* SD-10", "        node->data.binary_op.right = parse_cast(parser); /* SD-10"),
]
for pat, rep in subs:
    src, n = re.subn(pat, rep, src, count=1)
    assert n == 1, "anchor missing: %s" % pat
open(p, "w", encoding="utf-8").write(src)
'

run_mutation "cast-add-silently-dropped" "cast-add" \
  "core/toolsC/compiler/src/frontend/parser/aec_parser.c" '
import os, re
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/frontend/parser/aec_parser.c")
src = open(p, encoding="utf-8").read()
subs = [
  (r"    ASTNode \*left = parse_cast\(parser\);", "    ASTNode *left = parse_unary(parser);"),
  (r"        node->data\.binary_op\.right = parse_cast\(parser\);", "        node->data.binary_op.right = parse_unary(parser);"),
  (r"static ASTNode\* parse_cast\(Parser \*parser\) \{\n    ASTNode \*left = parse_unary\(parser\);", "static ASTNode* parse_cast(Parser *parser) {\n    ASTNode *left = parse_shift(parser);"),
  (r"    ASTNode \*left = parse_shift\(parser\);", "    ASTNode *left = parse_cast(parser);"),
  (r"node->data\.range\.end = parse_shift\(parser\);", "node->data.range.end = parse_cast(parser);"),
  (r"        node->data\.binary_op\.right = parse_range\(parser\); /\* SD-10", "        node->data.binary_op.right = parse_cast(parser); /* SD-10"),
]
for pat, rep in subs:
    src, n = re.subn(pat, rep, src, count=1)
    assert n == 1, "anchor missing: %s" % pat
open(p, "w", encoding="utf-8").write(src)
guard = re.compile(r"    if \(check\(parser, TK_PLUS\).*?\n        return left;\n    \}", re.S)
out, n = guard.subn("", src)
assert n == 1, "guard anchor missing (%d)" % n
open(p, "w", encoding="utf-8").write(out)
'

# --- SD-11: `&(E as ptr<S>)\field[...]` goes back to yielding a VALUE --------
# The indexed form gives up again (so the caller evaluates the object, i.e. the
# field's CONTENT) and the element size goes back to 1 (so a [8]UInt64 array is
# indexed byte-wise).  Both halves are reverted, exactly as they were.
run_mutation "cast-field-addr-evaluates-value" "cast-field-addr" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os, re
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
# (1) the indexed form goes back to giving up, so the caller falls back to
#     evaluating the object -- i.e. the field CONTENT instead of its ADDRESS.
pat1 = re.compile(r"if \(mc_resolve_access_layout\(ctx, obj, &obj_sym, &field\) != 0 \|\| !obj_sym \|\| !field\) \{.*?goto index_scaling;\n        \}", re.S)
src, n1 = pat1.subn("if (mc_resolve_access_layout(ctx, obj, &obj_sym, &field) != 0 || !obj_sym || !field) return -1;", src)
assert n1 == 1, "indexed-address fallback anchor missing (%d)" % n1
# (2) the element size goes back to 1, so any element wider than a byte is
#     scaled wrongly.
pat2 = re.compile(r"\n    /\* SD-11: the object may be a computed lvalue.*?\n    \}\n    return 1;", re.S)
src, n2 = pat2.subn("\n    return 1;", src)
assert n2 == 1, "element-size fallback anchor missing (%d)" % n2
open(p, "w", encoding="utf-8").write(src)
'

# --- SD-11b: casting a struct OBJECT to a pointer is allowed again ---------
# The owner ruled it a hard error; without the error the object's first word is
# silently used as the pointer, which is exactly the old silent-wrong-address.
run_mutation "struct-object-cast-allowed" "struct-object-cast" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """                mc_error(ctx, obj, hint);
                return -1;"""
new = """                (void)hint;   /* MUTATION: allow the object-first-word pointer again */"""
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- layout-comment fossil: a `[8]` annotation next to a 9-char string -------
# The trap that caused the Stage-1 `/AEFS/ANC` and AEFS `/AEFS/CKP` incidents:
# the comment disagreed with its own byte count (the value was right).  The
# contract-comment gate must catch it.
run_mutation "layout-comment-fossil-restored" "layout-comment-lengths" \
  "core/toolsC/aefstool/include/aefs_layout.h" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/aefstool/include/aefs_layout.h")
src = open(p, encoding="utf-8").read()
old = "/* [8]  \"AEFS/ANC\" 小端 0x434E412F53464541"
new = "/* [8]  \"/AEFS/ANC\" 小端 0x434E412F53464541"
assert src.count(old) == 1, "anchor missing"
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- R-56: the rel32 base for a user function call goes back to rel_off -------
# `disp = target_off - (rel_off + rel_width)` becomes `disp = target_off - rel_off`,
# i.e. every `call` lands exactly one displacement-width PAST the callee.  The
# targets then match no symbol at all, which is what the "rel32 base is wrong"
# hypothesis predicted and what tests/e0_assert.py --only call-targets must catch
# (including the `call 0x0` case, whose legitimately-zero target must move too).
run_mutation "call-target-base-wrong" "call-targets" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = "int64_t disp = (int64_t)target_off - (int64_t)(rel_off + (size_t)rel_width);"
new = "int64_t disp = (int64_t)target_off - (int64_t)(rel_off);   /* MUTATION: wrong rel32 base */"
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-1: the array length goes back to base 10 ----------------------------
# `strtoull(p, &next, 0)` -> `strtoull(p, &next, 10)`: the radix stops being
# self-detecting, so `[0x3C0]UInt8` parses as the decimal prefix "0" and the
# length is rejected/coerced again.  Detected by `e0_assert.py --only cr1-array-count`
# (the field after the hex-counted array moves from +0x3D0 back to +0x11).
run_mutation "cr1-array-count-base-10" "cr1-array-count" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = "factor = strtoull(p, &next, 0);                 /* CR-1: radix self-detecting */"
new = "factor = strtoull(p, &next, 10);                /* MUTATION: decimal only */"
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'
# and the diagnostic half: a length that cannot be parsed goes back to "one byte"
# (the pre-CR-1 `if (count == 0) count = 1;` path).  Detected by
# `e0_assert.py --only cr1-reject-bad-length`, which requires `[0x0]UInt8` and
# `[16Q]UInt8` to be REJECTED with a diagnostic.
run_mutation "cr1-bad-length-becomes-one-byte" "cr1-reject-bad-length" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os, re
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
pat = re.compile(r"        if \(mc_parse_array_count_text\(t \+ 1, \(size_t\)\(rbracket - t - 1\), &count\) != 0\) \{.*?\n        \}", re.S)
rep = "        if (mc_parse_array_count_text(t + 1, (size_t)(rbracket - t - 1), &count) != 0) {\n            count = 1;   /* MUTATION: pre-CR-1 silent one-byte collapse */\n        }"
src, n = pat.subn(rep, src, count=1)
assert n == 1, "anchor missing (%d)" % n
open(p, "w", encoding="utf-8").write(src)
'

# --- CR-2: the artifact stops being padded to the page boundary -------------
# `padded_end` becomes the unpadded content end, so pulse/off is no longer a
# multiple of 4096 and the zero tail's base is page-skewed.  Detected by
# `e0_assert.py --only zero-tail`.
run_mutation "cr2-pulse-not-page-aligned" "zero-tail" \
  "core/toolsC/compiler/src/formats/hda/hda_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/formats/hda/hda_gen.c")
src = open(p, encoding="utf-8").read()
old = """    uint64_t padded_end = (content_end + ((uint64_t)AETB_PULSE_ALIGN - 1)) &
                          ~((uint64_t)AETB_PULSE_ALIGN - 1);"""
new = """    uint64_t padded_end = content_end;   /* MUTATION: no page alignment */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-6: the element size goes back to the name-substring extraction ------
# The pre-CR-6 code: the text between the first `<` and the LAST `>` of the callee
# name.  For `ptr<UInt16>(p)[i]` that is "UInt16" (not a pointer form) and for
# `cast<ptr<UInt16>>(p)[i]` it is "ptr<UInt16"; both then step one byte and load
# one byte.  Detected by `e0_assert.py --only cr6-ptr-stride`.
run_mutation "cr6-ptr-stride-one-byte" "cr6-ptr-stride" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = "            const char *type_text = mc_unwrap_type_text(callee, type_buf, sizeof(type_buf));"
new = """            /* MUTATION: pre-CR-6 substring extraction */
            const char *type_text = NULL;
            {
                const char *lt = strchr(callee, (int)0x3C);
                const char *gt = strrchr(callee, (int)0x3E);
                if (lt && gt && gt > lt + 1) {
                    size_t len = (size_t)(gt - lt - 1);
                    if (len < sizeof(type_buf)) {
                        memcpy(type_buf, lt + 1, len);
                        type_buf[len] = (char)0;
                        type_text = type_buf;
                    }
                }
            }"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-2: the pad is no longer declared by the file length ------------------
# The bytes are still written (so the file length is page aligned) but `pulse/off`
# goes back to the unpadded content end: the trailing run is then undeclared.
# Detected by `check_aetb_layout.py --only emit-aetb` (zones must tile the file,
# and only a declared, all-zero pad may follow the last zone).
run_mutation "cr2-pad-undeclared" "emit-aetb" \
  "core/toolsC/aetb/src/aetb_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/aetb/src/aetb_gen.c")
src = open(p, encoding="utf-8").read()
old = "    hdr.pulse_memory_offset = padded_end;"
new = "    hdr.pulse_memory_offset = content_end;   /* MUTATION: pad left undeclared */"
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-2: the pad carries content instead of zeros --------------------------
run_mutation "cr2-pad-not-zero" "emit-aetb" \
  "core/toolsC/aetb/src/aetb_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/aetb/src/aetb_gen.c")
src = open(p, encoding="utf-8").read()
old = "        static const uint8_t zero_pad[64] = {0};"
new = "        static const uint8_t zero_pad[64] = {0xFF};   /* MUTATION: the pad is not zero */"
assert src.count(old) >= 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-8: indexing a scalar is silent again --------------------------------
# The IDENT-branch verdict is dropped, so `g/cr8/ctx/va[i]` on a UInt64 global
# compiles back into `&scalar + index` byte reads.  Detected by
# `e0_assert.py --only cr8-index-scalar`.
run_mutation "cr8-scalar-index-silent" "cr8-index-scalar" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """            if (elem_size == 0 && mc_type_is_known_non_indexable(ctx, sym->type_name)) {
                /* CR-8: `g/ml/ctx/va[index]` on a UInt64 global. */
                mc_index_type_error(ctx, access, obj->data.ident.name, sym->type_name);
            }"""
new = """            (void)mc_type_is_known_non_indexable;   /* MUTATION: no CR-8 verdict */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-2b: the zero-tail reference base is off by one byte -----------------
# The owner asked for exactly this mutation: write the base the code resolves
# against one byte away from the base the header declares.  Detected by
# `e0_assert.py --only pulse-refs-base` (the minimum zero-tail reference no longer
# equals pulse/off).
run_mutation "pulse-ref-base-off-by-one" "pulse-refs-base" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """        cr2_pulse_base_file = cr2_pads
            ? ((cr2_zone_end + ((uint64_t)AETB_PULSE_ALIGN - 1)) &
               ~((uint64_t)AETB_PULSE_ALIGN - 1))
            : cr2_zone_end;"""
new = """        cr2_pulse_base_file = cr2_pads
            ? (((cr2_zone_end + ((uint64_t)AETB_PULSE_ALIGN - 1)) &
                ~((uint64_t)AETB_PULSE_ALIGN - 1)) + 1)
            : cr2_zone_end;   /* MUTATION: off by one */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-2b: the pre-fix behaviour (unpadded content end) comes back ----------
# The literals the header uses (`pulse/off` = the padded file length) no longer
# agree with the base the code resolves against: every zero-tail global is then
# addressed `pad` bytes early, which is the Keybd.hda / Hdw-PlsB failure.
run_mutation "pulse-ref-base-unpadded" "pulse-refs-base" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """        int cr2_pads = (cr2_tf == MC_TF_AETB || cr2_tf == MC_TF_AEB ||
                        cr2_tf == MC_TF_AKI || cr2_tf == MC_TF_SRV ||
                        cr2_tf == MC_TF_HDA);"""
new = """        int cr2_pads = 0;   /* MUTATION: pre-CR-2b, no page alignment */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-10: the member-path lvalue is dropped silently again ---------------
# The base-object verdict is removed, so `g/a/b\c = v` (the Keybd '/' typo) falls
# back to the offset-0/no-store path and the assignment reports success.  Detected
# by `e0_assert.py --only cr10-lvalue-resolved`.
run_mutation "cr10-lvalue-silent-drop-member" "cr10-lvalue-resolved" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """            mc_lvalue_separator_hint(ctx, obj->data.ident.name, suffix, hint, sizeof(hint));
            mc_lvalue_error(ctx, obj, obj->data.ident.name, NULL,
                            "no local, global, register or field of that name exists here", hint);"""
new = """            (void)suffix; (void)hint;   /* MUTATION: pre-CR-10, no verdict */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-10: a bare unresolved assignment target is dropped again ------------
# The identifier branch falls through to "success" as it did before the fix:
# `g/nosuch/global = 5` emits no store, no symbol and no diagnostic, rc=0.
run_mutation "cr10-lvalue-silent-drop-ident" "cr10-lvalue-resolved" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """                    mc_lvalue_error(ctx, stmt, left_name, NULL,
                                    "the target is not a declared local, global, field, register "
                                    "or segment selector", hint);
                }
                return -1;"""
new = """                    (void)hint;   /* MUTATION: pre-CR-10 silent fall-through */
                }
                return mc_emit_preserve_acc_end(ctx, acc_guard);"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-10: the zero-tail (BSS) store is dropped again -----------------------
# The `MC_SYM_GLOBAL`-only kind test comes back, so a plain assignment to a
# no-initialiser global emits nothing (rc=0).  Detected by
# `e0_assert.py --only pulse-refs-base` (no store lands inside the declared tail)
# and by `--only cr10-lvalue-resolved`.
run_mutation "cr10-zero-tail-store-dropped" "pulse-refs-base" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """                        if (sym && (sym->kind == MC_SYM_GLOBAL || sym->kind == MC_SYM_PULSE_MEM)) {"""
new = """                        if (sym && sym->kind == MC_SYM_GLOBAL) {   /* MUTATION: pre-CR-10 */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-10: the indexed undeclared base invents an extern again --------------
run_mutation "cr10-indexed-extern-fallback" "cr10-lvalue-resolved" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """            char hint[320];
            mc_lvalue_separator_hint(ctx, obj->data.ident.name, NULL, hint, sizeof(hint));
            mc_lvalue_error(ctx, access, obj->data.ident.name, NULL,
                            "no local, global or `extern` declaration of that name exists here, "
                            "so this indexed access cannot be addressed", hint);
            return -1;"""
new = """            {   /* MUTATION: pre-CR-10 extern + PC32 relocation */
                uint32_t sym_idx = mc_find_or_add_extern_symbol(ctx->aetb, obj->data.ident.name);
                if (mc_emit_u8(&ctx->code, 0x48) != 0 || mc_emit_u8(&ctx->code, 0x8D) != 0 ||
                    mc_emit_u8(&ctx->code, 0x05) != 0) return -1;
                {
                    size_t rel_off = ctx->code.size;
                    if (mc_emit_u32(&ctx->code, 0) != 0) return -1;
                    aetb_gen_add_relocation_ex(ctx->aetb, rel_off, sym_idx, RELOC_PC32, -4);
                }
            }"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-12: the `.aki` positional-entry check is switched off -----------------
# Someone adds a helper before `@entry` again and the `.aki` builds with the helper
# as the machine's entry point (#UD at boot, rc=0, no diagnostic).  Detected by
# `e0_assert.py --only cr12-aki-entry`.
run_mutation "cr12-aki-entry-check-off" "cr12-aki-entry" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """    if (gen->target_format == MC_TF_AKI && mc.entry_point != 0 &&
        mc.func_count > 0 && mc.entry_point != (uint64_t)mc.funcs[0].offset) {"""
new = """    if (0 && gen->target_format == MC_TF_AKI && mc.entry_point != 0 &&
        mc.func_count > 0 && mc.entry_point != (uint64_t)mc.funcs[0].offset) {   /* MUTATION */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- CR-12/A: the explicit `.aeb` genesis field goes back to zero --------------
# `.aeb`/`.iya` then falls back to "position is the entry" (0 == the first emitted
# function), which is exactly the ambiguity the explicit field removes.  Detected by
# `e0_assert.py --only entry-explicit`.
run_mutation "entry-explicit-genesis-zero" "entry-explicit" \
  "core/toolsC/aetb/src/aetb_gen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/aetb/src/aetb_gen.c")
src = open(p, encoding="utf-8").read()
old = "    hdr.genesis_pt = gen->entry_point; "
new = "    hdr.genesis_pt = 0;   /* MUTATION: genesis falls back to offset 0 */"
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- R-58: the aarch64 `%` msub operands go back to the swapped order ---------
# `a64_insn_msub_reg(0, 1, 9, 0)` (X0 = X1 - X9*X0 = a - (a÷b)*b) becomes
# `a64_insn_msub_reg(0, 9, 0, 1)` (`msub x0, x0, x1, x9` = (a÷b) - b*a), the exact
# pre-fix defect: `123 % 10` evaluates to -1218 instead of 3.  Detected by
# `e0_assert.py --only modulo-aarch64`.
run_mutation "modulo-aarch64-msub-swapped" "modulo-aarch64" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = "return mc_emit_a64_insn(&ctx->code, a64_insn_msub_reg(0, 1, 9, 0));"
new = "return mc_emit_a64_insn(&ctx->code, a64_insn_msub_reg(0, 9, 0, 1));   /* MUTATION: swapped operands */"
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- R-59: the multi-line continuation bridge is removed ----------------------
# bridge_to_ops stops crossing the boundary newlines, i.e. the exact pre-fix
# parser: `a ||\n  b` dies with "Expected expression" on the newline and
# `a\n  || b` on the operator itself.  The fixture no longer compiles, so
# `or-continuation` cannot run its shape assertions => detected.
run_mutation "or-continuation-unbridged" "or-continuation" \
  "core/toolsC/compiler/src/frontend/parser/aec_parser.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/frontend/parser/aec_parser.c")
src = open(p, encoding="utf-8").read()
old = """    int pos = parser->pos;
    while (parser->tokens[pos].type != TK_EOF && parser->tokens[pos].type == TK_NEWLINE) {
        pos++;
    }
    for (int i = 0; i < op_count; i++) {"""
new = """    int pos = parser->pos;   /* MUTATION: the boundary newlines are not crossed */
    for (int i = 0; i < op_count; i++) {"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- R-59/A: the aarch64 `??` emission goes back to a silent drop -------------
# The CSEL is removed: `a ?? b` on aarch64 emits only the CMP and returns the
# right operand as the result -- the exact pre-fix behaviour (the old tail was
# a bare `return 0` that dropped the operator with no diagnostic).  The
# aarch64 image loses its `??` shape => detected.
run_mutation "coalesce-silently-dropped" "or-continuation" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = "return mc_emit_a64_insn(&ctx->code, a64_insn_csel_reg(0, 1, 0, A64_COND_NE));"
new = "return 0;   /* MUTATION: silent drop -- the operator and the left operand vanish */"
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- R-59/B: the x86 short-circuit tests go back to an unconditional REX -----
# The 16/32-bit machines emit `48 85 C0` (a 64-bit test) again -- the exact
# pre-fix width defect, now on the short-circuit path.  The no-REX assertion on
# the short-circuit fragments in the x16/x32 images fires => detected.
run_mutation "logical-and-or-rex-unconditional" "or-continuation" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """                if (mc_emit_expr(ctx, expr->data.binary_op.left) != 0) return -1;
                if (mc_is_x64(ctx) && mc_emit_u8(&ctx->code, 0x48) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* test rax, rax */"""
new = """                if (mc_emit_expr(ctx, expr->data.binary_op.left) != 0) return -1;
                if (mc_emit_u8(&ctx->code, 0x48) != 0) return -1;   /* MUTATION: unconditional REX */
                if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* test rax, rax */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- short-circuit: the `||` guard disappears (eager join comes back) --------
# The `je` over the right operand is removed, so the right side is emitted on
# the fall-through after the fast path instead of behind a branch -- the
# pre-fix eager behaviour that also misaligned RSP for a call in it.
# `or-continuation` reports "the left operand is not guarded" => detected.
run_mutation "logical-or-guard-removed" "or-continuation" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """                if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* test rax, rax */
                if (mc_emit_jz_label(ctx, l_short) != 0) return -1;
                if (strcmp(op, "&&") == 0) {"""
new = """                if (mc_emit_u8(&ctx->code, 0x85) != 0 || mc_emit_u8(&ctx->code, 0xC0) != 0) return -1; /* test rax, rax */
                if (strcmp(op, "&&") == 0) {   /* MUTATION: no short-circuit guard */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

# --- R-59/C: `÷` goes back to being unfodable in const position ---------------
# The fold table carries the never-arithmetic `/` but not `÷` again, so
# `const HALF: UInt64 = 100 ÷ 4` fails the SD-2 fold and the fixture
# does not compile => detected.
run_mutation "const-div-fold-reverted" "or-continuation" \
  "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c" '
import os
p = os.path.join(os.environ["MUT_ROOT"], "core/toolsC/compiler/src/middleend/codegen/aec_codegen.c")
src = open(p, encoding="utf-8").read()
old = """            else if (strcmp(expr->data.binary_op.op, "/") == 0 ||
                     strcmp(expr->data.binary_op.op, "÷") == 0) {"""
new = """            else if (strcmp(expr->data.binary_op.op, "/") == 0) {   /* MUTATION: ÷ does not fold */"""
assert src.count(old) == 1, "anchor missing (%d)" % src.count(old)
open(p, "w", encoding="utf-8").write(src.replace(old, new, 1))
'

echo "mutation_check: mutations_detected=$MUTATIONS_PASS mutations_missed=$MUTATIONS_FAIL"
for n in "${FAILED_NAMES[@]:-}"; do
  [ -n "$n" ] && echo "mutation_check: FAIL: $n" >&2
done
if [ "$MUTATIONS_FAIL" -gt 0 ]; then
  echo "RESULT: FAIL"
  exit 1
fi
echo "RESULT: PASS"
exit 0
