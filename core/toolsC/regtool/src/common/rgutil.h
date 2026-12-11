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
/* rgutil.h -- regtool 的宿主辅助面（诊断 / 内存 / 序列化 / 十六进制）
 *
 * 纪律（与兄弟工具 aefstool 一致，见其 util.h）：
 *   * 绝不静默：任何失败都返回非零并把可读原因写到 stderr；
 *   * 落盘一律**手工小端序列化**，绝不把 C 结构体内存布局写到文件（契约 P6）；
 *   * 宿主侧标识符不加下划线（AethelOS 命名纪律；唯一带下划线的是 xxh3.c 那份
 *     逐字节副本的内部静态符号）。
 */

#ifndef REGTOOL_RGUTIL_H
#define REGTOOL_RGUTIL_H

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "regf_layout.h"

/* 退出码约定（任何不符 → 非零，绝不"看起来能用"） */
#define RG_EXIT_OK      0
#define RG_EXIT_FAIL    1
#define RG_EXIT_USAGE   64

/* 机器可读原因 + 人类可读细节（两样都必须给：前者给流水线，后者给人） */
typedef struct RgDiag {
    char reason[48];     /* 与 regf_layout.h 的 REG_REASON_* 同一批字符串 */
    char detail[512];
} RgDiag;

void rgDiagSet(RgDiag *d, const char *reason, const char *fmt, ...);
void rgDiagClear(RgDiag *d);

int  rgFail(const char *fmt, ...);            /* -> stderr，恒返回 RG_EXIT_FAIL */
void rgWarn(const char *fmt, ...);
void rgInfo(const char *fmt, ...);
void rgNote(const char *fmt, ...);

void *rgAlloc(size_t n);
void *rgRealloc(void *p, size_t n);
char *rgStrdup(const char *s);
char *rgStrndup(const char *s, size_t n);

int   rgReadFile(const char *path, u8 **out, size_t *out_len, RgDiag *d);
int   rgWriteFile(const char *path, const u8 *buf, size_t len, RgDiag *d);

/* 小端序列化（写）/ 反序列化（读）；越界一律由调用方先判 */
static inline void rgPutU16(u8 *b, size_t off, u16 v) {
    b[off] = (u8)(v & 0xFFu);
    b[off + 1] = (u8)((v >> 8) & 0xFFu);
}
static inline void rgPutU32(u8 *b, size_t off, u32 v) {
    b[off] = (u8)(v & 0xFFu);
    b[off + 1] = (u8)((v >> 8) & 0xFFu);
    b[off + 2] = (u8)((v >> 16) & 0xFFu);
    b[off + 3] = (u8)((v >> 24) & 0xFFu);
}
static inline void rgPutU64(u8 *b, size_t off, u64 v) {
    int i;
    for (i = 0; i < 8; i++) b[off + (size_t)i] = (u8)((v >> (8 * i)) & 0xFFu);
}
static inline u16 rgGetU16(const u8 *b, size_t off) {
    return (u16)((u16)b[off] | ((u16)b[off + 1] << 8));
}
static inline u32 rgGetU32(const u8 *b, size_t off) {
    return (u32)b[off] | ((u32)b[off + 1] << 8) |
           ((u32)b[off + 2] << 16) | ((u32)b[off + 3] << 24);
}
static inline u64 rgGetU64(const u8 *b, size_t off) {
    u64 v = 0;
    int i;
    for (i = 0; i < 8; i++) v |= ((u64)b[off + (size_t)i]) << (8 * i);
    return v;
}

/* 8 字节向上取整（cell 粒度） */
static inline size_t rgAlign8(size_t n) { return (n + 7u) & ~(size_t)7u; }

void rgHexEncode(const u8 *in, size_t inlen, char *out /* 2*inlen+1 */);

/* 计数/长度上限（与运行期同一批常量） */
#define RG_KEY_MAX        256u    /* 一个 hive 的键上限 */
#define RG_VALUE_MAX      1024u   /* 一个 hive 的值上限 */
#define RG_DEPTH_MAX      8u      /* 路径层级上限 */

#endif /* REGTOOL_RGUTIL_H */
