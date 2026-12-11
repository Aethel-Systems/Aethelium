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
/* aefs.c -- AEFS 存储池实现
 *
 * 九节：
 *   1. 时间戳与记录序列化（实体 / 枢纽连接 / 卷记录）
 *   2. 池块读写（每块块尾 XXH3-32）
 *   3. Anchor（双副本交替提交）
 *   4. Checkpoint
 *   5. SSA（段摘要区）
 *   6. 日志条目（顺序追加、可跨块、块尾校验）
 *   7. 打开与全池扫描（内存目录重建）
 *   8. 追加写入（实体 / 墓碑 / 卷）
 *   9. 一致性检查
 *
 * GAP/LAYOUT 说明统一在 LAYOUT.md 与 STATUS.md 里登记；本文件里出现的
 * "GAP/LAYOUT" 注释只在紧邻该缺口的地方重复一句。
 */

#include "aefs/aefs.h"
#include "common/aethelid.h"
#include "common/serial.h"
#include "common/xxh3.h"

#include <time.h>

#define AEFS_ENT_MAGIC_U32   0x2F544E45u   /* 实体记录 magic 槽内的字节模式 */
#define AEFS_LNK_MAGIC_U32   0x2F4B4E4Cu   /* 枢纽连接记录 magic */

/* 小文件打包上限。条目 = AEFS_LOG_HEADER_SIZE(72) + 608(载荷头+实体记录) + 数据，
 * 跨块时每块损失 4 字节校验位，8 KiB 数据最多跨 3 块，余量充足。 */
#define AEFS_INLINE_MAX_BYTES  8192u

#define MAX_ERR 512

/* ================================================================== *
 * 1. 时间戳与记录序列化
 * ================================================================== */

/* AethelOS 纪元：2026-01-06T00:00:00Z（AethelOS.md 第六章） */
#define AETHEL_EPOCH_UNIX  1767657600ll

static u64 aef_now_ns(void)
{
    const char *sde = getenv("SOURCE_DATE_EPOCH");
    if (sde && *sde) return (u64)strtoull(sde, NULL, 10) * 1000000000ull;
#if defined(CLOCK_REALTIME)
    {
        struct timespec ts;
        if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
            i64 secs = (i64)ts.tv_sec - AETHEL_EPOCH_UNIX;
            if (secs < 0) secs = 0;
            return (u64)secs * 1000000000ull + (u64)ts.tv_nsec;
        }
    }
#endif
    return (u64)time(NULL) * 1000000000ull;
}

static void ent_serialize(const AefEntity *e, u8 out[AEFS_ENT_REC_SIZE])
{
    memset(out, 0, AEFS_ENT_REC_SIZE);
    put_u32(out, AEFS_ENT_OFF_MAGIC, AEFS_ENT_MAGIC_U32);
    put_u16(out, AEFS_ENT_OFF_VERSION, 1);
    put_u8(out, AEFS_ENT_OFF_KIND, e->kind);
    put_u8(out, AEFS_ENT_OFF_FLAGS, e->flags);
    put_bytes(out, AEFS_ENT_OFF_ID, e->id.b, AETHEL_ID_SIZE);
    put_bytes(out, AEFS_ENT_OFF_PARENT_HUB, e->parent_hub.b, AETHEL_ID_SIZE);
    put_bytes(out, AEFS_ENT_OFF_BODY_VOL, e->body_vol.b, AETHEL_ID_SIZE);
    put_cstr(out, AEFS_ENT_OFF_NAME, 64, e->name);
    put_u32(out, AEFS_ENT_OFF_NAME_BYTES, e->name_bytes);
    put_u64(out, AEFS_ENT_OFF_SIZE_BYTES, e->size_bytes);
    put_u64(out, AEFS_ENT_OFF_CONTENT_BLOCKS, e->content_blocks);
    put_u64(out, AEFS_ENT_OFF_FIRST_BLOCK, e->first_block);
    put_u64(out, AEFS_ENT_OFF_INLINE_BYTES, e->inline_bytes);
    put_u64(out, AEFS_ENT_OFF_CREATED, aef_now_ns());
    put_u64(out, AEFS_ENT_OFF_MODIFIED, aef_now_ns());
    put_u64(out, AEFS_ENT_OFF_TX, e->tx);
    put_u32(out, AEFS_ENT_OFF_CHECKSUM,
            aef_block_checksum_field(out, AEFS_ENT_REC_SIZE, AEFS_ENT_OFF_CHECKSUM));
}

static int ent_deserialize(const u8 *in, AefEntity *e, char *err, size_t errlen)
{
    u32 stored, actual;
    memset(e, 0, sizeof(*e));
    if (get_u32(in, AEFS_ENT_OFF_MAGIC) != AEFS_ENT_MAGIC_U32) {
        snprintf(err, errlen, "实体记录 magic 不匹配（0x%08X）",
                 get_u32(in, AEFS_ENT_OFF_MAGIC));
        return 0;
    }
    stored = get_u32(in, AEFS_ENT_OFF_CHECKSUM);
    actual = aef_block_checksum_field(in, AEFS_ENT_REC_SIZE, AEFS_ENT_OFF_CHECKSUM);
    if (stored != actual) {
        snprintf(err, errlen, "实体记录 XXH3-32 失败：存储 0x%08X 实算 0x%08X", stored, actual);
        return 0;
    }
    e->kind = get_u8(in, AEFS_ENT_OFF_KIND);
    e->flags = get_u8(in, AEFS_ENT_OFF_FLAGS);
    get_bytes(in, AEFS_ENT_OFF_ID, e->id.b, AETHEL_ID_SIZE);
    get_bytes(in, AEFS_ENT_OFF_PARENT_HUB, e->parent_hub.b, AETHEL_ID_SIZE);
    get_bytes(in, AEFS_ENT_OFF_BODY_VOL, e->body_vol.b, AETHEL_ID_SIZE);
    get_cstr(in, AEFS_ENT_OFF_NAME, 64, e->name);
    e->name_bytes = get_u32(in, AEFS_ENT_OFF_NAME_BYTES);
    e->size_bytes = get_u64(in, AEFS_ENT_OFF_SIZE_BYTES);
    e->content_blocks = get_u64(in, AEFS_ENT_OFF_CONTENT_BLOCKS);
    e->first_block = get_u64(in, AEFS_ENT_OFF_FIRST_BLOCK);
    e->inline_bytes = get_u64(in, AEFS_ENT_OFF_INLINE_BYTES);
    e->tx = get_u64(in, AEFS_ENT_OFF_TX);
    if (e->kind != AEFS_KIND_HUB && e->kind != AEFS_KIND_ENTITY &&
        e->kind != AEFS_KIND_VOLUME) {
        snprintf(err, errlen, "实体记录 kind=%u 非法", e->kind);
        return 0;
    }
    if (e->name_bytes > 64) {
        snprintf(err, errlen, "实体记录 name_bytes=%u 越界", e->name_bytes);
        return 0;
    }
    return 1;
}

void aef_lnk_serialize(const AefLinkRec *l, u8 out[AEFS_LNK_REC_SIZE])
{
    memset(out, 0, AEFS_LNK_REC_SIZE);
    put_u32(out, AEFS_LNK_OFF_MAGIC, AEFS_LNK_MAGIC_U32);
    put_u16(out, AEFS_LNK_OFF_VERSION, 1);
    put_u8(out, AEFS_LNK_OFF_STATE, l->state);
    put_bytes(out, AEFS_LNK_OFF_PARENT_HUB, l->parent_hub.b, AETHEL_ID_SIZE);
    put_bytes(out, AEFS_LNK_OFF_CHILD, l->child.b, AETHEL_ID_SIZE);
    put_cstr(out, AEFS_LNK_OFF_NAME, 64, l->name);
    put_u32(out, AEFS_LNK_OFF_NAME_BYTES, l->name_bytes);
    put_u8(out, AEFS_LNK_OFF_CHILD_KIND, l->child_kind);
    put_bytes(out, AEFS_LNK_OFF_BODY_VOL, l->body_vol.b, AETHEL_ID_SIZE);
    put_u64(out, AEFS_LNK_OFF_TX, l->tx);
    put_u32(out, AEFS_LNK_OFF_CHECKSUM,
            aef_block_checksum_field(out, AEFS_LNK_REC_SIZE, AEFS_LNK_OFF_CHECKSUM));
}

int aef_lnk_deserialize(const u8 *in, AefLinkRec *l, char *err, size_t errlen)
{
    u32 stored, actual;
    memset(l, 0, sizeof(*l));
    if (get_u32(in, AEFS_LNK_OFF_MAGIC) != AEFS_LNK_MAGIC_U32) {
        snprintf(err, errlen, "枢纽连接记录 magic 不匹配（0x%08X）",
                 get_u32(in, AEFS_LNK_OFF_MAGIC));
        return 0;
    }
    stored = get_u32(in, AEFS_LNK_OFF_CHECKSUM);
    actual = aef_block_checksum_field(in, AEFS_LNK_REC_SIZE, AEFS_LNK_OFF_CHECKSUM);
    if (stored != actual) {
        snprintf(err, errlen, "枢纽连接记录 XXH3-32 失败：存储 0x%08X 实算 0x%08X",
                 stored, actual);
        return 0;
    }
    l->state = get_u8(in, AEFS_LNK_OFF_STATE);
    get_bytes(in, AEFS_LNK_OFF_PARENT_HUB, l->parent_hub.b, AETHEL_ID_SIZE);
    get_bytes(in, AEFS_LNK_OFF_CHILD, l->child.b, AETHEL_ID_SIZE);
    get_cstr(in, AEFS_LNK_OFF_NAME, 64, l->name);
    l->name_bytes = get_u32(in, AEFS_LNK_OFF_NAME_BYTES);
    l->child_kind = get_u8(in, AEFS_LNK_OFF_CHILD_KIND);
    get_bytes(in, AEFS_LNK_OFF_BODY_VOL, l->body_vol.b, AETHEL_ID_SIZE);
    l->tx = get_u64(in, AEFS_LNK_OFF_TX);
    if (l->state != AEFS_LNK_STATE_LIVE && l->state != AEFS_LNK_STATE_TOMBSTONE) {
        snprintf(err, errlen, "枢纽连接记录 state=%u 非法", l->state);
        return 0;
    }
    return 1;
}

void aef_vrec_zero(AefVolumeRec *v) { memset(v, 0, sizeof(*v)); }

void aef_vrec_serialize(const AefVolumeRec *v, u8 out[AEFS_VOL_REC_SIZE])
{
    memset(out, 0, AEFS_VOL_REC_SIZE);
    put_bytes(out, AEFS_VREC_OFF_ID, v->id.b, AETHEL_ID_SIZE);
    put_bytes(out, AEFS_VREC_OFF_PARENT_ID, v->parent_id.b, AETHEL_ID_SIZE);
    put_cstr(out, AEFS_VREC_OFF_LABEL, AEFS_VREC_LABEL_MAX, v->label);
    put_u32(out, AEFS_VREC_OFF_LABEL_BYTES, v->label_bytes);
    put_cstr(out, AEFS_VREC_OFF_ALIAS, AEFS_VREC_ALIAS_MAX, v->alias);
    put_u32(out, AEFS_VREC_OFF_ALIAS_BYTES, v->alias_bytes);
    put_u64(out, AEFS_VREC_OFF_FLAGS, v->flags);
}

int aef_vrec_deserialize(const u8 in[AEFS_VOL_REC_SIZE], AefVolumeRec *v,
                         char *err, size_t errlen)
{
    memset(v, 0, sizeof(*v));
    get_bytes(in, AEFS_VREC_OFF_ID, v->id.b, AETHEL_ID_SIZE);
    if (aid_is_zero(&v->id)) {
        snprintf(err, errlen, "卷记录的卷 AethelID 为全零");
        return 0;
    }
    get_bytes(in, AEFS_VREC_OFF_PARENT_ID, v->parent_id.b, AETHEL_ID_SIZE);
    get_cstr(in, AEFS_VREC_OFF_LABEL, AEFS_VREC_LABEL_MAX, v->label);
    v->label_bytes = get_u32(in, AEFS_VREC_OFF_LABEL_BYTES);
    get_cstr(in, AEFS_VREC_OFF_ALIAS, AEFS_VREC_ALIAS_MAX, v->alias);
    v->alias_bytes = get_u32(in, AEFS_VREC_OFF_ALIAS_BYTES);
    v->flags = get_u64(in, AEFS_VREC_OFF_FLAGS);
    if (v->label_bytes > AEFS_VREC_LABEL_MAX || v->alias_bytes > AEFS_VREC_ALIAS_MAX) {
        snprintf(err, errlen, "卷记录字段长度非法：label=%u alias=%u",
                 v->label_bytes, v->alias_bytes);
        return 0;
    }
    if (v->label_bytes == 0) {
        snprintf(err, errlen, "卷记录的标签为空");
        return 0;
    }
    v->used = 1;
    return 1;
}

/* ================================================================== *
 * 2. 池块读写
 * ================================================================== */

u64 aef_pool_block_lba(const AefPool *p, u64 pool_block)
{
    return p->pool_first_lba + pool_block * AEFS_SECTORS_PER_BLOCK;
}

/* 池内块 -> 镜像内的字节偏移。用字节而非"绝对 4KB 块号"来表达，
 * 这样即使池首没有落在 4KB 边界上也不会写错位置。 */
static u64 pool_block_byte_off(const AefPool *p, u64 pool_block)
{
    return aef_pool_block_lba(p, pool_block) * AEFS_SECTOR_SIZE;
}

/* 供 dump/info 报告的"镜像内绝对 4096 字节块号"（仅用于展示） */
u64 aef_pool_block_abs(const AefPool *p, u64 pool_block)
{
    return pool_block_byte_off(p, pool_block) / AEFS_BLOCK_SIZE;
}

static int pool_read_block(AefPool *p, u64 pool_block, u8 *out, int verify,
                           char *err, size_t errlen)
{
    if (pool_block >= p->pool_blocks) {
        snprintf(err, errlen, "池内块号 %llu 越界（池总块数 %llu）",
                 (unsigned long long)pool_block, (unsigned long long)p->pool_blocks);
        return 0;
    }
    if (!img_read_at(p->im, pool_block_byte_off(p, pool_block), out, AEFS_BLOCK_SIZE)) {
        snprintf(err, errlen, "读取池内块 %llu 失败", (unsigned long long)pool_block);
        return 0;
    }
    if (verify) {
        u32 stored = get_u32(out, AEFS_BLOCK_CHECKSUM_OFF);
        u32 actual = aef_block_checksum_field(out, AEFS_BLOCK_SIZE, AEFS_BLOCK_CHECKSUM_OFF);
        if (stored != actual) {
            snprintf(err, errlen,
                     "池内块 %llu 的块尾 XXH3-32 校验失败：存储 0x%08X 实算 0x%08X",
                     (unsigned long long)pool_block, stored, actual);
            return 0;
        }
    }
    return 1;
}

static int pool_write_block(AefPool *p, u64 pool_block, u8 *blk, char *err, size_t errlen)
{
    if (pool_block >= p->pool_blocks) {
        snprintf(err, errlen, "池内块号 %llu 越界（池总块数 %llu）",
                 (unsigned long long)pool_block, (unsigned long long)p->pool_blocks);
        return 0;
    }
    put_u32(blk, AEFS_BLOCK_CHECKSUM_OFF,
            aef_block_checksum_field(blk, AEFS_BLOCK_SIZE, AEFS_BLOCK_CHECKSUM_OFF));
    if (!img_write_at(p->im, pool_block_byte_off(p, pool_block), blk, AEFS_BLOCK_SIZE)) {
        snprintf(err, errlen, "写入池内块 %llu 失败", (unsigned long long)pool_block);
        return 0;
    }
    return 1;
}

