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
# ============================================================================
# regtool tests -- 往返逐字节稳定 + 变异校验 + XXH3 逐长度交叉验证
#
# 判据（全部在工具之外）：
#   1. XXH3-32 对**每一个长度**与官方 python xxhash 现算现比（D-67 要求）；
#   2. .reg -> regf -> .reg -> regf 双向逐字节稳定；
#   3. 每一个定向变异都必须让 `regtool verify` 退出码非零，且原因码是预期的那个；
#   4. 文本层的错误写法必须**显式失败**（首行/BOM/根键/类型前缀/宽度/顺序/续行…）。
#
# 用法：
#   REGFTOOL=/path/to/regtool bash tests/run_tests.sh
#   （缺省用 ../build/output/regtool）
#
# 退出码：0 全部通过；1 有失败；2 环境不满足（缺 regtool / python 等）。
# ============================================================================
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "${HERE}/.." && pwd)"
TOOL="${REGFTOOL:-${ROOT}/build/output/regtool}"
FIXTURE="${HERE}/system.reg"
PY="$(command -v python3 || true)"

TMP="$(mktemp -d "${TMPDIR:-/tmp}/regtool-tests.XXXXXX")"
trap 'rm -rf "${TMP}"' EXIT

PASS=0
FAIL=0
SKIP=0

ok()   { PASS=$((PASS+1)); printf '  PASS  %s\n' "$1"; }
bad()  { FAIL=$((FAIL+1)); printf '  FAIL  %s\n' "$1"; }
skip() { SKIP=$((SKIP+1)); printf '  SKIP  %s\n' "$1"; }

need_tool() {
  if [ ! -x "${TOOL}" ]; then
    echo "RESULT: FAIL: 找不到可执行的 regtool：${TOOL}（先 make）" >&2
    exit 2
  fi
}

# 期望失败：命令必须非零退出，且（若给了 reason）输出里必须出现该原因码
expect_fail() {
  local label="$1"; shift
  local reason="$1"; shift
  local out rc
  out="$("$@" 2>&1)"; rc=$?
  if [ "${rc}" -eq 0 ]; then
    bad "${label}（本应失败，却退出 0）"
    return 1
  fi
  if [ -n "${reason}" ] && ! printf '%s' "${out}" | grep -q "reason=${reason}"; then
    bad "${label}（退出码 ${rc} 正确，但原因码不是 ${reason}）"
    printf '%s\n' "${out}" | sed 's/^/        | /' | head -4
    return 1
  fi
  ok "${label}（rc=${rc} reason=${reason:-任意}）"
  return 0
}

echo "== regtool tests =="
echo "tool    : ${TOOL}"
need_tool
echo "fixture : ${FIXTURE}"

# ---------------------------------------------------------------------------
# 1) XXH3-32 逐长度交叉验证（D-67）
# ---------------------------------------------------------------------------
echo "-- 1. XXH3-32 逐长度交叉验证 --"
"${TOOL}" selftest > "${TMP}/xxh3.txt" 2>/dev/null
if [ -z "${PY}" ]; then
  skip "python3 缺失，无法与官方 xxhash 交叉验证（硬编码官方向量仍在下一条）"
else
  if "${PY}" - <<PYEOF
import sys
try:
    import xxhash
except Exception:
    sys.exit(3)
buf = bytes(((i * 7 + 3) & 0xFF) for i in range(8193))
bad = 0; n = 0
for line in open("${TMP}/xxh3.txt", encoding="utf-8"):
    if not line.startswith("XXH3-VEC "):
        continue
    kv = dict(p.split("=") for p in line.split()[1:])
    ln = int(kv["len"]); want = int(kv["h32"], 16)
    got = xxhash.xxh3_64(buf[:ln]).intdigest() & 0xFFFFFFFF
    n += 1
    if got != want:
        bad += 1
        if bad <= 3:
            print("  长度 %d 不符：实算 0x%08X 官方 0x%08X" % (ln, got, want))
