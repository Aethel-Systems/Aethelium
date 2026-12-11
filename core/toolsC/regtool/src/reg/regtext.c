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
/* regtext.c -- `.reg` 文本排版的解析与打印 */

#include "reg/regtext.h"

static int rgIsSpace(u8 c) { return c == ' ' || c == '\t'; }

static int rgHexVal(u8 c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a') + 10;
    if (c >= 'A' && c <= 'F') return (int)(c - 'A') + 10;
    return -1;
}

/* p[0] 必须是 `"`。解析到闭合引号，处理 `\\` 与 `\"`。
 * 成功返回 1；used = 消耗的字节数（含两端引号）；out 与 outLen = 未转义内容。 */
static int rgParseQuoted(const u8 *p, size_t n, size_t *used,
                         u8 **out, size_t *outLen, int allowControl, RgDiag *d)
{
    size_t i = 1;                 /* 跳过开引号 */
    u8 *buf = (u8 *)rgAlloc(n + 1);
    size_t w = 0;

    if (n == 0 || p[0] != '"') {
        free(buf);
        rgDiagSet(d, REG_REASON_LINE, "期望以 '\"' 开始");
        return 0;
    }
    while (i < n) {
        u8 c = p[i];
        if (c == '"') {
            *used = i + 1;
            buf[w] = 0;
            *out = buf;
            *outLen = w;
            return 1;
        }
        if (c == '\\') {
            if (i + 1 >= n) break;
            if (p[i + 1] == '\\') { buf[w++] = '\\'; i += 2; continue; }
            if (p[i + 1] == '"')  { buf[w++] = '"';  i += 2; continue; }
            free(buf);
            rgDiagSet(d, REG_REASON_TEXT_ESCAPE,
                      "只认 `\\\\` 与 `\\\"` 两个转义（设计未定义其它转义，本工具不猜）");
            return 0;
        }
        if (!allowControl && (c < 0x20u || c == 0x7Fu)) {
            free(buf);
            rgDiagSet(d, REG_REASON_TEXT_BYTES, "第 %lu 字节 0x%02X 是控制字符",
                      (unsigned long)i, (unsigned)c);
            return 0;
        }
        buf[w++] = c;
        i++;
    }
    free(buf);
    rgDiagSet(d, REG_REASON_LINE, "字符串没有闭合引号");
    return 0;
}

/* 解析 `AA,BB,...`（允许空表）。成功返回 1 并填充 out/outLen。 */
static int rgParseHexList(const u8 *p, size_t n, u8 **out, size_t *outLen, RgDiag *d)
{
    u8 *buf = (u8 *)rgAlloc(n / 2 + 2);
    size_t w = 0;
    size_t i = 0;

    if (n == 0) {
        *out = buf; *outLen = 0;
        return 1;
    }
    for (;;) {
        int hi, lo;
        if (i + 1 >= n) {
            free(buf);
            rgDiagSet(d, REG_REASON_TYPE_UNDEF, "十六进制字节必须是两位");
            return 0;
        }
        hi = rgHexVal(p[i]);
        lo = rgHexVal(p[i + 1]);
        if (hi < 0 || lo < 0) {
            free(buf);
            rgDiagSet(d, REG_REASON_TYPE_UNDEF, "十六进制字节 '%c%c' 非法", p[i], p[i + 1]);
            return 0;
        }
        buf[w++] = (u8)((hi << 4) | lo);
        i += 2;
        if (i == n) break;
        if (p[i] != ',') {
            free(buf);
            rgDiagSet(d, REG_REASON_TYPE_UNDEF,
                      "十六进制表只允许逗号分隔、不得有尾随逗号或续行");
            return 0;
        }
        i++;
        if (i == n) {
            free(buf);
            rgDiagSet(d, REG_REASON_TYPE_UNDEF, "十六进制表以逗号结尾");
            return 0;
        }
    }
    *out = buf;
    *outLen = w;
    return 1;
}

