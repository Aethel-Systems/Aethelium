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
/* regmodel.c -- 键树模型与规范路径语法（regtool 与运行期同一套判定规则） */

#include "reg/regmodel.h"

const char *const REG_ROOT_NAMES[REG_ROOT_COUNT] = {
    "AESYS", "AEUSR", "AEAPP", "AEHDW", "AENEX"
};

RgKey *rgKeyNew(const char *name, size_t nameLen)
{
    RgKey *k = (RgKey *)rgAlloc(sizeof(RgKey));
    k->name = rgStrndup(name ? name : "", nameLen);
    k->nameLen = nameLen;
    k->flags = 0;
    k->kids = NULL; k->kidCount = 0; k->kidCap = 0;
    k->vals = NULL; k->valCount = 0; k->valCap = 0;
    k->cellOff = 0; k->subkeyListOff = 0; k->valueListOff = 0;
    k->fromText = 0;
    return k;
}

RgValue *rgValueNew(const char *name, size_t nameLen, u32 type,
                    const u8 *data, size_t size)
{
    RgValue *v = (RgValue *)rgAlloc(sizeof(RgValue));
    v->name = rgStrndup(name ? name : "", nameLen);
    v->nameLen = nameLen;
    v->type = type;
    v->size = size;
    v->data = (u8 *)rgAlloc(size + 1);
    if (size) memcpy(v->data, data, size);
    v->data[size] = 0;
    v->cellOff = 0;
    return v;
}

RgKey *rgKeyFindChild(const RgKey *k, const char *name, size_t nameLen)
{
    size_t i;
    for (i = 0; i < k->kidCount; i++) {
        RgKey *c = k->kids[i];
        if (c->nameLen == nameLen && memcmp(c->name, name, nameLen) == 0)
            return c;
    }
    return NULL;
}

RgKey *rgKeyAddChild(RgKey *parent, RgKey *child)
{
    if (parent->kidCount == parent->kidCap) {
        parent->kidCap = parent->kidCap ? parent->kidCap * 2 : 8;
        parent->kids = (RgKey **)rgRealloc(parent->kids,
                                           parent->kidCap * sizeof(RgKey *));
    }
    parent->kids[parent->kidCount++] = child;
    return child;
}

RgValue *rgValueFind(const RgKey *k, const char *name, size_t nameLen)
{
    size_t i;
    for (i = 0; i < k->valCount; i++) {
        RgValue *v = k->vals[i];
        if (v->nameLen == nameLen && memcmp(v->name, name, nameLen) == 0)
            return v;
    }
    return NULL;
}

void rgValueAdd(RgKey *k, RgValue *v)
{
    if (k->valCount == k->valCap) {
        k->valCap = k->valCap ? k->valCap * 2 : 8;
        k->vals = (RgValue **)rgRealloc(k->vals, k->valCap * sizeof(RgValue *));
    }
    k->vals[k->valCount++] = v;
}

void rgKeyFree(RgKey *k)
{
    size_t i;
    if (!k) return;
    for (i = 0; i < k->kidCount; i++) rgKeyFree(k->kids[i]);
    for (i = 0; i < k->valCount; i++) {
        free(k->vals[i]->name);
        free(k->vals[i]->data);
        free(k->vals[i]);
    }
    free(k->kids);
    free(k->vals);
    free(k->name);
    free(k);
}

void rgHiveFree(RgHive *h)
{
    if (!h) return;
    rgKeyFree(h->root);
    h->root = NULL;
}

/* ---------------------------------------------------------------------------
 * 规范路径语法
 * ------------------------------------------------------------------------- */

static int rgByteOkForName(u8 c)
{
    if (c < 0x21u || c > 0x7Eu) return 0;               /* 控制字符 / 空格 / 非 ASCII */
    if (c == REG_SEP_ROOT || c == REG_SEP_LEVEL || c == REG_SEP_VALUE) return 0;
    if (c == '/' || c == '\\') return 0;
    if (c == '_') return 0;                              /* 命名纪律：禁止下划线 */
    return 1;
}

int rgNameCheck(const char *name, size_t len, RgDiag *d)
{
    size_t i;
    if (len == 0) {
        rgDiagSet(d, REG_REASON_PATH_LEVEL, "名字为空");
        return 0;
    }
    if (len > REGF_NAME_MAX_BYTES) {
        rgDiagSet(d, REG_REASON_NAME_LEN, "名字 %lu 字节，超过上限 %u",
                  (unsigned long)len, (unsigned)REGF_NAME_MAX_BYTES);
        return 0;
    }
    for (i = 0; i < len; i++) {
        if (!rgByteOkForName((u8)name[i])) {
            rgDiagSet(d, REG_REASON_NAME_BYTES,
                      "名字第 %lu 字节 0x%02X 非法（允许 0x21..0x7E，且不含 > - : / \\ _）",
                      (unsigned long)i, (unsigned)(u8)name[i]);
            return 0;
        }
    }
    return 1;
}

