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
#include "common/util.h"

AefGlobal g_aef = { 0, 0, 0, 0, 0 };

int aef_fail(const char *fmt, ...)
{
    va_list ap;
    fputs("aefstool: 错误: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return AEF_EXIT_FAIL;
}

void aef_warn(const char *fmt, ...)
{
    va_list ap;
    fputs("aefstool: 警告: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void aef_info(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void aef_note(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
}

void *aef_alloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        fprintf(stderr, "aefstool: 错误: 宿主内存不足（请求 %zu 字节）\n", n);
        exit(AEF_EXIT_FAIL);
    }
    return p;
}

void *aef_calloc(size_t n, size_t m)
{
    if (m && n > (size_t)-1 / m) {
        fprintf(stderr, "aefstool: 错误: 尺寸溢出\n");
        exit(AEF_EXIT_FAIL);
    }
    return aef_alloc(n * m);
}

void *aef_realloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fprintf(stderr, "aefstool: 错误: 宿主内存不足（请求 %zu 字节）\n", n);
        exit(AEF_EXIT_FAIL);
    }
    return q;
}

char *aef_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = aef_alloc(n);
    memcpy(p, s, n);
    return p;
}

int aef_streq(const char *a, const char *b)
{
    return a && b && strcmp(a, b) == 0;
}

void aef_bytes_memzero(volatile void *p, size_t n)
{
    volatile u8 *q = (volatile u8 *)p;
    while (n--) *q++ = 0;
}

int aef_name_valid(const char *name, char *err, size_t errlen)
{
    const char *p;
    if (!name || !*name) {
        snprintf(err, errlen, "名字为空");
        return 0;
    }
    for (p = name; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '_') {
            snprintf(err, errlen,
                     "名字 \"%s\" 含下划线；AethelOS 命名规范禁止下划线（MAINLINE D-50 / HANDOVER 8.6）",
                     name);
            return 0;
        }
        /* '/' 与 '\' 都是普通字符（MAINLINE D-10 ②③④），不拦；
         * 只拦控制字符。 */
        if (c < 0x20) {
            snprintf(err, errlen, "名字含控制字符 0x%02X", c);
            return 0;
        }
    }
    if (strlen(name) > 255) {
        snprintf(err, errlen, "名字超过 255 字节");
        return 0;
    }
    return 1;
}

void aef_hex_encode(const u8 *in, size_t inlen, char *out)
{
    static const char *d = "0123456789abcdef";
    size_t i;
    for (i = 0; i < inlen; i++) {
        out[i * 2]     = d[(in[i] >> 4) & 0xF];
        out[i * 2 + 1] = d[in[i] & 0xF];
    }
    out[inlen * 2] = 0;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int aef_hex_decode(const char *in, u8 *out, size_t outlen)
{
    size_t i;
    for (i = 0; i < outlen; i++) {
        int hi = hexval(in[i * 2]);
        int lo = hexval(in[i * 2 + 1]);
        if (hi < 0 || lo < 0) return 0;
        out[i] = (u8)((hi << 4) | lo);
    }
    return 1;
}
