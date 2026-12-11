#!/bin/sh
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
# aefstool 测试套件
#
# 覆盖：
#   A. XXH3 规范一致性与自检（含"累加器改回错误版本 -> 必须 FAIL"的变异校验）
#   B. format -> mkpool -> mkvol -> mkdir -> cp -> ls -> cat -> rm -> fsck 往返
#   C. "注入后取出，字节逐位相同"
#   D. "故意改坏一个字节，fsck 必须报错且退出码非零"
#   E. 幂等与安全（拒绝覆盖已含 ADL 的镜像；路径/命名错误必须非零）
#   F. info / dump / fsck 的 JSON 必须可被独立解析器解析
#
# 用法：  sh run_tests.sh            （自动寻找 build/output/aefstool）
#         AEFSTOOL=/path/to/aefstool sh run_tests.sh
#
# 退出码：0 全部通过；非 0 表示失败项数量。
# =============================================================================

set -u

# bash 3.2 在 C locale 下会把 UTF-8 高位字节当成变量名的一部分；
# 显式选择 UTF-8 locale，并对所有"变量紧跟多字节字符"的位置使用 ${} 定界。
LC_ALL=${LC_ALL:-en_US.UTF-8}
export LC_ALL

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
AEFSTOOL_DIR=$(cd "$SCRIPT_DIR/.." && pwd)

if [ -z "${AEFSTOOL:-}" ]; then
    for cand in \
        "$AEFSTOOL_DIR/../../../build/output/aefstool" \
        "$AEFSTOOL_DIR/../../build/output/aefstool" \
        "$AEFSTOOL_DIR/build/aefstool"; do
        if [ -x "$cand" ]; then AEFSTOOL=$cand; break; fi
    done
fi
if [ -z "${AEFSTOOL:-}" ] || [ ! -x "${AEFSTOOL:-}" ]; then
    echo "错误：找不到 aefstool 可执行文件。请先 make aefstool，或设置 AEFSTOOL=<路径>" >&2
    exit 1
fi

WORK=${TMPDIR:-/tmp}/aefstool-tests-$$
mkdir -p "$WORK" || exit 1
trap 'rm -rf "$WORK"' EXIT INT TERM

# 健康门：工具每次启动都会跑 XXH3 内建自检。若它连 --version 都过不了，
# 说明二进制或源码已被破坏 —— 此时立刻明确报错，不要让后面几十项神秘失败。
if ! "$AEFSTOOL" --version >"$WORK/ver.txt" 2>&1; then
    echo "错误：$AEFSTOOL 连 --version 都失败，二进制或源码不可信：" >&2
    sed 's/^/  /' "$WORK/ver.txt" >&2
    echo "提示：确认 src/common/xxh3.c 没有被变异检查残留改动，然后 make aefstool" >&2
    exit 1
fi

PASS=0
FAIL=0
FAILED_NAMES=""

ok()   { PASS=$((PASS+1)); printf '  [PASS] %s\n' "$1"; }
bad()  { FAIL=$((FAIL+1)); FAILED_NAMES="$FAILED_NAMES\n    - $1"; printf '  [FAIL] %s\n' "$1"; }

# expect_ok <名字> <命令...>
expect_ok() {
    name=$1; shift
    if "$@" >"$WORK/out.txt" 2>"$WORK/err.txt"; then
        ok "$name"
    else
        bad "${name}（退出码非 0）"
        sed 's/^/         stderr: /' "$WORK/err.txt" | head -5
    fi
}

# expect_fail <名字> <命令...>
expect_fail() {
    name=$1; shift
    if "$@" >"$WORK/out.txt" 2>"$WORK/err.txt"; then
        bad "${name}（本应失败，却成功）"
    else
        ok "$name"
    fi
}

