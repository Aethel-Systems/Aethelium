/*
 * Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
/* ===========================================================================
 * regf_layout.h -- AethelOS 二进制 Hive（`regf`）的位级布局（冻结 v1）
 * ===========================================================================
 *
 * 权威顺序（MAINLINE 规则 0）：
 *   docs/design/AethelOS 注册表配置体系与用户态控制.md（设计，最高）
 *     > docs/AEFS-LAYOUT.md（字节契约；§4.3 = 本文件的直接来源）
 *     > docs/MAINLINE.md（裁定 D-59 / D-66 / D-67）
 *     > 本文件（把 §4.3 的"最小冻结"逐字段展开成可逐字节执行的表）
 *
 * §4.3 只给了字段清单与宽度，没有给若干必要的结构（子键表/值表的形状、cell 偏移
 * 基准、hbin 是否有头、空闲 cell 如何覆盖页尾）。**本文件不发明机制**：凡契约与
 * 裁定能直接读出的，逐字照办；凡读不出的，取**最保守解释**并在下面以
 * `REG-LAYOUT/GAP-n` 显式登记（同时写入 docs/handover/REGISTRY-IMPL.md 的
 * "待所有者裁定"）。**任何一方都不得在没有登记的情况下改动这里的偏移。**
 *
 * 与运行期实现的同源保证：
 *   AethelOS/Complete/src/DMKkernel/reg/Registry.ae 的第一章常量与本文件一一对应；
 *   script/checkRegistry.py 另有一份**独立的 Python 解析器**（不复用本文件），
 *   三方（宿主工具 / 运行期 Aethelium / 外部核验器）互为对照。
 *
 * 术语纪律（MAINLINE §8.6 / D-9..D-13）：本文件中不出现 inode / mount /
 * filesystem / partition / fd / driver / process / thread / task / heap 等禁用词。
 * ===========================================================================
 */

#ifndef REGTOOL_REGF_LAYOUT_H
#define REGTOOL_REGF_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

/* ---------------------------------------------------------------------------
 * 1. 文件头（hbin 0 = 前 4096 字节）
 *    契约 §4.3 逐字段：
 *      0x00  4  magic = "regf"
 *      0x04  4  version = 1
 *      0x08  4  type/codes/present 位图
 *      0x0C  4  header/checksum
 *      0x10  8  root/cell/offset
 *      0x18  8  hive/size
 *      0x20  3808 reserved = 0
 * ------------------------------------------------------------------------- */
#define REGF_MAGIC_BYTES  "regf"
#define REGF_MAGIC_LE     0x66676572u   /* 盘上字节 72 65 67 66 = 'r','e','g','f' */
#define REGF_VERSION      1u

#define REGF_PAGE         4096u         /* 一个 hbin = 4096 字节（契约 §4.3） */
#define REGF_HDR_BYTES    4096u         /* 文件头 = 一个 hbin（契约 §4.3） */
#define REGF_HDR_SIZE     REGF_HDR_BYTES

#define REGF_OFF_MAGIC        0x00u     /* [4] */
#define REGF_OFF_VERSION      0x04u     /* u32 */
#define REGF_OFF_TYPE_CODES   0x08u     /* u32 位图：bit k = 类型码 k 出现 */
#define REGF_OFF_CHECKSUM     0x0Cu     /* u32  header/checksum */
#define REGF_OFF_ROOT_CELL    0x10u     /* u64  根 cell 的偏移 */
#define REGF_OFF_HIVE_SIZE    0x18u     /* u64  hive/size（字节） */
/* REG-LAYOUT/GAP-10（**契约 §4.3 的算术自相矛盾，已登记**）：
 * 契约写「0x20 3808 reserved = 0」，但 0x20 + 3808 = 0xF00 != 0x1000 —— 于是
 * [0xF00,0x1000) 这 256 字节在契约里**无归属**，而 cell 区按"其后每 4096 字节为
 * 一个 hbin"必须从 0x1000 开始。最保守解释（本实现冻结）：把 [0x20,0x1000) 全部
 * 视为"必须为 0"的保留区（4064 字节），即**保留契约给出的全部偏移与头块大小**，
 * 只把那个笔误的宽度按块尾推算。写入方一律置 0；读取方发现非 0 即显式失败。
 * 待所有者裁定：把 §4.3 的 3808 更正为 4064，或说明那 256 字节的用途。 */