/* ================================================================== *
 * 3. Anchor
 * ================================================================== */

static void anchor_serialize(const AefPool *p, u64 seq_slot, u64 append_cursor,
                             u8 out[AEFS_BLOCK_SIZE])
{
    u64 data_first = AEFS_LOG_FIRST_BLOCK + p->log_segments * AEFS_BLOCKS_PER_SEGMENT;
    memset(out, 0, AEFS_BLOCK_SIZE);
    memcpy(out, "AEFS/ANC", AEFS_POOL_MAGIC_LEN);
    put_u32(out, AEFS_ANCHOR_OFF_VERSION, AEFS_POOL_VERSION);
    put_u32(out, AEFS_ANCHOR_OFF_BLOCK_SIZE, AEFS_BLOCK_SIZE);
    put_u32(out, AEFS_ANCHOR_OFF_SEGMENT_SIZE, AEFS_SEGMENT_SIZE);
    put_u32(out, AEFS_ANCHOR_OFF_BLOCKS_PER_SEGMENT, AEFS_BLOCKS_PER_SEGMENT);
    put_bytes(out, AEFS_ANCHOR_OFF_POOL_ID, p->pool_id.b, AETHEL_ID_SIZE);
    put_u32(out, AEFS_ANCHOR_OFF_MEDIA_PROFILE, p->media_profile);
    put_u64(out, AEFS_ANCHOR_OFF_TOTAL_BLOCKS, p->pool_blocks);
    put_u64(out, AEFS_ANCHOR_OFF_SEGMENT_COUNT, p->segment_count);
    put_u64(out, AEFS_ANCHOR_OFF_SSA_FIRST_BLOCK, AEFS_SSA_FIRST_BLOCK);
    put_u64(out, AEFS_ANCHOR_OFF_LOG_FIRST_BLOCK, AEFS_LOG_FIRST_BLOCK);
    put_u64(out, AEFS_ANCHOR_OFF_LOG_SEGMENTS, p->log_segments);
    put_u64(out, AEFS_ANCHOR_OFF_DATA_FIRST_BLOCK, data_first);
    put_u64(out, AEFS_ANCHOR_OFF_DATA_BLOCKS,
            p->pool_blocks > data_first ? p->pool_blocks - data_first : 0);
    put_bytes(out, AEFS_ANCHOR_OFF_ROOT_HUB_ID, p->root_hub_id.b, AETHEL_ID_SIZE);
    /* 活跃段序号（AefPool 定义的字段，见 LAYOUT.md 的 Anchor 表） */
    put_u64(out, AEFS_ANCHOR_OFF_ACTIVE_SEGMENT, p->active_segment_index);
    put_u64(out, AEFS_ANCHOR_OFF_APPEND_CURSOR, append_cursor);
    put_u64(out, AEFS_ANCHOR_OFF_LOG_SEQUENCE, p->log_sequence);
    put_u64(out, AEFS_ANCHOR_OFF_BTREE_ROOT, p->btree_root);
    put_u64(out, AEFS_ANCHOR_OFF_BTREE_NODES, p->btree_nodes);
    put_u64(out, AEFS_ANCHOR_OFF_SEQ_SLOT, seq_slot);
    put_cstr(out, AEFS_ANCHOR_OFF_POOL_LABEL, AEFS_ANCHOR_POOL_LABEL_MAX, p->pool_label);
    put_u32(out, AEFS_ANCHOR_OFF_NAME_BYTES, (u32)strlen(p->pool_label));
}

static int anchor_parse(const u8 *blk, AefPool *p, u64 *seq_slot, char *err, size_t errlen)
{
    u32 stored, actual;
    if (memcmp(blk, "AEFS/ANC", AEFS_POOL_MAGIC_LEN) != 0) {
        snprintf(err, errlen, "Anchor Block magic 不匹配");
        return 0;
    }
    stored = get_u32(blk, AEFS_ANCHOR_OFF_CHECKSUM);
    actual = aef_block_checksum_field(blk, AEFS_BLOCK_SIZE, AEFS_ANCHOR_OFF_CHECKSUM);
    if (stored != actual) {
        snprintf(err, errlen, "Anchor Block 块尾 XXH3-32 失败：存储 0x%08X 实算 0x%08X",
                 stored, actual);
        return 0;
    }
    if (get_u32(blk, AEFS_ANCHOR_OFF_VERSION) != AEFS_POOL_VERSION) {
        snprintf(err, errlen, "池格式版本 %u 与工具支持的 %u 不符",
                 get_u32(blk, AEFS_ANCHOR_OFF_VERSION), AEFS_POOL_VERSION);
        return 0;
    }
    if (get_u32(blk, AEFS_ANCHOR_OFF_BLOCK_SIZE) != AEFS_BLOCK_SIZE) {
        snprintf(err, errlen, "Anchor 声明的 block/size = %u，期望 %u",
                 get_u32(blk, AEFS_ANCHOR_OFF_BLOCK_SIZE), AEFS_BLOCK_SIZE);
        return 0;
    }
    if (get_u32(blk, AEFS_ANCHOR_OFF_SEGMENT_SIZE) != AEFS_SEGMENT_SIZE ||
        get_u32(blk, AEFS_ANCHOR_OFF_BLOCKS_PER_SEGMENT) != AEFS_BLOCKS_PER_SEGMENT) {
        snprintf(err, errlen, "Anchor 声明的段几何异常：segment=%u blocks/segment=%u",
                 get_u32(blk, AEFS_ANCHOR_OFF_SEGMENT_SIZE),
                 get_u32(blk, AEFS_ANCHOR_OFF_BLOCKS_PER_SEGMENT));
        return 0;
    }
    get_bytes(blk, AEFS_ANCHOR_OFF_POOL_ID, p->pool_id.b, AETHEL_ID_SIZE);
    p->media_profile = get_u32(blk, AEFS_ANCHOR_OFF_MEDIA_PROFILE);
    p->pool_blocks = get_u64(blk, AEFS_ANCHOR_OFF_TOTAL_BLOCKS);
    p->segment_count = get_u64(blk, AEFS_ANCHOR_OFF_SEGMENT_COUNT);
    p->log_segments = get_u64(blk, AEFS_ANCHOR_OFF_LOG_SEGMENTS);
    get_bytes(blk, AEFS_ANCHOR_OFF_ROOT_HUB_ID, p->root_hub_id.b, AETHEL_ID_SIZE);
    p->active_segment_index = get_u64(blk, AEFS_ANCHOR_OFF_ACTIVE_SEGMENT);
    p->append_cursor = get_u64(blk, AEFS_ANCHOR_OFF_APPEND_CURSOR);
    p->log_sequence = get_u64(blk, AEFS_ANCHOR_OFF_LOG_SEQUENCE);
    p->btree_root = get_u64(blk, AEFS_ANCHOR_OFF_BTREE_ROOT);
    p->btree_nodes = get_u64(blk, AEFS_ANCHOR_OFF_BTREE_NODES);
    *seq_slot = get_u64(blk, AEFS_ANCHOR_OFF_SEQ_SLOT);
    get_cstr(blk, AEFS_ANCHOR_OFF_POOL_LABEL, AEFS_ANCHOR_POOL_LABEL_MAX, p->pool_label);

    if (p->segment_count > AEFS_SSA_MAX_SEGMENTS) {
        snprintf(err, errlen,
                 "池有 %llu 个段，超过 SSA 区容量 %llu（需要调整池级元数据块布局）",
                 (unsigned long long)p->segment_count,
                 (unsigned long long)AEFS_SSA_MAX_SEGMENTS);
        return 0;
    }
    if (p->log_segments == 0 || p->log_segments > p->segment_count) {
        snprintf(err, errlen, "Anchor 声明的日志段数 %llu 非法（总段数 %llu）",
                 (unsigned long long)p->log_segments,
                 (unsigned long long)p->segment_count);
        return 0;
    }
    if (p->append_cursor < AEFS_SEGMENT_FIRST_DATA_BLOCK ||
        p->append_cursor > AEFS_SEGMENT_LAST_BLOCK) {
        snprintf(err, errlen, "Anchor 声明的追加游标 %llu 非法（合法区间 %llu..%llu）",
                 (unsigned long long)p->append_cursor,
                 (unsigned long long)AEFS_SEGMENT_FIRST_DATA_BLOCK,
                 (unsigned long long)AEFS_SEGMENT_LAST_BLOCK);
        return 0;
    }
    if (p->active_segment_index < AEFS_LOG_SEGMENT_FIRST_INDEX ||
        p->active_segment_index >= AEFS_LOG_SEGMENT_FIRST_INDEX + p->log_segments) {
        snprintf(err, errlen, "Anchor 声明的活跃段序号 %llu 非法（日志段区间 %llu..%llu）",
                 (unsigned long long)p->active_segment_index,
                 (unsigned long long)AEFS_LOG_SEGMENT_FIRST_INDEX,
                 (unsigned long long)(AEFS_LOG_SEGMENT_FIRST_INDEX + p->log_segments - 1));
        return 0;
    }
    return 1;
}

void aef_anchor_build_for_format(const AefPool *p, u64 seq_slot, u64 cursor,
                                 u8 out[AEFS_BLOCK_SIZE])
{
    anchor_serialize(p, seq_slot, cursor, out);
}

static int anchor_commit(AefPool *p, u64 append_cursor, char *err, size_t errlen)
{
    u8 blk0[AEFS_BLOCK_SIZE], blk1[AEFS_BLOCK_SIZE];
    u64 s0 = p->anchor_seq_0, s1 = p->anchor_seq_1;
    /* 序号必须**跨会话单调递增**：每个命令都是"打开 -> 提交一次 -> 关闭"，
     * 若按 "另一个副本 + 1" 计算，重开后会算出同一个值，序号永远不前进
     * （读取方也就永远分不清哪一份更新）。这里改成：
     *   新序号 = max(两副本) + 1，并把它写到**序号较小的那一份**上，
     * 于是每次提交都刷新较旧的一份，两份始终只差一个提交周期。 */
    {
        u64 hi = (s0 > s1) ? s0 : s1;
        u64 next = hi + 1;
        if (s0 <= s1) s0 = next; else s1 = next;
    }

    anchor_serialize(p, s0, append_cursor, blk0);
    anchor_serialize(p, s1, append_cursor, blk1);

    if (!pool_write_block(p, AEFS_ANCHOR_BLOCK_0, blk0, err, errlen)) return 0;
    if (!pool_write_block(p, AEFS_ANCHOR_BLOCK_1, blk1, err, errlen)) return 0;
    if (!img_flush(p->im)) {
        snprintf(err, errlen, "Anchor 同步到介质失败");
        return 0;
    }
    p->anchor_seq_0 = s0;
    p->anchor_seq_1 = s1;
    p->append_cursor = append_cursor;
    return 1;
}

/* ================================================================== *
 * 4. Checkpoint
 * ================================================================== */

static void ckpt_serialize(const AefPool *p, const AefCheckpoint *c,
                           u8 out[AEFS_BLOCK_SIZE])
{
    memset(out, 0, AEFS_BLOCK_SIZE);
    memcpy(out, "AEFS/CKP", AEFS_POOL_MAGIC_LEN);
    put_u32(out, AEFS_CKPT_OFF_VERSION, AEFS_POOL_VERSION);
    put_bytes(out, AEFS_CKPT_OFF_POOL_ID, p->pool_id.b, AETHEL_ID_SIZE);
    put_u64(out, AEFS_CKPT_OFF_SEQ, c->seq);
    put_u64(out, AEFS_CKPT_OFF_ACTIVE_SEGMENT, c->active_segment_index);
    put_u64(out, AEFS_CKPT_OFF_APPEND_CURSOR, c->append_cursor);
    put_u64(out, AEFS_CKPT_OFF_LOG_SEQUENCE, c->log_sequence);
    put_u64(out, AEFS_CKPT_OFF_BTREE_ROOT, c->btree_root);
    put_u64(out, AEFS_CKPT_OFF_BTREE_NODES, c->btree_nodes);
    put_u64(out, AEFS_CKPT_OFF_LIVE_ENTITIES, c->live_entities);
    put_u64(out, AEFS_CKPT_OFF_USED_LOG_BLOCKS, c->used_log_blocks);
}

static int ckpt_parse(const AefPool *p, const u8 *blk, AefCheckpoint *c,
                      char *err, size_t errlen)
{
    u32 stored, actual;
    AethelId pid;
    if (memcmp(blk, "AEFS/CKP", AEFS_POOL_MAGIC_LEN) != 0) {
        snprintf(err, errlen, "Checkpoint magic 不匹配");
        return 0;
    }
    stored = get_u32(blk, AEFS_CKPT_OFF_CHECKSUM);
    actual = aef_block_checksum_field(blk, AEFS_BLOCK_SIZE, AEFS_CKPT_OFF_CHECKSUM);
    if (stored != actual) {
        snprintf(err, errlen, "Checkpoint 块尾 XXH3-32 失败：存储 0x%08X 实算 0x%08X",
                 stored, actual);
        return 0;
    }
    get_bytes(blk, AEFS_CKPT_OFF_POOL_ID, pid.b, AETHEL_ID_SIZE);
    if (!aid_equal(&pid, &p->pool_id)) {
        snprintf(err, errlen, "Checkpoint 记录的池 AethelID 与本池不符");
        return 0;
    }
    c->seq = get_u64(blk, AEFS_CKPT_OFF_SEQ);
    c->active_segment_index = get_u64(blk, AEFS_CKPT_OFF_ACTIVE_SEGMENT);
    c->append_cursor = get_u64(blk, AEFS_CKPT_OFF_APPEND_CURSOR);
    c->log_sequence = get_u64(blk, AEFS_CKPT_OFF_LOG_SEQUENCE);
    c->btree_root = get_u64(blk, AEFS_CKPT_OFF_BTREE_ROOT);
    c->btree_nodes = get_u64(blk, AEFS_CKPT_OFF_BTREE_NODES);
    c->live_entities = get_u64(blk, AEFS_CKPT_OFF_LIVE_ENTITIES);
    c->used_log_blocks = get_u64(blk, AEFS_CKPT_OFF_USED_LOG_BLOCKS);
    return 1;
}

static int ckpt_commit(AefPool *p, char *err, size_t errlen)
{
    u8 blk[AEFS_BLOCK_SIZE];
    AefCheckpoint c;
    memset(&c, 0, sizeof(c));
    c.seq = p->log_sequence;
    c.active_segment_index = p->active_segment_index;
    c.append_cursor = p->append_cursor;
    c.log_sequence = p->log_sequence;
    c.btree_root = p->btree_root;
    c.btree_nodes = p->btree_nodes;
    c.live_entities = p->live_entities;
    c.used_log_blocks = p->log_blocks_used;
    ckpt_serialize(p, &c, blk);
    if (!pool_write_block(p, p->checkpoint_block, blk, err, errlen)) return 0;
    p->checkpoint_uses_first = !p->checkpoint_uses_first;
    if (!img_flush(p->im)) {
        snprintf(err, errlen, "Checkpoint 同步到介质失败");
        return 0;
    }
    return 1;
}

/* ================================================================== *
 * 5. SSA
 * ================================================================== */

#define SSA_PER_BLOCK AEFS_SSA_PER_BLOCK   /* 63 */