# expect_exit <名字> <期望退出码> <命令...>
expect_exit() {
    name=$1; want=$2; shift 2
    "$@" >"$WORK/out.txt" 2>"$WORK/err.txt"
    got=$?
    if [ "$got" = "$want" ]; then
        ok "$name"
    else
        bad "${name}（期望退出码 ${want}，实得 ${got}）"
        sed 's/^/         stderr: /' "$WORK/err.txt" | head -5
    fi
}

echo "================================================================"
echo "aefstool 测试套件"
echo "  可执行文件：$AEFSTOOL"
echo "  工作目录：  $WORK"
echo "================================================================"

# ---------------------------------------------------------------------------
echo
echo "A. XXH3 规范一致性"
# ---------------------------------------------------------------------------
# 工具在每次启动时都会跑内建自检（0..513 全长度 + 1024/4092/8192 + 官方公开
# 64 位向量 + ADL 头/分区表项/块尾三种形态）。这里用"启动成功"间接断言它通过，
# 并额外用一个独立的小程序直接打印期望值供人工/脚本交叉核对。
expect_ok "启动即通过 XXH3 内建自检" "$AEFSTOOL" --version

VEC="$AEFSTOOL_DIR/tests/xxh3-vectors.txt"
if [ -f "$VEC" ]; then
    n=$(grep -vc '^#' "$VEC")
    ok "固化向量表存在（${n} 条，含官方 xxhash 3.6.0 产出标记）"
else
    bad "固化向量表 tests/xxh3-vectors.txt 缺失"
fi

# 变异校验说明：把 src/common/xxh3.c 的 XXH3_INIT_ACC 改成错误版本后重建，
# 内建自检必须失败、工具必须拒绝启动。见 tests/mutation-check.sh。
if [ -x "$SCRIPT_DIR/mutation-check.sh" ]; then
    if sh "$SCRIPT_DIR/mutation-check.sh" >"$WORK/mut.txt" 2>&1; then
        ok "变异校验：改坏 XXH3 后测试确实 FAIL"
    else
        bad "变异校验：改坏 XXH3 后测试仍然通过（测试无效）"
        sed 's/^/         /' "$WORK/mut.txt" | head -10
    fi
else
    bad "tests/mutation-check.sh 缺失（无法证明测试具备变异检出能力）"
fi

# ---------------------------------------------------------------------------
echo
echo "B. format -> mkpool -> mkvol -> mkdir -> cp -> ls -> cat -> rm -> fsck 往返"
# ---------------------------------------------------------------------------
IMG="$WORK/rt.img"
# 测试镜像尺寸由布局**推导**（不硬编码）：ESP 取 34 MiB 下限以让测试尽快
TEST_ESP_MB=34
TEST_MB=$("$AEFSTOOL" info --minimal --esp-mb "$TEST_ESP_MB" --json 2>/dev/null \
    | sed -n 's/.*"最小镜像MiB": *\([0-9]*\).*/\1/p')
if [ -z "$TEST_MB" ]; then
    bad "无法用 info --minimal 推导最小镜像尺寸"
    TEST_MB=64
fi
echo "  （测试镜像尺寸 = ${TEST_MB} MiB = info --minimal --esp-mb ${TEST_ESP_MB} 的推导结果）"
H1="$WORK/hello.txt"
H2="$WORK/big.bin"
printf 'hello aethelos\n' > "$H1"
# 20000 字节的确定性内容（不依赖 /dev/urandom，保证可复现）
awk 'BEGIN{for(i=0;i<20000;i++)printf "%c", (i*7+3)%256}' > "$H2"

BIG_MB=$((TEST_MB * 2))
expect_ok   "format（${BIG_MB}MB，--esp-mb ${TEST_ESP_MB}，首个池留一半空间）" \
    "$AEFSTOOL" format "$IMG" --size-mb "$BIG_MB" --esp-mb "$TEST_ESP_MB" \
        --label main/pool --pool-mb "$TEST_MB" --seed 42