print("  XXH3 逐长度比对：%d 个长度，%d 处不符" % (n, bad))
sys.exit(1 if bad else 0)
PYEOF
  then
    rc=0
  else
    rc=$?
  fi
  case "${rc}" in
    0) ok "XXH3-32 与官方 xxhash 对 0..512 全长度 + 1024/1120/4092/4096/8192 完全一致" ;;
    3) skip "python xxhash 模块缺失，无法做逐长度交叉验证" ;;
    *) bad "XXH3-32 与官方 xxhash 不一致" ;;
  esac
fi
if grep -q "XXH3-OFFICIAL empty=0x2D06800538D394C2" "${TMP}/xxh3.txt" \
   && grep -q "XXH3-OFFICIAL abc=0x78AF5F94892F3950" "${TMP}/xxh3.txt" \
   && grep -q "XXH3-OFFICIAL nobody=0x6CB00603B5CC47E9" "${TMP}/xxh3.txt"; then
  ok "官方公开 64 位向量（empty/abc/nobody）逐位一致"
else
  bad "官方公开 64 位向量不一致"
fi

# ---------------------------------------------------------------------------
# 2) 编译 + 自校验 + 往返逐字节稳定
# ---------------------------------------------------------------------------
echo "-- 2. 编译 / 校验 / 往返稳定 --"
if "${TOOL}" compile "${FIXTURE}" "${TMP}/h1.regf" > "${TMP}/compile1.log" 2>&1; then
  ok "compile 成功（$(grep -o 'bytes=0x[0-9A-F]*' "${TMP}/compile1.log" | head -1)）"
else
  bad "compile 失败"
  sed 's/^/        | /' "${TMP}/compile1.log" | head -5
fi

if "${TOOL}" verify "${TMP}/h1.regf" > "${TMP}/verify1.log" 2>&1; then
  ok "verify 对刚编译出的 hive 通过"
else
  bad "verify 对刚编译出的 hive 失败"
  sed 's/^/        | /' "${TMP}/verify1.log" | head -5
fi

if "${TOOL}" dump "${TMP}/h1.regf" > "${TMP}/t1.reg" 2>"${TMP}/dump1.err"; then
  ok "dump 成功（$(wc -c < "${TMP}/t1.reg" | tr -d ' ') 字节规范文本）"
else
  bad "dump 失败"
  sed 's/^/        | /' "${TMP}/dump1.err" | head -5
fi

if "${TOOL}" compile "${TMP}/t1.reg" "${TMP}/h2.regf" > "${TMP}/compile2.log" 2>&1 \
   && cmp -s "${TMP}/h1.regf" "${TMP}/h2.regf"; then
  ok "往返逐字节稳定：compile(dump(H1)) == H1"
else
  bad "往返不稳定：compile(dump(H1)) != H1"
fi

if "${TOOL}" dump "${TMP}/h2.regf" > "${TMP}/t2.reg" 2>/dev/null && cmp -s "${TMP}/t1.reg" "${TMP}/t2.reg"; then
  ok "文本往返稳定：dump(compile(T1)) == T1"
else
  bad "文本往返不稳定"
fi

# 非规范顺序的输入：编译->dump->编译 仍必须稳定
if "${PY}" >/dev/null 2>&1; then
  "${PY}" - "${FIXTURE}" "${TMP}/noncanon.reg" <<'PYEOF'
import sys
src, dst = sys.argv[1], sys.argv[2]
lines = open(src, encoding="utf-8").read().splitlines()
header, rest = lines[0], lines[1:]
anchors = [l for l in rest if l.startswith('[')]
values = [l for l in rest if l.startswith('"')]
open(dst, "w", encoding="utf-8").write(header + "\n\n" + "\n".join(anchors + values) + "\n")
PYEOF
  if "${TOOL}" compile "${TMP}/noncanon.reg" "${TMP}/hn.regf" >/dev/null 2>&1 \
     && "${TOOL}" dump "${TMP}/hn.regf" > "${TMP}/tn.reg" 2>/dev/null \
     && "${TOOL}" compile "${TMP}/tn.reg" "${TMP}/hn2.regf" >/dev/null 2>&1 \
     && cmp -s "${TMP}/hn.regf" "${TMP}/hn2.regf"; then
    ok "非规范顺序输入仍往返稳定（dump 会重排，产物不变）"
  else
    bad "非规范顺序输入的往返不稳定"
  fi