static int ssa_entry_read(AefPool *p, u64 segment_index, u8 out[AEFS_SSA_ENTRY_SIZE],
                          char *err, size_t errlen)
{
    u64 blk_no = segment_index / SSA_PER_BLOCK;
    u64 slot = segment_index % SSA_PER_BLOCK;
    u8 *blk;
    int ok;
    if (AEFS_SSA_FIRST_BLOCK + blk_no >= AEFS_FIXED_META_BLOCKS) {
        snprintf(err, errlen,
                 "段 %llu 的 SSA 槽位越过 SSA 区上界（SSA 区最多容纳 %llu 段）",
                 (unsigned long long)segment_index,
                 (unsigned long long)AEFS_SSA_MAX_SEGMENTS);
        return 0;
    }
    blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    ok = pool_read_block(p, AEFS_SSA_FIRST_BLOCK + blk_no, blk, 0, err, errlen);
    if (ok) memcpy(out, blk + slot * AEFS_SSA_ENTRY_SIZE, AEFS_SSA_ENTRY_SIZE);
    free(blk);
    return ok;
}

static int ssa_entry_write(AefPool *p, u64 segment_index,
                           const u8 entry[AEFS_SSA_ENTRY_SIZE],
                           char *err, size_t errlen)
{
    u64 blk_no = segment_index / SSA_PER_BLOCK;
    u64 slot = segment_index % SSA_PER_BLOCK;
    u8 *blk;
    int ok;
    if (AEFS_SSA_FIRST_BLOCK + blk_no >= AEFS_FIXED_META_BLOCKS) {
        snprintf(err, errlen,
                 "段 %llu 的 SSA 槽位越过 SSA 区上界（SSA 区最多容纳 %llu 段）",
                 (unsigned long long)segment_index,
                 (unsigned long long)AEFS_SSA_MAX_SEGMENTS);
        return 0;
    }
    blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    ok = pool_read_block(p, AEFS_SSA_FIRST_BLOCK + blk_no, blk, 0, err, errlen);
    if (ok) {
        memcpy(blk + slot * AEFS_SSA_ENTRY_SIZE, entry, AEFS_SSA_ENTRY_SIZE);
        ok = pool_write_block(p, AEFS_SSA_FIRST_BLOCK + blk_no, blk, err, errlen);
    }
    free(blk);
    return ok;
}

static void ssa_entry_make(u8 out[AEFS_SSA_ENTRY_SIZE], u64 generation, u64 log_seq,
                           u64 used_blocks, u64 invalid_blocks, u64 entry_count,
                           u32 state)
{
    memset(out, 0, AEFS_SSA_ENTRY_SIZE);
    memcpy(out, "AEFS/SSA", AEFS_POOL_MAGIC_LEN);
    put_u64(out, AEFS_SSA_OFF_GENERATION, generation);
    put_u64(out, AEFS_SSA_OFF_LOG_SEQUENCE, log_seq);
    put_u64(out, AEFS_SSA_OFF_USED_BLOCKS, used_blocks);
    put_u64(out, AEFS_SSA_OFF_INVALID_BLOCKS, invalid_blocks);
    put_u64(out, AEFS_SSA_OFF_ENTRY_COUNT, entry_count);
    put_u32(out, AEFS_SSA_OFF_STATE, state);
    put_u32(out, AEFS_SSA_OFF_CHECKSUM,
            aef_block_checksum_field(out, AEFS_SSA_ENTRY_SIZE, AEFS_SSA_OFF_CHECKSUM));
}

typedef struct {
    u64 gen, log_seq, used, invalid, entries;
    u32 state;
} SsaInfo;

/* 全零的 SSA 槽位 = 该段从未被使用过。这是合法状态，不是不一致。
 * 只有"非全零但 magic/校验/字段不合法"才算不一致（fsck 会报出）。 */
static int ssa_entry_is_blank(const u8 entry[AEFS_SSA_ENTRY_SIZE])
{
    size_t i;
    for (i = 0; i < AEFS_SSA_ENTRY_SIZE; i++) if (entry[i]) return 0;
    return 1;
}

static int ssa_entry_parse(const u8 entry[AEFS_SSA_ENTRY_SIZE], SsaInfo *s,
                           char *err, size_t errlen)
{
    u32 stored, actual;
    if (ssa_entry_is_blank(entry)) {
        memset(s, 0, sizeof(*s));
        s->gen = 0;
        s->used = 1;                      /* 只占段首的 SSA 块自身 */
        s->state = AEFS_SSA_STATE_FREE;
        return 1;
    }
    if (memcmp(entry, "AEFS/SSA", AEFS_POOL_MAGIC_LEN) != 0) {
        snprintf(err, errlen, "SSA 摘要 magic 不匹配");
        return 0;
    }
    stored = get_u32(entry, AEFS_SSA_OFF_CHECKSUM);
    actual = aef_block_checksum_field(entry, AEFS_SSA_ENTRY_SIZE, AEFS_SSA_OFF_CHECKSUM);
    if (stored != actual) {
        snprintf(err, errlen, "SSA 摘要 XXH3-32 失败：存储 0x%08X 实算 0x%08X",
                 stored, actual);
        return 0;
    }
    s->gen = get_u64(entry, AEFS_SSA_OFF_GENERATION);
    s->log_seq = get_u64(entry, AEFS_SSA_OFF_LOG_SEQUENCE);
    s->used = get_u64(entry, AEFS_SSA_OFF_USED_BLOCKS);
    s->invalid = get_u64(entry, AEFS_SSA_OFF_INVALID_BLOCKS);
    s->entries = get_u64(entry, AEFS_SSA_OFF_ENTRY_COUNT);
    s->state = get_u32(entry, AEFS_SSA_OFF_STATE);
    if (s->used > AEFS_BLOCKS_PER_SEGMENT || s->invalid > s->used) {
        snprintf(err, errlen, "SSA 摘要计数非法：used=%llu invalid=%llu",
                 (unsigned long long)s->used, (unsigned long long)s->invalid);
        return 0;
    }
    if (s->state > AEFS_SSA_STATE_RECLAIM) {
        snprintf(err, errlen, "SSA 摘要状态码 %u 非法", s->state);
        return 0;
    }
    return 1;
}

/* ================================================================== *
 * 6. 日志条目
 * ================================================================== */

/* ---- 日志条目：单一口径 ------------------------------------------------
 * 三个数字只在 include/aefs_layout.h 定义一次（AEFS_LOG_HEADER_SIZE = 72）：
 *   载荷首字节偏移 = AEFS_LOG_HEADER_SIZE
 *   total/len      = AEFS_LOG_HEADER_SIZE + payload/len
 *   entry/checksum = XXH3-32(条目起始起 total/len 字节，本字段置 0)
 * 写入路径与读取路径都只能引用这一个常量。**任何调用点都不得自己算 total，
 * 也不得用 total/len - payload/len 反推头宽。** */

/* 唯一的条目总长函数：预留、组装、校验都引它，全仓不出现第二处加法。 */
static u32 log_entry_total_len(u32 payload_len)
{
    return (u32)AEFS_LOG_HEADER_SIZE + payload_len;
}

/* 唯一的条目头写入路径。total/len 由本函数自行推导，调用方无权传入 ——
 * 这就是"头宽 / 载荷起点 / total"三者不可能再分歧的机械保证。 */
static void log_entry_header(u8 *entry, u8 type, u64 seq, u64 tx,
                             u32 payload_len, const AethelId *entity)
{
    put_u32(entry, AEFS_LOG_OFF_MAGIC, AEFS_LOG_MAGIC_U32);
    put_u16(entry, AEFS_LOG_OFF_VERSION, 1);
    put_u8(entry, AEFS_LOG_OFF_TYPE, type);
    put_u8(entry, AEFS_LOG_OFF_FLAGS, 0);
    put_u64(entry, AEFS_LOG_OFF_SEQUENCE, seq);
    put_u64(entry, AEFS_LOG_OFF_TX_ID, tx);
    put_u32(entry, AEFS_LOG_OFF_TOTAL_LEN, log_entry_total_len(payload_len));
    put_u32(entry, AEFS_LOG_OFF_PAYLOAD_LEN, payload_len);
    put_bytes(entry, AEFS_LOG_OFF_ENTITY_ID, entity->b, AETHEL_ID_SIZE);
    put_u32(entry, AEFS_LOG_OFF_RESERVED, 0);
    put_u32(entry, AEFS_LOG_OFF_CHECKSUM, 0);   /* 计算时留 0 */
}

/* 唯一的密封路径：被哈希字节数**从条目头里读回**，因此不可能与 total/len
 * 分歧（不存在第二个"长度"来源）。 */
static void log_entry_seal(u8 *entry)
{
    u32 total = get_u32(entry, AEFS_LOG_OFF_TOTAL_LEN);
    put_u32(entry, AEFS_LOG_OFF_CHECKSUM,
            aef_block_checksum_field(entry, (size_t)total, AEFS_LOG_OFF_CHECKSUM));
}

/* 唯一的日志条目组装入口。所有条目类型（INLINE / CONTENT / TOMBSTONE /
 * BOOTSTRAP / VOLUME）都在此构造：调用方只提供 type 与载荷字节，头、total、
 * 载荷位置、校验和全部由本函数决定。返回缓冲区由调用方 free；失败返回 NULL。 */
static u8 *log_entry_build(u8 type, u64 seq, u64 tx, const AethelId *entity,
                           const u8 *payload, u32 payload_len, u64 *out_len)
{
    u32 total = log_entry_total_len(payload_len);
    u8 *ent = (u8 *)aef_alloc((size_t)total);

    memset(ent, 0, (size_t)total);
    log_entry_header(ent, type, seq, tx, payload_len, entity);
    if (payload_len && payload) {
        memcpy(ent + AEFS_LOG_HEADER_SIZE, payload, (size_t)payload_len);
    }
    log_entry_seal(ent);

    /* 落下之前先按同一口径复核一次头字段，防止将来有人在这里插入第二个长度来源。 */
    if (get_u32(ent, AEFS_LOG_OFF_TOTAL_LEN) != total ||
        get_u32(ent, AEFS_LOG_OFF_PAYLOAD_LEN) != payload_len) {
        free(ent);
        return NULL;
    }
    if (out_len) *out_len = (u64)total;
    return ent;
}

static u64 log_entry_write_blocks(AefPool *p, u64 first_block, const u8 *entry,
                                  u64 entry_len, char *err, size_t errlen)
{
    u64 written = 0, remain = entry_len;
    const u8 *src = entry;
    while (remain > 0) {
        u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        u64 chunk = (remain > AEFS_BLOCK_PAYLOAD_SIZE) ? AEFS_BLOCK_PAYLOAD_SIZE : remain;
        memset(blk, 0, AEFS_BLOCK_SIZE);
        memcpy(blk, src, (size_t)chunk);
        if (!pool_write_block(p, first_block + written, blk, err, errlen)) {
            free(blk);
            return 0;
        }
        free(blk);
        src += chunk;
        remain -= chunk;
        written++;
    }
    return written;
}

/* 追加一个完整日志条目的**提交顺序**：
 *   预留块 -> 写日志块 -> fsync -> 更新 SSA -> fsync -> 更新 Checkpoint -> fsync
 *   -> 更新 Anchor（提交点，fsync）
 * Anchor 最后写，所以 Anchor 指向的内容一定已经落稳。
 *
 * 分两步是因为"内联实体的记录里必须写它自己所在条目的首块号"：
 * 只有先预留出块号，才能构造出内容正确的条目字节。 */

/* 第一步：预留连续块。段不够时推进到下一个日志段（环形）。 */
static int log_reserve(AefPool *p, u64 blocks_needed, u64 *out_first_block,
                       u64 *out_seg_index, char *err, size_t errlen)
{
    u64 need;
    u8 ssa[AEFS_SSA_ENTRY_SIZE];
    SsaInfo si;
    char e2[MAX_ERR];

    if (blocks_needed == 0 || blocks_needed > AEFS_SEGMENT_LAST_BLOCK) {
        snprintf(err, errlen, "日志条目需要 %llu 块，超出单段可用块数 %llu",
                 (unsigned long long)blocks_needed,
                 (unsigned long long)AEFS_SEGMENT_LAST_BLOCK);
        return 0;
    }

    need = AEFS_SEGMENT_LAST_BLOCK - p->append_cursor + 1;
    if (blocks_needed > need) {
        u64 next = p->active_segment_index + 1;
        u64 last = AEFS_LOG_SEGMENT_FIRST_INDEX + p->log_segments - 1;
        if (next > last) next = AEFS_LOG_SEGMENT_FIRST_INDEX;   /* 环形回收 */
        if (ssa_entry_read(p, p->active_segment_index, ssa, e2, sizeof(e2)) &&
            ssa_entry_parse(ssa, &si, e2, sizeof(e2))) {
            ssa_entry_make(ssa, si.gen + 1, si.log_seq, si.used, si.invalid, si.entries,
                           (si.used >= AEFS_BLOCKS_PER_SEGMENT - 1)
                           ? AEFS_SSA_STATE_FULL : AEFS_SSA_STATE_FREE);
            if (!ssa_entry_write(p, p->active_segment_index, ssa, err, errlen)) return 0;
        }
        p->active_segment_index = next;
        p->append_cursor = AEFS_SEGMENT_FIRST_DATA_BLOCK;
        memset(&si, 0, sizeof(si));
        si.state = AEFS_SSA_STATE_FREE;
        si.used = 1;
        ssa_entry_make(ssa, si.gen + 1, 0, si.used, 0, 0, AEFS_SSA_STATE_ACTIVE);
        if (!ssa_entry_write(p, p->active_segment_index, ssa, err, errlen)) return 0;
    }

    *out_seg_index = p->active_segment_index;
    *out_first_block = p->active_segment_index * AEFS_BLOCKS_PER_SEGMENT + p->append_cursor;
    if (*out_first_block + blocks_needed > p->pool_blocks) {
        snprintf(err, errlen, "日志条目落盘越出池尾（块 %llu + %llu > %llu）",
                 (unsigned long long)*out_first_block, (unsigned long long)blocks_needed,
                 (unsigned long long)p->pool_blocks);
        return 0;
    }
    p->append_cursor += blocks_needed;   /* 先把游标推过去，失败则由上层整体放弃 */
    return 1;
}

/* 第二步：把已构造好的条目字节写下去并提交元数据。 */
static int log_commit(AefPool *p, u64 first_block, u64 seg_index, u64 blocks_needed,
                      const u8 *entry, u64 entry_len, char *err, size_t errlen)
{
    u8 ssa[AEFS_SSA_ENTRY_SIZE];
    SsaInfo si;

    if (!log_entry_write_blocks(p, first_block, entry, entry_len, err, errlen)) return 0;
    if (!img_flush(p->im)) {
        snprintf(err, errlen, "日志条目同步到介质失败");
        return 0;
    }

    if (!ssa_entry_read(p, seg_index, ssa, err, errlen)) return 0;
    if (!ssa_entry_parse(ssa, &si, err, errlen)) return 0;
    si.log_seq = p->log_sequence + 1;
    si.used += blocks_needed;
    si.entries += 1;
    si.state = AEFS_SSA_STATE_ACTIVE;
    ssa_entry_make(ssa, si.gen, si.log_seq, si.used, si.invalid, si.entries, si.state);
    if (!ssa_entry_write(p, seg_index, ssa, err, errlen)) return 0;
    if (!img_flush(p->im)) {
        snprintf(err, errlen, "SSA 同步到介质失败");
        return 0;
    }

    p->log_blocks_used += blocks_needed;
    p->log_sequence += 1;

    if (!ckpt_commit(p, err, errlen)) return 0;
    if (!anchor_commit(p, p->append_cursor, err, errlen)) return 0;
    return 1;
}