#define REGF_OFF_RESERVED     0x20u     /* 保留区起点 */
#define REGF_RESERVED_BYTES_LITERAL 3808u   /* 契约原文的宽度（算术上到不了块尾） */
#define REGF_RESERVED_BYTES   4064u     /* = REGF_HDR_BYTES - REGF_OFF_RESERVED */
#define REGF_RESERVED_TAIL    (REGF_OFF_RESERVED + REGF_RESERVED_BYTES)  /* = 0x1000 */

/* 校验口径（D-66，逐字节可执行）：把 0x0C..0x10 这 4 字节置 0，再对**整块 4096 字节**
 * 做 XXH3-64 取低 32 位。
 *
 * REG-LAYOUT/GAP-1：契约 §4.3 原文用的是"区间拼接"写法
 *   [0x00,0x0C) ∪ [0x10,0x1000)；D-66 已明确废止该写法（"校验/布局条款不得使用
 *   '跳过'这类相对词"），并要求**字段置 0 → 整段哈希**。本实现取 D-66。
 *   两者只在"校验字段本身为 0"时相同，因此本工具写盘时它们必然不同 —— 这一点由
 *   tests/run_tests.sh 的 xxh3 维度显式区分（绝不把两种口径混为一谈）。
 *
 * REG-LAYOUT/GAP-2（**重要，待所有者裁定**）：契约 §4.3 只定义了这**一个**校验和，
 *   它只覆盖文件头的 4096 字节，**不覆盖其后的 hbin 页**。因此单元格内部字段（cell
 *   size / 类型码 / 数据宽度）的损坏**不能靠校验和发现**，只能靠运行期读取器的
 *   **结构不变式**（见下面第 3 节：单元格必须精确铺满、引用必须落在已用单元格上、
 *   类型码与宽度必须合法、位图必须与实测一致）。是否需要"每 hbin 校验和"或
 *   "整 hive 哈希"，登记待裁定（REGISTRY-IMPL.md §待所有者裁定）。 */

/* ---------------------------------------------------------------------------
 * 2. 类型码全集（设计 §5.1，冻结；不得增删）
 * ------------------------------------------------------------------------- */
#define REG_TYPE_TEXT      0x0001u   /* REG_TEXT     变长 UTF-8（无 NUL） */
#define REG_TYPE_INT32     0x0004u   /* REG_INT32    严格 4 字节，小端 */
#define REG_TYPE_INT64     0x0008u   /* REG_INT64    严格 8 字节，小端 */
#define REG_TYPE_BYTES     0x0003u   /* REG_BYTES    变长原始字节 */
#define REG_TYPE_AETHELID  0x0010u   /* REG_AETHELID 严格 32 字节 */
#define REG_TYPE_SLICE     0x0011u   /* REG_SLICE    严格 8 字节 */

#define REG_TYPE_CODES_BITS 32u      /* 位图宽度 = 32 位（bit k = 类型码 k） */
#define REG_TYPE_MAX        0x0011u

/* 定宽类型码的强制宽度（0 = 变长） */
#define REG_TYPE_INT32_BYTES     4u
#define REG_TYPE_INT64_BYTES     8u
#define REG_TYPE_AETHELID_BYTES  32u
#define REG_TYPE_SLICE_BYTES     8u

/* 位图里允许出现的位（把已定义类型码折算成掩码） */
#define REG_TYPE_MASK_ALL \
    ((1u << REG_TYPE_TEXT) | (1u << REG_TYPE_INT32) | (1u << REG_TYPE_INT64) | \
     (1u << REG_TYPE_BYTES) | (1u << REG_TYPE_AETHELID) | (1u << REG_TYPE_SLICE))

/* ---------------------------------------------------------------------------
 * 3. 单元格（cell）
 *
 * 契约 §4.3：「其后每 4096 字节为一个 hbin；cell 布局：4 字节 size（bit31=1 表示
 * 空闲）+ 载荷」。
 *
 * REG-LAYOUT/GAP-3：`size` 是否**含**那 4 字节自身、粒度与对齐、以及 hbin 是否有头，
 *   契约未写。最保守解释（本文件冻结）：
 *     * size = 该 cell 的**总字节数，含 4 字节 size 自身**；
 *     * size 必须是 8 的倍数且 >= 8（8 = 空载荷的最小 cell）；
 *     * bit31 = 1 → 空闲（其 size 仍有效，用于跳过）；
 *     * hbin **没有头**（4096 字节全部是 cell 空间；不发明 §4.3 没有的头字段）；
 *     * cell 起址 8 字节对齐（4096 的页首天然满足）；
 *     * **cell 不跨页**（"4KB 页面为基本单位"是设计 §五的原文；跨页需要大数据机制，
 *       设计未定义 → 本轮对超页载荷**显式失败**，登记待裁定 GAP-7）；
 *     * [0x1000, hive/size) 必须被 cell **精确铺满**：从 0x1000 起按 size 步进，
 *       恰好落在 hive/size 上，途中每一步都合法。页尾不足一个 cell 的余量用**一个
 *       空闲 cell** 覆盖（这是 bit31=1 唯一的用法）。
 *   设计 §五 提到"双向链表管理单元格"，但 §4.3 的最小冻结里**没有** prev/next 字段；
 *   本实现按任务书"以 §4.3 的最小冻结为准"，不发明链表指针（GAP-5）。
 * ------------------------------------------------------------------------- */
