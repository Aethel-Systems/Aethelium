#!/usr/bin/env bash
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
#   corpus/pending/*.ae   blocked by a named task; reported, never silently green.
#
# Usage: tests/run_compiler_tests.sh [path-to-aethelc]
# Exit:  0 = PASS, 1 = FAIL.
# =============================================================================
set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"   # Aethelium repo root
AETHELC="${1:-$ROOT/build/output/aethelc}"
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

# compile <src> <outfile> -> prints rc, writes log to $OUT/<name>.log
compile() {
  local src="$1" out="$2" log="$3"
  "$AETHELC" "$src" -o "$out" --emit bin --bin-flat \
      --isa x86_64 --target kernel --mode architect >"$log" 2>&1 &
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

echo "== compiler: $AETHELC"
"$AETHELC" --version >/dev/null 2>&1 || true
shasum -a 256 "$AETHELC"

# ── positive ────────────────────────────────────────────────────────────────
for src in "$CORPUS"/positive/*.ae; do
  [ -e "$src" ] || continue
  name="$(basename "$src" .ae)"
  out="$OUT/$name.bin"
  log="$OUT/$name.log"
  if compile "$src" "$out" "$log"; then
    if [ ! -s "$out" ]; then
      FAIL=$((FAIL + 1)); FAILURES+=("$name: compiled but produced an empty artifact")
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

# R-38: comparisons must use R10, never RCX (a live RCX must survive an
# expression -- SYSCALL delivers the kernel's return RIP in RCX).
if [ -f "$OUT/compare_scratch.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/compare_scratch.bin" | tr -d ' \n')
  if printf '%s' "$hex" | grep -q "415a.*4939c2"; then
    echo "PASS      positive/compare_scratch uses R10 (not RCX) as the compare scratch"
  else
    FAIL=$((FAIL + 1))
    FAILURES+=("compare_scratch: comparison did not use pop r10 + cmp r10,rax (R-38 regression: RCX would be destroyed)")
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
  # xor edx,edx ; div r10   (zero-extend the dividend, then unsigned divide)
  if ! printf '%s' "$hex" | grep -q "31d249f7f2"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("unsigned_division: no 'xor edx,edx ; div r10' pair (R-25: division is not unsigned)")
  elif printf '%s' "$hex" | grep -qE "4899|f7fa|f7fb"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("unsigned_division: signed division survived (cqo/idiv present -- R-25 regression)")
  else
    echo "PASS      positive/unsigned_division uses xor edx,edx + div (R-25)"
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
#   * the R10 store is REX-encoded for UInt8/UInt16/UInt32 fields too;
#   * a live-bound RAX is restored by the store (`4c 89 50 00 58`) and the
#     `reg<"rax">` read then sees an intact RAX (`58 50 48 8b c0`) -- i.e. the
#     intent survives the store that captures the return RIP, in both orders;
#   * a `reg<"rsp"> = ...` write is NOT bracketed (`48 89 c4 50 48 8b c4`: the
#     stack-pointer write is followed by the next statement's guard, not by a
#     `pop rax`), while the statement after it still is.
if [ -f "$OUT/reg_alias_store_scratch.bin" ] && command -v od >/dev/null 2>&1; then
  hex=$(od -An -tx1 -v "$OUT/reg_alias_store_scratch.bin" | tr -d ' \n')
  if printf '%s' "$hex" | grep -q "5948894800488bc1"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the store before the reg<\"rcx\"> read still pops into RCX (R-47 regression: a live RCX binding is destroyed)")
  elif ! printf '%s' "$hex" | grep -q "415a4c895000488bc1"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: no 'pop r10; mov [rax],r10' before 'mov rax,rcx' (R-47: the store scratch did not step over the RCX binding)")
  elif ! printf '%s' "$hex" | grep -q "5150488d05"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the all-bound store did not protect RCX before saving the value (R-47: the fallback is missing)")
  elif ! printf '%s' "$hex" | grep -q "594889480059488bc1"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: the all-bound store did not restore RCX before the reg<\"rcx\"> read (R-47: the fallback lost the live binding)")
  elif ! printf '%s' "$hex" | grep -q "415a44885000" \
    || ! printf '%s' "$hex" | grep -q "415a6644895000" \
    || ! printf '%s' "$hex" | grep -q "415a44895000"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: R10 store is not REX-encoded for UInt8/UInt16/UInt32 fields (R-47: 8/16/32-bit stores lost the protection)")
  elif ! printf '%s' "$hex" | grep -q "415a4c89500058"; then
    FAIL=$((FAIL + 1))
    FAILURES+=("reg_alias_store_scratch: a store did not restore a live-bound RAX (R-47: the store destroyed the reg<\"rax\"> binding)")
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
    echo "PASS      positive/reg_alias_store_scratch keeps the store scratch off every bound reg<> (R-47)"
  fi
fi

# ── negative ────────────────────────────────────────────────────────────────
for src in "$CORPUS"/negative/*.ae; do
  [ -e "$src" ] || continue
  name="$(basename "$src" .ae)"
  out="$OUT/neg_$name.bin"
  log="$OUT/neg_$name.log"
  compile "$src" "$out" "$log"
  rc=$?
  if [ "$rc" -eq 124 ]; then
    FAIL=$((FAIL + 1)); FAILURES+=("$name: HUNG for ${BOUND_SECS}s (R-07 class bug)")
    continue
  fi
  if [ "$rc" -eq 0 ]; then
    FAIL=$((FAIL + 1)); FAILURES+=("$name: expected failure, but the compile succeeded")
    continue
  fi
  PASS=$((PASS + 1))
  echo "PASS      negative/$name rejected as required (rc=$rc)"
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
  compile "$src" "$out" "$log"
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