static int rgStartsWith(const u8 *p, size_t n, const char *lit, size_t *used)
{
    size_t l = strlen(lit);
    if (n < l) return 0;
    if (memcmp(p, lit, l) != 0) return 0;
    *used = l;
    return 1;
}

/* ---- 值行：`"名"=<负载>` ---- */
static int rgParseValueLine(const u8 *p, size_t n, RgKey *key, RgDiag *d)
{
    size_t used = 0, nameLen = 0;
    u8 *name = NULL;
    u8 *data = NULL;
    size_t dataLen = 0;
    u32 type = 0;
    size_t i;

    if (!rgParseQuoted(p, n, &used, &name, &nameLen, 0, d)) return 0;
    if (!rgNameCheck((const char *)name, nameLen, d)) { free(name); return 0; }
    if (used >= n) {
        free(name);
        rgDiagSet(d, REG_REASON_VALUE, "值名之后缺少 '='");
        return 0;
    }
    i = used;
    if (p[i] != '=') {
        free(name);
        rgDiagSet(d, REG_REASON_VALUE, "值名之后必须紧跟 '='");
        return 0;
    }
    if (rgValueFind(key, (const char *)name, nameLen)) {
        free(name);
        rgDiagSet(d, REG_REASON_DUP, "同一键内值名重复");
        return 0;
    }
    i++;
    if (i < n && p[i] == '"') {
        size_t vused = 0, vlen = 0;
        u8 *text = NULL;
        if (!rgParseQuoted(p + i, n - i, &vused, &text, &vlen, 0, d)) { free(name); return 0; }
        i += vused;
        type = REG_TYPE_TEXT;
        data = text;
        dataLen = vlen;
    } else if (rgStartsWith(p + i, n - i, "dword:", &used)) {
        size_t k;
        i += used;
        if (n - i != 8u) {
            free(name);
            rgDiagSet(d, REG_REASON_TYPE_SIZE,
                      "dword: 必须恰好 8 位十六进制（设计 §6.3），这里是 %lu 位",
                      (unsigned long)(n - i));
            return 0;
        }
        data = (u8 *)rgAlloc(REGF_VAL_FIXED_BYTES);
        {
            u32 value = 0;
            for (k = 0; k < 8; k++) {
                int hv = rgHexVal(p[i + k]);
                if (hv < 0) {
                    free(name); free(data);
                    rgDiagSet(d, REG_REASON_TYPE_SIZE, "dword: 含非十六进制字符");
                    return 0;
                }
                value = (value << 4) | (u32)hv;
            }
            rgPutU32(data, 0, value);   /* 文本是数值，落盘小端（设计 §5.1） */
        }
        dataLen = REG_TYPE_INT32_BYTES;
        type = REG_TYPE_INT32;
        i = n;                                  /* dword: 恰好吃掉整行 */
    } else if (rgStartsWith(p + i, n - i, "hex(b):", &used)) {
        i += used;
        if (!rgParseHexList(p + i, n - i, &data, &dataLen, d)) { free(name); return 0; }
        if (dataLen != REG_TYPE_INT64_BYTES) {
            free(name); free(data);
            rgDiagSet(d, REG_REASON_TYPE_SIZE, "hex(b): 必须是 8 字节，这里是 %lu",
                      (unsigned long)dataLen);
            return 0;
        }
        type = REG_TYPE_INT64;
        i = n;
    } else if (rgStartsWith(p + i, n - i, "hex(10):", &used)) {
        i += used;
        if (!rgParseHexList(p + i, n - i, &data, &dataLen, d)) { free(name); return 0; }
        if (dataLen != REG_TYPE_AETHELID_BYTES) {
            free(name); free(data);
            rgDiagSet(d, REG_REASON_TYPE_SIZE, "hex(10): 必须是 32 字节，这里是 %lu",
                      (unsigned long)dataLen);
            return 0;
        }
        type = REG_TYPE_AETHELID;
        i = n;
    } else if (rgStartsWith(p + i, n - i, "hex(11):", &used)) {
        i += used;
        if (!rgParseHexList(p + i, n - i, &data, &dataLen, d)) { free(name); return 0; }
        if (dataLen != REG_TYPE_SLICE_BYTES) {
            free(name); free(data);
            rgDiagSet(d, REG_REASON_TYPE_SIZE, "hex(11): 必须是 8 字节，这里是 %lu",
                      (unsigned long)dataLen);
            return 0;
        }
        type = REG_TYPE_SLICE;
        i = n;
    } else if (rgStartsWith(p + i, n - i, "hex:", &used)) {
        i += used;
        if (!rgParseHexList(p + i, n - i, &data, &dataLen, d)) { free(name); return 0; }
        type = REG_TYPE_BYTES;
        i = n;
    } else {
        free(name);
        rgDiagSet(d, REG_REASON_TYPE_UNDEF,
                  "未定义的类型前缀（只认 双引号 / dword: / hex: / hex(b): / hex(10): / hex(11):）");
        return 0;
    }
    if (i != n) {
        free(name); free(data);
        rgDiagSet(d, REG_REASON_LINE, "值行结尾有多余字节");
        return 0;
    }
    if (dataLen > REGF_MAX_VALUE_BYTES) {
        free(name); free(data);
        rgDiagSet(d, REG_REASON_SIZE_BIG,
                  "值 %lu 字节，超过单个 hbin 能承载的上限 %lu（GAP-7：本轮不支持跨页值）",
                  (unsigned long)dataLen, (unsigned long)REGF_MAX_VALUE_BYTES);
        return 0;
    }
    rgValueAdd(key, rgValueNew((const char *)name, nameLen, type, data, dataLen));
    free(name);
    free(data);
    return 1;
}

