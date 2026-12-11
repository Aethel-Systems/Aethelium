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
/* regmodel.h -- regtool 的内存模型（键树 / 值）+ 规范路径语法
 *
 * 这一层与物理布局无关：`regtext.c` 从 `.reg` 文本建它，`regf.c` 把它与 `regf`
 * 字节互相转换。**两份表示共用同一棵树**，因此"文本 → 二进制 → 文本"的往返稳定
 * 由结构决定，而不是靠两处各写一遍。
 *
 * 规范路径（设计第三章 §3.1；契约 D-59；`include/regf_layout.h` §5）：
 *     <根键> '>' <键名> ( '-' <键名> )* [ ':' <值名> ]
 * 键名/值名：1..64 字节、可打印 ASCII（0x21..0x7E）、不含 `>` `-` `:` `/` `\` 与
 * 下划线。任何歧义写法一律**拒绝**（返回具体 reason），绝不静默接受。
 */

#ifndef REGTOOL_REGMODEL_H
#define REGTOOL_REGMODEL_H

#include "common/rgutil.h"
#include "regf_layout.h"

typedef struct RgValue {
    char  *name;
    size_t nameLen;
    u32    type;
    u8    *data;
    size_t size;
    u64    cellOff;        /* 从 hive 读入时填；文本路径里为 0 */
} RgValue;

typedef struct RgKey {
    char   *name;
    size_t  nameLen;
    u16     flags;
    struct RgKey **kids;
    size_t  kidCount, kidCap;
    RgValue **vals;
    size_t  valCount, valCap;
    u64     cellOff;          /* 本键 cell 的偏移（读入时） */
    u64     subkeyListOff;
    u64     valueListOff;
    int     fromText;         /* 1 = 由文本声明（用于非规范顺序提示） */
} RgKey;

typedef struct RgHive {
    RgKey *root;              /* hive 根键：name 为空，不是五大主权根键之一 */
    const u8 *bytes;          /* 读入时的原始字节（不拥有） */
    size_t byteLen;
    u32 version;
    u32 typeCodesStored;      /* 文件头 0x08 的位图 */
    u32 typeCodesActual;      /* 遍历实测的位图 */
    u32 checksumStored;
    u32 checksumActual;
    u64 rootCellOff;
    u64 hiveBytes;            /* 文件头 0x18 的 hive/size */
    size_t keyCount;
    size_t valueCount;
    size_t usedCellCount;     /* 非空闲 cell 数 */
    size_t freeCellCount;
    int    loaded;            /* 1 = 由字节装入并已通过全部校验 */
} RgHive;

/* ---- 模型构造 / 析构 ---- */
RgKey   *rgKeyNew(const char *name, size_t nameLen);
RgValue *rgValueNew(const char *name, size_t nameLen, u32 type,
                    const u8 *data, size_t size);
RgKey   *rgKeyFindChild(const RgKey *k, const char *name, size_t nameLen);
RgKey   *rgKeyAddChild(RgKey *parent, RgKey *child);
RgValue *rgValueFind(const RgKey *k, const char *name, size_t nameLen);
void     rgValueAdd(RgKey *k, RgValue *v);
void     rgKeyFree(RgKey *k);
void     rgHiveFree(RgHive *h);

/* ---- 规范路径 ---- */
/* 形态校验：1 = 合法；0 = 拒绝（d 写入 reason/detail）。allowValue=0 时出现 ':' 即拒绝。 */
int   rgPathCheck(const char *path, size_t len, int allowValue, RgDiag *d);
/* 名字校验（键名与值名同一套规则） */
int   rgNameCheck(const char *name, size_t len, RgDiag *d);
/* 按规范路径找到键（不创建）。找不到 → NULL + reason=not/found */
RgKey *rgPathOpen(const RgHive *h, const char *path, size_t len, RgDiag *d);
/* 把 root 之下的一棵子树按 DFS 前序摊平成数组（键序即文本声明序） */
size_t rgKeyFlatten(const RgKey *root, RgKey **out, size_t cap);

#endif /* REGTOOL_REGMODEL_H */
