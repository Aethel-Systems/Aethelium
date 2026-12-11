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
/* rgutil.c -- regtool 宿主辅助面的实现 */

#include "common/rgutil.h"

void rgDiagSet(RgDiag *d, const char *reason, const char *fmt, ...)
{
    va_list ap;
    if (!d) return;
    snprintf(d->reason, sizeof(d->reason), "%s", reason ? reason : REG_REASON_NONE);
    va_start(ap, fmt);
    vsnprintf(d->detail, sizeof(d->detail), fmt, ap);
    va_end(ap);
}

void rgDiagClear(RgDiag *d)
{
    if (!d) return;
    d->reason[0] = '\0';
    d->detail[0] = '\0';
}

int rgFail(const char *fmt, ...)
{
    va_list ap;
    fputs("regtool: 失败: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return RG_EXIT_FAIL;
}

void rgWarn(const char *fmt, ...)
{
    va_list ap;
    fputs("regtool: 警告: ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void rgInfo(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
}

void rgNote(const char *fmt, ...)
{
    va_list ap;
    fputs("regtool: ", stdout);
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fputc('\n', stdout);
}

void *rgAlloc(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) {
        fputs("regtool: 失败: 宿主内存不足\n", stderr);
        exit(RG_EXIT_FAIL);
    }
    return p;
}

void *rgRealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fputs("regtool: 失败: 宿主内存不足\n", stderr);
        exit(RG_EXIT_FAIL);
    }
    return q;
}

char *rgStrdup(const char *s)
{
    size_t n;
    char *p;
    if (!s) return NULL;
    n = strlen(s);
    p = (char *)rgAlloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

char *rgStrndup(const char *s, size_t n)
{
    char *p = (char *)rgAlloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

int rgReadFile(const char *path, u8 **out, size_t *out_len, RgDiag *d)
{
    FILE *fh;
    long n;
    u8 *buf;
    size_t got;

    *out = NULL;
    *out_len = 0;
    fh = fopen(path, "rb");
    if (!fh) {
        rgDiagSet(d, REG_REASON_RANGE, "打不开输入文件：%s", path);
        return 0;
    }
    if (fseek(fh, 0, SEEK_END) != 0) { fclose(fh); rgDiagSet(d, REG_REASON_RANGE, "无法定长：%s", path); return 0; }
    n = ftell(fh);
    if (n < 0) { fclose(fh); rgDiagSet(d, REG_REASON_RANGE, "无法定长：%s", path); return 0; }
    if (fseek(fh, 0, SEEK_SET) != 0) { fclose(fh); rgDiagSet(d, REG_REASON_RANGE, "无法回绕：%s", path); return 0; }
    buf = (u8 *)rgAlloc((size_t)n + 1);
    got = fread(buf, 1, (size_t)n, fh);
    fclose(fh);
    if (got != (size_t)n) {
        free(buf);
        rgDiagSet(d, REG_REASON_RANGE, "读入字节数不符：%s", path);
        return 0;
    }
    buf[n] = 0;
    *out = buf;
    *out_len = (size_t)n;
    return 1;
}

int rgWriteFile(const char *path, const u8 *buf, size_t len, RgDiag *d)
{
    FILE *fh = fopen(path, "wb");
    size_t put;
    if (!fh) {
        rgDiagSet(d, REG_REASON_RANGE, "打不开输出文件：%s", path);
        return 0;
    }
    put = fwrite(buf, 1, len, fh);
    if (put != len) {
        fclose(fh);
        rgDiagSet(d, REG_REASON_RANGE, "写出字节数不符：%s（%lu/%lu）", path,
                  (unsigned long)put, (unsigned long)len);
        return 0;
    }
    if (fclose(fh) != 0) {
        rgDiagSet(d, REG_REASON_RANGE, "关闭输出文件失败：%s", path);
        return 0;
    }
    return 1;
}

void rgHexEncode(const u8 *in, size_t inlen, char *out)
{
    static const char digits[] = "0123456789ABCDEF";
    size_t i;
    for (i = 0; i < inlen; i++) {
        out[i * 2] = digits[(in[i] >> 4) & 0xF];
        out[i * 2 + 1] = digits[in[i] & 0xF];
    }
    out[inlen * 2] = '\0';
}
