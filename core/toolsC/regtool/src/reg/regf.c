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
/* regf.c -- `regf` 二进制的写出与全量校验（宿主侧权威实现）
 *
 * 与运行期同源：AethelOS/Complete/src/DMKkernel/reg/Registry.ae 逐条实现同一批
 * 不变式。任何不符都返回具体 reason（见 include/regf_layout.h 的 REG_REASON_*），
 * 绝不返回"看起来能用"的结果。
 */

#include "reg/regf.h"

/* ---------------------------------------------------------------------------
 * 1. 布局计划与写出
 * ------------------------------------------------------------------------- */

typedef enum RgCellKind {
    RG_CELL_KEY = 1,
    RG_CELL_SUBKEYS = 2,
    RG_CELL_VALUES = 3,
    RG_CELL_VALUE = 4,
    RG_CELL_FREE = 5
} RgCellKind;

typedef struct RgPlan {
    RgCellKind kind;
    size_t     bytes;      /* cell 总字节（含 4 字节 size 字段） */
    RgKey     *key;        /* kind = KEY / SUBKEYS / VALUES */
    RgValue   *val;        /* kind = VALUE */
    u64        off;
} RgPlan;

static size_t rgKeyCellBytes(const RgKey *k)
{
    return rgAlign8((size_t)REGF_KEY_FIXED_BYTES + k->nameLen);
}

/* 表 cell 的总字节 = 4（自身 size）+ 8（count+reserved）+ 8×count。
 * （**不含**那 4 字节会把后继 cell 的 size 字段写坏 —— 这类错误靠三方差分发现。） */
static size_t rgListCellBytes(size_t count)
{
    return rgAlign8((size_t)REGF_CELL_SIZE_BYTES + (size_t)REGF_LIST_HEADER_BYTES +
                    count * REGF_LIST_ENTRY_BYTES);
}

static size_t rgValueCellBytes(const RgValue *v)
{
    return rgAlign8((size_t)REGF_VAL_FIXED_BYTES + v->nameLen + v->size);
}

/* 确定性 PRNG：**只**用于空闲 cell 的载荷填充（--seed 严格决定这些字节）；
 * 任何字段都不来自它。 */
static u8 rgSeedByte(u64 *state)
{
    u64 x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return (u8)((x >> 24) & 0xFFu);
}