/* ---- 锚点行：`[路径]` ----
 *
 * `.reg` 的成熟语义（设计 §6.1「100% 继承经典排版分行与赋值习惯」）：
 * 锚点**隐含创建**其路径上的全部键。因此 `[AESYS>Security-APC]` 会先建出
 * `AESYS>Security`，再建 `AESYS>Security-APC` —— 这正是设计 §6.1 样例文本本身的
 * 写法（`-` 是层级递进符，见 §3.1 与 MAINLINE D-59）。
 * 隐含创建**不是静默的**：每一层都打印一条提示。
 *
 * 规范顺序：DFS 前序（父键锚点先于子键锚点）。不满足时给出提示，dump 一律按
 * 规范顺序输出，因此 compile → dump → compile 仍然逐字节稳定。
 *
 * 重复锚点：**显式声明过**的键不得再次声明（拒绝静默合并）；由隐含创建得到的键
 * 可以被后续锚点接管（那时它才被标记为显式声明）。
 */
static int rgParseAnchorLine(const u8 *p, size_t n, RgHive *h,
                             RgKey **dfs, size_t *dfsDepth,
                             RgKey **anchorList, size_t *anchorCount, RgDiag *d)
{
    char path[REGF_PATH_MAX_BYTES + 1];
    char names[REGF_PATH_LEVEL_MAX][REGF_NAME_MAX_BYTES + 1];
    size_t nlens[REGF_PATH_LEVEL_MAX];
    RgKey *chain[REGF_PATH_LEVEL_MAX + 1];
    size_t inner, levelCount = 0;
    size_t pos, k, d2;
    RgKey *cur;

    if (n < 3 || p[0] != '[' || p[n - 1] != ']') {
        rgDiagSet(d, REG_REASON_ANCHOR, "锚点必须是 [路径] 且 ']' 结尾");
        return 0;
    }
    inner = n - 2;
    if (inner >= sizeof(path)) {
        rgDiagSet(d, REG_REASON_ANCHOR, "锚点过长");
        return 0;
    }
    memcpy(path, p + 1, inner);
    path[inner] = 0;
    if (!rgPathCheck(path, inner, 0, d)) return 0;

    /* 拆层级：裸根键锚点 [AESYS] 是一层；否则从第 6 字节起按 '-' 拆 */
    if (inner == 5u) {
        memcpy(names[0], path, 5);
        names[0][5] = 0;
        nlens[0] = 5;
        levelCount = 1;
    } else {
        /* 第一层是根键自身（`>` 之前那 5 个字符） */
        memcpy(names[0], path, 5);
        names[0][5] = 0;
        nlens[0] = 5;
        levelCount = 1;
        pos = 6;
        for (;;) {
            size_t begin = pos;
            while (pos < inner && path[pos] != (char)REG_SEP_LEVEL) pos++;
            if (levelCount >= REGF_PATH_LEVEL_MAX) {
                rgDiagSet(d, REG_REASON_PATH_LEVEL, "层级超过上限 %u",
                          (unsigned)REGF_PATH_LEVEL_MAX);
                return 0;
            }
            nlens[levelCount] = pos - begin;
            memcpy(names[levelCount], path + begin, nlens[levelCount]);
            names[levelCount][nlens[levelCount]] = 0;
            levelCount++;
            if (pos >= inner) break;
            pos++;                      /* 跨过 '-' */
        }
    }

    chain[0] = h->root;
    cur = h->root;
    {
        int created = 0;
        for (k = 0; k < levelCount; k++) {
            RgKey *next = rgKeyFindChild(cur, names[k], nlens[k]);
            if (!next) {
                next = rgKeyNew(names[k], nlens[k]);
                if (cur == h->root) next->flags |= REGF_KEY_FLAG_ROOT;
                rgKeyAddChild(cur, next);
                created = 1;
            }
            chain[k + 1] = next;
            cur = next;
        }
        if (created) {
            rgWarn("锚点隐含创建了中间键（.reg 的成熟语义）：[%s]", path);
        }
    }
    if (cur->fromText) {
        rgDiagSet(d, REG_REASON_DUP, "键重复声明：%s（本工具不做静默合并）", path);
        return 0;
    }
    cur->fromText = 1;

    for (d2 = 0; d2 <= levelCount; d2++) dfs[d2] = chain[d2];
    *dfsDepth = levelCount + 1;
    if (anchorList && anchorCount) anchorList[(*anchorCount)++] = cur;
    return 1;
}

