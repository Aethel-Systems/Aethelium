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
/* aethelid.h -- 256 位 AethelID（32 字节）。彻底取代 UUID/GUID。 */

#ifndef AEFSTOOL_AETHELID_H
#define AEFSTOOL_AETHELID_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "aefs_layout.h"
#include "common/util.h"

typedef struct {
    u8 b[AETHEL_ID_SIZE];
} AethelId;

void  aid_zero(AethelId *id);
int   aid_is_zero(const AethelId *id);
int   aid_equal(const AethelId *a, const AethelId *b);
void  aid_copy(AethelId *dst, const AethelId *src);
int   aid_compare(const AethelId *a, const AethelId *b);

/* AEFS-LAYOUT.md §2.1 / LAYOUT/GAP-2：AethelID =
 *   4 字节前缀（大端的人类可读前缀，如 "0000"/"1001"/"FFFF"）
 * + 28 字节熵（CSPRNG，或 --seed 可控的确定性派生）
 * 读取方不得解析内部结构，只做等值比较与哈希键。 */
#define AEF_ID_PREFIX_BYTES   4u
#define AEF_ID_ENTROPY_BYTES  28u

/* 前缀修正：把前 4 字节写为大端表示的 4 字符前缀 ASCII。
 * prefix 为 NULL 或长度不足时前缀按全 0 处理（即 "0000" 以外的"无约定"形态）。 */
void  aid_set_prefix(AethelId *id, const char *prefix);
/* 取出前 4 字节前缀的十进制数字形态（如 "0000"），非数字前缀返回空串 */
void  aid_get_prefix(const AethelId *id, char out[8]);

/* 随机（CSPRNG）：介质身份、池身份等不可复现的场景 */
void  aid_random(AethelId *id);

/* 确定性派生：同一 (根种子, 域, 序号) 永远得到同一个 AethelID。
 * 构建流水线靠它复现整张镜像。 */
void  aid_derive(AethelId *id, const u8 root_seed[32], const char *domain, u64 index);

/* 从 --seed 值派生 32 字节根种子 */
void  aid_root_seed_from_u64(u8 root_seed[32], u64 seed);
void  aid_root_seed_random(u8 root_seed[32]);

/* 文本形态：64 个小写十六进制字符，NUL 结尾（65 字节缓冲） */
void  aid_to_hex(const AethelId *id, char out[AETHEL_ID_HEX_SIZE + 1]);
int   aid_from_hex(AethelId *id, const char *hex);

/* "AethelID 形态的类型标识符"：规范字符串原文放进前导字节，其余为 0。
 * 例：AEFS/POOL -> 41 45 46 53 2F 50 4F 4F 4C 00 ... */
void  aid_from_type_name(AethelId *id, const char *type_name);
/* 若该 AethelID 是"类型标识符"形态则输出其可见前缀，否则输出空串 */
void  aid_type_name(const AethelId *id, char out[AETHEL_ID_SIZE + 1]);

/* 短显示：前 8 位十六进制 + "…" + 后 4 位，仅用于人类可读输出 */
void  aid_to_short(const AethelId *id, char out[32]);

#endif /* AEFSTOOL_AETHELID_H */