int rgHiveEmit(const RgHive *h, u8 **out, size_t *outLen, u64 seed, RgDiag *d)
{
    RgKey **keys = NULL;
    size_t keyCount = 0;
    RgPlan *plan = NULL, *final = NULL;
    size_t planCount = 0, finalCount = 0, finalCap = 0;
    size_t i, j;
    u8 *buf = NULL;
    size_t off, usedBytes;
    u32 typeCodes = 0;

    if (!h || !h->root) {
        rgDiagSet(d, REG_REASON_RANGE, "模型为空");
        return 0;
    }
    keyCount = rgKeyFlatten(h->root, NULL, 0);
    if (keyCount == 0 || keyCount > RG_KEY_MAX) {
        rgDiagSet(d, REG_REASON_TREE_DEEP, "键数 %lu 超出上限 %u",
                  (unsigned long)keyCount, (unsigned)RG_KEY_MAX);
        return 0;
    }
    keys = (RgKey **)rgAlloc(sizeof(RgKey *) * keyCount);
    rgKeyFlatten(h->root, keys, keyCount);

    plan = (RgPlan *)rgAlloc(sizeof(RgPlan) * (keyCount * 3 + RG_VALUE_MAX + 4));
    /* 顺序固定 = 可复现：键（DFS 前序）→ 子键表 → 值表 → 值 cell。
     * 根键在最前，因此第一个 cell 就是 hive 根键 cell。 */
    for (i = 0; i < keyCount; i++) {
        plan[planCount].kind = RG_CELL_KEY;
        plan[planCount].bytes = rgKeyCellBytes(keys[i]);
        plan[planCount].key = keys[i];
        plan[planCount].val = NULL;
        plan[planCount].off = 0;
        planCount++;
    }
    for (i = 0; i < keyCount; i++) {
        if (!keys[i]->kidCount) continue;
        if (keys[i]->kidCount > REGF_LIST_MAX_ENTRIES) {
            rgDiagSet(d, REG_REASON_LIST_COUNT, "子键数 %lu 超出单页上限 %u",
                      (unsigned long)keys[i]->kidCount, (unsigned)REGF_LIST_MAX_ENTRIES);
            goto fail;
        }
        plan[planCount].kind = RG_CELL_SUBKEYS;
        plan[planCount].bytes = rgListCellBytes(keys[i]->kidCount);
        plan[planCount].key = keys[i];
        plan[planCount].val = NULL;
        plan[planCount].off = 0;
        planCount++;
    }
    for (i = 0; i < keyCount; i++) {
        if (!keys[i]->valCount) continue;
        if (keys[i]->valCount > REGF_LIST_MAX_ENTRIES) {
            rgDiagSet(d, REG_REASON_LIST_COUNT, "值数 %lu 超出单页上限 %u",
                      (unsigned long)keys[i]->valCount, (unsigned)REGF_LIST_MAX_ENTRIES);
            goto fail;
        }
        plan[planCount].kind = RG_CELL_VALUES;
        plan[planCount].bytes = rgListCellBytes(keys[i]->valCount);
        plan[planCount].key = keys[i];
        plan[planCount].val = NULL;
        plan[planCount].off = 0;
        planCount++;
    }
    for (i = 0; i < keyCount; i++) {
        for (j = 0; j < keys[i]->valCount; j++) {
            RgValue *v = keys[i]->vals[j];
            if (v->size > REGF_MAX_VALUE_BYTES) {
                rgDiagSet(d, REG_REASON_SIZE_BIG, "值 %lu 字节超出上限 %u（GAP-7：不跨页）",
                          (unsigned long)v->size, (unsigned)REGF_MAX_VALUE_BYTES);
                goto fail;
            }
            plan[planCount].kind = RG_CELL_VALUE;
            plan[planCount].bytes = rgValueCellBytes(v);
            plan[planCount].key = keys[i];
            plan[planCount].val = v;
            plan[planCount].off = 0;
            planCount++;
        }
    }

    /* 放置：cell 不跨页；页内余量与末页余量都写成**显式空闲 cell**，
     * 使 [0x1000, hive/size) 被 cell 精确铺满（这是读取器的结构不变式）。 */
    finalCap = planCount * 2 + 8;
    final = (RgPlan *)rgAlloc(sizeof(RgPlan) * finalCap);
    off = REGF_CELL_FIRST;
    for (i = 0; i < planCount; i++) {
        size_t pageEnd = ((off / REGF_PAGE) + 1) * REGF_PAGE;
        if (off + plan[i].bytes > pageEnd) {
            size_t pad = pageEnd - off;
            if (pad < REGF_CELL_MIN_BYTES || pad % REGF_CELL_ALIGN != 0) {
                rgDiagSet(d, REG_REASON_TILING, "页内余量 %lu 不是一个合法空闲 cell",
                          (unsigned long)pad);
                goto fail;
            }
            final[finalCount].kind = RG_CELL_FREE;
            final[finalCount].bytes = pad;
            final[finalCount].key = NULL;
            final[finalCount].val = NULL;
            final[finalCount].off = off;
            finalCount++;
            off = pageEnd;
        }
        plan[i].off = off;
        final[finalCount] = plan[i];
        finalCount++;
        off += plan[i].bytes;
    }
    if (off % REGF_PAGE != 0) {
        size_t pad = REGF_PAGE - (off % REGF_PAGE);
        final[finalCount].kind = RG_CELL_FREE;
        final[finalCount].bytes = pad;
        final[finalCount].key = NULL;
        final[finalCount].val = NULL;
        final[finalCount].off = off;
        finalCount++;
        off += pad;
    }
    usedBytes = off;                    /* hive/size：>= 8192 且是 4096 的倍数 */
    if (usedBytes < (size_t)REGF_PAGE * 2u) {
        size_t pad = (size_t)REGF_PAGE * 2u - usedBytes;
        final[finalCount].kind = RG_CELL_FREE;
        final[finalCount].bytes = pad;
        final[finalCount].key = NULL;
        final[finalCount].val = NULL;
        final[finalCount].off = usedBytes;
        finalCount++;
        usedBytes += pad;
    }
    if (finalCount > finalCap) {
        rgDiagSet(d, REG_REASON_TILING, "cell 计划溢出");
        goto fail;
    }

    buf = (u8 *)rgAlloc(usedBytes);
    memcpy(buf + REGF_OFF_MAGIC, REGF_MAGIC_BYTES, 4);
    rgPutU32(buf, REGF_OFF_VERSION, REGF_VERSION);
    rgPutU64(buf, REGF_OFF_ROOT_CELL, final[0].off);
    rgPutU64(buf, REGF_OFF_HIVE_SIZE, (u64)usedBytes);

    /* 先写全部 size 字段（含空闲 cell 的 bit31），再填载荷 */
    {
        u64 prng = seed ? seed : 1u;
        int seeded = seed ? 1 : 0;
        for (i = 0; i < finalCount; i++) {
            if (final[i].kind == RG_CELL_FREE) {
                rgPutU32(buf, final[i].off,
                         (u32)final[i].bytes | REGF_CELL_FREE_BIT);
                if (seeded) {
                    size_t b;
                    for (b = 4; b < final[i].bytes; b++) buf[final[i].off + b] = rgSeedByte(&prng);
                }
            } else {
                rgPutU32(buf, final[i].off, (u32)final[i].bytes);
            }
        }
    }
    for (i = 0; i < finalCount; i++) {
        RgPlan *c = &final[i];
        if (c->kind == RG_CELL_KEY) {
            RgKey *k = c->key;
            size_t p = c->off + REGF_CELL_SIZE_BYTES;
            rgPutU16(buf, p + REGF_KEY_OFF_FLAGS, k->flags);
            rgPutU16(buf, p + REGF_KEY_OFF_NAME_LEN, (u16)k->nameLen);
            if (k->nameLen) memcpy(buf + p + REGF_KEY_OFF_NAME, k->name, k->nameLen);
            k->cellOff = c->off;
        } else if (c->kind == RG_CELL_SUBKEYS) {
            RgKey *k = c->key;
            size_t p = c->off + REGF_CELL_SIZE_BYTES;
            rgPutU32(buf, p + REGF_LIST_OFF_COUNT, (u32)k->kidCount);
            rgPutU32(buf, p + REGF_LIST_OFF_RESERVED, 0);
            k->subkeyListOff = c->off;
        } else if (c->kind == RG_CELL_VALUES) {
            RgKey *k = c->key;
            size_t p = c->off + REGF_CELL_SIZE_BYTES;
            rgPutU32(buf, p + REGF_LIST_OFF_COUNT, (u32)k->valCount);
            rgPutU32(buf, p + REGF_LIST_OFF_RESERVED, 0);
            k->valueListOff = c->off;
        } else if (c->kind == RG_CELL_VALUE) {
            RgValue *v = c->val;
            size_t p = c->off + REGF_CELL_SIZE_BYTES;
            rgPutU32(buf, p + REGF_VAL_OFF_TYPE, v->type);
            rgPutU32(buf, p + REGF_VAL_OFF_SIZE, (u32)v->size);
            rgPutU16(buf, p + REGF_VAL_OFF_NAME_LEN, (u16)v->nameLen);
            if (v->nameLen) memcpy(buf + p + REGF_VAL_OFF_NAME, v->name, v->nameLen);
            if (v->size) memcpy(buf + p + REGF_VAL_OFF_NAME + v->nameLen, v->data, v->size);
            v->cellOff = c->off;
            typeCodes |= (1u << (v->type & 31u));
        }
    }
    /* 回填：键 cell 的两个表偏移 + 两个表里的 cell 偏移 */
    for (i = 0; i < finalCount; i++) {
        RgPlan *c = &final[i];
        if (c->kind == RG_CELL_KEY) {
            RgKey *k = c->key;
            size_t p = c->off + REGF_CELL_SIZE_BYTES + REGF_KEY_OFF_NAME + k->nameLen;
            rgPutU64(buf, p, k->subkeyListOff);
            rgPutU64(buf, p + 8, k->valueListOff);
        } else if (c->kind == RG_CELL_SUBKEYS) {
            RgKey *k = c->key;
            size_t p = c->off + REGF_CELL_SIZE_BYTES + REGF_LIST_OFF_ENTRIES;
            for (j = 0; j < k->kidCount; j++) rgPutU64(buf, p + j * 8, k->kids[j]->cellOff);
        } else if (c->kind == RG_CELL_VALUES) {
            RgKey *k = c->key;
            size_t p = c->off + REGF_CELL_SIZE_BYTES + REGF_LIST_OFF_ENTRIES;
            for (j = 0; j < k->valCount; j++) rgPutU64(buf, p + j * 8, k->vals[j]->cellOff);
        }
    }
    rgPutU32(buf, REGF_OFF_TYPE_CODES, typeCodes);
    {
        u8 *scratch = (u8 *)rgAlloc(REGF_HDR_BYTES);
        u32 sum = rgBlockChecksumField(buf, REGF_HDR_BYTES, REGF_OFF_CHECKSUM, scratch);
        free(scratch);
        rgPutU32(buf, REGF_OFF_CHECKSUM, sum);   /* D-66：字段置 0 → 整块哈希 */
    }

    free(plan);
    free(final);
    free(keys);
    *out = buf;
    *outLen = usedBytes;
    return 1;

fail:
    free(plan);
    free(final);
    free(keys);
    return 0;
}

