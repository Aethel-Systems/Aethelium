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
/* path.h -- AethelOS 路径语法解析（MAINLINE D-10 终版符号宪法）
 *
 * 规范形态（唯一权威样本来自 HANDOVER §8.6）：
 *
 *   >|                                  起源锚点（内存合成，非磁盘）
 *   >|-main/pool                        存储池（'/' 是普通字符串字符，池名可含 /）
 *   >|-main/pool->:SYS                  进入卷 SYS（'->' = '-' 递进 + '>' 卷标识符）
 *   >:SYS-CORE-config-system.regf       卷内推进（简写形态）
 *   >:SYS->:CORE-kernel.aki             卷中卷：绝对形态
 *   >:SYS-CORE-kernel.aki               卷中卷：简写形态
 *
 * 符号语义：
 *   '-' 目录递进（唯一路径推进手段）
 *   '>' 起源 / 卷标识符前缀
 *   ':' 关联（卷标识符）
 *   '|' 起源锚点终止符（仅紧跟 '>' 之后）
 *   '/' 普通字符串字符，可出现在任何名字里
 *   '&^' 唯一转义序列（本工具只保证不误解它，不做转义展开）
 *   '\' 永不转义、永不分隔，是名字里的普通字符
 *
 * 已废止写法（所有者的裁定）：'>:SYS->:CORE-...' 是冗余错误写法。
 * 本解析器遇到卷标识符后紧跟 '->:' 时显式报错，绝不静默接受。
 */

#ifndef AEFSTOOL_PATH_H
#define AEFSTOOL_PATH_H

#include "aefs/aefs.h"

#define AEF_PATH_MAX 1024
#define AEF_PATH_MAX_PARTS 64

typedef struct {
    int      has_origin;        /* 以 ">|" 开头 */
    char     pool[AEF_PATH_MAX];/* 池名（语义标签）或 "id:<hex>" 或 "hw:<...>" */
    int      has_pool;
    char     vol[AEF_PATH_MAX]; /* 首个卷标签 */
    int      has_vol;
    int      vol_via_arrow;     /* 卷是 "->"（绝对）还是 ">"（简写）形态 */
    int      has_vol_arrow;     /* 是否出现了 '->:' */
    char     parts[AEF_PATH_MAX_PARTS][AEF_PATH_MAX]; /* 卷内层级 */
    int      part_count;
} AefPath;

/* 解析。返回 0 时 err 里是明确原因（含已废止写法的专门提示）。 */
int  aef_path_parse(const char *s, AefPath *out, char *err, size_t errlen);

/* 解析结果 -> 规范文本（用于回显与机器可读输出） */
void aef_path_canonical(const AefPath *p, char *out, size_t outlen);

/* 名字校验：禁止下划线（AethelOS 命名规范） */
int  aef_path_check_name(const char *name, char *err, size_t errlen);

#endif /* AEFSTOOL_PATH_H */
