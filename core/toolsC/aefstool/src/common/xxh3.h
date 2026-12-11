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
#ifndef AEFSTOOL_XXH3_H
#define AEFSTOOL_XXH3_H

#include "common/util.h"

/* XXH3-32 = (u32)XXH3-64(x)，见 xxh3.c 顶部说明与 LAYOUT.md。 */
u32 aef_xxh3_32(const void *data, size_t len);
/* 规范 XXH3-64（无 seed）；供测试与交叉验证直接使用 */
u64 aef_xxh3_64(const void *data, size_t len);

/* 在已知校验字段偏移的块上计算校验值（该字段以 0 占位） */
u32 aef_block_checksum_field(const u8 *block, size_t block_size, size_t field_off);

/* 自检：与固化的官方期望值逐长度比对（0..513 全长度 + 1024/4092/8192
 * + 官方公开的 64 位向量 + ADL 头 / 分区表项 / 块尾三种形态）。
 * 任何一项不符返回 0，并给出可核对的原因。 */
int aef_xxh3_selftest(char *err, size_t errlen);

#endif /* AEFSTOOL_XXH3_H */