/* ---------------------------------------------------------------------------
 * 2. 全量校验（verify / dump 共用）
 * ------------------------------------------------------------------------- */

typedef struct RgCellRef {
    u64 off;
    u32 bytes;
    int free;
    int kind;          /* 0 未引用 / 1 键 / 2 子键表 / 3 值表 / 4 值 */
} RgCellRef;

typedef struct RgCtx {
    const u8 *buf;
    size_t len;
    RgCellRef *cells;
    size_t cellCount;
} RgCtx;

static RgCellRef *rgCellFind(RgCtx *c, u64 off)
{
    size_t i;
    for (i = 0; i < c->cellCount; i++) {
        if (c->cells[i].off == off) return &c->cells[i];
    }
    return NULL;
}

static int rgCellUse(RgCtx *c, u64 off, size_t needBytes, int kind, RgDiag *d)
{
    RgCellRef *r;
    if (off == 0 || off % REGF_CELL_ALIGN != 0 || off < REGF_CELL_FIRST || off >= c->len) {
        rgDiagSet(d, REG_REASON_CELL_REF, "cell 偏移 0x%llX 不合法",
                  (unsigned long long)off);
        return 0;
    }
    r = rgCellFind(c, off);
    if (!r) {
        rgDiagSet(d, REG_REASON_CELL_REF, "cell 偏移 0x%llX 不在任何 cell 起址上",
                  (unsigned long long)off);
        return 0;
    }
    if (r->free) {
        rgDiagSet(d, REG_REASON_CELL_FREE, "cell 0x%llX 是空闲 cell 却被引用",
                  (unsigned long long)off);
        return 0;
    }
    if ((size_t)r->bytes < needBytes || r->bytes < REGF_CELL_MIN_BYTES) {
        rgDiagSet(d, REG_REASON_CELL_SIZE,
                  "cell 0x%llX 只有 %u 字节，装不下 %lu 字节载荷",
                  (unsigned long long)off, (unsigned)r->bytes, (unsigned long)needBytes);
        return 0;
    }
    if (r->kind != 0) {
        rgDiagSet(d, REG_REASON_CELL_REF, "cell 0x%llX 被重复引用（%d → %d）",
                  (unsigned long long)off, r->kind, kind);
        return 0;
    }
    r->kind = kind;
    return 1;
}