#define REGF_CELL_SIZE_BYTES  4u
#define REGF_CELL_FREE_BIT    0x80000000u
#define REGF_CELL_SIZE_MASK   0x7FFFFFFFu
#define REGF_CELL_MIN_BYTES   8u
#define REGF_CELL_ALIGN       8u
#define REGF_CELL_FIRST       REGF_RESERVED_TAIL   /* 0x1000：第一个 cell 的偏移 */

/* 键 cell 载荷（契约 §4.3：flags(2) + name/len(2) + name + 子键表偏移(8) + 值表偏移(8)）
 * 载荷内偏移：
 *   +0            u16 flags
 *   +2            u16 name/len（字节数，不含 NUL）
 *   +4            name[name/len]（UTF-8）
 *   +4+name/len   u64 子键表 cell 偏移
 *   +12+name/len  u64 值表 cell 偏移
 * cell 总字节 = align8(4 + 4 + name/len + 16) */
#define REGF_KEY_OFF_FLAGS      0u
#define REGF_KEY_OFF_NAME_LEN   2u
#define REGF_KEY_OFF_NAME       4u
#define REGF_KEY_FIXED_AFTER_NAME 16u   /* 两个 u64 */
#define REGF_KEY_FIXED_BYTES    (REGF_CELL_SIZE_BYTES + REGF_KEY_OFF_NAME + REGF_KEY_FIXED_AFTER_NAME)
#define REGF_KEY_FLAG_ROOT      0x0001u /* bit0 = 主权根键（GAP-4 登记） */

/* 子键表 cell 载荷 / 值表 cell 载荷（同形）：
 *   +0 u32 count
 *   +4 u32 reserved = 0
 *   +8 u64 cell 偏移 × count
 * cell 总字节 = align8(4 + 8 + 8*count) */
#define REGF_LIST_OFF_COUNT     0u
#define REGF_LIST_OFF_RESERVED  4u
#define REGF_LIST_OFF_ENTRIES   8u
#define REGF_LIST_ENTRY_BYTES   8u
#define REGF_LIST_HEADER_BYTES  (4u + 4u)
/* 一个 4096 字节页最多容纳的表项数：align8(4 + 8 + 8n) <= 4096 */
#define REGF_LIST_MAX_ENTRIES   128u

/* 值 cell 载荷（契约 §4.3：type(4) + size(4) + name/len(2) + name + data）
 *   +0  u32 type
 *   +4  u32 size（= data 的字节数）
 *   +8  u16 name/len
 *   +10 name[name/len]
 *   +10+name/len  data[size]
 * cell 总字节 = align8(4 + 10 + name/len + size) */
#define REGF_VAL_OFF_TYPE       0u
#define REGF_VAL_OFF_SIZE       4u
#define REGF_VAL_OFF_NAME_LEN   8u
#define REGF_VAL_OFF_NAME       10u
#define REGF_VAL_FIXED_BYTES    (REGF_CELL_SIZE_BYTES + REGF_VAL_OFF_NAME)  /* 14 */
#define REGF_VAL_SIZE_IS_DATA   1u      /* size 字段 = data 字节数（GAP-6 登记） */

/* 名字上限（与 VFS/NAME/MAX 一致：64 字节） */
#define REGF_NAME_MAX_BYTES     64u

/* 路径上限（注册表路径，与 VFS/PATH/MAX 一致） */
#define REGF_PATH_MAX_BYTES     512u
/* 路径层级上限。REG-LAYOUT/GAP-8：设计给了 `-` 递进但没给深度上限；
 * 注册表路径按设计是扁平的（示例最多 3 层）。本实现冻结 16 层并显式拒绝更深者
 * （拒绝比截断安全：绝不静默丢弃层级）。 */