fi

# ---------------------------------------------------------------------------
# 3) --seed：只影响空闲 cell 的载荷
# ---------------------------------------------------------------------------
echo "-- 3. --seed 确定性 --"
"${TOOL}" compile "${FIXTURE}" "${TMP}/s1.regf" --seed 1 >/dev/null 2>&1
"${TOOL}" compile "${FIXTURE}" "${TMP}/s1b.regf" --seed 1 >/dev/null 2>&1
"${TOOL}" compile "${FIXTURE}" "${TMP}/s2.regf" --seed 2 >/dev/null 2>&1
if cmp -s "${TMP}/s1.regf" "${TMP}/s1b.regf"; then
  ok "同一 seed 逐字节相同"
else
  bad "同一 seed 结果不同"
fi
if cmp -s "${TMP}/s1.regf" "${TMP}/s2.regf"; then
  bad "不同 seed 结果相同（seed 未生效）"
else
  ok "不同 seed 结果不同"
fi
if "${TOOL}" verify "${TMP}/s1.regf" >/dev/null 2>&1 && "${TOOL}" verify "${TMP}/s2.regf" >/dev/null 2>&1; then
  ok "两种 seed 的产物都通过 verify（seed 不参与任何字段）"
else
  bad "带 seed 的产物 verify 失败"
fi

# ---------------------------------------------------------------------------
# 4) 定向变异：每一个都必须被显式拒绝
# ---------------------------------------------------------------------------
echo "-- 4. 变异校验（必须失败） --"
mut() {  # mut <kind> <in> <out>
  "${PY}" "${HERE}/mutate.py" "$1" "$2" "$3"
}

if [ -z "${PY}" ] || ! "${PY}" -c "import xxhash" 2>/dev/null; then
  skip "缺少 python3/xxhash，跳过变异用例"
else
  while IFS='|' read -r kind reasons; do
    [ -z "${kind}" ] && continue
    out="${TMP}/mut-${kind}.regf"
    if ! mut "${kind}" "${TMP}/h1.regf" "${out}" >/dev/null 2>"${TMP}/mut-${kind}.err"; then
      bad "变异 ${kind} 的构造失败"
      sed 's/^/        | /' "${TMP}/mut-${kind}.err" | head -3
      continue
    fi
    r="$(printf '%s' "${reasons}" | cut -d, -f1)"
    outlog="$("${TOOL}" verify "${out}" 2>&1)"; rc=$?
    if [ "${rc}" -eq 0 ]; then
      bad "变异 ${kind} 未被拒绝（verify 退出 0）"
      continue
    fi
    hit=0
    for cand in $(printf '%s' "${reasons}" | tr ',' ' '); do
      if printf '%s' "${outlog}" | grep -q "reason=${cand}"; then hit=1; break; fi
    done
    if [ "${hit}" -eq 1 ]; then
      ok "变异 ${kind} 被拒绝（rc=${rc}，原因属于 {${reasons}}）"
    else
      bad "变异 ${kind} 被拒绝但原因码不在 {${reasons}}"
      printf '%s\n' "${outlog}" | grep -o "reason=[a-z/]*" | head -2 | sed 's/^/        | /'
    fi
  done <<'CASES'
magic|magic
version|version
checksum|checksum
hive-size|hive/size
reserved|reserved
bitmap|bitmap
root-cell-size|cell/align,cell/size,tiling,cell/ref,cell/span
cell-size-overrun|tiling,cell/span,cell/ref,cell/align
value-type|type/code
value-size|type/size
list-offset|cell/ref,cell/size
truncate|hive/size,range
CASES
fi