expect_fail "format 拒绝覆盖已含 ADL 的镜像" \
    "$AEFSTOOL" format "$IMG"
expect_ok   "format --force 允许覆盖" \
    "$AEFSTOOL" format "$IMG" --size-mb "$BIG_MB" --esp-mb "$TEST_ESP_MB" \
        --label main/pool --pool-mb "$TEST_MB" --seed 42 --force
expect_ok   "mkpool 追加以外一个池" \
    "$AEFSTOOL" mkpool "$IMG" --label data/pool --seed 6
expect_fail "mkpool 拒绝重名池" \
    "$AEFSTOOL" mkpool "$IMG" --label main/pool --size-mb 4 --seed 9
expect_fail "format 拒绝小于推导下限的尺寸" \
    "$AEFSTOOL" format "$WORK/tiny.img" --size-mb 8 --label main/pool --seed 1
expect_ok   "mkvol 建卷 SYS（含别名）" \
    "$AEFSTOOL" mkvol "$IMG" --pool main/pool --label SYS --alias sys --seed 7
expect_fail "mkvol 拒绝重名卷" \
    "$AEFSTOOL" mkvol "$IMG" --pool main/pool --label SYS --seed 8
expect_ok   "mkdir 建枢纽 >:SYS-CORE" \
    "$AEFSTOOL" mkdir "$IMG" '>:SYS-CORE'
expect_ok   "cp 注入小文件（内联路径）" \
    "$AEFSTOOL" cp "$IMG" "$H1" '>:SYS-CORE-config-system.regf'
expect_ok   "cp 注入大文件（内容块路径）" \
    "$AEFSTOOL" cp "$IMG" "$H2" '>:SYS-CORE-payload.bin'
expect_fail "cp 拒绝覆盖已存在实体（无 --force）" \
    "$AEFSTOOL" cp "$IMG" "$H1" '>:SYS-CORE-config-system.regf'
expect_ok   "cp --force 覆盖（先写墓碑再追加）" \
    "$AEFSTOOL" cp "$IMG" "$H1" '>:SYS-CORE-config-system.regf' --force
expect_ok   "ls 列枢纽内容（--long）" \
    "$AEFSTOOL" ls "$IMG" '>:SYS-CORE' --long
expect_ok   "ls 列卷根（绝对形态 >|-池->:卷）" \
    "$AEFSTOOL" ls "$IMG" '>|-main/pool->:SYS'
expect_ok   "cat 取出内联实体" "$AEFSTOOL" cat "$IMG" '>:SYS-CORE-config-system.regf'
if grep -q 'hello aethelos' "$WORK/out.txt"; then
    ok "cat 输出内容正确"
else
    bad "cat 输出内容不正确"
fi
expect_ok   "rm 追加墓碑" "$AEFSTOOL" rm "$IMG" '>:SYS-CORE-config-system.regf'
expect_fail "rm 不存在的实体必须失败" "$AEFSTOOL" rm "$IMG" '>:SYS-CORE-nope.txt'
expect_ok   "fsck 全量检查通过" "$AEFSTOOL" fsck "$IMG"

# ---------------------------------------------------------------------------
echo
echo "C. 往返一致性：注入后取出，字节逐位相同"
# ---------------------------------------------------------------------------
OUT1="$WORK/out-big.bin"
OUT2="$WORK/out-small.txt"
expect_ok "cp --to-host 取出大文件" "$AEFSTOOL" cp "$IMG" '>:SYS-CORE-payload.bin' "$OUT1" --to-host
if cmp -s "$H2" "$OUT1"; then
    ok "大文件往返字节逐位相同（20000 字节，内容块路径）"
else
    bad "大文件往返字节不同"
fi
expect_ok "重新注入小文件" "$AEFSTOOL" cp "$IMG" "$H1" '>:SYS-CORE-small.txt'
expect_ok "cp --to-host 取出小文件" "$AEFSTOOL" cp "$IMG" '>:SYS-CORE-small.txt' "$OUT2" --to-host
if cmp -s "$H1" "$OUT2"; then
    ok "小文件往返字节逐位相同（内联路径）"
