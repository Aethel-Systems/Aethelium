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
#include "aefs/path.h"

#include <string.h>

int aef_path_check_name(const char *name, char *err, size_t errlen)
{
    const char *q;
    if (!name || !*name) {
        snprintf(err, errlen, "名字为空");
        return 0;
    }
    if (strlen(name) > 64) {
        snprintf(err, errlen, "名字 \"%s\" 超过 64 字节（实体记录上限）", name);
        return 0;
    }
    for (q = name; *q; q++) {
        unsigned char c = (unsigned char)*q;
        if (c == '_') {
            snprintf(err, errlen,
                     "名字 \"%s\" 含下划线；AethelOS 命名规范禁止下划线"
                     "（MAINLINE D-50、HANDOVER §8.6）", name);
            return 0;
        }
        if (c < 0x20) {
            snprintf(err, errlen, "名字含控制字符 0x%02X", c);
            return 0;
        }
    }
    return 1;
}

static int push_part(AefPath *out, const char *s, size_t n, char *err, size_t errlen)
{
    if (n == 0) return 1;
    if (out->part_count >= AEF_PATH_MAX_PARTS) {
        snprintf(err, errlen, "路径层级超过上限 %d", AEF_PATH_MAX_PARTS);
        return 0;
    }
    if (n >= AEF_PATH_MAX) {
        snprintf(err, errlen, "路径层级超过 %d 字节", AEF_PATH_MAX - 1);
        return 0;
    }
    memcpy(out->parts[out->part_count], s, n);
    out->parts[out->part_count][n] = 0;
    if (!aef_path_check_name(out->parts[out->part_count], err, errlen)) return 0;
    out->part_count++;
    return 1;
}

static int set_field(char *dst, size_t dstlen, const char *s, size_t n,
                     char *err, size_t errlen)
{
    if (n >= dstlen) {
        snprintf(err, errlen, "字段长度 %zu 超过上限 %zu", n, dstlen - 1);
        return 0;
    }
    memcpy(dst, s, n);
    dst[n] = 0;
    return 1;
}