# 坏 hive 不得被 dump 成"看起来能用"的文本
if [ -f "${TMP}/mut-magic.regf" ]; then
  expect_fail "dump 拒绝 magic 被改坏的 hive" "magic" \
      "${TOOL}" dump "${TMP}/mut-magic.regf"
fi

# ---------------------------------------------------------------------------
# 5) 文本层的错误写法必须显式失败
# ---------------------------------------------------------------------------
echo "-- 5. 文本层错误写法（必须失败） --"
mk() { printf '%s' "$2" > "${TMP}/txt-$1.reg"; }

HDR='AethelOS Registry Editor Version 1.00'
mk noheader "[AESYS]
\"a\"=dword:00000001
"
mk bom "$(printf '\xEF\xBB\xBF')${HDR}
[AESYS]
"
mk lowerroot "${HDR}

[aesys>Boot]
\"a\"=dword:00000001
"
mk badroot "${HDR}

[AXSYS>Boot]
\"a\"=dword:00000001
"
mk slashkey "${HDR}

[AESYS>Foo/Bar]
\"a\"=dword:00000001
"
mk valuepath "${HDR}

[AESYS>Boot:LoaderPath]
\"a\"=dword:00000001
"
mk doublecolon "${HDR}

[AESYS>Boot:X:Y]
\"a\"=dword:00000001
"
mk badprefix "${HDR}

[AESYS>Boot]
\"a\"=word:00000001
"
mk hex16 "${HDR}

[AESYS>Boot]
\"a\"=hex(2):01,02
"
mk qword "${HDR}

[AESYS>Boot]
\"a\"=hex(b):01,02,03
"
mk aid "${HDR}

[AESYS>Boot]
\"a\"=hex(10):01,02,03
"
mk slice "${HDR}

[AESYS>Boot]
\"a\"=hex(11):01,02,03
"
mk dwlen "${HDR}

[AESYS>Boot]
\"a\"=dword:0001
"
mk dupline "${HDR}

[AESYS>Boot]
\"a\"=dword:00000001
\"a\"=dword:00000002
"
mk dupanchor "${HDR}

[AESYS>Boot]
\"a\"=dword:00000001
[AESYS>Boot]
\"b\"=dword:00000001
"
mk orphanvalue "${HDR}

\"a\"=dword:00000001
[AESYS>Boot]
"
mk continuation "${HDR}

[AESYS>Boot]
\"a\"=hex:01,02,\\
03,04
"
mk defaultvalue "${HDR}

[AESYS>Boot]
@=dword:00000001
"
mk trailingcomma "${HDR}

[AESYS>Boot]
\"a\"=hex:01,02,
"
mk empty ""
mk underscore "${HDR}

[AESYS>Boot]
\"a_b\"=dword:00000001
"
mk emptyvalue "${HDR}

[AESYS>Boot]
\"\"=dword:00000001
"
mk deeppath "${HDR}

[AESYS>A-B-C-D-E-F-G-H-I-J-K-L-M-N-O-P-Q]
\"a\"=dword:00000001
"

