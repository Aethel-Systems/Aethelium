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
/* regtext.h -- `.reg` 文本排版的解析与打印（设计第六章 §6.1/§6.3）
 *
 * 铁律（设计 §6.3）：
 *   1. 首行**必须且只能**是 `AethelOS Registry Editor Version 1.00`（与旧时代遗毒
 *      做硬性物理隔离）；带 BOM 的文件即为不符，显式拒绝。
 *   2. 键路径包裹在 `[...]` 中，路径内部只能出现五大根键、`>` 与 `-`。
 *   3. 类型前缀（**只有这五个**，其余一律显式失败，绝不静默当作字节流）：
 *        "..."        -> REG_TEXT（UTF-8；本工具的行式排版里只认 `\\` 与 `\"` 两个转义）
 *        dword:XXXXXXXX  -> REG_INT32（严格 8 位十六进制）
 *        hex:AA,BB,...   -> REG_BYTES
 *        hex(b):...      -> REG_INT64（严格 8 字节）
 *        hex(10):...     -> REG_AETHELID（严格 32 字节）
 *        hex(11):...     -> REG_SLICE（严格 8 字节）
 *
 * REG-LAYOUT/GAP-9（登记待裁定）：设计没有定义"续行"（Windows 的 `\` 行尾续行）与
 * `@=` 默认值。本工具**拒绝**这两者（显式失败），而不是猜一种语义。
 */

#ifndef REGTOOL_REGTEXT_H
#define REGTOOL_REGTEXT_H

#include "reg/regmodel.h"

#define RG_TEXT_HEADER "AethelOS Registry Editor Version 1.00"
#define RG_TEXT_HEADER_BYTES 37u

/* 解析：成功 1；失败 0 且 d 写 reason/detail。h->root 一定是新建的空根键。 */
int rgTextParse(const u8 *buf, size_t len, RgHive *h, RgDiag *d);

/* 打印：成功 1；失败 0（例如文本值含控制字节，行式排版无法稳定往返）。 */
int rgTextPrint(FILE *out, const RgHive *h, RgDiag *d);

/* 把键路径渲染成规范形态（根键 + '>' + 以 '-' 连接的层级）。返回字节数或 0。 */
size_t rgPathRender(const RgKey *key, const RgKey *hiveRoot, char *out, size_t cap);

#endif /* REGTOOL_REGTEXT_H */
