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
/* serial.h -- 显式小端序列化原语
 *
 * 落盘绝不使用 C 结构体内存布局。所有整数按小端逐字节写出/读入，
 * 位宽与偏移一律来自 aefs_layout.h。 */

#ifndef AEFSTOOL_SERIAL_H
#define AEFSTOOL_SERIAL_H

#include "common/util.h"

/* ---- 写 ---- */
static inline void put_u8(u8 *b, size_t off, u8 v)   { b[off] = v; }
static inline void put_u16(u8 *b, size_t off, u16 v) {
    b[off] = (u8)(v & 0xFF); b[off + 1] = (u8)((v >> 8) & 0xFF);
}
static inline void put_u32(u8 *b, size_t off, u32 v) {
    b[off]     = (u8)(v & 0xFF);
    b[off + 1] = (u8)((v >> 8) & 0xFF);
    b[off + 2] = (u8)((v >> 16) & 0xFF);
    b[off + 3] = (u8)((v >> 24) & 0xFF);
}
static inline void put_u64(u8 *b, size_t off, u64 v) {
    int i;
    for (i = 0; i < 8; i++) b[off + (size_t)i] = (u8)((v >> (8 * i)) & 0xFF);
}
static inline void put_bytes(u8 *b, size_t off, const void *src, size_t n) {
    if (n) memcpy(b + off, src, n);
}
static inline void put_zeros(u8 *b, size_t off, size_t n) {
    if (n) memset(b + off, 0, n);
}
/* 固定宽度字符串：拷贝（最多 cap 字节）后以 0 填充其余 */
static inline void put_cstr(u8 *b, size_t off, size_t cap, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n > cap) n = cap;
    memset(b + off, 0, cap);
    if (n) memcpy(b + off, s, n);
}

/* ---- 读 ---- */
static inline u8 get_u8(const u8 *b, size_t off) { return b[off]; }
static inline u16 get_u16(const u8 *b, size_t off) {
    return (u16)((u16)b[off] | ((u16)b[off + 1] << 8));
}
static inline u32 get_u32(const u8 *b, size_t off) {
    return (u32)b[off] | ((u32)b[off + 1] << 8) |
           ((u32)b[off + 2] << 16) | ((u32)b[off + 3] << 24);
}
static inline u64 get_u64(const u8 *b, size_t off) {
    u64 v = 0;
    int i;
    for (i = 7; i >= 0; i--) v = (v << 8) | (u64)b[off + (size_t)i];
    return v;
}
static inline void get_bytes(const u8 *b, size_t off, void *dst, size_t n) {
    if (n) memcpy(dst, b + off, n);
}
/* 读出 NUL 结尾（或吃满 cap）的字符串到 out（out 至少 cap+1 字节） */
static inline void get_cstr(const u8 *b, size_t off, size_t cap, char *out) {
    size_t i;
    for (i = 0; i < cap; i++) {
        out[i] = (char)b[off + i];
        if (out[i] == 0) break;
    }
    out[cap] = 0;
}

/* 校验和辅助：把 off 处的 4 字节以 0 占位后计算整段 XXH3-32，
 * 这正是 AEFS.md §四.1 的"块尾校验和、计算时不含量字段本身"。 */
struct Xxh3;
u32 aef_xxh3_32(const void *data, size_t len);
u32 aef_block_checksum_field(const u8 *block, size_t block_size, size_t field_off);

#endif /* AEFSTOOL_SERIAL_H */
