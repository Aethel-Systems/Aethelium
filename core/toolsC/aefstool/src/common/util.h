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
/* util.h -- 错误上报、日志、宿主内存辅助、字符串辅助
 *
 * 术语纪律：本文件与全工具不使用 driver / inode / mount / umount /
 * partition（Unix 概念）/ block device / filesystem / superblock /
 * task / thread / process / fd / syscall 等词。宿主 C 代码使用 libc 的
 * 内存分配函数是宿主侧行为，函数名保留（C 语言的既有符号），
 * 注释中不把它描述为 AethelOS 的内存模型。 */

#ifndef AEFSTOOL_UTIL_H
#define AEFSTOOL_UTIL_H

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "aefs_layout.h"

/* 退出码约定（绝不静默：任何失败都必须非零） */
#define AEF_EXIT_OK        0
#define AEF_EXIT_FAIL      1   /* 一般失败：参数非法、空间不足、路径不存在 */
#define AEF_EXIT_INCONSISTENT 2 /* 一致性检查发现不一致（fsck 专用，便于流水线区分） */
#define AEF_EXIT_USAGE     64  /* 用法错误 */

/* 全局开关 */
typedef struct AefGlobal {
    int   json;         /* --json：机器可读输出 */
    int   force;        /* --force */
    int   verbose;
    u64   seed;         /* --seed：0 = 不做确定性派生（用 CSPRNG） */
    int   seed_set;
} AefGlobal;

extern AefGlobal g_aef;

/* 人类可读诊断 -> stderr，总是返回 AEF_EXIT_FAIL，便于 `return aef_fail(...)` */
int  aef_fail(const char *fmt, ...);
void aef_warn(const char *fmt, ...);
void aef_info(const char *fmt, ...);
void aef_note(const char *fmt, ...);

/* 宿主侧内存辅助。失败即非零退出（不静默返回 NULL 让调用方踩空）。 */
void *aef_alloc(size_t n);
void *aef_calloc(size_t n, size_t m);
void *aef_realloc(void *p, size_t n);

/* 字符串辅助 */
char *aef_strdup(const char *s);
int   aef_streq(const char *a, const char *b);
/* 把名字按 AethelOS 命名规范校验：允许 / - : > < 和 &^ 转义，禁止下划线 */
int   aef_name_valid(const char *name, char *err, size_t errlen);

/* 十六进制 */
void aef_hex_encode(const u8 *in, size_t inlen, char *out /* 2*inlen+1 */);
int  aef_hex_decode(const char *in, u8 *out, size_t outlen);
void aef_bytes_memzero(volatile void *p, size_t n);

#endif /* AEFSTOOL_UTIL_H */