static int rgNameOkBytes(const u8 *p, size_t n, RgDiag *d)
{
    size_t i;
    if (n > REGF_NAME_MAX_BYTES) {
        rgDiagSet(d, REG_REASON_NAME_LEN, "名字 %lu 字节超过上限 %u",
                  (unsigned long)n, (unsigned)REGF_NAME_MAX_BYTES);
        return 0;
    }
    for (i = 0; i < n; i++) {
        u8 ch = p[i];
        if (ch < 0x21u || ch > 0x7Eu || ch == REG_SEP_ROOT || ch == REG_SEP_LEVEL ||
            ch == REG_SEP_VALUE || ch == '/' || ch == '\\' || ch == '_') {
            rgDiagSet(d, REG_REASON_NAME_BYTES, "名字第 %lu 字节 0x%02X 非法",
                      (unsigned long)i, (unsigned)ch);
            return 0;
        }
    }
    return 1;
}

static int rgTypeWidthOk(u32 type, size_t size, RgDiag *d)
{
    switch (type) {
    case REG_TYPE_TEXT:
    case REG_TYPE_BYTES:
        return 1;
    case REG_TYPE_INT32:
        if (size == REG_TYPE_INT32_BYTES) return 1;
        break;
    case REG_TYPE_INT64:
        if (size == REG_TYPE_INT64_BYTES) return 1;
        break;
    case REG_TYPE_AETHELID:
        if (size == REG_TYPE_AETHELID_BYTES) return 1;
        break;
    case REG_TYPE_SLICE:
        if (size == REG_TYPE_SLICE_BYTES) return 1;
        break;
    default:
        rgDiagSet(d, REG_REASON_TYPE_CODE, "未定义类型码 0x%04X", (unsigned)type);
        return 0;
    }
    rgDiagSet(d, REG_REASON_TYPE_SIZE, "类型码 0x%04X 要求定宽，实际 %lu 字节",
              (unsigned)type, (unsigned long)size);
    return 0;
}

typedef struct RgPending {
    RgKey *parent;     /* 模型里的父键；NULL 表示 hive 根键 */
    u64    off;
} RgPending;

/* 根键集合的合法性。
 *
 * REG-LAYOUT/GAP-11：设计第二章把五大主权根键冻结为**全系统**的根集合（系统 Hive
 * 必须五个齐备），但设计 §4.1 的"应用私有 Hive"（`Data-/config.regf`）只承载该应用
 * 的子树，不可能五个齐备。因此本实现在**布局层**只要求：
 *   * 至少 1 个、至多 5 个根键；
 *   * 每个根键名必须是五大之一，且不得重复；
 *   * 根键（hive 根键的直接子键）必须带主权位；更深的键不得带。
 * 系统 Hive 是否"五个齐备"由上层（RegistryKeys 的自证与所有者裁定）判定，
 * 不在这里一刀切 —— 否则会把设计明文允许的应用私有 Hive 判成非法。 */