/* 便捷：预留 + 提交（调用方不关心里面写的是什么块号） */
static int log_append(AefPool *p, const u8 *entry, u64 entry_len, u64 *out_first_block,
                      char *err, size_t errlen)
{
    u64 blocks_needed = (entry_len + AEFS_BLOCK_PAYLOAD_SIZE - 1) / AEFS_BLOCK_PAYLOAD_SIZE;
    u64 first = 0, seg = 0;
    if (entry_len == 0) {
        snprintf(err, errlen, "日志条目长度为 0");
        return 0;
    }
    if (!log_reserve(p, blocks_needed, &first, &seg, err, errlen)) return 0;
    if (!log_commit(p, first, seg, blocks_needed, entry, entry_len, err, errlen)) return 0;
    if (out_first_block) *out_first_block = first;
    return 1;
}

/* 拼接一个实体/卷日志条目的完整字节。payload_len 含载荷头与实体记录。 */
/* entry_first_block：本条目将要落在的池内首块号。实体记录里要如实写下它，
 * 这样读取方（以及 fsck）能凭实体记录直接回到承载它的日志条目。
 * 内联实体没有任何数据块，这个字段就是它唯一的位置线索。 */
static u8 *build_entity_entry(const AefEntity *e, const u8 *inline_data, u64 inline_len,
                              u8 type, u64 seq, u64 tx, u64 entry_first_block,
                              u64 *out_len)
{
    u32 payload_len = (u32)(AEFS_PAY_HEADER_SIZE + (u64)AEFS_ENT_REC_SIZE + inline_len);
    u8 *pay = (u8 *)aef_alloc(payload_len);
    u8 *ent;
    AefEntity rec = *e;
    u64 rec_first = (rec.flags & AEFS_ENT_FLAG_INLINE)
                    ? entry_first_block : rec.first_block;

    memset(pay, 0, payload_len);
    rec.first_block = rec_first;

    put_bytes(pay, AEFS_PAY_OFF_PARENT_ID, e->parent_hub.b, AETHEL_ID_SIZE);
    put_bytes(pay, AEFS_PAY_OFF_SELF_ID, e->id.b, AETHEL_ID_SIZE);
    put_u8(pay, AEFS_PAY_OFF_KIND, e->kind);
    put_u8(pay, AEFS_PAY_OFF_NAME_BYTES, (u8)e->name_bytes);
    put_u64(pay, AEFS_PAY_OFF_SIZE_BYTES, e->size_bytes);
    put_u64(pay, AEFS_PAY_OFF_CONTENT_BLOCKS, e->content_blocks);
    put_u64(pay, AEFS_PAY_OFF_FIRST_BLOCK, e->first_block);
    put_cstr(pay, AEFS_PAY_OFF_NAME, 64, e->name);
    ent_serialize(&rec, pay + AEFS_PAY_ENTITY_REC_OFF);
    if (inline_len && inline_data) {
        memcpy(pay + AEFS_PAY_INLINE_DATA_OFF, inline_data, (size_t)inline_len);
    }
    /* 头、total/len、载荷位置、校验和一律由 log_entry_build 唯一决定 */
    ent = log_entry_build(type, seq, tx, &e->id, pay, payload_len, out_len);
    free(pay);
    return ent;
}

/* 拼接墓碑条目：载荷 = 父枢纽[32] + 子实体[32] + 名字[64] = 128 字节 */
#define AEFS_TOMBSTONE_PAYLOAD_SIZE  128u

static u8 *build_tombstone_entry(const AethelId *parent, const AethelId *child,
                                 const char *name, u64 seq, u64 tx, u64 *out_len)
{
    u8 pay[AEFS_TOMBSTONE_PAYLOAD_SIZE];

    memset(pay, 0, sizeof(pay));
    put_bytes(pay, 0, parent->b, AETHEL_ID_SIZE);
    put_bytes(pay, 32, child->b, AETHEL_ID_SIZE);
    put_cstr(pay, 64, 64, name);
    return log_entry_build(AEFS_LOG_TYPE_TOMBSTONE, seq, tx, child,
                           pay, AEFS_TOMBSTONE_PAYLOAD_SIZE, out_len);
}

static u8 *build_volume_entry(const AefVolumeRec *v, const AethelId *hub,
                              u64 seq, u64 tx, u64 *out_len)
{
    u32 payload_len = AEFS_VOL_REC_SIZE + 96u;
    u8 *pay = (u8 *)aef_alloc(payload_len);
    u8 *ent;

    memset(pay, 0, payload_len);
    put_bytes(pay, 0, v->id.b, AETHEL_ID_SIZE);
    put_bytes(pay, 32, hub->b, AETHEL_ID_SIZE);
    aef_vrec_serialize(v, pay + 96u);
    ent = log_entry_build(AEFS_LOG_TYPE_VOLUME, seq, tx, &v->id, pay, payload_len, out_len);
    free(pay);
    return ent;
}

int aef_anchor_verify(const u8 blk[AEFS_BLOCK_SIZE], AefPool *scratch,
                      u64 *seq_slot, char *err, size_t errlen)
{
    AefPool tmp = *scratch;
    if (!anchor_parse(blk, &tmp, seq_slot, err, errlen)) return 0;
    return 1;
}

int aef_checkpoint_verify_at(AefPool *p, u64 *block_io, u64 *seq_out)
{
    u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    AefCheckpoint c;
    char e2[MAX_ERR];
    u64 i;
    int found = 0;
    /* 两个检查点块都试；优先调用方指定的那个 */
    for (i = 0; i < AEFS_CHECKPOINT_BLOCK_COUNT; i++) {
        u64 b = (i == 0) ? *block_io : (AEFS_CHECKPOINT_BLOCK_FIRST + 1
                                        - (*block_io - AEFS_CHECKPOINT_BLOCK_FIRST));
        if (b < AEFS_CHECKPOINT_BLOCK_FIRST ||
            b >= AEFS_CHECKPOINT_BLOCK_FIRST + AEFS_CHECKPOINT_BLOCK_COUNT) continue;
        if (!pool_read_block(p, b, blk, 0, e2, sizeof(e2))) continue;
        if (memcmp(blk, "AEFS/CKP", AEFS_POOL_MAGIC_LEN) != 0) continue;
        if (ckpt_parse(p, blk, &c, e2, sizeof(e2))) {
            *block_io = b;
            if (seq_out) *seq_out = c.seq;
            found = 1;
            break;
        }
    }
    free(blk);
    return found;
}

void aef_pool_locations(const AefPool *p, AefLocations *out)
{
    memset(out, 0, sizeof(*out));
    out->anchor0_ok = p->anchor0_ok;
    out->anchor1_ok = p->anchor1_ok;
    out->anchor_seq_0 = p->anchor_seq_0;
    out->anchor_seq_1 = p->anchor_seq_1;
    out->active_segment_index = p->active_segment_index;
    out->append_cursor = p->append_cursor;
    out->log_sequence = p->log_sequence;
    out->segment_count = p->segment_count;
    out->log_segments = p->log_segments;
    out->checkpoint_ok = 1;
    out->checkpoint_block = p->checkpoint_block;
    out->checkpoint_seq = p->checkpoint_seq;
}

/* ================================================================== *
 * 7. 打开与全池扫描
 * ================================================================== */

static void ents_push(AefPool *p, const AefEntity *e)
{
    if (p->ent_count == p->ent_cap) {
        p->ent_cap = p->ent_cap ? p->ent_cap * 2 : 64;
        p->ents = (AefEntity *)aef_realloc(p->ents, p->ent_cap * sizeof(AefEntity));
    }
    p->ents[p->ent_count++] = *e;
}

static void links_push(AefPool *p, const AefLinkRec *l)
{
    if (p->link_count == p->link_cap) {
        p->link_cap = p->link_cap ? p->link_cap * 2 : 64;
        p->links = (AefLinkRec *)aef_realloc(p->links, p->link_cap * sizeof(AefLinkRec));
    }
    p->links[p->link_count++] = *l;
}

static AefEntity *ents_find(AefPool *p, const AethelId *id)
{
    size_t i;
    for (i = 0; i < p->ent_count; i++) {
        if (aid_equal(&p->ents[i].id, id)) return &p->ents[i];
    }
    return NULL;
}

static AefLinkRec *links_find(AefPool *p, const AethelId *parent, const char *name)
{
    size_t i;
    for (i = 0; i < p->link_count; i++) {
        if (p->links[i].state != AEFS_LNK_STATE_LIVE) continue;
        if (!aid_equal(&p->links[i].parent_hub, parent)) continue;
        if (strcmp(p->links[i].name, name) == 0) return &p->links[i];
    }
    return NULL;
}

typedef struct {
    AefPool    *p;
    AefsReport *rep;
} LoadCtx;

static int load_entry_cb(void *ctxp, u8 type, u64 seq, u64 tx, const AethelId *entity,
                         const u8 *payload, u64 payload_len, char *err, size_t errlen)
{
    LoadCtx *ctx = (LoadCtx *)ctxp;
    AefPool *p = ctx->p;

    p->log_entries_seen++;
    if (seq > p->log_sequence) p->log_sequence = seq;

    if (type == AEFS_LOG_TYPE_TOMBSTONE) {
        AefLinkRec l;
        if (payload_len < 128) {
            snprintf(err, errlen, "墓碑条目载荷只有 %llu 字节（需要 128）",
                     (unsigned long long)payload_len);
            return 0;
        }
        memset(&l, 0, sizeof(l));
        get_bytes(payload, 0, l.parent_hub.b, AETHEL_ID_SIZE);
        get_bytes(payload, 32, l.child.b, AETHEL_ID_SIZE);
        get_cstr(payload, 64, 64, l.name);
        l.name_bytes = (u32)strlen(l.name);
        l.state = AEFS_LNK_STATE_TOMBSTONE;
        l.tx = tx;
        {
            AefLinkRec *old = links_find(p, &l.parent_hub, l.name);
            if (old) { old->state = AEFS_LNK_STATE_TOMBSTONE; old->tx = tx; }
        }
        links_push(p, &l);
        {
            AefEntity *e = ents_find(p, &l.child);
            if (e) e->flags |= AEFS_ENT_FLAG_TOMBSTONE;
        }
        if (ctx->rep) ctx->rep->tombstones++;
        return 1;
    }

    if (type == AEFS_LOG_TYPE_VOLUME) {
        AefVolumeRec v;
        AefLinkRec l;
        if (payload_len < AEFS_VOL_REC_SIZE) {
            snprintf(err, errlen, "卷条目载荷只有 %llu 字节（需要 %u）",
                     (unsigned long long)payload_len, AEFS_VOL_REC_SIZE);
            return 0;
        }
        if (!aef_vrec_deserialize(payload + 96u, &v, err, errlen)) return 0;
        memset(&l, 0, sizeof(l));
        get_bytes(payload, 32, l.parent_hub.b, AETHEL_ID_SIZE);
        aid_copy(&l.child, &v.id);
        snprintf(l.name, sizeof(l.name), "%s", v.label);
        l.name_bytes = v.label_bytes;
        l.child_kind = AEFS_KIND_VOLUME;
        l.state = AEFS_LNK_STATE_LIVE;
        l.tx = tx;
        aid_copy(&l.body_vol, &v.id);
        {
            AefEntity e;
            memset(&e, 0, sizeof(e));
            aid_copy(&e.id, &v.id);
            aid_copy(&e.parent_hub, &l.parent_hub);
            aid_copy(&e.body_vol, &v.id);
            snprintf(e.name, sizeof(e.name), "%s", v.label);
            e.name_bytes = v.label_bytes;
            e.kind = AEFS_KIND_VOLUME;
            e.tx = tx;
            {
                AefEntity *old = ents_find(p, &e.id);
                if (old) *old = e; else ents_push(p, &e);
            }
        }
        links_push(p, &l);
        p->live_entities++;
        return 1;
    }

    if (type == AEFS_LOG_TYPE_INLINE || type == AEFS_LOG_TYPE_BOOTSTRAP) {
        AefEntity e;
        AefLinkRec l;
        if (payload_len < AEFS_PAY_HEADER_SIZE + AEFS_ENT_REC_SIZE) {
            snprintf(err, errlen, "条目载荷只有 %llu 字节（载荷头 + 实体记录需要 %u）",
                     (unsigned long long)payload_len,
                     AEFS_PAY_HEADER_SIZE + AEFS_ENT_REC_SIZE);
            return 0;
        }
        if (!ent_deserialize(payload + AEFS_PAY_ENTITY_REC_OFF, &e, err, errlen)) return 0;
        {
            AefEntity *old = ents_find(p, &e.id);
            if (old) *old = e; else ents_push(p, &e);
        }
        memset(&l, 0, sizeof(l));
        aid_copy(&l.parent_hub, &e.parent_hub);
        aid_copy(&l.child, &e.id);
        snprintf(l.name, sizeof(l.name), "%s", e.name);
        l.name_bytes = e.name_bytes;
        l.child_kind = e.kind;
        aid_copy(&l.body_vol, &e.body_vol);
        l.state = AEFS_LNK_STATE_LIVE;
        l.tx = tx;
        {
            AefLinkRec *old = links_find(p, &l.parent_hub, l.name);
            if (old) { old->state = AEFS_LNK_STATE_TOMBSTONE; }
        }
        links_push(p, &l);
        p->live_entities++;
        return 1;
    }

    if (type == AEFS_LOG_TYPE_CONTENT) {
        /* 内容块本身不携带目录信息，实体元数据由 INLINE 条目给出 */
        return 1;
    }

    {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(entity, hex);
        snprintf(err, errlen, "未知日志条目类型 %u（条目实体 %s）", type, hex);
    }
    return 0;
}

typedef int (*LogEntryFn)(void *ctx, u8 type, u64 seq, u64 tx, const AethelId *entity,
                          const u8 *payload, u64 payload_len, char *err, size_t errlen);