int rgPathCheck(const char *path, size_t len, int allowValue, RgDiag *d)
{
    size_t i;
    int rootIdx = -1;
    size_t pos;
    size_t nameStart;
    int sawValue = 0;
    size_t levels = 1;

    if (!path) {
        rgDiagSet(d, REG_REASON_PATH_FORM, "路径为空指针");
        return 0;
    }
    if (len < 5 || len >= REGF_PATH_MAX_BYTES) {
        rgDiagSet(d, REG_REASON_PATH_BYTES, "路径 %lu 字节，合法区间 [5,%u)",
                  (unsigned long)len, (unsigned)REGF_PATH_MAX_BYTES);
        return 0;
    }
    /* 1. 根键：严格 5 个字符，且必须是五大主权根键之一（小写不参与） */
    for (i = 0; i < REG_ROOT_COUNT; i++) {
        if (memcmp(path, REG_ROOT_NAMES[i], 5) == 0) { rootIdx = (int)i; break; }
    }
    if (rootIdx < 0) {
        rgDiagSet(d, REG_REASON_PATH_ROOT,
                  "前 5 字节不是五大主权根键之一（AESYS/AEUSR/AEAPP/AEHDW/AENEX）");
        return 0;
    }
    if (len == 5) return 1;   /* 裸根键：合法（锚点 [AESYS] 与 reg/key/open("AESYS")） */
    /* 2. 根键切入符 */
    if ((u8)path[5] != (u8)REG_SEP_ROOT) {
        rgDiagSet(d, REG_REASON_PATH_FORM, "第 6 字节必须是根键切入符 '>'");
        return 0;
    }
    if ((u8)path[6] == (u8)REG_SEP_ROOT) {
        rgDiagSet(d, REG_REASON_PATH_FORM, "根键切入符连续出现（歧义写法）");
        return 0;
    }
    /* 3. 键名与（可选）值名 */
    pos = 6;
    nameStart = pos;
    while (pos < len) {
        u8 c = (u8)path[pos];
        if (c == (u8)REG_SEP_ROOT || c == '/' || c == '\\') {
            rgDiagSet(d, REG_REASON_PATH_FORM,
                      "第 %lu 字节 0x%02X 非法：只允许 '>' 一次、'-' 递进、':' 定位值",
                      (unsigned long)pos, (unsigned)c);
            return 0;
        }
        if (c == (u8)REG_SEP_LEVEL) {
            levels++;
            if (levels > REGF_PATH_LEVEL_MAX) {
                rgDiagSet(d, REG_REASON_PATH_LEVEL, "层级超过上限 %u",
                          (unsigned)REGF_PATH_LEVEL_MAX);
                return 0;
            }
            if (!rgNameCheck(path + nameStart, pos - nameStart, d)) return 0;
            nameStart = pos + 1;
            if (nameStart >= len) {
                rgDiagSet(d, REG_REASON_PATH_LEVEL, "路径以 '-' 结尾（空名）");
                return 0;
            }
            if ((u8)path[nameStart] == (u8)REG_SEP_LEVEL) {
                rgDiagSet(d, REG_REASON_PATH_LEVEL, "出现连续 '-'（空名）");
                return 0;
            }
            pos++;
            continue;
        }
        if (c == (u8)REG_SEP_VALUE) {
            if (sawValue) {
                rgDiagSet(d, REG_REASON_PATH_VALUE, "出现第二个 ':'（歧义写法）");
                return 0;
            }
            if (!rgNameCheck(path + nameStart, pos - nameStart, d)) return 0;
            sawValue = 1;
            nameStart = pos + 1;
            if (nameStart >= len) {
                rgDiagSet(d, REG_REASON_PATH_VALUE, "路径以 ':' 结尾（空值名）");
                return 0;
            }
            pos++;
            continue;
        }
        pos++;
    }
    if (!rgNameCheck(path + nameStart, len - nameStart, d)) return 0;
    if (sawValue && !allowValue) {
        rgDiagSet(d, REG_REASON_PATH_VALUE,
                  "本入口只接受键路径；':' 属于值定位（请用 reg/value/* 入口）");
        return 0;
    }
    return 1;
}

/* 把 path（已通过 rgPathCheck）解析成键；返回键 cell 偏移以外的模型指针 */
RgKey *rgPathOpen(const RgHive *h, const char *path, size_t len, RgDiag *d)
{
    size_t pos, nameStart;
    int rootIdx = -1;
    size_t i;
    RgKey *cur;

    if (!rgPathCheck(path, len, 0, d)) return NULL;
    for (i = 0; i < REG_ROOT_COUNT; i++) {
        if (memcmp(path, REG_ROOT_NAMES[i], 5) == 0) { rootIdx = (int)i; break; }
    }
    cur = rgKeyFindChild(h->root, REG_ROOT_NAMES[rootIdx], 5);
    if (!cur) {
        rgDiagSet(d, REG_REASON_NOT_FOUND, "根键 %s 不存在", REG_ROOT_NAMES[rootIdx]);
        return NULL;
    }
    if (len == 5) return cur;   /* 裸根键 */
    pos = 6;
    nameStart = pos;
    while (pos <= len) {
        if (pos == len || (u8)path[pos] == (u8)REG_SEP_LEVEL) {
            RgKey *next = rgKeyFindChild(cur, path + nameStart, pos - nameStart);
            if (!next) {
                rgDiagSet(d, REG_REASON_NOT_FOUND, "子键不存在：%.*s",
                          (int)(pos - nameStart), path + nameStart);
                return NULL;
            }
            cur = next;
            nameStart = pos + 1;
        }
        pos++;
    }
    return cur;
}

static void rgFlattenInto(const RgKey *k, RgKey **out, size_t cap, size_t *cursor)
{
    size_t i;
    if (*cursor < cap) out[*cursor] = (RgKey *)k;
    (*cursor)++;
    for (i = 0; i < k->kidCount; i++) rgFlattenInto(k->kids[i], out, cap, cursor);
}

size_t rgKeyFlatten(const RgKey *root, RgKey **out, size_t cap)
{
    size_t cursor = 0;
    rgFlattenInto(root, out, cap, &cursor);
    return cursor;
}
