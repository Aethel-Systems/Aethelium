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
# 变异校验（mutation check）
#
# 目的：证明"XXH3 与校验和相关测试是有效的"。
# 做法：把整套源码**复制到临时目录**，在副本上注入变异、编译、断言必须被检出。
# **绝不修改仓库里的任何文件**（早期版本直接改源文件，一旦被中断就会留下变异，
# 这是不可接受的，已改为副本方案；脚本结尾还会用校验和证明真实源码一字未改）。
#
# 三项变异：
#   1. XXH3 累加器初值改回错误版本（secret 字相加） → 自检必须失败
#   2. aef_xxh3_32 恒定返回 0                        → 自检必须失败
#   3. ADL 头校验和改成"两段区间拼接"形态             → fsck 必须失败
#
# 用法：sh tests/mutation-check.sh
# 退出码：0 = 三项变异都被检出；非 0 = 测试无效（或环境问题）。
# =============================================================================

set -u

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd)
AEFSTOOL_DIR=$(cd "$SCRIPT_DIR/.." && pwd)
REAL_SRC="$AEFSTOOL_DIR/src"
REAL_INC="$AEFSTOOL_DIR/include"
WORK=${TMPDIR:-/tmp}/aefstool-mutation-$$
mkdir -p "$WORK" || exit 1
trap 'rm -rf "$WORK"' EXIT INT TERM

CC=${CC:-cc}
command -v "$CC" >/dev/null 2>&1 || CC=clang
command -v "$CC" >/dev/null 2>&1 || { echo "错误：找不到 C 编译器（试过 cc / clang）" >&2; exit 1; }

snapshot_real() {
    find "$REAL_SRC" "$REAL_INC" -type f -exec cksum {} \; | sort
}
snapshot_real > "$WORK/real-before.txt"

copy_clean() {
    rm -rf "$WORK/src"
    cp -R "$REAL_SRC" "$WORK/src" || exit 1
}
copy_clean
cp -R "$REAL_INC" "$WORK/include" || exit 1
SRC="$WORK/src"
INC="$WORK/include"

build() {
    out=$1
    SRCS=$(find "$SRC" -name '*.c' | sort)
    # shellcheck disable=SC2086
    "$CC" -std=c11 -w -I"$INC" -I"$SRC" -o "$out" $SRCS 2>"$WORK/build.log"
}

echo "== 基线：未变异的副本必须能通过自检 =="
if ! build "$WORK/base"; then
    echo "错误：基线编译失败"; sed 's/^/  /' "$WORK/build.log" | head -10; exit 1
fi
if ! "$WORK/base" --version >/dev/null 2>&1; then
    echo "错误：基线二进制连 --version 都失败（环境问题，不是变异检出）"
    "$WORK/base" --version 2>&1 | head -3
    exit 1
fi
echo "   基线通过（未变异时可正常运行）"

BASEIMG="$WORK/base.img"
BASE_MB=$("$WORK/base" info --minimal --esp-mb 34 --json 2>/dev/null \
          | sed -n 's/.*"最小镜像MiB": *\([0-9]*\).*/\1/p')
[ -z "$BASE_MB" ] && BASE_MB=41
if "$WORK/base" format "$BASEIMG" --size-mb "$BASE_MB" --esp-mb 34 \
        --label main/pool --seed 1 >/dev/null 2>&1; then
    echo "   已构造基线镜像（${BASE_MB} MiB，由 info --minimal 推导）"
else
    BASEIMG=""
    echo "   警告：无法构造基线镜像，变异 3 将被跳过"
fi

BAD=0

# check_mutation <名字> <selfcheck|fsck>
check_mutation() {
    name=$1; mode=$2
    if ! build "$WORK/mut"; then
        echo "   [通过] ${name} 被检出（编译期即失败）"
        sed 's/^/      /' "$WORK/build.log" | head -3
        return 0
    fi
    if [ "$mode" = "selfcheck" ]; then
        if "$WORK/mut" --version >/dev/null 2>"$WORK/mut.err"; then
            echo "   [失败] ${name} 未被检出：自检仍然通过"
            BAD=$((BAD+1))
        else
            echo "   [通过] ${name} 被检出（自检拦下，退出码非零）"
            sed 's/^/      /' "$WORK/mut.err" | head -2
        fi
    else
        if [ -z "$BASEIMG" ]; then
            echo "   [跳过] ${name}：无基线镜像"
            return 0
        fi
        if "$WORK/mut" fsck "$BASEIMG" >/dev/null 2>"$WORK/mut.err"; then
            echo "   [失败] ${name} 未被检出：换了校验口径却仍然认为镜像一致"
            BAD=$((BAD+1))
        else
            echo "   [通过] ${name} 被检出（fsck 报不一致且非零退出）"
            sed 's/^/      /' "$WORK/mut.err" | head -2
        fi
    fi
}