static int scan_segment(AefPool *p, u64 seg_index, LogEntryFn fn, void *ctx,
                        AefsReport *rep, char *err, size_t errlen)
{
    u8 ssa[AEFS_SSA_ENTRY_SIZE];
    SsaInfo si;
    u64 cursor = AEFS_SEGMENT_FIRST_DATA_BLOCK;
    char e2[MAX_ERR];

    if (!ssa_entry_read(p, seg_index, ssa, e2, sizeof(e2))) {
        if (rep) { rep->ssa_entries_bad++; rep->reports++; }
        aef_warn("段 %llu 的 SSA 摘要无法读取：%s", (unsigned long long)seg_index, e2);
        return 1;
    }
    if (!ssa_entry_parse(ssa, &si, e2, sizeof(e2))) {
        if (rep) { rep->ssa_entries_bad++; rep->reports++; }
        aef_warn("段 %llu 的 SSA 摘要非法：%s", (unsigned long long)seg_index, e2);
        return 1;
    }
    if (si.state == AEFS_SSA_STATE_FREE && si.used <= 1) return 1;

    while (cursor < si.used) {
        u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        u64 base = seg_index * AEFS_BLOCKS_PER_SEGMENT + cursor;
        u8 type;
        u64 seq, tx;
        u32 total_len, payload_len;
        AethelId entity;
        u8 *entry = NULL;
        u64 consumed, got, b;
        char e3[MAX_ERR];

        if (!pool_read_block(p, base, blk, 1, e3, sizeof(e3))) {
            /* 该块的块尾校验失败 ⇒ 它承载的日志条目不可读。
             * 按 AEFS.md §四.1 这属于"日志条目校验失败"，必须同时登记为条目异常。 */
            if (rep) { rep->blocks_bad++; rep->orphans++; rep->reports++; }
            aef_warn("段 %llu 块 %llu 承载的日志条目不可读（块尾 XXH3-32 失败）：%s",
                     (unsigned long long)seg_index, (unsigned long long)cursor, e3);
            if (!rep) {
                /* 读取路径：绝不静默当成功 */
                snprintf(err, errlen,
                         "段 %llu 块 %llu 承载的日志条目不可读（块尾 XXH3-32 失败）：%s",
                         (unsigned long long)seg_index, (unsigned long long)cursor, e3);
                free(blk);
                return 0;
            }
            free(blk);
            return 1;
        }
        if (get_u32(blk, 0) != AEFS_LOG_MAGIC_U32) {
            free(blk);
            break;   /* 未写入的尾部 */
        }
        type = get_u8(blk, AEFS_LOG_OFF_TYPE);
        seq = get_u64(blk, AEFS_LOG_OFF_SEQUENCE);
        tx = get_u64(blk, AEFS_LOG_OFF_TX_ID);
        total_len = get_u32(blk, AEFS_LOG_OFF_TOTAL_LEN);
        payload_len = get_u32(blk, AEFS_LOG_OFF_PAYLOAD_LEN);
        get_bytes(blk, AEFS_LOG_OFF_ENTITY_ID, entity.b, AETHEL_ID_SIZE);

        if (total_len < AEFS_LOG_HEADER_SIZE || total_len > 64u * 1024u * 1024u ||
            payload_len > total_len) {
            if (rep) { rep->orphans++; rep->reports++; }
            aef_warn("段 %llu 块 %llu 的日志条目长度非法：total=%u payload=%u",
                     (unsigned long long)seg_index, (unsigned long long)cursor,
                     total_len, payload_len);
            free(blk);
            if (!rep) {
                snprintf(err, errlen,
                         "段 %llu 块 %llu 的日志条目长度字段非法：total=%u payload=%u",
                         (unsigned long long)seg_index, (unsigned long long)cursor,
                         total_len, payload_len);
                return 0;
            }
            break;
        }
        /* 单一口径的读取侧强制：载荷起点恒为 AEFS_LOG_HEADER_SIZE，因此
         * total/len 必须恰好等于 AEFS_LOG_HEADER_SIZE + payload/len。
         * 旧 64 字节头镜像（total = payload + 64）**恰好**满足"长度不越界"，
         * 若这里不判，读取方就会把载荷整体认错 8 字节（例如"卷记录的标签为空"）。
         * 绝不按 total - payload 反推头宽：不一致就是不一致，必须显式报出。 */
        if (total_len != log_entry_total_len(payload_len)) {
            if (rep) { rep->orphans++; rep->reports++; }
            aef_warn("段 %llu 块 %llu 的条目长度口径不一致：total=%u payload=%u，"
                     "按 %u 字节头应为 %u（旧 64 字节头镜像必须被拒绝）",
                     (unsigned long long)seg_index, (unsigned long long)cursor,
                     total_len, payload_len, (unsigned)AEFS_LOG_HEADER_SIZE,
                     log_entry_total_len(payload_len));
            free(blk);
            if (!rep) {
                snprintf(err, errlen,
                         "段 %llu 块 %llu 的日志条目长度口径不一致：total=%u payload=%u，"
                         "按 %u 字节头应为 %u",
                         (unsigned long long)seg_index, (unsigned long long)cursor,
                         total_len, payload_len, (unsigned)AEFS_LOG_HEADER_SIZE,
                         log_entry_total_len(payload_len));
                return 0;
            }
            break;
        }
        consumed = (total_len + AEFS_BLOCK_PAYLOAD_SIZE - 1) / AEFS_BLOCK_PAYLOAD_SIZE;
        if (consumed == 0 || cursor + consumed > si.used) {
            if (rep) { rep->orphans++; rep->reports++; }
            aef_warn("段 %llu 块 %llu 的条目声明 %llu 块，但段内已用到 %llu",
                     (unsigned long long)seg_index, (unsigned long long)cursor,
                     (unsigned long long)consumed, (unsigned long long)si.used);
            free(blk);
            if (!rep) {
                snprintf(err, errlen,
                         "段 %llu 块 %llu 的日志条目声明 %llu 块，超出段内已用范围 %llu",
                         (unsigned long long)seg_index, (unsigned long long)cursor,
                         (unsigned long long)consumed, (unsigned long long)si.used);
                return 0;
            }
            break;
        }

        entry = (u8 *)aef_alloc((size_t)total_len);
        got = 0;
        for (b = 0; b < consumed; b++) {
            u8 *bb = (b == 0) ? blk : (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
            u64 chunk = total_len - got;
            if (chunk > AEFS_BLOCK_PAYLOAD_SIZE) chunk = AEFS_BLOCK_PAYLOAD_SIZE;
            if (b != 0) {
                char e4[MAX_ERR];
                if (!pool_read_block(p, base + b, bb, 1, e4, sizeof(e4))) {
                    if (rep) { rep->blocks_bad++; rep->orphans++; rep->reports++; }
                    aef_warn("段 %llu 块 %llu 承载的日志条目不可读（块尾 XXH3-32 失败）：%s",
                             (unsigned long long)seg_index,
                             (unsigned long long)(cursor + b), e4);
                    free(bb);
                    free(entry);
                    free(blk);
                    if (!rep) {
                        snprintf(err, errlen,
                                 "段 %llu 块 %llu 的日志条目续块校验失败：%s",
                                 (unsigned long long)seg_index,
                                 (unsigned long long)(cursor + b), e4);
                        return 0;
                    }
                    return 1;
                }
            }
            memcpy(entry + got, bb, (size_t)chunk);
            got += chunk;
            if (b != 0) free(bb);
        }

        {
            u32 stored = get_u32(entry, AEFS_LOG_OFF_CHECKSUM);
            u32 actual = aef_block_checksum_field(entry, (size_t)total_len,
                                                  AEFS_LOG_OFF_CHECKSUM);
            if (stored != actual) {
                if (rep) { rep->orphans++; rep->reports++; }
                aef_warn("段 %llu 块 %llu 的条目 XXH3-32 失败：存储 0x%08X 实算 0x%08X"
                         "（按 AEFS.md §四.1 判为条目损坏）",
                         (unsigned long long)seg_index, (unsigned long long)cursor,
                         stored, actual);
                free(entry);
                free(blk);
                if (!rep) {
                    snprintf(err, errlen,
                             "段 %llu 块 %llu 的日志条目 entry/checksum 校验失败："
                             "存储 0x%08X 实算 0x%08X（按 AEFS.md §四.1 判为损坏）",
                             (unsigned long long)seg_index, (unsigned long long)cursor,
                             stored, actual);
                    return 0;
                }
                break;
            }
        }

        if (!fn(ctx, type, seq, tx, &entity,
                entry + AEFS_LOG_HEADER_SIZE, payload_len, err, errlen)) {
            free(entry);
            free(blk);
            return 0;
        }
        if (rep) rep->log_bytes += total_len;
        free(entry);
        free(blk);
        cursor += consumed;
    }
    return 1;
}

static int pool_load(AefPool *p, char *err, size_t errlen)
{
    LoadCtx ctx;
    u64 seg;
    char e2[MAX_ERR];

    ctx.p = p;
    ctx.rep = NULL;

    p->ent_count = 0;
    p->link_count = 0;
    p->live_entities = 0;
    p->log_entries_seen = 0;
    p->log_blocks_used = 0;

    /* 读取路径：任何一条日志条目的校验和不符/长度非法都必须**硬失败**，
     * 绝不静默当成功（AEFS.md §四.1：每次物理读取都要重算并强制比对）。
     * 需要"尽量多报"的场景由 fsck 走 aefs_check（它带 rep，逐条登记后继续）。 */
    for (seg = AEFS_LOG_SEGMENT_FIRST_INDEX;
         seg < AEFS_LOG_SEGMENT_FIRST_INDEX + p->log_segments; seg++) {
        if (!scan_segment(p, seg, load_entry_cb, &ctx, NULL, e2, sizeof(e2))) {
            snprintf(err, errlen,
                     "池内日志重放失败：%s。镜像已损坏，请运行 \"aefstool fsck\" 查看详情",
                     e2);
            return 0;
        }
    }
    return 1;
}

/* 前置声明：打开实现 */
static AefPool *pool_open_impl(const char *img_path, const char *pool_label,
                               u32 want_index, char *err, size_t errlen);

AefPool *aef_pool_open(const char *img_path, const char *pool_label_or_null,
                       char *err, size_t errlen)
{
    return pool_open_impl(img_path, pool_label_or_null, (u32)-1, err, errlen);
}

void aef_pool_close(AefPool *p)
{
    if (!p) return;
    if (p->im) img_close(p->im);
    free(p->ents);
    free(p->links);
    free(p->exts);
    free(p->vols);
    free(p);
}

/* ================================================================== *
 * 8. 查询与追加写入
 * ================================================================== */

AefEntity *aef_entity_by_id(AefPool *p, const AethelId *id) { return ents_find(p, id); }

AefEntity *aef_entity_by_name(AefPool *p, const AethelId *parent_hub, const char *name)
{
    AefLinkRec *l = links_find(p, parent_hub, name);
    if (!l) return NULL;
    return ents_find(p, &l->child);
}

AefLinkRec *aef_link_by_name(AefPool *p, const AethelId *parent_hub, const char *name)
{
    return links_find(p, parent_hub, name);
}

size_t aef_children_of(AefPool *p, const AethelId *hub, AefLinkRec **out)
{
    size_t i, n = 0;
    AefLinkRec *buf = (AefLinkRec *)aef_alloc(sizeof(AefLinkRec) * (p->link_count + 1));
    for (i = 0; i < p->link_count; i++) {
        if (p->links[i].state != AEFS_LNK_STATE_LIVE) continue;
        if (!aid_equal(&p->links[i].parent_hub, hub)) continue;
        buf[n++] = p->links[i];
    }
    *out = buf;
    return n;
}

AefVolumeRec *aef_volume_by_label(AefPool *p, const char *label)
{
    static AefVolumeRec scratch;
    size_t i;
    if (!label) return NULL;
    /* 池根枢纽也是合法的卷起点（>| 直属池本身） */
    if (strcmp(p->pool_label, label) == 0) {
        aef_vrec_zero(&scratch);
        aid_copy(&scratch.id, &p->root_hub_id);
        snprintf(scratch.label, sizeof(scratch.label), "%s", p->pool_label);
        scratch.label_bytes = (u32)strlen(scratch.label);
        scratch.used = 1;
        return &scratch;
    }
    for (i = 0; i < p->vol_count; i++) {
        if (strcmp(p->vols[i].label, label) == 0) { scratch = p->vols[i]; return &scratch; }
    }
    return NULL;
}

AefVolumeRec *aef_volume_by_id(AefPool *p, const AethelId *id)
{
    static AefVolumeRec scratch;
    size_t i;
    if (aid_is_zero(id)) return NULL;
    if (aid_equal(id, &p->root_hub_id)) {
        aef_vrec_zero(&scratch);
        aid_copy(&scratch.id, &p->root_hub_id);
        snprintf(scratch.label, sizeof(scratch.label), "%s", p->pool_label);
        scratch.label_bytes = (u32)strlen(scratch.label);
        scratch.used = 1;
        return &scratch;
    }
    for (i = 0; i < p->vol_count; i++) {
        if (aid_equal(&p->vols[i].id, id)) { scratch = p->vols[i]; return &scratch; }
    }
    return NULL;
}

size_t aef_volumes(AefPool *p, AefVolumeRec **out)
{
    size_t n = p->vol_count;
    AefVolumeRec *buf = (AefVolumeRec *)aef_alloc(sizeof(AefVolumeRec) * (n + 1));
    if (n) memcpy(buf, p->vols, sizeof(AefVolumeRec) * n);
    *out = buf;
    return n;
}

static int  ext_load(AefPool *p, char *err, size_t errlen);
static int  ext_commit(AefPool *p, char *err, size_t errlen);
static u64  ext_alloc(AefPool *p, u64 blocks, const AethelId *owner, u64 tx,
                      char *err, size_t errlen);

/* 把一个内容块写满：数据 + 0 填充 + 块尾 XXH3-32 */
static int write_content_block(AefPool *p, u64 pool_block, const u8 *data, u64 len,
                               char *err, size_t errlen)
{
    u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    memset(blk, 0, AEFS_BLOCK_SIZE);
    if (len) memcpy(blk, data, (size_t)len);
    if (!pool_write_block(p, pool_block, blk, err, errlen)) {
        free(blk);
        return 0;
    }
    free(blk);
    return 1;
}

int aef_write_entity(AefPool *p, const AethelId *parent_hub, const char *name,
                     u8 kind, const AethelId *body_vol,
                     const u8 *content, u64 content_len,
                     const AethelId *preferred_id,
                     AethelId *out_id, char *err, size_t errlen)
{
    AefEntity e;
    u8 *entry = NULL;
    u64 entry_len = 0, first_block = 0;
    u64 tx = p->log_sequence + 1;
    u8 type = AEFS_LOG_TYPE_INLINE;

    if (aef_link_by_name(p, parent_hub, name)) {
        snprintf(err, errlen, "父枢纽下已存在名为 \"%s\" 的实体", name);
        return 0;
    }
    if (kind != AEFS_KIND_HUB && kind != AEFS_KIND_ENTITY && kind != AEFS_KIND_VOLUME) {
        snprintf(err, errlen, "实体种类 %u 非法", kind);
        return 0;
    }
    if (content_len > 0 && kind != AEFS_KIND_ENTITY) {
        snprintf(err, errlen, "只有数字实体（kind=%u）可以携带内容，收到 kind=%u",
                 AEFS_KIND_ENTITY, kind);
        return 0;
    }

    memset(&e, 0, sizeof(e));
    if (preferred_id && !aid_is_zero(preferred_id)) {
        aid_copy(&e.id, preferred_id);
    } else {
        u8 seed[32];
        memcpy(seed, p->pool_id.b, 32);
        aid_derive(&e.id, seed, name, tx);
        if (aid_is_zero(&e.id)) e.id.b[0] = 1;
    }
    aid_copy(&e.parent_hub, parent_hub);
    if (body_vol) aid_copy(&e.body_vol, body_vol);
    else aid_copy(&e.body_vol, &p->root_hub_id);
    snprintf(e.name, sizeof(e.name), "%s", name);
    e.name_bytes = (u32)strlen(e.name);
    e.kind = kind;
    e.tx = tx;
    e.size_bytes = content_len;

    if (kind == AEFS_KIND_ENTITY && content_len > 0) {
        if (content_len <= AEFS_INLINE_MAX_BYTES) {
            /* 小文件打包：实体记录与内容一起进日志条目 */
            e.flags |= AEFS_ENT_FLAG_INLINE;
            e.inline_bytes = content_len;
            e.content_blocks = 0;
            e.first_block = 0;
        } else {
            /* 大文件：内容先落内容块区，再落日志条目 */
            u64 blocks = (content_len + AEFS_BLOCK_PAYLOAD_SIZE - 1) / AEFS_BLOCK_PAYLOAD_SIZE;
            u64 first = ext_alloc(p, blocks, &e.id, tx, err, errlen);
            u64 i, done = 0;
            if (first == 0) return 0;
            for (i = 0; i < blocks; i++) {
                u64 chunk = content_len - done;
                if (chunk > AEFS_BLOCK_PAYLOAD_SIZE) chunk = AEFS_BLOCK_PAYLOAD_SIZE;
                if (!write_content_block(p, first + i, content + done, chunk, err, errlen)) {
                    return 0;
                }
                done += chunk;
            }
            if (!img_flush(p->im)) {
                snprintf(err, errlen, "内容块同步到介质失败");
                return 0;
            }
            e.content_blocks = blocks;
            e.first_block = first;
            e.inline_bytes = 0;
        }
    }

    /* 先算条目总长（唯一公式 log_entry_total_len），预留块号，再用真实块号构造条目并提交 */
    {
        u64 inline_len = (e.flags & AEFS_ENT_FLAG_INLINE) ? content_len : 0;
        u32 payload_len = (u32)(AEFS_PAY_HEADER_SIZE + (u64)AEFS_ENT_REC_SIZE + inline_len);
        u64 total_len = log_entry_total_len(payload_len);
        u64 need = (total_len + AEFS_BLOCK_PAYLOAD_SIZE - 1) / AEFS_BLOCK_PAYLOAD_SIZE;
        u64 seg = 0;

        if (!log_reserve(p, need, &first_block, &seg, err, errlen)) return 0;
        if (e.flags & AEFS_ENT_FLAG_INLINE) e.first_block = first_block;
        entry = build_entity_entry(&e, (e.flags & AEFS_ENT_FLAG_INLINE) ? content : NULL,
                                   inline_len, type, tx, tx, first_block, &entry_len);
        if (!entry) {
            snprintf(err, errlen, "日志条目组装失败（长度口径不一致）");
            return 0;
        }
        if (!log_commit(p, first_block, seg, need, entry, entry_len, err, errlen)) {
            free(entry);
            return 0;
        }
        free(entry);
    }
    /* 区段分配表随内容块一起提交 */
    if (!(e.flags & AEFS_ENT_FLAG_INLINE) && e.content_blocks > 0) {
        if (!ext_commit(p, err, errlen)) return 0;
    }
    {
        AefEntity *old = ents_find(p, &e.id);
        if (old) *old = e; else ents_push(p, &e);
    }
    {
        AefLinkRec l;
        AefLinkRec *old;
        memset(&l, 0, sizeof(l));
        aid_copy(&l.parent_hub, parent_hub);
        aid_copy(&l.child, &e.id);
        snprintf(l.name, sizeof(l.name), "%s", e.name);
        l.name_bytes = e.name_bytes;
        l.child_kind = kind;
        aid_copy(&l.body_vol, &e.body_vol);
        l.state = AEFS_LNK_STATE_LIVE;
        l.tx = tx;
        old = links_find(p, parent_hub, name);
        if (old) old->state = AEFS_LNK_STATE_TOMBSTONE;
        links_push(p, &l);
    }
    p->live_entities++;
    if (p->log_sequence <= tx) p->log_sequence = tx;
    if (out_id) aid_copy(out_id, &e.id);
    return 1;
}

int aef_write_tombstone(AefPool *p, const AethelId *parent_hub, const AethelId *child,
                        char *err, size_t errlen)
{
    AefEntity *e = ents_find(p, child);
    AefLinkRec *l;
    u8 *entry;
    u64 entry_len = 0, first_block = 0;
    u64 tx = p->log_sequence + 1;
    const char *name;

    if (!e) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(child, hex);
        snprintf(err, errlen, "目标实体 %s 在池内不存在", hex);
        return 0;
    }
    l = links_find(p, parent_hub, e->name);
    if (!l) {
        snprintf(err, errlen, "父枢纽下没有名为 \"%s\" 的存活连接", e->name);
        return 0;
    }
    name = e->name;
    entry = build_tombstone_entry(parent_hub, child, name, tx, tx, &entry_len);
    if (!entry) {
        snprintf(err, errlen, "墓碑条目组装失败（长度口径不一致）");
        return 0;
    }
    if (!log_append(p, entry, entry_len, &first_block, err, errlen)) {
        free(entry);
        return 0;
    }
    free(entry);
    (void)first_block;
    l->state = AEFS_LNK_STATE_TOMBSTONE;
    l->tx = tx;
    e->flags |= AEFS_ENT_FLAG_TOMBSTONE;
    {
        AefLinkRec t;
        memset(&t, 0, sizeof(t));
        aid_copy(&t.parent_hub, parent_hub);
        aid_copy(&t.child, child);
        snprintf(t.name, sizeof(t.name), "%s", name);
        t.name_bytes = (u32)strlen(name);
        t.state = AEFS_LNK_STATE_TOMBSTONE;
        t.tx = tx;
        links_push(p, &t);
    }
    if (p->live_entities) p->live_entities--;
    return 1;
}