#define REGF_PATH_LEVEL_MAX     16u

/* 一个 cell 能承载的最大载荷（不跨页的最保守上界）：整页减去 cell size 字段与
 * 值 cell 的固定头，再向下取 8 的倍数。 */
#define REGF_MAX_VALUE_BYTES    (REGF_PAGE - REGF_VAL_FIXED_BYTES - REGF_NAME_MAX_BYTES)

/* ---------------------------------------------------------------------------
 * 4. 五大主权根键（设计第二章：严格 5 个英文字符，小写不参与）
 * ------------------------------------------------------------------------- */
#define REG_ROOT_COUNT 5u
extern const char *const REG_ROOT_NAMES[REG_ROOT_COUNT];   /* AESYS/AEUSR/AEAPP/AEHDW/AENEX */

/* ---------------------------------------------------------------------------
 * 5. 规范路径（设计第三章 §3.1；MAINLINE D-59）
 *    形态：<根键> [ '>' <键名> ( '-' <键名> )* [ ':' <值名> ] ]
 *    （裸根键 `<根键>` 合法：它指根键自身，也是 `[AESYS]` 这种锚点的形态）
 *    * `>` 从五大主权根键切入；`-` 键与子键递进；`:` 定位值；
 *    * 键名/值名：1..64 字节，可打印 ASCII（0x21..0x7E），且**不得**含
 *      `>` `-` `:` `/` `\` 与下划线；不得以空名出现；
 *    * 与文件系统路径（`>:SYS-CORE-...`）是**两套语法**，不得混用（GAP-8）。
 * ------------------------------------------------------------------------- */
#define REG_SEP_ROOT      0x3Eu   /* '>' */
#define REG_SEP_LEVEL     0x2Du   /* '-' */
#define REG_SEP_VALUE     0x3Au   /* ':' */

/* 返回码（regtool 与运行期一致的可读原因码，写入诊断行） */
#define REG_REASON_NONE          "none"
#define REG_REASON_RANGE         "range"
#define REG_REASON_MAGIC         "magic"
#define REG_REASON_VERSION       "version"
#define REG_REASON_HIVE_SIZE     "hive/size"
#define REG_REASON_CHECKSUM      "checksum"
#define REG_REASON_RESERVED      "reserved"
#define REG_REASON_ROOT_CELL     "root/cell"
#define REG_REASON_CELL_SIZE     "cell/size"
#define REG_REASON_CELL_ALIGN    "cell/align"
#define REG_REASON_CELL_FREE     "cell/free"
#define REG_REASON_CELL_OVERUN   "cell/overrun"
#define REG_REASON_CELL_SPAN     "cell/span"
#define REG_REASON_TILING        "tiling"
#define REG_REASON_CELL_REF      "cell/ref"
#define REG_REASON_ORPHAN        "orphan"
#define REG_REASON_LIST_COUNT    "list/count"
#define REG_REASON_NAME_LEN      "name/len"
#define REG_REASON_NAME_BYTES    "name/bytes"
#define REG_REASON_TYPE_CODE     "type/code"
#define REG_REASON_TYPE_SIZE     "type/size"
#define REG_REASON_BITMAP        "bitmap"
#define REG_REASON_TREE_DEEP     "tree/deep"
#define REG_REASON_TREE_LOOP     "tree/loop"
#define REG_REASON_PATH_FORM     "path/form"
#define REG_REASON_PATH_ROOT     "path/root"
#define REG_REASON_PATH_LEVEL    "path/level"
#define REG_REASON_PATH_VALUE    "path/value"
#define REG_REASON_PATH_BYTES    "path/bytes"
#define REG_REASON_NOT_FOUND     "not/found"
#define REG_REASON_CAPACITY      "capacity"
#define REG_REASON_READONLY      "readonly"
#define REG_REASON_HEADER        "header"
#define REG_REASON_LINE          "line"
#define REG_REASON_ANCHOR        "anchor"
#define REG_REASON_VALUE         "value"
#define REG_REASON_DUP           "dup"
#define REG_REASON_TYPE_UNDEF    "type/undef"
#define REG_REASON_SIZE_BIG      "size/too/big"
#define REG_REASON_TEXT_ESCAPE   "text/escape"
#define REG_REASON_TEXT_BYTES    "text/bytes"

#endif /* REGTOOL_REGF_LAYOUT_H */