int rgTextParse(const u8 *buf, size_t len, RgHive *h, RgDiag *d)
{
    size_t pos = 0;
    size_t lineNo = 0;
    RgKey *lastAnchor = NULL;
    RgKey *dfs[REGF_PATH_LEVEL_MAX + 2];
    size_t dfsDepth = 0;
    RgKey *anchorList[1024];
    size_t anchorCount = 0;

    h->root = rgKeyNew("", 0);
    dfs[0] = h->root;
    dfsDepth = 1;

    if (len >= 3 && buf[0] == 0xEFu && buf[1] == 0xBBu && buf[2] == 0xBFu) {
        rgDiagSet(d, REG_REASON_HEADER,
                  "文件带 UTF-8 BOM；设计 §6.3 要求首行就是标识串（BOM 即不符）");
        return 0;
    }

    while (pos < len) {
        size_t start = pos;
        size_t end;
        const u8 *p;
        size_t n;

        while (pos < len && buf[pos] != '\n') pos++;
        end = pos;
        if (pos < len) pos++;               /* 跨过 '\n' */
        lineNo++;
        if (end > start && buf[end - 1] == '\r') end--;
        p = buf + start;
        n = end - start;
        while (n > 0 && rgIsSpace(p[n - 1])) n--;
        while (n > 0 && rgIsSpace(p[0])) { p++; n--; }

        if (lineNo == 1) {
            if (n != RG_TEXT_HEADER_BYTES || memcmp(p, RG_TEXT_HEADER, n) != 0) {
                rgDiagSet(d, REG_REASON_HEADER,
                          "首行必须且只能是 `%s`（实际 %lu 字节）",
                          RG_TEXT_HEADER, (unsigned long)n);
                return 0;
            }
            continue;
        }
        if (n == 0) continue;
        if (p[0] == ';') continue;
        if (p[0] == '[') {
            if (anchorCount >= 1024) {
                rgDiagSet(d, REG_REASON_ANCHOR, "锚点超过 1024 个");
                return 0;
            }
            if (!rgParseAnchorLine(p, n, h, dfs, &dfsDepth, anchorList, &anchorCount, d))
                return 0;
            lastAnchor = dfs[dfsDepth - 1];
        } else if (p[0] == '"') {
            if (!lastAnchor) {
                rgDiagSet(d, REG_REASON_VALUE, "值行出现在任何锚点之前");
                return 0;
            }
            if (!rgParseValueLine(p, n, lastAnchor, d)) return 0;
        } else {
            rgDiagSet(d, REG_REASON_LINE,
                      "第 %lu 行既不是注释、空行、锚点，也不是值行",
                      (unsigned long)lineNo);
            return 0;
        }
    }
    if (lineNo == 0) {
        rgDiagSet(d, REG_REASON_HEADER, "文件为空：首行必须是 `%s`", RG_TEXT_HEADER);
        return 0;
    }
    if (h->root->kidCount == 0) {
        rgDiagSet(d, REG_REASON_ANCHOR, "没有任何 `[...]` 锚点：hive 里没有键");
        return 0;
    }
    /* 文本锚点顺序是否为规范前序（DFS）。不是也不影响产物（产物只由树的
     * 子键序/值序决定，dump 一律按前序输出），但要显式提示，绝不静默重排。 */
    {
        size_t total = rgKeyFlatten(h->root, NULL, 0);
        RgKey **order = (RgKey **)rgAlloc(sizeof(RgKey *) * (total ? total : 1));
        size_t a, k;
        long prev = -1;
        int canonical = 1;
        rgKeyFlatten(h->root, order, total);
        for (a = 0; a < anchorCount; a++) {
            long idx = -1;
            for (k = 0; k < total; k++) {
                if (order[k] == anchorList[a]) { idx = (long)k; break; }
            }
            if (idx < 0 || idx <= prev) { canonical = 0; break; }
            prev = idx;
        }
        free(order);
        if (!canonical) {
            rgWarn("锚点顺序不是规范前序（DFS）：dump 会按规范顺序重排，"
                   "compile → dump → compile 仍然逐字节稳定");
        }
    }
    return 1;
}