int aef_write_volume(AefPool *p, const AefVolumeRec *v, char *err, size_t errlen)
{
    u8 *entry;
    u64 entry_len = 0, first_block = 0;
    u64 tx = p->log_sequence + 1;
    AefVolumeRec vol = *v;

    if (aef_volume_by_label(p, vol.label)) {
        snprintf(err, errlen, "池内已存在名为 \"%s\" 的卷", vol.label);
        return 0;
    }
    if (aid_is_zero(&vol.id)) {
        u8 seed[32];
        memcpy(seed, p->pool_id.b, 32);
        aid_derive(&vol.id, seed, vol.label, p->live_entities + 1);
    }
    if (aef_volume_by_id(p, &vol.id)) {
        snprintf(err, errlen, "池内已存在同一 AethelID 的卷");
        return 0;
    }
    entry = build_volume_entry(&vol, &p->root_hub_id, tx, tx, &entry_len);
    if (!entry) {
        snprintf(err, errlen, "卷条目组装失败（长度口径不一致）");
        return 0;
    }
    if (!log_append(p, entry, entry_len, &first_block, err, errlen)) {
        free(entry);
        return 0;
    }
    free(entry);
    /* 卷清单块是卷记录的权威容器（日志条目是它的可核对副本） */
    if (!aef_volume_registry_append(p, &vol, err, errlen)) return 0;
    if (p->log_sequence <= tx) p->log_sequence = tx;
    (void)first_block;
    {
        AefEntity e;
        memset(&e, 0, sizeof(e));
        aid_copy(&e.id, &vol.id);
        aid_copy(&e.parent_hub, &p->root_hub_id);
        aid_copy(&e.body_vol, &vol.id);
        snprintf(e.name, sizeof(e.name), "%s", vol.label);
        e.name_bytes = vol.label_bytes ? vol.label_bytes : (u32)strlen(vol.label);
        e.kind = AEFS_KIND_VOLUME;
        e.tx = tx;
        {
            AefEntity *old = ents_find(p, &e.id);
            if (old) *old = e; else ents_push(p, &e);
        }
    }
    {
        AefLinkRec l;
        memset(&l, 0, sizeof(l));
        aid_copy(&l.parent_hub, &p->root_hub_id);
        aid_copy(&l.child, &vol.id);
        snprintf(l.name, sizeof(l.name), "%s", vol.label);
        l.name_bytes = (u32)strlen(l.name);
        l.child_kind = AEFS_KIND_VOLUME;
        aid_copy(&l.body_vol, &vol.id);
        l.state = AEFS_LNK_STATE_LIVE;
        l.tx = tx;
        links_push(p, &l);
    }
    p->live_entities++;
    return 1;
}

/* ---- 内容块区段分配表 ---- */

static int ext_load(AefPool *p, char *err, size_t errlen)
{
    u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    u32 count, i;
    char e2[MAX_ERR];

    p->ext_count = 0;
    p->ext_cap = 0;
    free(p->exts);
    p->exts = NULL;
    p->ext_next_free = 0;
    p->ext_used_blocks = 0;

    if (!pool_read_block(p, AEFS_EXTENT_MAP_BLOCK, blk, 0, e2, sizeof(e2))) {
        free(blk);
        snprintf(err, errlen, "读取区段分配表失败：%s", e2);
        return 0;
    }
    if (get_u64(blk, AEFS_EXT_OFF_MAGIC_) == 0 ||
        memcmp(blk, "AEFS/EXT", AEFS_POOL_MAGIC_LEN) != 0) {
        /* 池尚未写入任何内容块：视为空表（不是错误） */
        p->ext_next_free = AEFS_LOG_FIRST_BLOCK + p->log_segments * AEFS_BLOCKS_PER_SEGMENT;
        free(blk);
        return 1;
    }
    if (!pool_read_block(p, AEFS_EXTENT_MAP_BLOCK, blk, 1, e2, sizeof(e2))) {
        free(blk);
        snprintf(err, errlen, "区段分配表校验失败：%s", e2);
        return 0;
    }
    count = get_u32(blk, AEFS_EXT_OFF_REC_COUNT_);
    if (count > AEFS_EXT_REC_MAX) {
        free(blk);
        snprintf(err, errlen, "区段分配表记录数 %u 超过上限 %u", count, AEFS_EXT_REC_MAX);
        return 0;
    }
    p->ext_next_free = get_u64(blk, AEFS_EXT_OFF_NEXT_FREE_);
    p->ext_used_blocks = get_u64(blk, AEFS_EXT_OFF_USED_BLOCKS_);
    for (i = 0; i < count; i++) {
        const u8 *r = blk + AEFS_EXT_OFF_REC_OFF_ + (size_t)i * AEFS_EXT_REC_SIZE;
        AefExtent x;
        memset(&x, 0, sizeof(x));
        get_bytes(r, AEFS_EXT_REC_OFF_OWNER, x.owner.b, AETHEL_ID_SIZE);
        x.first_block = get_u64(r, AEFS_EXT_REC_OFF_FIRST);
        x.blocks = get_u64(r, AEFS_EXT_REC_OFF_BLOCKS);
        x.tx = get_u64(r, AEFS_EXT_REC_OFF_TX);
        if (x.blocks == 0 || x.first_block < AEFS_LOG_FIRST_BLOCK ||
            x.first_block + x.blocks > p->pool_blocks) {
            free(blk);
            snprintf(err, errlen, "区段记录 %u 非法：首块 %llu 块数 %llu",
                     i, (unsigned long long)x.first_block, (unsigned long long)x.blocks);
            return 0;
        }
        if (p->ext_count == p->ext_cap) {
            p->ext_cap = p->ext_cap ? p->ext_cap * 2 : 16;
            p->exts = (AefExtent *)aef_realloc(p->exts, p->ext_cap * sizeof(AefExtent));
        }
        p->exts[p->ext_count++] = x;
    }
    free(blk);
    if (p->ext_next_free == 0) {
        p->ext_next_free = AEFS_LOG_FIRST_BLOCK + p->log_segments * AEFS_BLOCKS_PER_SEGMENT;
    }
    return 1;
}

static int ext_commit(AefPool *p, char *err, size_t errlen)
{
    u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    u32 i;
    memset(blk, 0, AEFS_BLOCK_SIZE);
    memcpy(blk, "AEFS/EXT", AEFS_POOL_MAGIC_LEN);
    put_u32(blk, AEFS_EXT_OFF_VERSION_, 1);
    put_u64(blk, AEFS_EXT_OFF_NEXT_FREE_, p->ext_next_free);
    put_u64(blk, AEFS_EXT_OFF_USED_BLOCKS_, p->ext_used_blocks);
    put_u32(blk, AEFS_EXT_OFF_REC_COUNT_, (u32)p->ext_count);
    for (i = 0; i < p->ext_count && i < AEFS_EXT_REC_MAX; i++) {
        u8 *r = blk + AEFS_EXT_OFF_REC_OFF_ + (size_t)i * AEFS_EXT_REC_SIZE;
        put_bytes(r, AEFS_EXT_REC_OFF_OWNER, p->exts[i].owner.b, AETHEL_ID_SIZE);
        put_u64(r, AEFS_EXT_REC_OFF_FIRST, p->exts[i].first_block);
        put_u64(r, AEFS_EXT_REC_OFF_BLOCKS, p->exts[i].blocks);
        put_u64(r, AEFS_EXT_REC_OFF_TX, p->exts[i].tx);
    }
    if (!pool_write_block(p, AEFS_EXTENT_MAP_BLOCK, blk, err, errlen)) {
        free(blk);
        return 0;
    }
    free(blk);
    if (!img_flush(p->im)) {
        snprintf(err, errlen, "区段分配表同步到介质失败");
        return 0;
    }
    return 1;
}

static u64 ext_alloc(AefPool *p, u64 blocks, const AethelId *owner, u64 tx,
                     char *err, size_t errlen)
{
    u64 first = p->ext_next_free;
    if (first == 0) {
        first = AEFS_LOG_FIRST_BLOCK + p->log_segments * AEFS_BLOCKS_PER_SEGMENT;
    }
    if (first + blocks > p->pool_blocks) {
        snprintf(err, errlen,
                 "内容块空间不足：需要 %llu 块，剩余 %llu 块（可用上界 %llu）",
                 (unsigned long long)blocks,
                 (unsigned long long)(p->pool_blocks > first ? p->pool_blocks - first : 0),
                 (unsigned long long)p->pool_blocks);
        return 0;
    }
    if (p->ext_count >= AEFS_EXT_REC_MAX) {
        snprintf(err, errlen,
                 "区段分配表已满（上限 %u 条）；这是本实现的已知限制，见 STATUS.md",
                 AEFS_EXT_REC_MAX);
        return 0;
    }
    if (p->ext_count == p->ext_cap) {
        p->ext_cap = p->ext_cap ? p->ext_cap * 2 : 16;
        p->exts = (AefExtent *)aef_realloc(p->exts, p->ext_cap * sizeof(AefExtent));
    }
    memset(&p->exts[p->ext_count], 0, sizeof(AefExtent));
    aid_copy(&p->exts[p->ext_count].owner, owner);
    p->exts[p->ext_count].first_block = first;
    p->exts[p->ext_count].blocks = blocks;
    p->exts[p->ext_count].tx = tx;
    p->ext_count++;
    p->ext_next_free = first + blocks;
    p->ext_used_blocks += blocks;
    return first;
}

/* ---- 卷清单块 ---- */

int aef_volume_registry_load(AefPool *p, char *err, size_t errlen)
{
    u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    u32 count, i;
    char e2[MAX_ERR];

    p->vol_count = 0;
    p->vol_cap = 0;
    free(p->vols);
    p->vols = NULL;

    if (!pool_read_block(p, AEFS_VOLUME_RECORD_BLOCK, blk, 0, e2, sizeof(e2))) {
        free(blk);
        snprintf(err, errlen, "读取卷清单块失败：%s", e2);
        return 0;
    }
    if (memcmp(blk, "AEFS/VOL", AEFS_POOL_MAGIC_LEN) != 0) {
        free(blk);
        return 1;   /* 尚未写入任何卷 */
    }
    if (!pool_read_block(p, AEFS_VOLUME_RECORD_BLOCK, blk, 1, e2, sizeof(e2))) {
        free(blk);
        snprintf(err, errlen, "卷清单块校验失败：%s", e2);
        return 0;
    }
    count = get_u32(blk, AEFS_VREG_OFF_COUNT_);
    if (count > AEFS_VREG_REC_MAX) {
        free(blk);
        snprintf(err, errlen, "卷清单记录数 %u 超过上限 %u", count, AEFS_VREG_REC_MAX);
        return 0;
    }
    p->vol_cap = count ? count : 1;
    p->vols = (AefVolumeRec *)aef_alloc(sizeof(AefVolumeRec) * (p->vol_cap + 8));
    p->vol_cap += 8;
    for (i = 0; i < count; i++) {
        const u8 *r = blk + AEFS_VREG_OFF_REC_OFF_ + (size_t)i * AEFS_VOL_REC_SIZE;
        AefVolumeRec v;
        if (!aef_vrec_deserialize(r, &v, e2, sizeof(e2))) {
            free(blk);
            free(p->vols);
            p->vols = NULL;
            p->vol_count = p->vol_cap = 0;
            snprintf(err, errlen, "卷清单第 %u 条记录非法：%s", i, e2);
            return 0;
        }
        p->vols[p->vol_count++] = v;
    }
    free(blk);
    return 1;
}

