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
# run_compiler_tests.sh -- compiler corpus, negative tests and hang guards.
#
# Compiler-owned test suite. Lives in the COMPILER repository on purpose: these
# tests exercise `aethelc` itself (language, encodings, diagnostics), not
# AethelOS. AethelOS consumes a built compiler the same way a Python project
# consumes an installed interpreter -- it does not rebuild or re-test it.
#
# Implements HANDOVER §7.8 and the bounded-time requirement for R-07
# (`pipeline(...)` used to hang the compiler forever). `timeout`/`gtimeout` do
# not exist on this host, so every compile runs in the background and is bounded
# by a 1 s-granularity poll loop.
#
# Corpus layout:
#   corpus/positive/*.ae  must compile (rc 0) and produce a non-empty artifact;
#                         if golden/<name>.bin exists, the bytes must match;
#   corpus/negative/*.ae  must FAIL (rc != 0) with a diagnostic;
#   corpus/multifile/*    compiled as an ordered input list (project file first,
#                         later-file struct definitions after it);
#   corpus/pending/*.ae   blocked by a named task; reported, never silently green.
#
# Usage: tests/run_compiler_tests.sh [path-to-aethelc]
# Exit:  0 = PASS, 1 = FAIL.
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"   # Aethelium repo root
AETHELC="${1:-$ROOT/build/output/aethelc}"

# Evidence-timeliness discipline (COMPILER-SILENT-DEFECTS.md §14.4c):
# every language-behaviour conclusion is only meaningful with the exact compiler.
if [ -x "$AETHELC" ]; then
    echo "compiler fingerprint: sha256=$(shasum -a 256 "$AETHELC" | awk '{print $1}') mtime=$(date -r "$AETHELC" "+%Y-%m-%d %H:%M:%S")"
fi
CORPUS="$ROOT/tests/corpus"
GOLDEN="$ROOT/tests/golden"
OUT="${TMPDIR:-/tmp}/aethelium-compiler-tests.$$"
BOUND_SECS=15

mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT

[ -x "$AETHELC" ] || { echo "run_compiler_tests: ERROR: no compiler at $AETHELC" >&2
                       echo "RESULT: FAIL"; exit 1; }

PASS=0
FAIL=0
PENDING=0
FAILURES=()

# compile <src> <outfile> <log> [extra args]
#
# A corpus entry may carry a sidecar `<name>.ae.args` with extra compiler flags
# (appended after the defaults, so a later `--emit srv` / `--isa aarch64` wins),
# and a sidecar `<name>.ae.expect` with a substring its diagnostic MUST contain.
# The `expect` half is what makes a negative test assert the *message*, not merely
# a non-zero exit code (R-25/R-31 style assertion discipline).
compile() {
  local src="$1" out="$2" log="$3"
  local extra="${4:-}"
  # shellcheck disable=SC2086
  "$AETHELC" "$src" -o "$out" --emit bin --bin-flat \
      --isa x86_64 --target kernel --mode architect $extra >"$log" 2>&1 &
  local pid=$!
  local i=1
  while [ "$i" -le "$BOUND_SECS" ]; do
    sleep 1
    kill -0 "$pid" 2>/dev/null || break
    i=$((i + 1))
  done
  if kill -0 "$pid" 2>/dev/null; then
    kill -KILL "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    return 124   # bounded-timeout sentinel
  fi
  wait "$pid" 2>/dev/null
  return $?
}

# corpus_extra <src> -> the sidecar flags, whitespace-normalised (or empty)
corpus_extra() {
  [ -f "$1.args" ] && tr '\n' ' ' < "$1.args" || true
}

# corpus_expect <src> <log> <name> <failures-array-name>
# Returns 0 when the entry has no expectation or the log contains it.
check_expectation() {
  local src="$1" log="$2" name="$3"
  [ -f "$src.expect" ] || return 0
  local want
  want="$(cat "$src.expect")"
  if ! grep -qF -- "$want" "$log"; then
    return 1
  fi
  return 0
}

echo "== compiler: $AETHELC"
"$AETHELC" --version >/dev/null 2>&1 || true
shasum -a 256 "$AETHELC"