static int rgRootsValid(RgKey *root, RgDiag *d)
{
    size_t i, k;
    if (root->kidCount == 0 || root->kidCount > REG_ROOT_COUNT) {
        rgDiagSet(d, REG_REASON_ROOT_CELL, "hive 根键下有 %lu 个根键，合法区间 [1,%u]",
                  (unsigned long)root->kidCount, (unsigned)REG_ROOT_COUNT);
        return 0;
    }
    for (k = 0; k < root->kidCount; k++) {
        RgKey *c = root->kids[k];
        int known = 0;
        for (i = 0; i < REG_ROOT_COUNT; i++) {
            if (c->nameLen == 5 && memcmp(c->name, REG_ROOT_NAMES[i], 5) == 0) { known = 1; break; }
        }
        if (!known) {
            rgDiagSet(d, REG_REASON_ROOT_CELL, "根键 `%.*s` 不是五大主权根键之一",
                      (int)c->nameLen, c->name);
            return 0;
        }
        for (i = 0; i < k; i++) {
            if (c->nameLen == root->kids[i]->nameLen &&
                memcmp(c->name, root->kids[i]->name, c->nameLen) == 0) {
                rgDiagSet(d, REG_REASON_DUP, "根键 `%.*s` 重复出现", (int)c->nameLen, c->name);
                return 0;
            }
        }
        if ((c->flags & REGF_KEY_FLAG_ROOT) == 0) {
            rgDiagSet(d, REG_REASON_ROOT_CELL, "根键 %.*s 的 flags 未置主权位",
                      (int)c->nameLen, c->name);
            return 0;
        }
    }
    return 1;
}