static int vreg_commit(AefPool *p, char *err, size_t errlen)
{
    u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    u32 i;
    memset(blk, 0, AEFS_BLOCK_SIZE);
    memcpy(blk, "AEFS/VOL", AEFS_POOL_MAGIC_LEN);
    put_u32(blk, AEFS_VREG_OFF_VERSION_, 1);
    put_u32(blk, AEFS_VREG_OFF_COUNT_, (u32)p->vol_count);
    for (i = 0; i < p->vol_count && i < AEFS_VREG_REC_MAX; i++) {
        aef_vrec_serialize(&p->vols[i], blk + AEFS_VREG_OFF_REC_OFF_ + (size_t)i * AEFS_VOL_REC_SIZE);
    }
    if (!pool_write_block(p, AEFS_VOLUME_RECORD_BLOCK, blk, err, errlen)) {
        free(blk);
        return 0;
    }
    free(blk);
    if (!img_flush(p->im)) {
        snprintf(err, errlen, "卷清单同步到介质失败");
        return 0;
    }
    return 1;
}

int aef_volume_registry_append(AefPool *p, const AefVolumeRec *v, char *err, size_t errlen)
{
    if (p->vol_count >= AEFS_VREG_REC_MAX) {
        snprintf(err, errlen, "卷清单已满（上限 %u 条）", AEFS_VREG_REC_MAX);
        return 0;
    }
    if (p->vol_count == p->vol_cap) {
        p->vol_cap = p->vol_cap ? p->vol_cap * 2 : 8;
        p->vols = (AefVolumeRec *)aef_realloc(p->vols, p->vol_cap * sizeof(AefVolumeRec));
    }
    p->vols[p->vol_count++] = *v;
    return vreg_commit(p, err, errlen);
}

/* ---- 读取实体内容 ---- */

static int read_inline_payload(AefPool *p, const AefEntity *e, u8 **out, u64 *out_len,
                               char *err, size_t errlen)
{
    u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
    u64 base = e->first_block;
    u32 total_len, payload_len;
    u8 *entry;
    u64 got, b, consumed;

    if (base == 0 || base >= p->pool_blocks) {
        free(blk);
        snprintf(err, errlen, "实体 \"%s\" 记录的条目首块 %llu 非法",
                 e->name, (unsigned long long)base);
        return 0;
    }
    if (!pool_read_block(p, base, blk, 1, err, errlen)) {
        free(blk);
        return 0;
    }
    total_len = get_u32(blk, AEFS_LOG_OFF_TOTAL_LEN);
    payload_len = get_u32(blk, AEFS_LOG_OFF_PAYLOAD_LEN);
    if (total_len < AEFS_LOG_HEADER_SIZE + AEFS_PAY_HEADER_SIZE ||
        total_len > 64u * 1024u * 1024u) {
        free(blk);
        snprintf(err, errlen, "实体 \"%s\" 的条目长度 %u 非法", e->name, total_len);
        return 0;
    }
    /* 与全池扫描同一口径：载荷起点恒为 AEFS_LOG_HEADER_SIZE，绝不由
     * total - payload 反推（旧 64 字节头镜像在此必须被拒绝）。 */
    if (total_len != log_entry_total_len(payload_len)) {
        free(blk);
        snprintf(err, errlen,
                 "实体 \"%s\" 的条目长度口径不一致：total=%u payload=%u，按 %u 字节头应为 %u",
                 e->name, total_len, payload_len, (unsigned)AEFS_LOG_HEADER_SIZE,
                 log_entry_total_len(payload_len));
        return 0;
    }
    entry = (u8 *)aef_alloc(total_len);
    consumed = (total_len + AEFS_BLOCK_PAYLOAD_SIZE - 1) / AEFS_BLOCK_PAYLOAD_SIZE;
    got = 0;
    for (b = 0; b < consumed; b++) {
        u8 *bb = (b == 0) ? blk : (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        u64 chunk = total_len - got;
        if (chunk > AEFS_BLOCK_PAYLOAD_SIZE) chunk = AEFS_BLOCK_PAYLOAD_SIZE;
        if (b != 0 && !pool_read_block(p, base + b, bb, 1, err, errlen)) {
            free(bb); free(entry); free(blk);
            return 0;
        }
        memcpy(entry + got, bb, (size_t)chunk);
        got += chunk;
        if (b != 0) free(bb);
    }
    free(blk);
    {
        u32 stored = get_u32(entry, AEFS_LOG_OFF_CHECKSUM);
        u32 actual = aef_block_checksum_field(entry, total_len, AEFS_LOG_OFF_CHECKSUM);
        if (stored != actual) {
            free(entry);
            snprintf(err, errlen, "实体 \"%s\" 的日志条目 XXH3-32 失败：存储 0x%08X 实算 0x%08X",
                     e->name, stored, actual);
            return 0;
        }
    }
    {
        u64 pay = AEFS_LOG_HEADER_SIZE;
        u64 inline_len = e->inline_bytes;
        if (inline_len > payload_len ||
            pay + AEFS_PAY_INLINE_DATA_OFF + inline_len > total_len) {
            free(entry);
            snprintf(err, errlen, "实体 \"%s\" 的内联长度 %llu 越出条目", e->name,
                     (unsigned long long)inline_len);
            return 0;
        }
        *out = (u8 *)aef_alloc((size_t)inline_len + 1);
        memcpy(*out, entry + pay + AEFS_PAY_INLINE_DATA_OFF, (size_t)inline_len);
        *out_len = inline_len;
    }
    free(entry);
    return 1;
}

int aef_read_entity(AefPool *p, const AefEntity *e, u8 **out, u64 *out_len,
                    char *err, size_t errlen)
{
    if (e->flags & AEFS_ENT_FLAG_TOMBSTONE) {
        snprintf(err, errlen, "实体 \"%s\" 已被墓碑标记为删除", e->name);
        return 0;
    }
    if (e->kind == AEFS_KIND_HUB) {
        snprintf(err, errlen, "\"%s\" 是枢纽，没有可读取的数据内容", e->name);
        return 0;
    }
    if (e->flags & AEFS_ENT_FLAG_INLINE) return read_inline_payload(p, e, out, out_len, err, errlen);

    /* 内容块路径 */
    if (e->content_blocks == 0 || e->first_block == 0) {
        *out = (u8 *)aef_alloc(1);
        *out_len = 0;
        return 1;
    }
    if (e->first_block + e->content_blocks > p->pool_blocks) {
        snprintf(err, errlen, "实体 \"%s\" 的内容块区间 %llu+%llu 越出池尾",
                 e->name, (unsigned long long)e->first_block,
                 (unsigned long long)e->content_blocks);
        return 0;
    }
    {
        u64 total = e->content_blocks * AEFS_BLOCK_PAYLOAD_SIZE;
        u8 *buf = (u8 *)aef_alloc((size_t)total + 1);
        u64 i, got = 0;
        if (e->size_bytes > total) {
            free(buf);
            snprintf(err, errlen, "实体 \"%s\" 声明 %llu 字节，但 %llu 个内容块最多容纳 %llu 字节",
                     e->name, (unsigned long long)e->size_bytes,
                     (unsigned long long)e->content_blocks, (unsigned long long)total);
            return 0;
        }
        for (i = 0; i < e->content_blocks; i++) {
            u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
            u64 want = e->size_bytes - got;
            if (want > AEFS_BLOCK_PAYLOAD_SIZE) want = AEFS_BLOCK_PAYLOAD_SIZE;
            if (!pool_read_block(p, e->first_block + i, blk, 1, err, errlen)) {
                free(blk);
                free(buf);
                return 0;
            }
            memcpy(buf + got, blk, (size_t)want);
            got += want;
            free(blk);
            if (got >= e->size_bytes) break;
        }
        if (got != e->size_bytes) {
            free(buf);
            snprintf(err, errlen, "实体 \"%s\" 内容不完整：读到 %llu / %llu 字节",
                     e->name, (unsigned long long)got, (unsigned long long)e->size_bytes);
            return 0;
        }
        *out = buf;
        *out_len = e->size_bytes;
        return 1;
    }
}

/* ================================================================== *
 * 9. 打开实现（放在最后，便于前面函数都已定义）
 * ================================================================== */

static AefPool *pool_open_impl(const char *img_path, const char *pool_label,
                               u32 want_index, char *err, size_t errlen)
{
    Image *im;
    DiskGeom g;
    AdlHeader hdr;
    AdlEntry entries[ADL_ENTRY_COUNT];
    u32 count = 0, i;
    AdlEntry *chosen = NULL;
    AefPool *p;

    im = img_open(img_path, 1);
    if (!im) {
        snprintf(err, errlen, "无法打开镜像 \"%s\"", img_path);
        return NULL;
    }
    /* 用镜像自身的 GPT 头确定 M（与 format 时用的 ESP 大小无关） */
    if (!geom_detect_from_gpt(im, &g, err, errlen)) {
        img_close(im);
        return NULL;
    }
    if (!adl_read_header_at(im, g.adl_primary_header, &hdr, err, errlen)) {
        char e2[512], e3[512];
        snprintf(e2, sizeof(e2), "%s", err);
        /* 主 ADL 头不可用：退回备份 ADL 头（LBA Last） */
        if (!adl_read_header_at(im, g.adl_backup_header, &hdr, e3, sizeof(e3))) {
            img_close(im);
            snprintf(err, errlen,
                     "主 ADL 头部（LBA %llu）不可用：%s；备份 ADL 头部（LBA %llu）也不可用：%s",
                     (unsigned long long)g.adl_primary_header, e2,
                     (unsigned long long)g.adl_backup_header, e3);
            return NULL;
        }
        aef_warn("主 ADL 头部不可用，已改用备份 ADL 头部：%s", e2);
    }
    /* 契约要求：一切布局以 ADL Header 字段为准，不硬编码 */
    if (!adl_derive_geometry(img_size(im), &hdr, &g, err, errlen)) {
        img_close(im);
        return NULL;
    }

    if (want_index != (u32)-1) {
        u8 raw[ADL_ENTRY_SIZE];
        if (!adl_table_read_entry(im, hdr.table_lba, hdr.table_entry_size, want_index, raw)) {
            img_close(im);
            snprintf(err, errlen, "读取分区表项 %u 失败", want_index);
            return NULL;
        }
        if (!adl_entry_deserialize(raw, &entries[0], err, errlen)) {
            img_close(im);
            return NULL;
        }
        if (!entries[0].used) {
            img_close(im);
            snprintf(err, errlen, "分区表项 %u 为空", want_index);
            return NULL;
        }
        count = 1;
        chosen = &entries[0];
    } else {
        if (!adl_table_scan(im, hdr.table_lba, hdr.table_entry_size,
                            entries, ADL_ENTRY_COUNT, &count, err, errlen)) {
            img_close(im);
            return NULL;
        }
        for (i = 0; i < count; i++) {
            char tn[AETHEL_ID_SIZE + 1];
            aid_type_name(&entries[i].type, tn);
            if (strcmp(tn, ADL_TYPE_POOL) != 0) continue;
            if (pool_label && *pool_label && strcmp(entries[i].name, pool_label) != 0) continue;
            chosen = &entries[i];
            break;
        }
        if (!chosen) {
            img_close(im);
            if (pool_label && *pool_label)
                snprintf(err, errlen, "镜像上没有名为 \"%s\" 的 AEFS 存储池", pool_label);
            else
                snprintf(err, errlen, "镜像上没有任何 AEFS/POOL 分区");
            return NULL;
        }
    }

    p = (AefPool *)aef_alloc(sizeof(AefPool));
    p->im = im;
    p->geom = g;
    p->partition_start = chosen->start_lba;
    p->partition_end = chosen->end_lba;
    p->pool_first_lba = chosen->start_lba;
    p->pool_blocks = (chosen->end_lba - chosen->start_lba + 1) / AEFS_SECTORS_PER_BLOCK;
    p->checkpoint_block = AEFS_CHECKPOINT_BLOCK_FIRST;
    p->checkpoint_uses_first = 1;
    p->btree_root = 0;
    p->btree_nodes = 0;
    snprintf(p->pool_label, sizeof(p->pool_label), "%s", chosen->name);
    aid_copy(&p->pool_id, &chosen->id);

    /* 读两个 Anchor 副本，取序号较大者作为权威（GAP/LAYOUT：副本选择规则
     * 由本实现定义，并写进 LAYOUT.md） */
    {
        u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        AefPool cand0, cand1;
        u64 s0 = 0, s1 = 0;
        int ok0, ok1;
        char e0[MAX_ERR], e1[MAX_ERR];

        memset(&cand0, 0, sizeof(cand0));
        memset(&cand1, 0, sizeof(cand1));
        cand0.im = im; cand1.im = im;
        cand0.pool_first_lba = p->pool_first_lba;
        cand1.pool_first_lba = p->pool_first_lba;
        cand0.pool_blocks = p->pool_blocks;
        cand1.pool_blocks = p->pool_blocks;

        if (!img_read_block(im, (aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_0) * AEFS_SECTOR_SIZE) / AEFS_BLOCK_SIZE, blk)) {
            free(blk);
            aef_pool_close(p);
            snprintf(err, errlen, "读取主 Anchor Block 失败");
            return NULL;
        }
        ok0 = anchor_parse(blk, &cand0, &s0, e0, sizeof(e0));
        if (!img_read_block(im, (aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_1) * AEFS_SECTOR_SIZE) / AEFS_BLOCK_SIZE, blk)) {
            free(blk);
            aef_pool_close(p);
            snprintf(err, errlen, "读取备份 Anchor Block 失败");
            return NULL;
        }
        ok1 = anchor_parse(blk, &cand1, &s1, e1, sizeof(e1));
        free(blk);

        p->anchor0_ok = ok0;
        p->anchor1_ok = ok1;
        if (!ok0 && !ok1) {
            aef_pool_close(p);
            snprintf(err, errlen,
                     "两个 Anchor Block 都无法解析：副本0=[%s]；副本1=[%s]", e0, e1);
            return NULL;
        }
        if (ok1 && (!ok0 || s1 > s0)) {
            if (!ok0) aef_warn("Anchor 副本 0 不可解析，改用副本 1：%s", e0);
            else if (s1 > s0 + 2)
                aef_warn("Anchor 副本 1 的序号（%llu）比副本 0（%llu）领先超过一个提交周期，"
                         "可能存在未完成的提交", (unsigned long long)s1, (unsigned long long)s0);
            p->media_profile = cand1.media_profile;
            p->segment_count = cand1.segment_count;
            p->log_segments = cand1.log_segments;
            aid_copy(&p->root_hub_id, &cand1.root_hub_id);
            p->active_segment_index = cand1.active_segment_index;
            p->append_cursor = cand1.append_cursor;
            p->log_sequence = cand1.log_sequence;
            p->btree_root = cand1.btree_root;
            p->btree_nodes = cand1.btree_nodes;
            snprintf(p->pool_label, sizeof(p->pool_label), "%s", cand1.pool_label);
            aid_copy(&p->pool_id, &cand1.pool_id);
        } else {
            p->media_profile = cand0.media_profile;
            p->segment_count = cand0.segment_count;
            p->log_segments = cand0.log_segments;
            aid_copy(&p->root_hub_id, &cand0.root_hub_id);
            p->active_segment_index = cand0.active_segment_index;
            p->append_cursor = cand0.append_cursor;
            p->log_sequence = cand0.log_sequence;
            p->btree_root = cand0.btree_root;
            p->btree_nodes = cand0.btree_nodes;
            snprintf(p->pool_label, sizeof(p->pool_label), "%s", cand0.pool_label);
            aid_copy(&p->pool_id, &cand0.pool_id);
        }
        p->anchor_seq_0 = (u32)s0;
        p->anchor_seq_1 = (u32)s1;
    }

    /* 校验检查点（两个都试） */
    {
        u8 *blk = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        AefCheckpoint c;
        u64 i2;
        int found = 0;
        for (i2 = 0; i2 < AEFS_CHECKPOINT_BLOCK_COUNT; i2++) {
            char e2[MAX_ERR];
            if (!pool_read_block(p, AEFS_CHECKPOINT_BLOCK_FIRST + i2, blk, 0, e2, sizeof(e2)))
                continue;
            if (memcmp(blk, "AEFS/CKP", AEFS_POOL_MAGIC_LEN) != 0) continue;
            if (ckpt_parse(p, blk, &c, e2, sizeof(e2))) {
                p->checkpoint_seq = c.seq;
                p->checkpoint_at_block = AEFS_CHECKPOINT_BLOCK_FIRST + i2;
                found = 1;
            }
        }
        if (!found) {
            aef_warn("池 %s 的两个 Checkpoint 都无法通过校验（格式仍可读，建议运行 fsck --repair）",
                     p->pool_label);
        }
        free(blk);
    }

    if (!pool_load(p, err, errlen)) {
        aef_pool_close(p);
        return NULL;
    }
    if (!ext_load(p, err, errlen)) {
        aef_pool_close(p);
        return NULL;
    }
    if (!aef_volume_registry_load(p, err, errlen)) {
        aef_pool_close(p);
        return NULL;
    }
    return p;
}