/* ---------------------------------------------------------------------------
 * 打印
 * ------------------------------------------------------------------------- */

static int rgPathSearch(const RgKey *cur, const RgKey *target,
                        const char *prefix, size_t prefixLen,
                        char *out, size_t cap)
{
    size_t i;
    for (i = 0; i < cur->kidCount; i++) {
        const RgKey *kid = cur->kids[i];
        size_t need = prefixLen + 1 + kid->nameLen;
        char sep = (prefixLen == 5u) ? (char)REG_SEP_ROOT : (char)REG_SEP_LEVEL;
        char buf[REGF_PATH_MAX_BYTES];
        if (need >= sizeof(buf) || need >= cap) return 0;
        memcpy(buf, prefix, prefixLen);
        buf[prefixLen] = sep;
        memcpy(buf + prefixLen + 1, kid->name, kid->nameLen);
        buf[need] = 0;
        if (kid == target) {
            memcpy(out, buf, need + 1);
            return 1;
        }
        if (rgPathSearch(kid, target, buf, need, out, cap)) return 1;
    }
    return 0;
}

size_t rgPathRender(const RgKey *key, const RgKey *hiveRoot, char *out, size_t cap)
{
    size_t i;
    if (key == hiveRoot) { out[0] = 0; return 0; }
    for (i = 0; i < hiveRoot->kidCount; i++) {
        const RgKey *rootKey = hiveRoot->kids[i];
        if (rootKey == key) {
            if (cap < 6) return 0;
            memcpy(out, rootKey->name, 5);
            out[5] = 0;
            return 5;
        }
        if (rgPathSearch(rootKey, key, rootKey->name, rootKey->nameLen, out, cap)) {
            return strlen(out);
        }
    }
    return 0;
}