# ── positive ────────────────────────────────────────────────────────────────
for src in "$CORPUS"/positive/*.ae; do
  [ -e "$src" ] || continue
  name="$(basename "$src" .ae)"
  out="$OUT/$name.bin"
  log="$OUT/$name.log"
  if compile "$src" "$out" "$log" "$(corpus_extra "$src")"; then
    if [ ! -s "$out" ]; then
      FAIL=$((FAIL + 1)); FAILURES+=("$name: compiled but produced an empty artifact")
      continue
    fi
    if ! check_expectation "$src" "$log" "$name"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("$name: diagnostic does not contain '$(cat "$src.expect")'")
      continue
    fi
    gold="$GOLDEN/$name.bin"
    if [ -f "$gold" ]; then
      if ! cmp -s "$gold" "$out"; then
        FAIL=$((FAIL + 1))
        FAILURES+=("$name: machine code differs from $gold (bytes: "
                   "$(wc -c < "$gold") vs $(wc -c < "$out"))")
        continue
      fi
    fi
    PASS=$((PASS + 1))
    echo "PASS      positive/$name ($(wc -c < "$out") bytes)"
  else
    rc=$?
    FAIL=$((FAIL + 1)); FAILURES+=("$name: expected success (rc=0), got rc=$rc")
    sed -n '1,3p' "$log" | sed 's/^/          /'
  fi
done

# ── late struct definition (deferred-codegen regression) ────────────────────
# A project file may use a struct that is declared in a LATER input (the AethelOS
# shape: project sources first, AELibrary model files last).  Code generation is
# deferred until every input has been parsed, so the layout table must already
# contain the later definition.  The golden pins the resolved offsets (8/12/16),
# not merely rc=0: a "scalar base" mis-resolution would change the image.
LATE_DIR="$CORPUS/multifile"
if [ -f "$LATE_DIR/late_struct_use.ae" ] && [ -f "$LATE_DIR/late_struct_types.ae" ]; then
  late_out="$OUT/late_struct_use.bin"
  late_log="$OUT/late_struct_use.log"
  "$AETHELC" "$LATE_DIR/late_struct_use.ae" "$LATE_DIR/late_struct_types.ae" \
      -o "$late_out" --emit bin --bin-flat --isa x86_64 --target kernel --mode architect \
      >"$late_log" 2>&1
  late_rc=$?
  late_gold="$GOLDEN/late_struct_use.bin"
  if [ "$late_rc" -ne 0 ] || [ ! -s "$late_out" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("late_struct_use: later-file struct definition was not resolved at codegen (rc=$late_rc)")
    sed -n '1,3p' "$late_log" | sed 's/^/          /'
  elif [ -f "$late_gold" ] && ! cmp -s "$late_gold" "$late_out"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("late_struct_use: machine code differs from $late_gold; field offsets are wrong")
  else
    PASS=$((PASS + 1))
    echo "PASS      multifile/late_struct_use resolves a struct declared in a later input"
  fi
fi

# ── SIMD intrinsic emission ─────────────────────────────────────────────────
# The golden above already pins every byte.  This block additionally names the
# instructions, so a future VEX/EVEX encoding regression fails with a readable
# message instead of only "bytes differ".
if [ -f "$OUT/simd_avx2.bin" ] && command -v ndisasm >/dev/null 2>&1; then
  dis="$OUT/simd_avx2.dis"
  ndisasm -b64 "$OUT/simd_avx2.bin" >"$dis" 2>/dev/null
  missing=""
  for want in \
      "vmovqqu ymm0,yword" \
      "vmovqqa ymm0,yword" \
      "vpbroadcastd ymm0,dword" \
      "vpaddd ymm2,ymm0,ymm1" \
      "vpsubd ymm2,ymm0,ymm1" \
      "vpmulld ymm2,ymm0,ymm1" \
      "vpand ymm2,ymm0,ymm1" \
      "vpor ymm2,ymm0,ymm1" \
      "vpxor ymm2,ymm0,ymm1" \
      "vpslld ymm1,ymm0,byte" \
      "vpslld ymm1,ymm0,xmm3" \
      "vpminud ymm2,ymm0,ymm1" \
      "vpmaxud ymm2,ymm0,ymm1" \
      "vpcmpeqd ymm2,ymm0,ymm1" \
      "vpblendd ymm2,ymm0,ymm1,byte" \
      "vpackssdw ymm2,ymm0,ymm1" \
      "vpackusdw ymm2,ymm0,ymm1" \
      "vpunpckldq ymm2,ymm0,ymm1" \
      "vpunpckhdq ymm2,ymm0,ymm1" \
      "vphaddd ymm2,ymm0,ymm1" \
      "vpaddd xmm2,xmm0,xmm1" \
      "vmovdqu32 zmm0,zword" \
      "vpaddd zmm2,zmm0,zmm1" \
      "vpmulld zmm2,zmm0,zmm1" \
      "vpternlogd zmm0" \
      "vpslld zmm1,zmm0,byte" ; do
    if ! grep -qF -- "$want" "$dis"; then
      missing="$missing '$want'"
    fi
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("simd_avx2: expected instruction(s) not emitted:$missing")
  else
    PASS=$((PASS + 1))
    echo "PASS      positive/simd_avx2 emits the expected AVX2/AVX-512 instructions"
  fi
fi

# Signed-lane predicates must choose the signed opcode family.
if [ -f "$OUT/simd_signed.bin" ] && command -v ndisasm >/dev/null 2>&1; then
  dis="$OUT/simd_signed.dis"
  ndisasm -b64 "$OUT/simd_signed.bin" >"$dis" 2>/dev/null
  missing=""
  for want in \
      "vpminsd ymm2,ymm0,ymm1" \
      "vpmaxsd ymm2,ymm0,ymm1" \
      "vpcmpgtd ymm2,ymm0,ymm1" \
      "vpsrad ymm1,ymm0,byte" \
      "vpsrad zmm1,zmm0,byte" ; do
    if ! grep -qF -- "$want" "$dis"; then
      missing="$missing '$want'"
    fi
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("simd_signed: expected signed instruction(s) not emitted:$missing")
  else
    PASS=$((PASS + 1))
    echo "PASS      positive/simd_signed emits signed min/max/compare/shift opcodes"
  fi
fi

# gate_interrupt must actually emit an IRETQ epilogue.
if [ -f "$OUT/gate_interrupt.bin" ] && command -v ndisasm >/dev/null 2>&1; then
  n=$(ndisasm -b64 "$OUT/gate_interrupt.bin" 2>/dev/null | grep -c 'iret')
  if [ "$n" -lt 1 ]; then
    FAIL=$((FAIL + 1)); FAILURES+=("gate_interrupt: no IRETQ epilogue in the emitted gate")
  else
    echo "PASS      positive/gate_interrupt emits $n IRETQ epilogue(s)"
  fi
fi

# R-31: const arrays with element width > 1 byte must emit FULL-width
# little-endian initializers. The pre-fix codegen emitted only each element's low
# byte, packed at base+k, which made [N]UInt64 tables read back as zeros.
#
# Why this compiles the source a SECOND time with `--emit aki`: the `--bin-flat`
# image used by the positive loop above carries CODE ONLY (168 bytes here) -- the
# ConstantTruth/MirrorState data section is not appended, so the initializer bytes
# are simply not observable in it. The .aki container does carry that section,
# which is exactly the container the kernel ships, i.e. the one that regressed.
# Both halves are asserted: the UInt64 run must be present (the fix) AND the
# UInt8 run must still be present (that half held before the fix, so its presence
# proves this check is really inspecting the emitted table).
if [ -f "$CORPUS/positive/const_array_width.ae" ] && command -v od >/dev/null 2>&1; then
  "$AETHELC" "$CORPUS/positive/const_array_width.ae" -o "$OUT/const_array_width.aki" \
      --emit aki --isa x86_64 --target kernel --mode architect \
      >"$OUT/const_array_width.aki.log" 2>&1
  if [ -s "$OUT/const_array_width.aki" ]; then
    hex=$(od -An -tx1 -v "$OUT/const_array_width.aki" | tr -d ' \n')
    want_u64="887766554433221111100f0e0d0c0b0a"
    want_u8="22334455"
    if ! printf '%s' "$hex" | grep -q "$want_u64"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("const_array_width: UInt64 initializers not emitted at full width (R-31 byte-wise write regression)")
    elif ! printf '%s' "$hex" | grep -q "$want_u8"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("const_array_width: UInt8 table missing -- assertion is not inspecting the table")
    else
      echo "PASS      positive/const_array_width emits full-width UInt64 + intact UInt8 initializers"
    fi
  else
    FAIL=$((FAIL + 1))
    FAILURES+=("const_array_width: could not produce the .aki container for the data-section check")
  fi
fi

# R-38 + R-54: a comparison must borrow NO register at all.
#
# R-38 was the first half: `pop rcx; cmp rcx, rax` destroyed the SYSCALL return
# RIP (RCX) that the kernel entry must capture. It was fixed by moving the scratch
# to R10 -- but R10 is a member of the EightCC elastic extension group
# (RBX/RBP/R8-R15, AethelOS/docs/ICC.md §2: "必须被保持"), so that "fix" silently
# destroyed a live extended-operand channel (see the R-54 block below).
#
# R-54 removes the scratch entirely: the left operand stays on the stack and the
# comparison reads it as `cmp [rsp], rax` (48 39 04 24) -- the same `left - right`
# as before -- then discards the slot with `add rsp, 8` AFTER the condition code
# has been consumed by SETcc. Asserted: the new form is present, and neither the
# old RCX form nor the R10 form survives.
if [ -f "$OUT/compare_scratch.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/compare_scratch.bin" | tr -d ' \n')
  if ! printf '%s' "$hex" | grep -q "48390424"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("compare_scratch: no 'cmp [rsp],rax' (R-54 regression: the comparison borrowed a scratch register)")
  elif printf '%s' "$hex" | grep -qE "415a4939c2|594839c[28]"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("compare_scratch: a register-borrowing comparison survived (R-38/R-54 regression: R10 is an elastic-extended register, RCX carries SYSCALL's return RIP)")
  else
    echo "PASS      positive/compare_scratch compares via [rsp] without borrowing any register (R-38/R-54)"
  fi
fi

# R-41: `reg<"X"> = expr` (X != RAX, X != RSP) must preserve RAX. Before the fix
# the accumulator was left holding the expression value, so `reg<"rcx"> = 0`
# silently zeroed an already-loaded RAX (in-guest proof: CPUID.01H ran with
# EAX = 0 and the capability matrix read 0x6 instead of 0xD).
if [ -f "$OUT/reg_alias_acc_guard.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/reg_alias_acc_guard.bin" | tr -d ' \n')
  # push rax ; mov rax,0 ; mov rcx,rax ; pop rax
  if ! printf '%s' "$hex" | grep -q "5048c7c0000000004889c158"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_acc_guard: reg<\"rcx\"> is not RAX-guarded (R-41 regression: RAX silently destroyed)")
  # and a store to RAX itself must NOT be guarded (pop immediately before it)
  elif ! printf '%s' "$hex" | grep -q "5848c7c001000000"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_acc_guard: reg<\"rax\"> store was needlessly guarded (guard must skip RAX/RSP)")
  else
    echo "PASS      positive/reg_alias_acc_guard preserves RAX across reg<> stores (R-41)"
  fi
fi

# R-25: `÷` and `%` must be UNSIGNED. The pre-fix codegen emitted `cqo` + `idiv`,
# which silently gives wrong answers for any UInt64 dividend >= 0x8000_0000_0000_0000
# (addresses, frame numbers, masks) -- e.g. `0xFFFFFFFFFFFFF000 / 0x1000` yields a
# negative quotient or #DE instead of 0xFFFFFFFFFFFFF.
if [ -f "$OUT/unsigned_division.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/unsigned_division.bin" | tr -d ' \n')
  # xor edx,edx ; div qword [rsp]   (zero-extend the dividend, then unsigned divide)
  # R-54: the divisor must come from the stack, not from R10 -- `mov r10, rax ;
  # div r10` parked it in an elastic-extended register and destroyed that channel.
  if ! printf '%s' "$hex" | grep -q "31d248f73424"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("unsigned_division: no 'xor edx,edx ; div qword [rsp]' pair (R-25/R-54: division is not unsigned or the divisor was parked in R10)")
  elif printf '%s' "$hex" | grep -qE "4899|f7fa|f7fb|49f7f2"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("unsigned_division: signed division survived, or the divisor went through R10 (R-25/R-54 regression)")
    FAIL=$((FAIL + 1))
    FAILURES+=("unsigned_division: signed division survived (cqo/idiv present -- R-25 regression)")
  else
    echo "PASS      positive/unsigned_division uses xor edx,edx + div (R-25)"
  fi
fi

# R-58: aarch64 `%` must compute a - (a÷b)*b. The pre-fix codegen called
# a64_insn_msub_reg(0, 9, 0, 1), which assembles to `msub x0, x0, x1, x9`
# = (a÷b) - b*a -- `123 % 10` returned -1218 instead of 3. The operand order
# must be (rd=0, ra=1, rn=9, rm=0): `udiv x9, x1, x0` (29 08 C0 9A)
# immediately followed by `msub x0, x9, x0, x1` (20 85 00 9B), and the old
# swapped-operand encoding (00 A4 01 9B) must not survive. Same unsigned
# semantics as the x86-64 path (R-25 family); the x86-64 lock above is
# unchanged and independent.
if [ -f "$OUT/modulo_aarch64.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/modulo_aarch64.bin" | tr -d ' \n')
  if ! printf '%s' "$hex" | grep -q "2908c09a2085009b"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("modulo_aarch64: no 'udiv x9,x1,x0 ; msub x0,x9,x0,x1' pair (R-58: % is not a - (a÷b)*b)")
  elif printf '%s' "$hex" | grep -q "00a4019b"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("modulo_aarch64: swapped-operand msub survived (R-58 regression: (a÷b) - b*a)")
  else
    echo "PASS      positive/modulo_aarch64 emits udiv + correctly-ordered msub (R-58)"
  fi
fi

# Compound assignment must READ the left value before applying the operator.
#
# The parser used to consume `+=` and discard it, so `x += 3` compiled as
# `x = 3`. The fixed codegen materialises the lvalue address once, loads the old
# value from it, applies the operator and stores back. The byte run below pins
# the whole shape for the four lvalue kinds plus every arithmetic operator:
#   mov rcx,[rcx]  (48 8b 09)   -- the old value is actually read
#   mov [rcx],rax  (48 89 41 00)-- the result is stored back to the same address
#   add/sub/imul/div/shl/shr/and/or/xor rcx/rax (or rax,cl) -- one per operator.
if [ -f "$OUT/compound_assignment.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/compound_assignment.bin" | tr -d ' \n')
  missing=""
  for pair in "488b09:load-left" "488941:store-back" "4801c1:+=" "4829c1:-=" \
              "480fafc8:*=" "48f73424:÷=/%=" "48d3e0:<<=" "48d3e8:>>=" \
              "4821c1:&=" "4809c1:|=" "4831c1:^="; do
    code="${pair%%:*}"; op="${pair##*:}"
    printf '%s' "$hex" | grep -q "$code" || missing="$missing '$op'"
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("compound_assignment: missing read-modify-write sequence(s) for$missing (the operator or the left-value read was dropped)")
  else
    echo "PASS      positive/compound_assignment reads, applies and stores back for every compound operator"
  fi
fi

# Signed integer semantics are type-directed on BOTH targets.
#
# Before the fix `÷`/`%` always emitted div/udiv, `< <= > >=` always emitted the
# unsigned condition codes and aarch64 `>>` always emitted lsrv. The two corpus
# entries below mix Int64 and UInt64 operands, so each direction proves the
# other: the signed form must appear for the Int64 expressions and the unsigned
# form must still appear for the UInt64 expressions.
if [ -f "$OUT/signed_semantics.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/signed_semantics.bin" | tr -d ' \n')
  missing=""
  for pair in "4899:cqo" "48f73c24:idiv" "0f9c:setl" "0f9e:setle" "0f9f:setg" "0f9d:setge" \
              "48d3f8:sar" "31d248f73424:unsigned-div"; do
    code="${pair%%:*}"; op="${pair##*:}"
    printf '%s' "$hex" | grep -q "$code" || missing="$missing '$op'"
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("signed_semantics: missing signed/unsigned form(s):$missing (signedness is not type-directed)")
  else
    echo "PASS      positive/signed_semantics emits signed div/idiv/setl..setge/sar and keeps unsigned div for UInt64"
  fi
fi
if [ -f "$OUT/signed_aarch64.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/signed_aarch64.bin" | tr -d ' \n')
  missing=""
  for pair in "200cc09a:sdiv" "290cc09a:signed-%" "2085009b:msub" "2028c09a:asr" \
              "6b0000:b.lt" "2008c09a:udiv"; do
    code="${pair%%:*}"; op="${pair##*:}"
    printf '%s' "$hex" | grep -q "$code" || missing="$missing '$op'"
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("signed_aarch64: missing AArch64 form(s):$missing (signedness or >> is not type-directed)")
  else
    echo "PASS      positive/signed_aarch64 emits sdiv/signed-%/asr/b.lt and keeps udiv for UInt64"
  fi
fi

# AArch64 `>>`: arithmetic for Int64, logical for UInt64 -- both in one unit.
if [ -f "$OUT/aarch64_shift.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/aarch64_shift.bin" | tr -d ' \n')
  if ! printf '%s' "$hex" | grep -q "2028c09a"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("aarch64_shift: no 'asr x0,x1,x0' for Int64 >> (the old unconditional lsrv is back)")
  elif ! printf '%s' "$hex" | grep -q "2024c09a"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("aarch64_shift: no 'lsr x0,x1,x0' for UInt64 >> (shift is no longer type-directed)")
  else
    echo "PASS      positive/aarch64_shift emits asr for Int64 and lsr for UInt64"
  fi
fi

# Float64/Float32: literals keep their IEEE-754 bits and real FP instructions are
# emitted (the backend used to truncate the literal to an integer and had no SSE
# arithmetic at all).
if [ -f "$OUT/float64.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/float64.bin" | tr -d ' \n')
  missing=""
  for pair in "000000000000f83f:1.5-bits" "f20f58c1:addsd" "f20f5cc1:subsd" \
              "f20f59c1:mulsd" "f20f5ec1:divsd" "660f2ec1:ucomisd" "66480f6ec1:movq"; do
    code="${pair%%:*}"; op="${pair##*:}"
    printf '%s' "$hex" | grep -q "$code" || missing="$missing '$op'"
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("float64: missing FP form(s):$missing (literal bits or SSE arithmetic were dropped)")
  else
    echo "PASS      positive/float64 keeps 1.5's bits and emits addsd/subsd/mulsd/divsd/ucomisd"
  fi
fi
if [ -f "$OUT/float64_aarch64.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/float64_aarch64.bin" | tr -d ' \n')
  missing=""
  for pair in "0028611e:fadd" "0038611e:fsub" "0008611e:fmul" "0018611e:fdiv" \
              "0020611e:fcmp" "0000669e:fmov-x0-d0" "0000679e:fmov-d0-x0"; do
    code="${pair%%:*}"; op="${pair##*:}"
    printf '%s' "$hex" | grep -q "$code" || missing="$missing '$op'"
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("float64_aarch64: missing FP form(s):$missing")
  else
    echo "PASS      positive/float64_aarch64 emits fadd/fsub/fmul/fdiv/fcmp and the FMOV bridge"
  fi
fi

# A leading minus is a unary node; constant folding must handle it (and float
# constant arithmetic must fold as floating point, not as raw bit integers).
if [ -f "$OUT/const_negative.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/const_negative.bin" | tr -d ' \n')
  missing=""
  for pair in "48c7c0fbffffff:-5-folded" "000000000000d0bf:-0.25-bits" \
              "48b80000000000000080:INT64_MIN-folded"; do
    code="${pair%%:*}"; op="${pair##*:}"
    printf '%s' "$hex" | grep -q "$code" || missing="$missing '$op'"
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("const_negative: missing folded constant(s):$missing (unary/float folding failed)")
  else
    echo "PASS      positive/const_negative folds unary minus, float constant arithmetic and INT64_MIN"
  fi
fi

# R-53: relational comparison must use the UNSIGNED condition codes.
#
# The pre-fix codegen emitted setl/setle/setg/setge (0F 9C/9E/9F/9D), which is a
# silent wrong answer for any UInt64 operand at or above 2^63 -- addresses, frame
# numbers, masks and hashes all live up there. Caught for real in AethelOS: the
# bootstrap-stack window check reported "below the window" AND "above the window"
# for the same rsp, which is arithmetically impossible.
#
# Both halves are asserted: all four unsigned opcodes must be present, and no
# signed relational setcc may survive. `==`/`!=` are sign-agnostic and untouched.
if [ -f "$OUT/unsigned_comparison.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/unsigned_comparison.bin" | tr -d ' \n')
  missing=""
  for pair in "0f92:<" "0f96:<=" "0f97:>" "0f93:>="; do
    code="${pair%%:*}"; op="${pair##*:}"
    printf '%s' "$hex" | grep -q "$code" || missing="$missing '$op'"
  done
  if [ -n "$missing" ]; then
    FAIL=$((FAIL + 1))
    FAILURES+=("unsigned_comparison: no unsigned setcc for$missing (R-53: comparison is signed)")
  elif printf '%s' "$hex" | grep -qE "0f9c|0f9e|0f9f|0f9d"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("unsigned_comparison: signed relational setcc survived (R-53 regression)")
  else
    echo "PASS      positive/unsigned_comparison uses unsigned setcc for < <= > >= (R-53)"
  fi
fi

# R-47: a live `reg<"X">` binding must survive an lvalue store.
#
# The store sequence is
#     <value> -> RAX ; push rax ; <address> -> RAX ; pop SCRATCH ; mov [rax], SCRATCH
# and it is hostile to a live `reg<"X">` binding in two ways: SCRATCH used to be
# hard-coded to RCX (`reg<"rcx">` aliases the physical RCX, whose read is exactly
# `mov rax, rcx`), and RAX itself is destroyed (it ends up holding the destination
# address, while the read of `reg<"rax">` is a bare `mov rax, rax`). In AethelOS
# both bit at once -- RAX carried the EightCC intent, RCX carried SYSCALL's return
# RIP -- so the store that captured the return RIP destroyed the intent, and the
# later `g/cpu/0\syscall/intent = intent/reg` saved the previous store's address:
# a kernel address. sysretq returned to it (#PF -> #DF).
#
# The corpus file holds five probes. All halves are asserted:
#   * the RCX-clobbering form `59 48 89 48 00 48 8b c1` must be gone;
#   * a bound RCX is stepped over with R10 (`41 5a ; 4c 89 50 00`) and the clean
#     `mov rax, rcx` read still follows;
#   * when RCX *and* R10 are bound, RCX is protected before the value is saved
#     (`51 50 ..`) and restored before the read (`59 48 89 48 00 59 48 8b c1`);
#   * the store is RCX-width-encoded for UInt8/UInt16/UInt32 fields too
#     (`59 88 48 00`, `59 66 89 48 00`, `59 89 48 00`);
#   * a live-bound RAX is restored by the store (`59 48 89 48 00 59 58`) and the
#     `reg<"rax">` read then sees an intact RAX (`58 50 48 8b c0`) -- i.e. the
#     intent survives the store that captures the return RIP, in both orders;
#   * a `reg<"rsp"> = ...` write is NOT bracketed (`48 89 c4 50 48 8b c4`: the
#     stack-pointer write is followed by the next statement's guard, not by a
#     `pop rax`), while the statement after it still is.
#
# R-54 tightened the scratch pool to RCX alone. R-47 allowed {RCX, R10} and fell
# back to R10 whenever RCX was live-bound -- and R10 is a member of the EightCC
# elastic extension group, so that fallback silently destroyed a live extended
# operand channel (measured on the real `syscall/entry`, whose first statement is
# exactly this shape). The R10 forms below must therefore be GONE, not present.
if [ -f "$OUT/reg_alias_store_scratch.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/reg_alias_store_scratch.bin" | tr -d ' \n')
  if printf '%s' "$hex" | grep -q "5948894800488bc1"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the store before the reg<\"rcx\"> read still pops into RCX (R-47 regression: a live RCX binding is destroyed)")
  elif printf '%s' "$hex" | grep -q "415a4c895000\|4989c[0-7]*4c895000"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: R10 was used as the store scratch (R-54 regression: R10 is an EightCC elastic-extended register and must never be borrowed)")
  elif ! printf '%s' "$hex" | grep -q "5150488d05"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the RCX-bound store did not protect RCX before saving the value (R-47/R-54: the push rcx fallback is missing)")
  elif ! printf '%s' "$hex" | grep -q "594889480059488bc1"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the RCX-bound store did not restore RCX before the reg<\"rcx\"> read (R-47: the live binding was lost)")
  elif ! printf '%s' "$hex" | grep -q "59884800" \
    || ! printf '%s' "$hex" | grep -q "5966894800" \
    || ! printf '%s' "$hex" | grep -q "59894800"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the RCX scratch store is not width-encoded for UInt8/UInt16/UInt32 fields (R-47: 8/16/32-bit stores lost the protection)")
  elif ! printf '%s' "$hex" | grep -q "59488948005958"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: a store did not restore a live-bound RAX after restoring RCX (R-47: the store destroyed the reg<\"rax\"> binding)")
  elif ! printf '%s' "$hex" | grep -q "5850488bc0"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the reg<\"rax\"> read did not see an intact RAX (R-47/R-39: the saved intent is the previous store's address)")
  elif printf '%s' "$hex" | grep -q "4889c458"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: a reg<\"rsp\"> write is bracketed by push rax/pop rax (R-52: the pop lands on the new stack)")
  elif ! printf '%s' "$hex" | grep -q "4889c450488bc4"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the store after the reg<\"rsp\"> write is not guarded (R-47: the assertion is not inspecting the statements)")
  else
    echo "PASS      positive/reg_alias_store_scratch: the store scratch is RCX-only and every bound reg<> survives (R-47/R-54)"
  fi
fi

# R-54: the EightCC elastic extension group is a CALL OPERAND CHANNEL.
#
# AethelOS/docs/ICC.md §2 freezes the calling matrix as four core registers
# (RAX = EightCC intent/status, RDI = op1, RSI = slice control, RDX = op2) plus an
# elastic extension group the EightCC immediate activates per call
# (docs/design/AethelOS内核直接调用规范设计-EightCC.md §1.2), and requires
# "必须被保持: RBX、RBP、R8-R15（入口全程保持）". A caller therefore has the right
# to load R8/R9/R10 and expect those exact bits at the ICC slot -- and to read them
# back after the call.
#
# Before R-54 the compiler broke that in two places: the comparison helper was
# `pop r10; cmp r10,rax`, and the lvalue-store helper borrowed R10 whenever RCX was
# live-bound. Measured on the real kernel ICC entry (`syscall/entry` in
# Complete/src/DMKkernel/core/PerCpu.ae) the FIRST statement is a store with
# `reg<"rcx">` bound: the user's extended operand was replaced by the SYSCALL return
# RIP before the kernel ever looked at it. Silent, rc=0, no diagnostic.
#
# The corpus file loads R8/R9/R10/R11, evaluates a comparison (the exact construct
# that used to eat R10), issues the named EightCC call `Sys/AudW`, then captures the
# four registers. Asserted, byte for byte:
#   * the ICC slot itself is the frozen 6 bytes (48 B8 <EightCC> 0F 05 90 90 90 90);
#   * the comparison is the scratch-free `cmp [rsp],rax` (48 39 04 24) and the R10
#     form (`41 5A .. 49 39 C2`) is gone;
#   * the window between the LAST channel load (`mov r11,rax` = 49 89 C3) and the
#     ICC immediate contains no WRITE to R8-R15 -- neither `mov r8-r15,rax`
#     (49 89 C0-C7) nor `pop r8-r15` (41 58-41 5F).  The call-site register
#     closure's `push r8-r15` (41 50-41 57) is allowed: a push is a READ -- it
#     saves the elastic group before argument evaluation and the exact inverse
#     pops restore it after the slot, so the channel bits reach the gate;
#   * the post-call capture reads R8, R9, R10, R11 back in that order and stores
#     them through the RCX scratch (59 48 89 48 00), i.e. the capture does not
#     borrow an extended register either.
if [ -f "$OUT/icc_extended_regs.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/icc_extended_regs.bin" | tr -d ' \n')
  slot="48b85379732f417564570f0590909090"
  if ! printf '%s' "$hex" | grep -q "$slot"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("icc_extended_regs: the named EightCC call did not emit the frozen ICC slot (48 B8 <EightCC> 0F 05 90 90 90 90)")
  else
    window=$(printf '%s' "$hex" | sed -E 's/^.*(4989c0|4989c1|4989c2|4989c3)//' \
                            | sed 's/48b85379732f417564570f0590909090.*$//')
    after=$(printf '%s' "$hex" | sed 's/^.*48b85379732f417564570f0590909090//')
    if ! printf '%s' "$hex" | grep -q "48390424"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("icc_extended_regs: the comparison in the channel window is not the scratch-free 'cmp [rsp],rax' (R-54 regression)")
    elif printf '%s' "$hex" | grep -q "415a4939c2"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("icc_extended_regs: 'pop r10; cmp r10,rax' survived -- that destroys the R10 operand channel (R-54 regression)")
    elif printf '%s' "$window" | grep -qE "4989c[0-7]|415[89a-f]"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("icc_extended_regs: the codegen wrote an extended register (RBX/RBP/R8-R15) between the channel load and the ICC slot (R-54: the elastic operand channel never reaches the gate)")
    elif ! printf '%s' "$after" | grep -qE "498bc0.*498bc1.*498bc2.*498bc3"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("icc_extended_regs: the post-call capture does not read R8/R9/R10/R11 back in order (R-54: the call path did not preserve the channel)")
    elif ! printf '%s' "$after" | grep -q "5948894800"; then
      FAIL=$((FAIL + 1))
      FAILURES+=("icc_extended_regs: the post-call capture did not use the RCX scratch (R-54: it borrowed an extended register)")
    else
      echo "PASS      positive/icc_extended_regs keeps R8/R9/R10 live through the ICC slot and captures them with the RCX scratch (R-54)"
    fi
  fi
fi

# R-54, kernel-entry half: ICC.md §2 "必须被保持: RBX、RBP、R8-R15（入口全程保持）".
# For an interrupt gate the compiler is the one that establishes and tears down the
# GPR frame, so the save/restore of the whole elastic group IS the ABI. Asserted:
# the 15-GPR push in the frozen order r15,r14,r13,r12,r11,r10,r9,r8,rbp,rdi,rsi,rdx,
# rcx,rbx,rax, then the exact inverse pop, then IRETQ. A push without its matching
# pop (or the wrong order) silently corrupts the very registers the contract keeps.
if [ -f "$OUT/icc_gate_gpr_frame.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/icc_gate_gpr_frame.bin" | tr -d ' \n')
  push15="4157415641554154415341524151415055575652515350"
  pop15="585b595a5e5f5d41584159415a415b415c415d415e415f48cf"
  if ! printf '%s' "$hex" | grep -q "$push15"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("icc_gate_gpr_frame: the frame:\\gpr interrupt gate does not push r15..r8 (ICC.md §2: RBX/RBP/R8-R15 must be preserved)")
  elif ! printf '%s' "$hex" | grep -q "$pop15"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("icc_gate_gpr_frame: the frame:\\gpr interrupt gate does not pop the exact inverse rax..r15 before IRETQ (R-54: the elastic group is not restored bit for bit)")
  else
    echo "PASS      positive/icc_gate_gpr_frame saves and restores all 15 GPRs around the gate body (ICC.md §2/R-54)"
  fi
fi

# CR-1: `[0x3C0]UInt8` is 0x3C0 bytes -- an array length is parsed with a
# self-detecting radix, and a length that cannot be parsed is fatal.
#
# The old code read the count with `strtoul(p, &next, 10)` and then coerced
# `count == 0` to 1.  AethelOS declares page-sized fields in hex
# (`gap: [0x3C0]UInt8`, Complete/src/Hardware/input/Keybd.ae), so `0x3C0` parsed
# as the decimal prefix "0" -> 0 -> ONE byte.  Measured in the product: the
# `Keybd/Ring/Page` layout came out 0x882 instead of 0x1100 and every `\chars`
# access was `add rax,0x441` instead of `add rax,0x800` -- rc=0, no diagnostic.
#
# The corpus fixture is that shape in miniature: two 8-byte fields, then
# `gap: [0x3C0]UInt8`, so `chars` must be at +0x10 + 0x3C0 = +0x3D0.  Asserted:
# `gap` is addressed at +0x10 (the assertion really is looking at the layout),
# `chars` is addressed at +0x3D0, and the collapsed `add rax,0x11` is gone.
if [ -f "$OUT/cr1_hex_array_layout.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/cr1_hex_array_layout.bin" | tr -d ' \n')
  # add rax,0x10  = 48 05 10 00 00 00     (gap   at +0x10)
  # add rax,0x11  = 48 05 11 00 00 00     (the CR-1 collapse)
  # add rax,0x3D0 = 48 05 D0 03 00 00     (chars at +0x10 + 0x3C0)
  if printf '%s' "$hex" | grep -q "480511000000"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("cr1_hex_array_layout: [0x3C0]UInt8 collapsed to one byte (CR-1 regression: the length was parsed in base 10 and a failed parse was coerced to 1)")
  elif ! printf '%s' "$hex" | grep -q "480510000000"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("cr1_hex_array_layout: no `add rax,0x10` for the first field -- the assertion is not inspecting the struct layout")
  elif ! printf '%s' "$hex" | grep -q "4805d0030000"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("cr1_hex_array_layout: the field after `[0x3C0]UInt8` is not at +0x3D0 (CR-1: the hex length is not read as 0x3C0)")
  else
    echo "PASS      positive/cr1_hex_array_layout reads [0x3C0]UInt8 as 0x3C0 bytes (CR-1)"
  fi
fi

# ── negative ────────────────────────────────────────────────────────────────
for src in "$CORPUS"/negative/*.ae; do
  [ -e "$src" ] || continue
  name="$(basename "$src" .ae)"
  out="$OUT/neg_$name.bin"
  log="$OUT/neg_$name.log"
  compile "$src" "$out" "$log" "$(corpus_extra "$src")"
  rc=$?
  if [ "$rc" -eq 124 ]; then
    FAIL=$((FAIL + 1)); FAILURES+=("$name: HUNG for ${BOUND_SECS}s (R-07 class bug)")
    continue
  fi
  if [ "$rc" -eq 0 ]; then
    FAIL=$((FAIL + 1)); FAILURES+=("$name: expected failure, but the compile succeeded")
    continue
  fi
  if ! check_expectation "$src" "$log" "$name"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("$name: rejected (rc=$rc) but the message lacks '$(cat "$src.expect")'")
    continue
  fi
  PASS=$((PASS + 1))
  if [ -f "$src.expect" ]; then
    echo "PASS      negative/$name rejected with the required message (rc=$rc)"
  else
    echo "PASS      negative/$name rejected as required (rc=$rc)"
  fi
done

# ── pending (blocked) ───────────────────────────────────────────────────────
for src in "$CORPUS"/pending/*.ae; do
  [ -e "$src" ] || continue
  name="$(basename "$src" .ae)"
  out="$OUT/pend_$name.bin"
  log="$OUT/pend_$name.log"
  marker="$src.blocked-by"
  reason="unrecorded"
  [ -f "$marker" ] && reason="$(tr -d '\n' < "$marker")"
  compile "$src" "$out" "$log" "$(corpus_extra "$src")"
  rc=$?
  if [ "$rc" -ne 0 ]; then
    echo "PENDING   pending/$name: now rejected (rc=$rc) -- flip to negative/ and drop the"
    echo "          '$reason' blocker"
  else
    echo "PENDING   pending/$name: still accepted (rc=0), blocked by $reason"
  fi
  PENDING=$((PENDING + 1))
done

echo "run_compiler_tests: pass=$PASS fail=$FAIL pending=$PENDING"
for f in "${FAILURES[@]:-}"; do
  [ -n "$f" ] && echo "run_compiler_tests: FAIL: $f" >&2
done
if [ "$FAIL" -gt 0 ]; then
  echo "RESULT: FAIL"
  exit 1
fi
echo "RESULT: PASS"
exit 0