/* ================================================================== *
 * 10. 一致性检查
 * ================================================================== */

int aefs_check(const char *img_path, const DiskGeom *g, u32 adl_index,
               u64 part_start, u64 part_end,
               AefsReport *rep, char *err, size_t errlen, int json)
{
    AefPool *p;
    Image *im;
    DiskGeom gg;
    AefPool tmp;
    char e2[MAX_ERR];
    u64 seg, blk;
    LoadCtx ctx;

    (void)adl_index;
    (void)json;
    memset(rep, 0, sizeof(*rep));

    im = img_open(img_path, 0);
    if (!im) {
        snprintf(err, errlen, "无法以只读方式打开镜像 \"%s\"", img_path);
        return 0;
    }
    if (g) {
        gg = *g;
    } else {
        AdlHeader hh;
        char e0[MAX_ERR];
        if (!geom_from_image(img_size(im), &gg, e0, sizeof(e0)) ||
            !adl_read_header_at(im, gg.adl_primary_header, &hh, e0, sizeof(e0)) ||
            !adl_derive_geometry(img_size(im), &hh, &gg, e0, sizeof(e0))) {
            img_close(im);
            snprintf(err, errlen, "无法由 ADL 头部还原几何：%s", e0);
            return 0;
        }
    }

    memset(&tmp, 0, sizeof(tmp));
    tmp.im = im;
    tmp.geom = gg;
    tmp.pool_first_lba = part_start;
    tmp.pool_blocks = (part_end - part_start + 1) / AEFS_SECTORS_PER_BLOCK;
    tmp.checkpoint_block = AEFS_CHECKPOINT_BLOCK_FIRST;
    tmp.checkpoint_uses_first = 1;

    /* Anchor 副本逐个校验 */
    {
        u8 *b = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        AefPool c0 = tmp, c1 = tmp;
        u64 s0 = 0, s1 = 0;
        if (pool_read_block(&tmp, AEFS_ANCHOR_BLOCK_0, b, 0, e2, sizeof(e2))) {
            rep->anchor0_ok = anchor_parse(b, &c0, &s0, e2, sizeof(e2));
            if (!rep->anchor0_ok) { rep->reports++; aef_warn("Anchor 副本 0：%s", e2); }
        }
        if (pool_read_block(&tmp, AEFS_ANCHOR_BLOCK_1, b, 0, e2, sizeof(e2))) {
            rep->anchor1_ok = anchor_parse(b, &c1, &s1, e2, sizeof(e2));
            if (!rep->anchor1_ok) { rep->reports++; aef_warn("Anchor 副本 1：%s", e2); }
        }
        if (rep->anchor0_ok) {
            tmp.segment_count = c0.segment_count;
            tmp.log_segments = c0.log_segments;
            tmp.active_segment_index = c0.active_segment_index;
            tmp.append_cursor = c0.append_cursor;
            tmp.log_sequence = c0.log_sequence;
            aid_copy(&tmp.pool_id, &c0.pool_id);
            aid_copy(&tmp.root_hub_id, &c0.root_hub_id);
            snprintf(tmp.pool_label, sizeof(tmp.pool_label), "%s", c0.pool_label);
        } else if (rep->anchor1_ok) {
            tmp.segment_count = c1.segment_count;
            tmp.log_segments = c1.log_segments;
            tmp.active_segment_index = c1.active_segment_index;
            tmp.append_cursor = c1.append_cursor;
            tmp.log_sequence = c1.log_sequence;
            aid_copy(&tmp.pool_id, &c1.pool_id);
            aid_copy(&tmp.root_hub_id, &c1.root_hub_id);
            snprintf(tmp.pool_label, sizeof(tmp.pool_label), "%s", c1.pool_label);
        } else {
            free(b);
            img_close(im);
            snprintf(err, errlen, "两个 Anchor Block 都不可解析，无法继续检查");
            return 0;
        }
        if (rep->anchor0_ok && rep->anchor1_ok && s0 != s1) {
            /* 双副本交替提交本来就会让序号相差一个提交周期，这是正常状态，
             * 不判定为不一致、也不计入报告条数。只有差值超过 2 才可疑。 */
            u64 lo = (s0 < s1) ? s0 : s1;
            u64 hi = (s0 > s1) ? s0 : s1;
            if (hi - lo > 2) {
                rep->reports++;
                aef_warn("两个 Anchor 副本序号相差 %llu（%llu 与 %llu），"
                         "超过一个提交周期：可能存在未完成的提交",
                         (unsigned long long)(hi - lo),
                         (unsigned long long)s0, (unsigned long long)s1);
            }
        }
        free(b);
    }

    p = &tmp;
    if (p->log_segments == 0 || p->log_segments > p->segment_count) {
        img_close(im);
        snprintf(err, errlen, "Anchor 声明的日志段数非法");
        return 0;
    }

    /* Checkpoint */
    {
        u8 *b = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        u64 i;
        int any = 0;
        for (i = 0; i < AEFS_CHECKPOINT_BLOCK_COUNT; i++) {
            AefCheckpoint c;
            if (!pool_read_block(p, AEFS_CHECKPOINT_BLOCK_FIRST + i, b, 0, e2, sizeof(e2)))
                continue;
            if (memcmp(b, "AEFS/CKP", AEFS_POOL_MAGIC_LEN) != 0) continue;
            if (ckpt_parse(p, b, &c, e2, sizeof(e2))) any = 1;
            else rep->reports++;
        }
        rep->checkpoint_ok = any;
        if (!any) { rep->reports++; aef_warn("两个 Checkpoint 都无法通过校验"); }
        free(b);
    }

    /* ---- 池级固定元数据块逐块验校验和 ----
     * 这是"绝不静默"的硬要求：Anchor / Checkpoint / 区段分配表 / 卷清单
     * 都在池首固定块里，必须逐个验证它们的块尾 XXH3-32。 */
    {
        static const u64 meta_blocks[] = {
            AEFS_ANCHOR_BLOCK_0, AEFS_ANCHOR_BLOCK_1,
            AEFS_CHECKPOINT_BLOCK_FIRST, AEFS_CHECKPOINT_BLOCK_FIRST + 1,
            AEFS_EXTENT_MAP_BLOCK, AEFS_VOLUME_RECORD_BLOCK
        };
        size_t mb;
        for (mb = 0; mb < sizeof(meta_blocks) / sizeof(meta_blocks[0]); mb++) {
            u8 *b = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
            rep->blocks_checked++;
            if (!pool_read_block(p, meta_blocks[mb], b, 1, e2, sizeof(e2))) {
                rep->blocks_bad++;
                /* Anchor / Checkpoint 已在上面单独报过，避免重复刷屏 */
                if (meta_blocks[mb] != AEFS_ANCHOR_BLOCK_0 &&
                    meta_blocks[mb] != AEFS_ANCHOR_BLOCK_1 &&
                    meta_blocks[mb] != AEFS_CHECKPOINT_BLOCK_FIRST &&
                    meta_blocks[mb] != AEFS_CHECKPOINT_BLOCK_FIRST + 1) {
                    rep->reports++;
                    aef_warn("池级元数据块 %llu 的块尾 XXH3-32 失败：%s",
                             (unsigned long long)meta_blocks[mb], e2);
                }
            }
            free(b);
        }
    }

    /* ---- SSA 区逐块验校验和（含未使用段所在块，只要该块非全零） ---- */
    {
        u64 blk;
        for (blk = AEFS_SSA_FIRST_BLOCK; blk < AEFS_FIXED_META_BLOCKS; blk++) {
            u8 *b = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
            int all_zero = 1;
            size_t k;
            if (!pool_read_block(p, blk, b, 0, e2, sizeof(e2))) {
                rep->blocks_bad++; rep->reports++;
                aef_warn("SSA 区块 %llu 读取失败：%s", (unsigned long long)blk, e2);
                free(b);
                continue;
            }
            for (k = 0; k < AEFS_BLOCK_SIZE; k++) if (b[k]) { all_zero = 0; break; }
            if (!all_zero) {
                rep->blocks_checked++;
                if (!pool_read_block(p, blk, b, 1, e2, sizeof(e2))) {
                    rep->blocks_bad++; rep->reports++;
                    aef_warn("SSA 区块 %llu 的块尾 XXH3-32 失败：%s",
                             (unsigned long long)blk, e2);
                }
            }
            free(b);
        }
    }

    /* SSA 全量 + 每个"已用"日志块的块尾校验（含全部已写日志段） */
    for (seg = 0; seg < p->segment_count; seg++) {
        u8 ssa[AEFS_SSA_ENTRY_SIZE];
        SsaInfo si;
        if (!ssa_entry_read(p, seg, ssa, e2, sizeof(e2))) {
            rep->ssa_entries_bad++; rep->reports++;
            continue;
        }
        if (!ssa_entry_parse(ssa, &si, e2, sizeof(e2))) {
            rep->ssa_entries_bad++; rep->reports++;
            aef_warn("段 %llu 的 SSA 摘要非法：%s", (unsigned long long)seg, e2);
            continue;
        }
        for (blk = AEFS_SEGMENT_FIRST_DATA_BLOCK; blk < si.used; blk++) {
            u8 *b = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
            u64 abs = seg * AEFS_BLOCKS_PER_SEGMENT + blk;
            if (abs >= p->pool_blocks) break;
            rep->blocks_checked++;
            if (!pool_read_block(p, abs, b, 1, e2, sizeof(e2))) {
                rep->blocks_bad++;
                rep->reports++;
                aef_warn("段 %llu 块 %llu（池内块 %llu）块尾校验失败：%s",
                         (unsigned long long)seg, (unsigned long long)blk,
                         (unsigned long long)abs, e2);
            }
            free(b);
        }
    }

    /* 日志重建 + 一致性核对 */
    ctx.p = p;
    ctx.rep = rep;
    p->ent_count = 0; p->ent_cap = 0; p->ents = NULL;
    p->link_count = 0; p->link_cap = 0; p->links = NULL;
    p->live_entities = 0;
    for (seg = AEFS_LOG_SEGMENT_FIRST_INDEX;
         seg < AEFS_LOG_SEGMENT_FIRST_INDEX + p->log_segments; seg++) {
        if (!scan_segment(p, seg, load_entry_cb, &ctx, rep, e2, sizeof(e2))) {
            rep->reports++;
            aef_warn("扫描段 %llu 失败：%s", (unsigned long long)seg, e2);
        }
    }
    rep->live_entities = p->live_entities;
    {
        size_t i;
        for (i = 0; i < p->ent_count; i++) {
            if (p->ents[i].flags & AEFS_ENT_FLAG_TOMBSTONE) continue;
            if (p->ents[i].kind == AEFS_KIND_ENTITY) {
                rep->content_bytes += p->ents[i].size_bytes;
                rep->content_blocks += p->ents[i].content_blocks;
            }
        }
    }

    /* ---- 内容块逐块验校验和 ----
     * 内容块在数据区，不被"日志段已用块"扫描覆盖，必须按区段分配表逐个验证。 */
    {
        char e3[MAX_ERR];
        if (!ext_load(p, e3, sizeof(e3))) {
            rep->reports++;
            aef_warn("区段分配表不可用：%s", e3);
        } else {
            size_t x;
            for (x = 0; x < p->ext_count; x++) {
                u64 k;
                for (k = 0; k < p->exts[x].blocks; k++) {
                    u8 *b = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
                    rep->blocks_checked++;
                    if (!pool_read_block(p, p->exts[x].first_block + k, b, 1,
                                         e3, sizeof(e3))) {
                        rep->blocks_bad++; rep->reports++;
                        aef_warn("内容块 %llu（区段 %zu）的块尾 XXH3-32 失败：%s",
                                 (unsigned long long)(p->exts[x].first_block + k), x, e3);
                    }
                    free(b);
                }
            }
            rep->content_blocks = 0;
            for (x = 0; x < p->ext_count; x++) rep->content_blocks += p->exts[x].blocks;
        }
    }

    /* 悬空检查 */
    {
        size_t i;
        for (i = 0; i < p->link_count; i++) {
            if (p->links[i].state != AEFS_LNK_STATE_LIVE) continue;
            if (!ents_find(p, &p->links[i].child)) {
                rep->links_bad++;
                rep->reports++;
                aef_warn("连接 \"%s\" 指向的实体在池内没有对应记录", p->links[i].name);
            }
        }
        for (i = 0; i < p->ent_count; i++) {
            size_t j;
            int found = 0;
            if (p->ents[i].flags & AEFS_ENT_FLAG_TOMBSTONE) continue;
            if (aid_equal(&p->ents[i].id, &p->root_hub_id)) continue;
            for (j = 0; j < p->link_count; j++) {
                if (p->links[j].state != AEFS_LNK_STATE_LIVE) continue;
                if (aid_equal(&p->links[j].child, &p->ents[i].id)) { found = 1; break; }
            }
            if (!found) {
                char hex[AETHEL_ID_HEX_SIZE + 1];
                aid_to_hex(&p->ents[i].id, hex);
                rep->entities_bad++;
                rep->reports++;
                aef_warn("实体 \"%s\"（%s）没有任何存活的父连接", p->ents[i].name, hex);
            }
        }
    }

    /* ---- 卷清单记录逐条校验（记录级，不只是块级） ---- */
    {
        AefVolumeRec *vols = NULL;
        char e4[MAX_ERR];
        if (!aef_volume_registry_load(p, e4, sizeof(e4))) {
            rep->reports++;
            aef_warn("卷清单记录非法：%s", e4);
        } else {
            size_t nv = aef_volumes(p, &vols);
            rep->live_entities += nv;   /* 卷也是实体 */
            free(vols);
        }
    }

    free(p->ents);
    free(p->links);
    free(p->exts);
    free(p->vols);
    img_close(im);
    return 1;
}