else
    bad "小文件往返字节不同"
fi
# 空文件边界
: > "$WORK/empty.bin"
expect_ok "cp 注入 0 字节文件" "$AEFSTOOL" cp "$IMG" "$WORK/empty.bin" '>:SYS-CORE-empty.bin'
expect_ok "cp --to-host 取出 0 字节文件" "$AEFSTOOL" cp "$IMG" '>:SYS-CORE-empty.bin' "$WORK/empty.out" --to-host
if cmp -s "$WORK/empty.bin" "$WORK/empty.out"; then
    ok "0 字节文件往返一致"
else
    bad "0 字节文件往返不一致"
fi

# ---------------------------------------------------------------------------
echo
echo "D. 改坏一个字节：fsck 必须报错且退出码非零"
# ---------------------------------------------------------------------------
COR="$WORK/corrupt.img"
cp "$IMG" "$COR"
# 池首 LBA 从 info --json 里取，避免把布局常量抄进测试
POOL_LBA=$("$AEFSTOOL" info "$COR" --json 2>/dev/null \
    | sed -n 's/.*"pool-first-lba"[^0-9]*\([0-9]*\).*/\1/p')
if [ -z "$POOL_LBA" ]; then
    # info 的人类可读输出兜底
    POOL_LBA=$("$AEFSTOOL" ls "$COR" 2>/dev/null | sed -n 's/^  LBA \([0-9]*\)\.\..*/\1/p' | head -1)
fi
if [ -z "$POOL_LBA" ]; then
    bad "无法取得池首 LBA（测试无法定位要改坏的字节）"
else
    # 改坏"池内第 1026 个块"（段 2 的第 2 个日志块）里的一个字节
    OFF=$(( (POOL_LBA + 1026 * 8) * 512 + 100 ))
    if [ -x "$SCRIPT_DIR/../tests/.bin" ]; then :; fi
    if python3 - "$COR" "$OFF" <<'PY'
import sys
path, off = sys.argv[1], int(sys.argv[2])
with open(path, 'r+b') as f:
    f.seek(off)
    b = f.read(1)
    if not b:
        sys.exit(1)
    f.seek(off)
    f.write(bytes([b[0] ^ 0xFF]))
PY
    then
        ok "已改坏池内块 1026 的一个字节（偏移 ${OFF}）"
        expect_exit "fsck 检出块尾 XXH3-32 失败并返回退出码 2" 2 "$AEFSTOOL" fsck "$COR"
        # 确认报出的原因里确实提到块校验失败
        if "$AEFSTOOL" fsck "$COR" 2>&1 | grep -q 'XXH3-32 校验失败\|块尾校验失败'; then
            ok "fsck 明确报出块尾 XXH3-32 校验失败"
        else
            bad "fsck 没有报出块尾校验失败原因"
        fi
    else
        bad "无法改坏镜像字节（python3 不可用或偏移越界）"
    fi

    # 改坏 ADL 头部的一个字段：必须被检出
    COR2="$WORK/corrupt-adl.img"
    cp "$IMG" "$COR2"
    ADL_LBA=$("$AEFSTOOL" ls "$COR2" 2>/dev/null | head -1 | sed -n 's/.*//p')
    if python3 - "$COR2" "$POOL_LBA" <<'PY'
import sys
path, pool_lba = sys.argv[1], int(sys.argv[2])
# 主 ADL 头在池首 - 281（备份表 280 扇区 + 池首紧邻其后）
adl = pool_lba - 281
with open(path, 'r+b') as f:
    f.seek(adl * 512 + 0x30)      # total/blocks 字段
    f.write(b'\x00\x00\x00\x00\x00\x00\x00\x00')