static int rgLoadWalk(RgCtx *c, RgHive *h, RgDiag *d)
{
    RgPending *stack = (RgPending *)rgAlloc(sizeof(RgPending) * (RG_KEY_MAX + 8));
    size_t sp = 0;

    stack[sp].parent = NULL;
    stack[sp].off = h->rootCellOff;
    sp++;

    while (sp > 0) {
        RgPending item = stack[--sp];
        const u8 *cell;
        const u8 *p;
        u16 flags, nameLen;
        u64 subOff, valOff;
        RgKey *key;
        size_t need;
        size_t i;

        if (h->keyCount >= RG_KEY_MAX) {
            free(stack);
            rgDiagSet(d, REG_REASON_TREE_LOOP, "键数超过上限 %u（疑似成环）",
                      (unsigned)RG_KEY_MAX);
            return 0;
        }
        {
            /* 先用最保守的固定宽度占位，读到名字后再复核 */
            RgCellRef *r = rgCellFind(c, item.off);
            if (!r || r->free) {
                free(stack);
                rgDiagSet(d, REG_REASON_CELL_REF, "键 cell 0x%llX 不是已用 cell",
                          (unsigned long long)item.off);
                return 0;
            }
            cell = c->buf + item.off;
            p = cell + REGF_CELL_SIZE_BYTES;
            nameLen = rgGetU16(p, REGF_KEY_OFF_NAME_LEN);
            need = (size_t)REGF_KEY_FIXED_BYTES + nameLen;
            if (!rgCellUse(c, item.off, need, 1, d)) { free(stack); return 0; }
        }
        flags = rgGetU16(p, REGF_KEY_OFF_FLAGS);
        if (!rgNameOkBytes(p + REGF_KEY_OFF_NAME, nameLen, d)) { free(stack); return 0; }
        subOff = rgGetU64(p, REGF_KEY_OFF_NAME + nameLen);
        valOff = rgGetU64(p, REGF_KEY_OFF_NAME + nameLen + 8);

        if (item.parent == NULL) {
            if (nameLen != 0) {
                free(stack);
                rgDiagSet(d, REG_REASON_ROOT_CELL, "hive 根键 cell 的名字必须为空");
                return 0;
            }
            if (flags != 0) {
                free(stack);
                rgDiagSet(d, REG_REASON_ROOT_CELL, "hive 根键 cell 的 flags 必须为 0");
                return 0;
            }
        } else if (nameLen == 0) {
            free(stack);
            rgDiagSet(d, REG_REASON_NAME_LEN, "非根键 cell 0x%llX 名字为空",
                      (unsigned long long)item.off);
            return 0;
        }
        if ((flags & ~REGF_KEY_FLAG_ROOT) != 0) {
            free(stack);
            rgDiagSet(d, REG_REASON_ROOT_CELL, "键 cell 0x%llX 的 flags=0x%04X 含未定义位",
                      (unsigned long long)item.off, (unsigned)flags);
            return 0;
        }
        if (item.parent != NULL && item.parent->cellOff == h->rootCellOff) {
            /* hive 根键的直接子键 = 主权根键 */
            if ((flags & REGF_KEY_FLAG_ROOT) == 0) {
                free(stack);
                rgDiagSet(d, REG_REASON_ROOT_CELL, "根键 %.*s 未置主权位",
                          (int)nameLen, (const char *)(p + REGF_KEY_OFF_NAME));
                return 0;
            }
        } else if (item.parent != NULL && (flags & REGF_KEY_FLAG_ROOT)) {
            free(stack);
            rgDiagSet(d, REG_REASON_ROOT_CELL, "非根键 %.*s 却带主权位",
                      (int)nameLen, (const char *)(p + REGF_KEY_OFF_NAME));
            return 0;
        }
        key = rgKeyNew((const char *)(p + REGF_KEY_OFF_NAME), nameLen);
        key->flags = flags;
        key->cellOff = item.off;
        key->subkeyListOff = subOff;
        key->valueListOff = valOff;
        if (item.parent == NULL) {
            h->root = key;
        } else {
            rgKeyAddChild(item.parent, key);
        }
        h->keyCount++;

        if (subOff != 0) {
            u32 count;
            size_t listNeed;
            if (!rgCellUse(c, subOff, REGF_LIST_OFF_ENTRIES, 2, d)) { free(stack); return 0; }
            count = rgGetU32(c->buf + subOff + REGF_CELL_SIZE_BYTES, REGF_LIST_OFF_COUNT);
            if (count > REGF_LIST_MAX_ENTRIES) {
                free(stack);
                rgDiagSet(d, REG_REASON_LIST_COUNT, "子键表 count=%u 超上限 %u",
                          (unsigned)count, (unsigned)REGF_LIST_MAX_ENTRIES);
                return 0;
            }
            listNeed = (size_t)REGF_CELL_SIZE_BYTES + (size_t)REGF_LIST_OFF_ENTRIES +
                       (size_t)count * REGF_LIST_ENTRY_BYTES;
            if (rgGetU32(c->buf + subOff, 0) < listNeed) {
                free(stack);
                rgDiagSet(d, REG_REASON_LIST_COUNT, "子键表 cell 装不下 %u 项", (unsigned)count);
                return 0;
            }
            if (rgGetU32(c->buf + subOff + REGF_CELL_SIZE_BYTES,
                         REGF_LIST_OFF_RESERVED) != 0) {
                free(stack);
                rgDiagSet(d, REG_REASON_CELL_REF, "子键表保留字段非 0");
                return 0;
            }
            for (i = count; i > 0; i--) {
                u64 childOff = rgGetU64(c->buf + subOff + REGF_CELL_SIZE_BYTES +
                                        REGF_LIST_OFF_ENTRIES + (i - 1) * 8, 0);
                RgCellRef *r = rgCellFind(c, childOff);
                if (!r) {
                    free(stack);
                    rgDiagSet(d, REG_REASON_CELL_REF, "子键表第 %lu 项偏移 0x%llX 不存在",
                              (unsigned long)(i - 1), (unsigned long long)childOff);
                    return 0;
                }
                if (r->free) {
                    free(stack);
                    rgDiagSet(d, REG_REASON_CELL_FREE, "子键表第 %lu 项指向空闲 cell",
                              (unsigned long)(i - 1));
                    return 0;
                }
                if (sp >= RG_KEY_MAX + 8) {
                    free(stack);
                    rgDiagSet(d, REG_REASON_TREE_DEEP, "键栈溢出");
                    return 0;
                }
                stack[sp].parent = key;
                stack[sp].off = childOff;
                sp++;
            }
        }
        if (valOff != 0) {
            u32 count;
            size_t listNeed;
            if (!rgCellUse(c, valOff, REGF_LIST_OFF_ENTRIES, 3, d)) { free(stack); return 0; }
            count = rgGetU32(c->buf + valOff + REGF_CELL_SIZE_BYTES, REGF_LIST_OFF_COUNT);
            if (count > REGF_LIST_MAX_ENTRIES) {
                free(stack);
                rgDiagSet(d, REG_REASON_LIST_COUNT, "值表 count=%u 超上限 %u",
                          (unsigned)count, (unsigned)REGF_LIST_MAX_ENTRIES);
                return 0;
            }
            listNeed = (size_t)REGF_CELL_SIZE_BYTES + (size_t)REGF_LIST_OFF_ENTRIES +
                       (size_t)count * REGF_LIST_ENTRY_BYTES;
            if (rgGetU32(c->buf + valOff, 0) < listNeed) {
                free(stack);
                rgDiagSet(d, REG_REASON_LIST_COUNT, "值表 cell 装不下 %u 项", (unsigned)count);
                return 0;
            }
            if (rgGetU32(c->buf + valOff + REGF_CELL_SIZE_BYTES,
                         REGF_LIST_OFF_RESERVED) != 0) {
                free(stack);
                rgDiagSet(d, REG_REASON_CELL_REF, "值表保留字段非 0");
                return 0;
            }
            for (i = 0; i < count; i++) {
                u64 vOff = rgGetU64(c->buf + valOff + REGF_CELL_SIZE_BYTES +
                                    REGF_LIST_OFF_ENTRIES + i * 8, 0);
                const u8 *vp;
                u32 type, vsize;
                u16 vnameLen;
                size_t vneed;
                if (h->valueCount >= RG_VALUE_MAX) {
                    free(stack);
                    rgDiagSet(d, REG_REASON_TREE_LOOP, "值数超过上限 %u",
                              (unsigned)RG_VALUE_MAX);
                    return 0;
                }
                if (!rgCellUse(c, vOff, REGF_VAL_FIXED_BYTES, 4, d)) { free(stack); return 0; }
                vp = c->buf + vOff + REGF_CELL_SIZE_BYTES;
                type = rgGetU32(vp, REGF_VAL_OFF_TYPE);
                vsize = rgGetU32(vp, REGF_VAL_OFF_SIZE);
                vnameLen = rgGetU16(vp, REGF_VAL_OFF_NAME_LEN);
                vneed = (size_t)REGF_VAL_FIXED_BYTES + vnameLen + vsize;
                if (!rgNameOkBytes(vp + REGF_VAL_OFF_NAME, vnameLen, d)) { free(stack); return 0; }
                if (!rgTypeWidthOk(type, vsize, d)) { free(stack); return 0; }
                if (rgGetU32(c->buf + vOff, 0) < vneed) {
                    free(stack);
                    rgDiagSet(d, REG_REASON_CELL_SIZE,
                              "值 cell 0x%llX 装不下 %lu 字节载荷",
                              (unsigned long long)vOff, (unsigned long)vneed);
                    return 0;
                }
                rgValueAdd(key, rgValueNew((const char *)(vp + REGF_VAL_OFF_NAME),
                                           vnameLen, type,
                                           vp + REGF_VAL_OFF_NAME + vnameLen, vsize));
                h->valueCount++;
                h->typeCodesActual |= (1u << (type & 31u));
            }
        }
    }
    free(stack);
    return 1;
}

