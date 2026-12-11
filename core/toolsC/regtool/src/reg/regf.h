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
/* regf.h -- `.reg` 模型 <-> `regf` 字节（编译 / 校验 / 装回模型）
 *
 * 位级权威：include/regf_layout.h（逐字段展开自 docs/AEFS-LAYOUT.md §4.3 +
 * MAINLINE D-66/D-67）。运行期同源实现：
 * AethelOS/Complete/src/DMKernel/reg/Registry.ae。
 *
 * 三件事：
 *   rgHiveEmit   模型 -> 字节（compile）
 *   rgHiveLoad   字节 -> 模型 + **全量校验**（verify / dump 共用；任何不符即失败）
 *   rgHiveCheck  只校验不建模型（verify 的轻量路径，内部同样走 rgHiveLoad）
 */

#ifndef REGTOOL_REGF_H
#define REGTOOL_REGF_H

#include "common/rgxxh3.h"
#include "reg/regmodel.h"

/* 模型 -> 字节。seed 只影响**空闲 cell 的载荷填充**（页尾余量与页内对齐余量），
 * 不参与任何字段；seed=0 → 全 0。成功 1；失败 0（d 写 reason/detail）。 */
int rgHiveEmit(const RgHive *h, u8 **out, size_t *outLen, u64 seed, RgDiag *d);

/* 字节 -> 模型 + 全量校验。成功 1；失败 0。bytes 不被接管（不释放）。 */
int rgHiveLoad(const u8 *bytes, size_t len, RgHive *h, RgDiag *d);

/* 只校验：内部调用 rgHiveLoad 并在成功后释放模型。 */
int rgHiveCheck(const u8 *bytes, size_t len, RgHive *facts, RgDiag *d);

#endif /* REGTOOL_REGF_H */