int aef_path_parse(const char *s, AefPath *out, char *err, size_t errlen)
{
    const char *p = s;

    memset(out, 0, sizeof(*out));
    if (!s || !*s) {
        snprintf(err, errlen, "路径为空");
        return 0;
    }
    if (strlen(s) >= AEF_PATH_MAX) {
        snprintf(err, errlen, "路径超过 %d 字节", AEF_PATH_MAX - 1);
        return 0;
    }

    /* 1. 起源锚点 */
    if (p[0] == '>' && p[1] == '|') {
        out->has_origin = 1;
        p += 2;
        if (*p == 0) return 1;           /* 只写 >| ：起源锚点本身 */
        if (*p != '-') {
            snprintf(err, errlen,
                     "起源锚点之后必须紧跟 '-' 递进（规范形态 >|-main/pool），实得 \"%s\"", p);
            return 0;
        }
        p++;
        /* 池名：直到 "->" （进入卷）或 '>' 或结尾。
         * 注意 '/' 是普通字符，池名本身可以含 '/'，所以只能靠 "->" 断句。 */
        {
            const char *start = p;
            while (*p && !(*p == '>') && !(p[0] == '-' && p[1] == '>')) p++;
            if (!set_field(out->pool, sizeof(out->pool), start, (size_t)(p - start),
                           err, errlen)) return 0;
            if (out->pool[0] == 0) {
                snprintf(err, errlen, "起源锚点之后的池名为空（规范形态 >|-main/pool）");
                return 0;
            }
            out->has_pool = 1;
        }
        if (*p == 0) return 1;           /* 只到池 */
        /* 规范形态 >|-池名->:卷：其后必须是 "->:" */
        if (!(p[0] == '-' && p[1] == '>')) {
            snprintf(err, errlen,
                     "池名之后期望 \"->:\"（进入卷，规范形态 >|-池名->:卷），实得 \"%s\"", p);
            return 0;
        }
        p += 2;                          /* 吃掉 "->"，下面按 ':' 处理 */
        out->has_vol_arrow = 1;
    } else if (p[0] == '>') {
        /* 简写形态：>:SYS-... 或 >:SYS */
        p++;
    } else {
        snprintf(err, errlen,
                 "路径必须以 '>|'（起源锚点）或 '>'（卷标识符）开头，实得 \"%s\"", s);
        return 0;
    }

    /* 2. 卷标识符 */
    if (*p == ':') {
        const char *start = ++p;
        while (*p && *p != '-' && *p != '>') p++;
        if (!set_field(out->vol, sizeof(out->vol), start, (size_t)(p - start),
                       err, errlen)) return 0;
        if (out->vol[0] == 0) {
            snprintf(err, errlen, "卷标识符 ':' 之后没有卷名");
            return 0;
        }
        out->has_vol = 1;
        out->vol_via_arrow = out->has_origin ? 1 : 0;
    } else if (out->has_origin) {
        /* >|-pool 后面如果没有 '>'，就到池为止 */
        if (*p == 0) return 1;
        snprintf(err, errlen,
                 "池名之后期望 '>' 引入卷标识符，实得 \"%s\"", p);
        return 0;
    } else {
        snprintf(err, errlen, "起源锚点之后期望 ':' 引入卷标识符，实得 \"%s\"", p);
        return 0;
    }

    /* 3. 卷内层级 */
    while (*p) {
        if (*p == '-') {
            p++;
            if (*p == 0) {
                snprintf(err, errlen, "路径以 '-' 结尾，缺少层级名");
                return 0;
            }
            /* 已废止写法检测：卷名之后再次出现 ">:”：>:SYS->:CORE-... */
            if (p[0] == '>' && p[1] == ':') {
                snprintf(err, errlen,
                         "路径里出现了第二处 \">:\"（位置偏移 %ld）。卷标识符只允许出现一次："
                         "\">:SYS->:CORE-kernel.aki\" 这类写法已废止（AEFS-LAYOUT.md P7）。"
                         "请改用简写形态 \">:SYS-CORE-kernel.aki\"，"
                         "或绝对形态 \">|-池名->:SYS-CORE-kernel.aki\"",
                         (long)(p - s));
                return 0;
            }
            {
                const char *start = p;
                while (*p && *p != '-') p++;
                if (!push_part(out, start, (size_t)(p - start), err, errlen)) return 0;
            }
        } else if (*p == '>') {
            snprintf(err, errlen,
                     "路径中出现了第二处 '>'（位置偏移 %ld）。卷标识符只允许在池之后出现一次；"
                     "卷中卷请用 '>:SYS-CORE-...' 或 '>|-池名->:SYS-CORE-...'",
                     (long)(p - s));
            return 0;
        } else {
            snprintf(err, errlen, "路径中出现无法识别的字符 '%c'（偏移 %ld）", *p, (long)(p - s));
            return 0;
        }
    }
    return 1;
}

void aef_path_canonical(const AefPath *p, char *out, size_t outlen)
{
    size_t n = 0;
    int i;
    out[0] = 0;
#define APPEND(str) do { \
        size_t _l = strlen(str); \
        if (n + _l + 1 < outlen) { memcpy(out + n, str, _l); n += _l; out[n] = 0; } \
    } while (0)
    /* 起源锚点形态与简写形态不能混用：
     *   有池 -> >|-池名[->:卷][-层级...]
     *   无池 -> >:卷[-层级...]（无池时卷标识符必须存在） */
    if (p->has_pool) {
        APPEND(">|-");
        APPEND(p->pool);
        if (p->has_vol) { APPEND("->:"); APPEND(p->vol); }
    } else if (p->has_vol) {
        APPEND(">:");
        APPEND(p->vol);
    } else {
        APPEND(">|");
    }
    for (i = 0; i < p->part_count; i++) {
        APPEND("-");
        APPEND(p->parts[i]);
    }
#undef APPEND
}