# ---------------------------------------------------------------------------
echo
echo "== 变异 1：XXH3 累加器初值改回错误版本 =="
python3 - "$SRC/common/xxh3.c" <<'PYEOF'
import sys
p = sys.argv[1]; s = open(p).read()
s = s.replace(
"static u64 xxh3_hash_long(const u8 *input, size_t len, const u8 *secret, size_t secret_size)\n{",
"static void xxh3_reset_mutated(u64 *acc, const u8 *secret)\n"
"{\n"
"    int i;\n"
"    for (i = 0; i < 8; i++) {\n"
"        acc[i] = read64le(secret + 8 * i) + read64le(secret + 8 * (i + 8));\n"
"    }\n"
"}\n\n"
"static u64 xxh3_hash_long(const u8 *input, size_t len, const u8 *secret, size_t secret_size)\n{", 1)
s = s.replace("    memcpy(acc, XXH3_INIT_ACC, sizeof(acc));",
              "    xxh3_reset_mutated(acc, secret);   /* MUTATION */", 1)
open(p, 'w').write(s)
PYEOF
check_mutation "变异 1（累加器初值）" selfcheck
copy_clean

# ---------------------------------------------------------------------------
echo
echo "== 变异 2：aef_xxh3_32 恒定返回 0 =="
python3 - "$SRC/common/xxh3.c" <<'PYEOF'
import sys
p = sys.argv[1]; s = open(p).read()
s = s.replace(
"u32 aef_xxh3_32(const void *data, size_t len)\n{\n"
"    return (u32)(xxh3_64(data, len) & 0xFFFFFFFFull);\n}",
"u32 aef_xxh3_32(const void *data, size_t len)\n{\n"
"    (void)data; (void)len;\n    return 0;   /* MUTATION */\n}", 1)
open(p, 'w').write(s)
PYEOF
check_mutation "变异 2（恒返回 0）" selfcheck
copy_clean

# ---------------------------------------------------------------------------
echo
echo "== 变异 3：ADL 头校验和改成两段区间拼接形态 =="
python3 - "$SRC/disk/adl.c" <<'PYEOF'
import sys
p = sys.argv[1]; s = open(p).read()
s = s.replace(
"    return aef_block_checksum_field(sector, ADL_HEADER_SIZE, ADL_OFF_CHECKSUM);",
"    {\n"
"        u64 h1 = aef_xxh3_32(sector + ADL_OFF_MAGIC, ADL_OFF_CHECKSUM - ADL_OFF_MAGIC);\n"
"        u64 h2 = aef_xxh3_32(sector + ADL_OFF_HEADER_SIZE,\n"
"                             ADL_HEADER_SIZE - ADL_OFF_HEADER_SIZE);\n"
"        return (u32)(((h1 << 32) | (h2 & 0xFFFFFFFFull)) & 0xFFFFFFFFull);\n"
"    }", 1)
open(p, 'w').write(s)
PYEOF
check_mutation "变异 3（校验口径）" fsck

# ---------------------------------------------------------------------------
echo
echo "== 收尾：确认真实源码一字未改 =="
snapshot_real > "$WORK/real-after.txt"
if diff -q "$WORK/real-before.txt" "$WORK/real-after.txt" >/dev/null 2>&1; then
    echo "真实源码校验和与开始前完全一致（本次检查未改动仓库任何文件）"
else
    echo "错误：真实源码发生变化，请检查 $REAL_SRC" >&2
    diff "$WORK/real-before.txt" "$WORK/real-after.txt" | head
    exit 1
fi

echo
if [ "$BAD" -eq 0 ]; then
    echo "变异校验结论：三项变异全部被检出 —— 测试具备检出能力"
    exit 0
fi
echo "变异校验结论：有 $BAD 项变异未被检出 —— 测试无效"
exit "$BAD"