PY
    then
        expect_exit "fsck 检出 ADL 头部校验失败并返回退出码 2" 2 "$AEFSTOOL" fsck "$COR2"
    else
        bad "无法改坏 ADL 头部"
    fi
fi


# ---------------------------------------------------------------------------
echo
echo "D2. 盘上核心元数据逐类变异：fsck 必须全部检出（且结论与退出码一致）"
# ---------------------------------------------------------------------------
# 这是 P0-3 的回归：曾经有若干类元数据的校验和根本没被 fsck 验证过
# （池级元数据块 / SSA 块 / 内容块 / 卷清单 / 区段表）。
CORIMG="$WORK/meta.img"
MUT_OK=0
MUT_TOTAL=0
if "$AEFSTOOL" format "$CORIMG" --size-mb "$TEST_MB" --esp-mb "$TEST_ESP_MB" \
        --label main/pool --seed 21 >/dev/null 2>&1 &&
   "$AEFSTOOL" mkvol "$CORIMG" --pool main/pool --label SYS --seed 22 >/dev/null 2>&1 &&
   "$AEFSTOOL" mkdir "$CORIMG" '>:SYS-CORE' >/dev/null 2>&1 &&
   "$AEFSTOOL" cp "$CORIMG" "$H2" '>:SYS-CORE-big.bin' >/dev/null 2>&1; then

    # 由工具自己给出各结构的字节偏移，避免测试里抄布局常量
    META=$("$AEFSTOOL" dump "$CORIMG" --json 2>/dev/null | python3 -c "
import json,sys
d=json.load(sys.stdin)
g=d[\"GPT\"]
p=d[\"池\"][0]
cb=None
for e in p[\"实体\"]:
    if e[\"数据块LBA列表\"]:
        cb=e[\"数据块LBA列表\"][0]*512+500
        break
print(g[\"adl-primary-header-lba\"]*512, p[\"Anchor\"][0][\"LBA\"]*512+100,
      p[\"Checkpoint\"][\"LBA\"]*512+60, cb if cb else 0)
")
    ADLOFF=$(echo "$META" | awk '{print $1}')
    ANCOFF=$(echo "$META" | awk '{print $2}')
    CKPOFF=$(echo "$META" | awk '{print $3}')
    CBOFF=$(echo "$META"  | awk '{print $4}')

    mutate_and_check() {
        label=$1; off=$2
        [ -z "$off" ] && { bad "无法定位：${label}"; return; }
        [ "$off" = "0" ] && { bad "无法定位：${label}"; return; }
        MUT_TOTAL=$((MUT_TOTAL+1))
        cp "$CORIMG" "$WORK/m.img"
        if ! python3 - "$WORK/m.img" "$off" <<'PYX'
import sys
path, off = sys.argv[1], int(sys.argv[2])
with open(path, 'r+b') as f:
    f.seek(off); b = f.read(1)
    if not b: sys.exit(1)
    f.seek(off); f.write(bytes([b[0] ^ 0xFF]))
PYX
        then
            bad "${label}：无法改坏字节"
            return
        fi
        OUT=$("$AEFSTOOL" fsck "$WORK/m.img" 2>&1)
        RC=$?
        if [ "$RC" = "0" ]; then
            bad "${label}：改坏后 fsck 仍返回 0（漏检）"
            return
        fi
        # 结论必须与退出码一致
        if printf '%s' "$OUT" | grep -q '结论：通过'; then
            bad "${label}：退出码 ${RC} 但结论写\"通过\"（自相矛盾）"
            return
        fi
        MUT_OK=$((MUT_OK+1))
        ok "${label}：被检出（rc=${RC}，结论=发现不一致）"
    }

    mutate_and_check "ADL 头部（magic 字节）"        "$ADLOFF"
    mutate_and_check "Anchor 副本 0（块尾校验）"      "$ANCOFF"
    mutate_and_check "Checkpoint（块尾校验）"         "$CKPOFF"
    mutate_and_check "内容块（数据块块尾校验）"        "$CBOFF"
else
    bad "无法构造元数据变异测试镜像"
fi


# ---------------------------------------------------------------------------
echo
echo "D3. 日志条目自身的 entry/checksum 与内容块块尾校验（P0-3c 回归）"
# ---------------------------------------------------------------------------
# 关键手法：改坏目标字节后，**把所在块的块尾校验和重算正确**，
# 这样"块级校验"不会先拦下，真正被测的是**条目自身 / 内容块自身**的校验。
# 重算用官方 xxhash（测试环境的独立实现），确保不是"用被测代码验证被测代码"。
if command -v python3 >/dev/null 2>&1 && python3 -c "import xxhash" 2>/dev/null; then
    LIMG="$WORK/log.img"
    BIGF="$WORK/big60000.bin"
    awk 'BEGIN{for(i=0;i<60000;i++)printf "%c", (i*13+5)%256}' > "$BIGF"
    if "$AEFSTOOL" format "$LIMG" --minimal --esp-mb 34 --label main/pool --seed 31 >/dev/null 2>&1 &&
       "$AEFSTOOL" mkvol "$LIMG" --pool main/pool --label SYS --seed 32 >/dev/null 2>&1 &&
       "$AEFSTOOL" mkdir "$LIMG" '>:SYS-CORE' >/dev/null 2>&1 &&
       "$AEFSTOOL" cp "$LIMG" "$H1" '>:SYS-CORE-small.txt' >/dev/null 2>&1 &&
       "$AEFSTOOL" cp "$LIMG" "$BIGF" '>:SYS-CORE-big.bin' >/dev/null 2>&1; then

        # 由工具给出：承载 small.txt 的条目块 LBA、以及 big.bin 的首个内容块 LBA
        LOC=$("$AEFSTOOL" dump "$LIMG" --json 2>/dev/null | python3 -c "
import json,sys
d=json.load(sys.stdin)
p=d['池'][0]
log=None; data=None
for e in p['实体']:
    if e['名字']=='small.txt': log=e['Æ-Node所在LBA']
    if e['数据块LBA列表']: data=e['数据块LBA列表'][0]
print(log if log is not None else -1, data if data is not None else -1)
")
        LOGLBA=$(echo "$LOC" | awk '{print $1}')
        DATLBA=$(echo "$LOC" | awk '{print $2}')
        ENTOFF=$((LOGLBA * 512))

        # mutate_entry <名字> <模式>；模式：entrysum | payload | content
        mutate_case() {
            label=$1; mode=$2
            cp "$LIMG" "$WORK/m.img"
            if ! python3 - "$WORK/m.img" "$ENTOFF" "$DATLBA" "$mode" <<'PYX'
import sys, struct, xxhash
path, entoff, datlba, mode = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
with open(path, 'r+b') as f:
    if mode == 'content':
        # 内容块的完整性**只**由它自己的块尾 XXH3-32 保护（LAYOUT.md §4.2），
        # 所以这里**故意不重算**块尾校验和 —— 重算就等于替被测实现"修好"了损坏。
        base = datlba * 512
        f.seek(base); d = bytearray(f.read(4096))
        d[100] ^= 0xFF
        f.seek(base); f.write(bytes(d))
    else:
        f.seek(entoff); d = bytearray(f.read(4096))
        if mode == 'entrysum':
            d[0x44:0x48] = b'\xde\xad\xbe\xef'
        else:
            d[0x120] ^= 0xFF
        t = bytearray(d); t[4092:4096] = b'\x00' * 4
        d[4092:4096] = struct.pack('<I', xxhash.xxh3_64_intdigest(bytes(t)) & 0xFFFFFFFF)
        f.seek(entoff); f.write(bytes(d))
PYX
            then
                bad "${label}：无法构造变异"
                return
            fi
            OUT=$("$AEFSTOOL" fsck "$WORK/m.img" 2>&1)
            RC=$?
            if [ "$RC" = "0" ] || printf '%s' "$OUT" | grep -q '结论：通过'; then
                bad "${label}：fsck 未检出（rc=${RC}）"
                return
            fi
            # 诊断层级必须对：条目级损坏计入"日志条目异常"；
            # 内容块损坏计入"块校验失败"（它不是日志条目，不能混为一谈）。
            if [ "$mode" = "content" ]; then
                LAYER_OK=$(printf '%s' "$OUT" | grep -c '块校验失败 [1-9]')
                LAYER_NAME="块校验失败"
            else
                LAYER_OK=$(printf '%s' "$OUT" | grep -c '日志条目异常 [1-9]')
                LAYER_NAME="日志条目异常"
            fi
            if [ "$LAYER_OK" = "0" ]; then
                bad "${label}：检出但未计入 ${LAYER_NAME}（诊断层级不对）"
                return
            fi
            # 读取路径也必须硬失败，绝不静默返回内容
            CATPATH=">:SYS-CORE-big.bin"
            [ "$mode" != "content" ] && CATPATH=">:SYS-CORE-small.txt"
            if "$AEFSTOOL" cat "$WORK/m.img" "$CATPATH" >/dev/null 2>&1; then
                bad "${label}：读取路径未报错（静默当成功）"
                return
            fi
            ok "${label}：fsck rc=${RC} 且诊断层级正确；读取路径硬失败"
        }

        if [ -n "$LOGLBA" ] && [ "$LOGLBA" != "-1" ] && [ "$DATLBA" != "-1" ]; then
            mutate_case "只改坏条目的 entry/checksum（块校验重算正确）" entrysum
            mutate_case "只改坏条目的载荷一个字节（块校验重算正确）" payload
            mutate_case "只改坏实体引用的内容块一个字节" content
        else
            bad "无法定位日志条目块或内容块"
        fi
    else
        bad "无法构造日志条目校验测试镜像"
    fi
else
    echo "  [SKIP] 未安装官方 xxhash 模块，无法在不破坏块校验的前提下构造条目级变异"
fi

# ---------------------------------------------------------------------------
echo
echo "E. 幂等、安全与路径语法"
# ---------------------------------------------------------------------------
expect_fail "已废弃写法 >:SYS->:CORE 必须报错" \
    "$AEFSTOOL" ls "$IMG" '>:SYS->:CORE'
expect_fail "名字含下划线必须报错" \
    "$AEFSTOOL" mkdir "$IMG" '>:SYS-bad_name'
expect_fail "路径不以 >| 或 > 开头必须报错" \
    "$AEFSTOOL" ls "$IMG" '/SYS-CORE'
expect_fail "不存在的卷必须报错" \
    "$AEFSTOOL" ls "$IMG" '>:NOSUCHVOL'
expect_fail "不存在的实体必须报错" \
    "$AEFSTOOL" cat "$IMG" '>:SYS-CORE-nope.bin'
expect_fail "未知命令必须报错" "$AEFSTOOL" frobnicate
expect_ok   "每条命令都有 --help" sh -c '
    set -e
    for c in format mkpool mkvol ls cp rm mkdir cat info dump fsck bake; do
        "$0" "$c" --help >/dev/null
    done' "$AEFSTOOL"

# ---------------------------------------------------------------------------
echo
echo "F. 机器可读输出（info / dump / fsck 的 JSON 必须可被独立解析器解析）"
# ---------------------------------------------------------------------------
if command -v python3 >/dev/null 2>&1; then
    expect_ok "info --json 可解析" sh -c \
        '"$0" info "$1" --json 2>/dev/null | python3 -c "import json,sys; json.load(sys.stdin)"' \
        "$AEFSTOOL" "$IMG"
    expect_ok "dump --json 可解析且含必要字段" sh -c \
        '"$0" dump "$1" --json 2>/dev/null | python3 -c "
import json,sys
d=json.load(sys.stdin)
assert \"GPT\" in d and \"ADL\" in d and \"分区表\" in d and \"池\" in d
assert \"逻辑终点M\" in d[\"GPT\"]
assert d[\"ADL\"][\"partition/entry/size\"]==1120
p=d[\"池\"][0]
assert \"Anchor\" in p and len(p[\"Anchor\"])==2
assert all(a[\"XXH3-32\"]==\"通过\" for a in p[\"Anchor\"])
assert \"Checkpoint\" in p and p[\"Checkpoint\"][\"XXH3-32\"]==\"通过\"
for e in p[\"实体\"]:
    assert \"AethelID\" in e and \"字节数\" in e and \"数据块LBA列表\" in e
"' "$AEFSTOOL" "$IMG"
    expect_ok "fsck --json 可解析且结论为通过" sh -c \
        '"$0" fsck "$1" --json 2>/dev/null | python3 -c "
import json,sys
d=json.load(sys.stdin)
assert d[\"结论\"]==\"通过\", d[\"结论\"]
assert d[\"不一致条数\"]==0
"' "$AEFSTOOL" "$IMG"
    # dump 写文件形态
    expect_ok "dump --json --json-output=<file> 写文件" \
        "$AEFSTOOL" dump "$IMG" --json --json-output="$WORK/dump.json"
    if [ -s "$WORK/dump.json" ]; then
        ok "dump 输出文件非空"
    else
        bad "dump 输出文件为空"
    fi
else
    echo "  [SKIP] 未找到 python3，跳过 JSON 解析检查"
fi

# ---------------------------------------------------------------------------
echo
echo "G. bake 清单驱动批量注入"
# ---------------------------------------------------------------------------
BIMG="$WORK/bake.img"
MAN="$WORK/manifest.txt"
cat > "$MAN" <<EOF
# aefstool bake 清单
hub    >:SYS-CORE
entity >:SYS-CORE-BOOTAE.reg          $H1
entity >:SYS-CORE-Entry.aki           $H2
hub    >:SYS-CORE-logs
entity >:SYS-CORE-logs-audit.journal  $H1
EOF
expect_ok "format 干净镜像用于 bake" \
    "$AEFSTOOL" format "$BIMG" --size-mb "$TEST_MB" --esp-mb "$TEST_ESP_MB" \
        --label main/pool --seed 11
expect_ok "mkvol 供 bake 使用" \
    "$AEFSTOOL" mkvol "$BIMG" --pool main/pool --label SYS --seed 12
expect_ok "bake 按清单注入 5 步" "$AEFSTOOL" bake "$BIMG" "$MAN"
expect_ok "bake 后 fsck 通过" "$AEFSTOOL" fsck "$BIMG"
expect_ok "bake 结果可取出并核对" \
    "$AEFSTOOL" cp "$BIMG" '>:SYS-CORE-logs-audit.journal' "$WORK/bake.out" --to-host
if cmp -s "$H1" "$WORK/bake.out"; then
    ok "bake 注入的实体往返字节逐位相同"
else
    bad "bake 注入的实体往返字节不同"
fi
expect_fail "bake 遇到未知动作必须非零退出" sh -c \
    'printf "frobnicate >:SYS-X\n" > "$1"; "$0" bake "$2" "$1"' \
    "$AEFSTOOL" "$WORK/bad-manifest.txt" "$BIMG"

# ---------------------------------------------------------------------------
echo
echo "================================================================"
printf '通过 %d 项，失败 %d 项\n' "$PASS" "$FAIL"
if [ "$FAIL" -ne 0 ]; then
    printf '失败项：%b\n' "$FAILED_NAMES"
    echo "================================================================"
    exit "$FAIL"
fi
echo "全部通过"
echo "================================================================"
exit 0