int rgTextPrint(FILE *out, const RgHive *h, RgDiag *d)
{
    RgKey **order;
    size_t count, i, j;
    char path[REGF_PATH_MAX_BYTES];

    count = rgKeyFlatten(h->root, NULL, 0);
    order = (RgKey **)rgAlloc(sizeof(RgKey *) * (count ? count : 1));
    rgKeyFlatten(h->root, order, count);

    fputs(RG_TEXT_HEADER "\n", out);
    for (i = 0; i < count; i++) {
        RgKey *k = order[i];
        if (k == h->root) continue;
        if (rgPathRender(k, h->root, path, sizeof(path)) == 0) {
            free(order);
            rgDiagSet(d, REG_REASON_PATH_FORM, "无法渲染键路径（键名异常）");
            return 0;
        }
        fputc('\n', out);
        fprintf(out, "[%s]\n", path);
        for (j = 0; j < k->valCount; j++) {
            RgValue *v = k->vals[j];
            size_t b;
            if (v->type == REG_TYPE_TEXT) {
                fputc('"', out);
                for (b = 0; b < v->nameLen; b++) {
                    u8 c = (u8)v->name[b];
                    if (c == '\\' || c == '"') fputc('\\', out);
                    fputc((int)c, out);
                }
                fputs("\"=\"", out);
                for (b = 0; b < v->size; b++) {
                    u8 c = v->data[b];
                    if (c < 0x20u || c == 0x7Fu) {
                        free(order);
                        rgDiagSet(d, REG_REASON_TEXT_BYTES,
                                  "文本值 `%.*s` 第 %lu 字节 0x%02X 是控制字符："
                                  "行式排版无法稳定往返（GAP-9）",
                                  (int)v->nameLen, v->name, (unsigned long)b, (unsigned)c);
                        return 0;
                    }
                    if (c == '\\' || c == '"') fputc('\\', out);
                    fputc((int)c, out);
                }
                fputs("\"\n", out);
                continue;
            }
            fputc('"', out);
            for (b = 0; b < v->nameLen; b++) {
                u8 c = (u8)v->name[b];
                if (c == '\\' || c == '"') fputc('\\', out);
                fputc((int)c, out);
            }
            fputs("\"=", out);
            if (v->type == REG_TYPE_INT32) {
                u32 x = rgGetU32(v->data, 0);
                fprintf(out, "dword:%08X\n", (unsigned)x);
            } else if (v->type == REG_TYPE_INT64) {
                fprintf(out, "hex(b):");
                for (b = 0; b < v->size; b++) fprintf(out, "%s%02X", b ? "," : "", v->data[b]);
                fputc('\n', out);
            } else if (v->type == REG_TYPE_AETHELID) {
                fprintf(out, "hex(10):");
                for (b = 0; b < v->size; b++) fprintf(out, "%s%02X", b ? "," : "", v->data[b]);
                fputc('\n', out);
            } else if (v->type == REG_TYPE_SLICE) {
                fprintf(out, "hex(11):");
                for (b = 0; b < v->size; b++) fprintf(out, "%s%02X", b ? "," : "", v->data[b]);
                fputc('\n', out);
            } else if (v->type == REG_TYPE_BYTES) {
                fprintf(out, "hex:");
                for (b = 0; b < v->size; b++) fprintf(out, "%s%02X", b ? "," : "", v->data[b]);
                fputc('\n', out);
            } else {
                free(order);
                rgDiagSet(d, REG_REASON_TYPE_CODE, "未定义类型码 0x%04X", (unsigned)v->type);
                return 0;
            }
        }
    }
    free(order);
    return 1;
}