expect_fail "首行不是标识串"        "header"     "${TOOL}" compile "${TMP}/txt-noheader.reg" "${TMP}/o.regf"
expect_fail "带 UTF-8 BOM"          "header"     "${TOOL}" compile "${TMP}/txt-bom.reg" "${TMP}/o.regf"
expect_fail "根键小写"              "path/root"  "${TOOL}" compile "${TMP}/txt-lowerroot.reg" "${TMP}/o.regf"
expect_fail "根键不在五大之列"      "path/root"  "${TOOL}" compile "${TMP}/txt-badroot.reg" "${TMP}/o.regf"
expect_fail "键名含 '/'（歧义）"    "path/form"  "${TOOL}" compile "${TMP}/txt-slashkey.reg" "${TMP}/o.regf"
expect_fail "锚点里出现值定位 ':'"  "path/value" "${TOOL}" compile "${TMP}/txt-valuepath.reg" "${TMP}/o.regf"
expect_fail "路径出现两个 ':'"      "path/value" "${TOOL}" compile "${TMP}/txt-doublecolon.reg" "${TMP}/o.regf"
expect_fail "未定义类型前缀"        "type/undef" "${TOOL}" compile "${TMP}/txt-badprefix.reg" "${TMP}/o.regf"
expect_fail "hex(2) 未定义"         "type/undef" "${TOOL}" compile "${TMP}/txt-hex16.reg" "${TMP}/o.regf"
expect_fail "hex(b) 不足 8 字节"    "type/size"  "${TOOL}" compile "${TMP}/txt-qword.reg" "${TMP}/o.regf"
expect_fail "hex(10) 不足 32 字节"  "type/size"  "${TOOL}" compile "${TMP}/txt-aid.reg" "${TMP}/o.regf"
expect_fail "hex(11) 不足 8 字节"   "type/size"  "${TOOL}" compile "${TMP}/txt-slice.reg" "${TMP}/o.regf"
expect_fail "dword: 不是 8 位"      "type/size"  "${TOOL}" compile "${TMP}/txt-dwlen.reg" "${TMP}/o.regf"
expect_fail "同一键内值名重复"      "dup"        "${TOOL}" compile "${TMP}/txt-dupline.reg" "${TMP}/o.regf"
expect_fail "键重复声明"            "dup"        "${TOOL}" compile "${TMP}/txt-dupanchor.reg" "${TMP}/o.regf"
expect_fail "值行在任何锚点之前"    "value"      "${TOOL}" compile "${TMP}/txt-orphanvalue.reg" "${TMP}/o.regf"
expect_fail "续行（设计未定义）"    "type/undef" "${TOOL}" compile "${TMP}/txt-continuation.reg" "${TMP}/o.regf"
expect_fail "默认值 @=（设计未定义）" "line" "${TOOL}" compile "${TMP}/txt-defaultvalue.reg" "${TMP}/o.regf"
expect_fail "十六进制表尾随逗号"    "type/undef" "${TOOL}" compile "${TMP}/txt-trailingcomma.reg" "${TMP}/o.regf"
expect_fail "空文件"                "header"     "${TOOL}" compile "${TMP}/txt-empty.reg" "${TMP}/o.regf"
expect_fail "值名含下划线"          "name/bytes" "${TOOL}" compile "${TMP}/txt-underscore.reg" "${TMP}/o.regf"
expect_fail "值名为空"              "path/level" "${TOOL}" compile "${TMP}/txt-emptyvalue.reg" "${TMP}/o.regf"
expect_fail "层级超过 16"           "path/level" "${TOOL}" compile "${TMP}/txt-deeppath.reg" "${TMP}/o.regf"

# ---------------------------------------------------------------------------
# 6) 用法与缺文件
# ---------------------------------------------------------------------------
echo "-- 6. 用法错误 --"
"${TOOL}" >/dev/null 2>&1; [ $? -eq 64 ] && ok "无参数 -> 64" || bad "无参数退出码不是 64"
"${TOOL}" frobnicate >/dev/null 2>&1; [ $? -eq 64 ] && ok "未知动词 -> 64" || bad "未知动词退出码不是 64"
"${TOOL}" verify "${TMP}/does-not-exist.regf" >/dev/null 2>&1; [ $? -ne 0 ] && ok "缺文件 -> 非零" || bad "缺文件却退出 0"
"${TOOL}" compile "${FIXTURE}" "${TMP}/o.regf" --seed >/dev/null 2>&1; [ $? -eq 64 ] && ok "--seed 缺值 -> 64" || bad "--seed 缺值退出码不是 64"

# ---------------------------------------------------------------------------
echo
echo "tests: PASS=${PASS} FAIL=${FAIL} SKIP=${SKIP}"
if [ "${FAIL}" -ne 0 ]; then
  echo "RESULT: FAIL"
  exit 1
fi
echo "RESULT: PASS"
exit 0