int rgHiveLoad(const u8 *bytes, size_t len, RgHive *h, RgDiag *d)
{
    u8 *scratch = NULL;
    RgCtx ctx;
    size_t off, i;
    size_t used = 0, freeCells = 0;
    u64 hiveBytes, rootOff;
    u32 stored, actual;

    memset(h, 0, sizeof(*h));
    h->bytes = bytes;
    h->byteLen = len;

    if (!bytes || len < (size_t)REGF_PAGE * 2u) {
        rgDiagSet(d, REG_REASON_RANGE, "缓冲 %lu 字节，小于两个 hbin 的下限 %u",
                  (unsigned long)len, (unsigned)(REGF_PAGE * 2u));
        return 0;
    }
    if (memcmp(bytes + REGF_OFF_MAGIC, REGF_MAGIC_BYTES, 4) != 0) {
        rgDiagSet(d, REG_REASON_MAGIC,
                  "文件头 0x00 的 magic 不是 \"regf\"（实际 %02X%02X%02X%02X）",
                  bytes[0], bytes[1], bytes[2], bytes[3]);
        return 0;
    }
    h->version = rgGetU32(bytes, REGF_OFF_VERSION);
    if (h->version != REGF_VERSION) {
        rgDiagSet(d, REG_REASON_VERSION, "version=%u，本实现只认 %u",
                  (unsigned)h->version, (unsigned)REGF_VERSION);
        return 0;
    }
    hiveBytes = rgGetU64(bytes, REGF_OFF_HIVE_SIZE);
    h->hiveBytes = hiveBytes;
    if (hiveBytes != (u64)len || hiveBytes % REGF_PAGE != 0 ||
        hiveBytes < (u64)REGF_PAGE * 2u) {
        rgDiagSet(d, REG_REASON_HIVE_SIZE,
                  "hive/size=0x%llX 与缓冲长度 %lu 不符（必须是 >=8192 的 4096 倍数）",
                  (unsigned long long)hiveBytes, (unsigned long)len);
        return 0;
    }
    scratch = (u8 *)rgAlloc(REGF_HDR_BYTES);
    actual = rgBlockChecksumField(bytes, REGF_HDR_BYTES, REGF_OFF_CHECKSUM, scratch);
    free(scratch);
    h->checksumActual = actual;
    h->checksumStored = rgGetU32(bytes, REGF_OFF_CHECKSUM);
    if (actual != h->checksumStored) {
        rgDiagSet(d, REG_REASON_CHECKSUM,
                  "header/checksum 存 0x%08X，实算 0x%08X（字段置 0 后整块 4096 字节哈希）",
                  (unsigned)h->checksumStored, (unsigned)actual);
        return 0;
    }
    for (i = REGF_OFF_RESERVED; i < REGF_HDR_BYTES; i++) {
        if (bytes[i] != 0) {
            rgDiagSet(d, REG_REASON_RESERVED, "保留区第 0x%lX 字节非 0（必须为 0）",
                      (unsigned long)i);
            return 0;
        }
    }
    rootOff = rgGetU64(bytes, REGF_OFF_ROOT_CELL);
    h->rootCellOff = rootOff;

    ctx.buf = bytes;
    ctx.len = len;
    ctx.cells = (RgCellRef *)rgAlloc(sizeof(RgCellRef) * (len / REGF_CELL_MIN_BYTES + 2));
    ctx.cellCount = 0;
    off = REGF_CELL_FIRST;
    while (off < len) {
        u32 raw = rgGetU32(bytes, off);
        u32 sz = raw & REGF_CELL_SIZE_MASK;
        size_t pageEnd = ((off / REGF_PAGE) + 1) * REGF_PAGE;
        if (sz < REGF_CELL_MIN_BYTES) {
            free(ctx.cells);
            rgDiagSet(d, REG_REASON_CELL_SIZE, "cell 0x%lX 的 size=%u 小于下限 %u",
                      (unsigned long)off, (unsigned)sz, (unsigned)REGF_CELL_MIN_BYTES);
            return 0;
        }
        if (sz % REGF_CELL_ALIGN != 0) {
            free(ctx.cells);
            rgDiagSet(d, REG_REASON_CELL_ALIGN, "cell 0x%lX 的 size=%u 不是 %u 的倍数",
                      (unsigned long)off, (unsigned)sz, (unsigned)REGF_CELL_ALIGN);
            return 0;
        }
        if (off + sz > pageEnd) {
            free(ctx.cells);
            rgDiagSet(d, REG_REASON_CELL_SPAN, "cell 0x%lX 的 size=%u 跨过页边界",
                      (unsigned long)off, (unsigned)sz);
            return 0;
        }
        if (off + sz > len) {
            free(ctx.cells);
            rgDiagSet(d, REG_REASON_CELL_OVERUN, "cell 0x%lX 越出 hive 末尾",
                      (unsigned long)off);
            return 0;
        }
        ctx.cells[ctx.cellCount].off = off;
        ctx.cells[ctx.cellCount].bytes = sz;
        ctx.cells[ctx.cellCount].free = (raw & REGF_CELL_FREE_BIT) ? 1 : 0;
        ctx.cells[ctx.cellCount].kind = 0;
        ctx.cellCount++;
        if (ctx.cells[ctx.cellCount - 1].free) freeCells++; else used++;
        off += sz;
    }
    if (off != len) {
        free(ctx.cells);
        rgDiagSet(d, REG_REASON_TILING, "cell 链走到 0x%lX，未落在 hive 末尾 0x%lX",
                  (unsigned long)off, (unsigned long)len);
        return 0;
    }
    h->usedCellCount = used;
    h->freeCellCount = freeCells;

    {
        RgCellRef *r = rgCellFind(&ctx, rootOff);
        if (!r) {
            free(ctx.cells);
            rgDiagSet(d, REG_REASON_ROOT_CELL,
                      "root/cell/offset=0x%llX 不在任何 cell 起址上",
                      (unsigned long long)rootOff);
            return 0;
        }
        if (r->free || r->bytes < REGF_KEY_FIXED_BYTES) {
            free(ctx.cells);
            rgDiagSet(d, REG_REASON_ROOT_CELL,
                      "root/cell/offset=0x%llX 不是合法键 cell",
                      (unsigned long long)rootOff);
            return 0;
        }
    }
    if (!rgLoadWalk(&ctx, h, d)) {
        free(ctx.cells);
        rgHiveFree(h);
        return 0;
    }
    for (i = 0; i < ctx.cellCount; i++) {
        if (!ctx.cells[i].free && ctx.cells[i].kind == 0) {
            free(ctx.cells);
            rgHiveFree(h);
            rgDiagSet(d, REG_REASON_ORPHAN, "cell 0x%llX 是已用 cell 却无人引用",
                      (unsigned long long)ctx.cells[i].off);
            return 0;
        }
    }
    stored = rgGetU32(bytes, REGF_OFF_TYPE_CODES);
    h->typeCodesStored = stored;
    if ((stored & ~REG_TYPE_MASK_ALL) != 0) {
        free(ctx.cells);
        rgHiveFree(h);
        rgDiagSet(d, REG_REASON_BITMAP, "type/codes/present=0x%08X 含未定义类型码位",
                  (unsigned)stored);
        return 0;
    }
    if (stored != h->typeCodesActual) {
        free(ctx.cells);
        rgHiveFree(h);
        rgDiagSet(d, REG_REASON_BITMAP, "type/codes/present 声明 0x%08X，遍历实测 0x%08X",
                  (unsigned)stored, (unsigned)h->typeCodesActual);
        return 0;
    }
    if (!rgRootsValid(h->root, d)) {
        free(ctx.cells);
        rgHiveFree(h);
        return 0;
    }
    free(ctx.cells);
    h->loaded = 1;
    return 1;
}

int rgHiveCheck(const u8 *bytes, size_t len, RgHive *facts, RgDiag *d)
{
    RgHive tmp;
    if (!rgHiveLoad(bytes, len, &tmp, d)) return 0;
    if (facts) {
        *facts = tmp;
        facts->root = NULL;     /* 轻量路径不交出模型所有权 */
    }
    rgHiveFree(&tmp);
    return 1;
}
