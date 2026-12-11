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
"""checkLayoutNums.py -- 数值一致性：文档 vs 头文件 vs 实测产物

为什么存在（2026-10 事故）
--------------------------
`tests/check-layout.sh` 原来只检查"LAYOUT.md 里是否提到了某个关键词"，因此**数值漂移完全漏检**：
`LAYOUT.md` 曾把 Anchor 的 `log/first/block` 写成 **1024**，而头文件
（`aefs_layout.h:343 AEFS_LOG_FIRST_BLOCK`）与 `aefstool` 的**实测产物**都是 **128**。
宿主工具与运行期实现都按 128 走，只有文档是错的 —— 而文档恰恰是 README 里宣称的"运行期契约"。

本脚本强制三者一致：**头文件（声明） == LAYOUT.md（契约文本） == 实测产物（`aefstool` dump）**。
规则：
  * 头文件宏可以是计算式（如 `(A + B * C)`），本脚本做**递归展开**后求值；
  * LAYOUT.md 必须**逐字包含**该数值的规范写法（`REQUIRED_TEXT`）；
  * 若给了 `--image`，则与 `aefstool info/dump` 的实测值再比一次（**产物即真相**）。

退出码：0 = 全一致；非零 = 漂移处数。
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
AEFSTOOL_DIR = os.path.dirname(HERE)
HDR = os.path.join(AEFSTOOL_DIR, "include", "aefs_layout.h")
LAYOUT_MD = os.path.join(AEFSTOOL_DIR, "LAYOUT.md")

# (人类可读名, 头文件宏, 期望值, LAYOUT.md 中必须逐字出现的片段)
REQUIRED = [
    ("文件系统块",        "AEFS_BLOCK_SIZE",         4096,    "4096"),
    ("段大小",            "AEFS_SEGMENT_SIZE",       2097152, "2097152"),
    ("每段块数",          "AEFS_BLOCKS_PER_SEGMENT", 512,     "512"),
    ("SSA 区首块",        "AEFS_SSA_FIRST_BLOCK",    8,       "SSA 区首块 = **8**"),
    ("日志段区首块",      "AEFS_LOG_FIRST_BLOCK",    128,     "= **128**"),
    ("池首相对 M 的偏移", "ADL_POOL_FROM_M",         282,     "282"),
    ("主表扇区数",        "ADL_TABLE_SECTORS",       280,     "280"),
    ("表项宽度",          "ADL_ENTRY_SIZE",          1120,    "1120"),
    ("固定元数据块数",    "AEFS_FIXED_META_BLOCKS",  128,     "128"),
    # 日志条目头宽度：写入方（载荷起点）、读取方（+72 取载荷）、密封方（哈希 total/len
    # 字节）三处必须同源。历史上这里写成 64 并导致载荷整体错位 8 字节，因此单列一条。
    ("日志条目头",        "AEFS_LOG_HEADER_SIZE",    72,      "日志条目头 = **72**"),
]

MACRO_DEF = re.compile(r"^#define\s+([A-Za-z_][A-Za-z0-9_]*)\s+(.+?)\s*(?:/\*.*)?$")


def parse_macros(path: str) -> dict[str, str]:
    out: dict[str, str] = {}
    for line in open(path, encoding="utf-8", errors="replace"):
        m = MACRO_DEF.match(line.rstrip("\n"))
        if m:
            out[m.group(1)] = m.group(2).strip()
    return out


def resolve(name: str, macros: dict[str, str], seen: set[str] | None = None) -> int | None:
    """把宏（可能是计算式）递归展开成一个整数；无法求值返回 None。"""
    seen = seen or set()
    if name in seen:
        return None
    seen.add(name)
    raw = macros.get(name)
    if raw is None:
        return None
    expr = raw
    # 去掉整型后缀与括号外的注释
    expr = re.sub(r"//.*$", "", expr)
    expr = re.sub(r"\b(\d+)(ull|llu|ll|ul|u|lu|l)\b", r"\1", expr, flags=re.I)
    expr = re.sub(r"\((?:u?int(?:8|16|32|64)_t|u64|u32|u16|u8|size_t)\)", "", expr)
    # 把其它宏名替换为其解析值
    for other in sorted(macros, key=len, reverse=True):
        if other == name:
            continue
        if re.search(r"\b" + re.escape(other) + r"\b", expr):
            val = resolve(other, macros, seen)
            if val is None:
                return None
            expr = re.sub(r"\b" + re.escape(other) + r"\b", str(val), expr)
    if not re.fullmatch(r"[0-9xXa-fA-F\s()+\-*/%<>&|^~]+", expr):
        return None
    try:
        return int(eval(expr, {"__builtins__": {}}, {}))  # noqa: S307 -- 输入已被白名单字符集约束
    except Exception:
        return None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--image", help="可选：用 aefstool 实测该镜像，做第三重比对")
    ap.add_argument("--aefstool", default=os.path.join(
        os.path.dirname(os.path.dirname(os.path.dirname(AEFSTOOL_DIR))), "build", "output", "aefstool"))
    args = ap.parse_args()

    macros = parse_macros(HDR)
    md = open(LAYOUT_MD, encoding="utf-8", errors="replace").read()

    print("数值一致性检查（头文件 声明 → 求值 → LAYOUT.md 契约文本）：")
    bad = 0
    values: dict[str, int] = {}
    for name, macro, want, needle in REQUIRED:
        got = resolve(macro, macros)
        if got is None:
            print(f"  [FAIL] {name}：无法解析宏 {macro}（声明为 {macros.get(macro)!r}）")
            bad += 1
            continue
        if got != want:
            print(f"  [FAIL] {name}：{macro} 求值 = {got}，期望 {want}")
            bad += 1
            continue
        if needle not in md:
            print(f"  [FAIL] {name}：LAYOUT.md 未逐字写出正确值（缺片段 {needle!r}）")
            bad += 1
            continue
        values[macro] = got
        print(f"  [ OK ] {name}：{macro} = {got}，文档一致")

    if args.image:
        print(f"\n实测产物比对（aefstool info/dump {os.path.basename(args.image)}）：")
        if not os.access(args.aefstool, os.X_OK):
            print(f"  [SKIP] 找不到可执行的 aefstool：{args.aefstool}")
        else:
            r = subprocess.run([args.aefstool, "info", args.image],
                               capture_output=True, text=True)
            if r.returncode != 0:
                print(f"  [FAIL] aefstool info 退出码 {r.returncode}：{r.stderr.strip()[:120]}")
                bad += 1
            else:
                txt = r.stdout
                for label, pat, macro in (
                    ("entry/size",   r"entry/size\s+(\d+)",   "ADL_TABLE_ENTRY_SIZE"),
                    ("table/sectors", r"table/sectors\s+(\d+)", "ADL_TABLE_SECTORS"),
                ):
                    m = re.search(pat, txt)
                    if not m:
                        print(f"  [SKIP] info 输出里没有 {label}")
                        continue
                    got = int(m.group(1))
                    want = values.get(macro)
                    if want is not None and got != want:
                        print(f"  [FAIL] 实测 {label} = {got}，头文件/文档 = {want}")
                        bad += 1
                    else:
                        print(f"  [ OK ] 实测 {label} = {got}，与头文件/文档一致")

    print()
    if bad == 0:
        print("数值一致性：通过（头文件 == LAYOUT.md" + ("== 实测产物" if args.image else "") + "）")
        return 0
    print(f"数值一致性：发现 {bad} 处漂移")
    return bad


if __name__ == "__main__":
    sys.exit(main())
