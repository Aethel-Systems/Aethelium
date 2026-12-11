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
#include "disk/adl.h"
#include "common/serial.h"
#include "common/xxh3.h"

/* ------------------------------------------------------------------ *
 * ADL Header
 * ------------------------------------------------------------------ */

void adl_header_init(AdlHeader *h, const DiskGeom *g, const AethelId *disk_id,
                     u32 media_profile, u32 partition_count)
{
    memset(h, 0, sizeof(*h));
    h->magic = ADL_MAGIC_U64;
    aid_copy(&h->disk_id, disk_id);
    h->version = ADL_VERSION;
    h->block_size = AEFS_BLOCK_SIZE;
    h->total_blocks = g->image_sectors;
    h->table_lba = g->adl_primary_table;
    h->table_backup_lba = g->adl_backup_table;
    h->media_profile = media_profile;
    h->partition_count = partition_count;
    h->table_entry_size = ADL_ENTRY_SIZE;
    h->table_sectors = (u32)g->adl_table_sectors;
}

u32 adl_header_checksum(const u8 sector[ADL_HEADER_SIZE])
{
    /* 冻结口径（见 LAYOUT.md §2 与 STATUS.md「校验和口径」）：
     *   把 header/checksum 字段（0x58..0x5C）**按 0 参与哈希**，
     *   对整个 512 字节头部算一次 XXH3-32。
     * 注意：这与契约 §2.2 括号里写的 "over [0x00,0x58) ∪ [0x5C,0x200)"
     * （两段拼接、共 508 字节）**不是同一个值**——两者长度不同。
     * 本工具统一采用"字段置 0 + 整段哈希"，因为它是唯一一条对所有块类型
     * （512 字节头、1120 字节表项、64 字节 SSA 摘要、4096 字节块、变长日志
     * 条目）都成立的规则，不会产生例外。两种形态的期望值都固化在
     * src/common/xxh3.c 的自检表里，任何一方实现错都能立刻测出来。 */
    return aef_block_checksum_field(sector, ADL_HEADER_SIZE, ADL_OFF_CHECKSUM);
}

int adl_header_reserved_is_zero(const u8 sector[ADL_HEADER_SIZE], u32 *first_nonzero)
{
    u32 i;
    for (i = 0; i < ADL_RESERVED_BYTES; i++) {
        if (sector[ADL_OFF_RESERVED + i] != 0) {
            if (first_nonzero) *first_nonzero = ADL_OFF_RESERVED + i;
            return 0;
        }
    }
    return 1;
}

void adl_header_serialize(const AdlHeader *h, u8 out[ADL_HEADER_SIZE])
{
    memset(out, 0, ADL_HEADER_SIZE);
    /* magic：按契约的字节序列落盘 */
    memcpy(out + ADL_OFF_MAGIC, ADL_MAGIC_BYTES, ADL_MAGIC_LEN);
    put_bytes(out, ADL_OFF_DISK_ID, h->disk_id.b, AETHEL_ID_SIZE);
    put_u32(out, ADL_OFF_VERSION, h->version);
    put_u32(out, ADL_OFF_BLOCK_SIZE, h->block_size);
    put_u64(out, ADL_OFF_TOTAL_BLOCKS, h->total_blocks);
    put_u64(out, ADL_OFF_TABLE_LBA, h->table_lba);
    put_u64(out, ADL_OFF_TABLE_BACKUP_LBA, h->table_backup_lba);
    put_u32(out, ADL_OFF_MEDIA_PROFILE, h->media_profile);
    put_u32(out, ADL_OFF_PARTITION_COUNT, h->partition_count);
    put_u32(out, ADL_OFF_TABLE_ENTRY_SIZE, h->table_entry_size);
    put_u32(out, ADL_OFF_TABLE_SECTORS, h->table_sectors);
    /* header/size 必须先写，再算校验和 —— 校验和覆盖整段 512 字节，
     * 顺序颠倒会让"写入时算的值"与"读取时算的值"不一致。 */
    put_u32(out, ADL_OFF_HEADER_SIZE, ADL_HEADER_SIZE);
    put_u32(out, ADL_OFF_CHECKSUM, adl_header_checksum(out));
    /* 0x60..0x200 保留：memset 已置 0，且契约要求必须为 0 */
}

int adl_header_deserialize(const u8 in[ADL_HEADER_SIZE], AdlHeader *h,
                           char *err, size_t errlen)
{
    u32 stored, actual, hdr_size;

    memset(h, 0, sizeof(*h));

    if (memcmp(in + ADL_OFF_MAGIC, ADL_MAGIC_BYTES, ADL_MAGIC_LEN) != 0) {
        snprintf(err, errlen,
                 "ADL Header magic 字节序列不匹配：期望 2F 41 45 54 48 45 4C 2F"
                 "（\"/AETHEL/\"），实得 %02X %02X %02X %02X %02X %02X %02X %02X",
                 in[0], in[1], in[2], in[3], in[4], in[5], in[6], in[7]);
        return 0;
    }
    stored = get_u32(in, ADL_OFF_CHECKSUM);
    actual = adl_header_checksum(in);
    if (stored != actual) {
        snprintf(err, errlen, "ADL Header XXH3-32 校验失败：存储 0x%08X，实算 0x%08X",
                 stored, actual);
        return 0;
    }
    hdr_size = get_u32(in, ADL_OFF_HEADER_SIZE);
    if (hdr_size != ADL_HEADER_SIZE) {
        snprintf(err, errlen, "ADL header/size = %u，期望 %u",
                 hdr_size, ADL_HEADER_SIZE);
        return 0;
    }

    h->magic = get_u64(in, ADL_OFF_MAGIC);
    get_bytes(in, ADL_OFF_DISK_ID, h->disk_id.b, AETHEL_ID_SIZE);
    h->version = get_u32(in, ADL_OFF_VERSION);
    h->block_size = get_u32(in, ADL_OFF_BLOCK_SIZE);
    h->total_blocks = get_u64(in, ADL_OFF_TOTAL_BLOCKS);
    h->table_lba = get_u64(in, ADL_OFF_TABLE_LBA);
    h->table_backup_lba = get_u64(in, ADL_OFF_TABLE_BACKUP_LBA);
    h->media_profile = get_u32(in, ADL_OFF_MEDIA_PROFILE);
    h->partition_count = get_u32(in, ADL_OFF_PARTITION_COUNT);
    h->table_entry_size = get_u32(in, ADL_OFF_TABLE_ENTRY_SIZE);
    h->table_sectors = get_u32(in, ADL_OFF_TABLE_SECTORS);

    if (h->version != ADL_VERSION) {
        snprintf(err, errlen, "ADL 版本不受支持：%u（本工具实现契约版本 %u）",
                 h->version, ADL_VERSION);
        return 0;
    }
    if (h->block_size != AEFS_BLOCK_SIZE) {
        snprintf(err, errlen, "AEFS block/size 为 %u，本工具只支持 %u",
                 h->block_size, AEFS_BLOCK_SIZE);
        return 0;
    }
    if (h->table_entry_size != ADL_ENTRY_SIZE) {
        snprintf(err, errlen,
                 "ADL 声明 partition/entry/size = %u，本工具实现契约值 %u"
                 "（不得硬编码，此处为显式不匹配）",
                 h->table_entry_size, ADL_ENTRY_SIZE);
        return 0;
    }
    if (h->partition_count > ADL_ENTRY_COUNT) {
        snprintf(err, errlen, "ADL 声明 partition/count = %u，超过上限 %u",
                 h->partition_count, ADL_ENTRY_COUNT);
        return 0;
    }
    {
        u32 expect = (u32)((ADL_TABLE_BYTES + AEFS_SECTOR_SIZE - 1) / AEFS_SECTOR_SIZE);
        if (h->table_sectors != expect) {
            snprintf(err, errlen,
                     "ADL 声明 partition/table/sectors = %u，与 %u 项 x %u 字节不符（应为 %u）",
                     h->table_sectors, ADL_ENTRY_COUNT, ADL_ENTRY_SIZE, expect);
            return 0;
        }
    }
    return 1;
}

int adl_write_headers(Image *im, const DiskGeom *g, const AdlHeader *h)
{
    u8 sec[ADL_HEADER_SIZE];
    adl_header_serialize(h, sec);
    if (!img_write_sector(im, g->adl_primary_header, sec)) return 0;
    if (!img_write_sector(im, g->adl_backup_header, sec)) return 0;
    if (!img_flush(im)) return 0;
    return 1;
}

int adl_read_header_at(Image *im, u64 lba, AdlHeader *h, char *err, size_t errlen)
{
    u8 sec[ADL_HEADER_SIZE];
    if (!img_read_sector(im, lba, sec)) {
        snprintf(err, errlen, "读取 LBA %llu 失败", (unsigned long long)lba);
        return 0;
    }
    return adl_header_deserialize(sec, h, err, errlen);
}

int adl_derive_geometry(u64 image_bytes, const AdlHeader *h, DiskGeom *g,
                        char *err, size_t errlen)
{
    u64 image_sectors = image_bytes / AEFS_SECTOR_SIZE;
    u64 T = h->table_sectors;

    memset(g, 0, sizeof(*g));
    g->image_bytes = image_bytes;
    g->image_sectors = image_sectors;
    g->last_lba = image_sectors - 1;

    if (h->total_blocks != image_sectors) {
        /* 磁盘被镜像出来或被截断：以实际镜像为准，但必须报出 */
        aef_warn("ADL Header 声明 total/blocks = %llu，镜像实际 %llu 个 512B 块",
                 (unsigned long long)h->total_blocks, (unsigned long long)image_sectors);
    }
    /* 合法性：表必在 M+2；M 必须容下 GPT+ESP 下限；表之后还必须有池 + 尾巴。
     * 注意 M 可以出现在磁盘的任意位置（边界压缩的本意），**不能**假设它在盘的前半。 */
    if (h->table_lba < ADL_PRIMARY_TABLE_FROM_M) {
        snprintf(err, errlen, "ADL 声明的 partition/table/lba = %llu 不合理",
                 (unsigned long long)h->table_lba);
        return 0;
    }
    g->m = h->table_lba - ADL_PRIMARY_TABLE_FROM_M;   /* M = table/lba - 2 */
    if (g->m < 66ull + (u64)ADL_MIN_ESP_SECTORS) {
        snprintf(err, errlen,
                 "由 ADL 推出的逻辑终点 M=%llu 小于下限（GPT 66 + ESP 下限 %llu 扇区）",
                 (unsigned long long)g->m, (unsigned long long)ADL_MIN_ESP_SECTORS);
        return 0;
    }
    if (h->table_lba + T + ADL_TAIL_SECTORS > image_sectors) {
        snprintf(err, errlen,
                 "ADL 声明的表 LBA %llu + 表 %llu 扇区 + 尾巴 %llu 扇区越过镜像末尾 %llu",
                 (unsigned long long)h->table_lba, (unsigned long long)T,
                 (unsigned long long)ADL_TAIL_SECTORS, (unsigned long long)image_sectors);
        return 0;
    }
    g->primary_gpt_lba = ADL_PRIMARY_GPT_LBA;
    g->esp_first = ADL_ESP_FIRST_LBA;
    g->esp_last = g->m - ADL_BACKUP_GPT_TABLE_FROM_M - 1;
    if (g->esp_last < g->esp_first) {
        snprintf(err, errlen, "ADL 推出的逻辑终点 M=%llu 使 ESP 区间为空",
                 (unsigned long long)g->m);
        return 0;
    }
    g->esp_sectors = g->esp_last - g->esp_first + 1;
    g->backup_gpt_table = g->m - ADL_BACKUP_GPT_TABLE_FROM_M;
    g->backup_gpt_header = g->m;

    g->adl_primary_header = h->table_lba - 1;
    g->adl_primary_table = h->table_lba;
    g->adl_table_sectors = T;
    g->adl_backup_table = h->table_backup_lba;
    g->adl_backup_header = g->last_lba;
    g->pool_first_lba = h->table_lba + T;
    /* 池末向下取到 4KB 边界，与 layout.c 的 geom_from_m 口径完全一致 */
    g->pool_last_lba = ((g->adl_backup_table) / AEFS_SECTORS_PER_BLOCK)
                       * AEFS_SECTORS_PER_BLOCK - 1;
    if (g->pool_last_lba < g->pool_first_lba) {
        snprintf(err, errlen,
                 "ADL 推出的池区为空：池首 LBA %llu > 池末 LBA %llu",
                 (unsigned long long)g->pool_first_lba,
                 (unsigned long long)g->pool_last_lba);
        return 0;
    }
    g->pool_sectors = g->pool_last_lba - g->pool_first_lba + 1;
    g->pool_blocks = g->pool_sectors / AEFS_SECTORS_PER_BLOCK;
    g->segment_count = g->pool_blocks / AEFS_BLOCKS_PER_SEGMENT;
    g->log_segments = g->segment_count > AEFS_LOG_SEGMENT_FIRST_INDEX
                      ? g->segment_count - AEFS_LOG_SEGMENT_FIRST_INDEX : 0;
    g->log_blocks = g->log_segments * AEFS_BLOCKS_PER_SEGMENT;
    g->data_first_block = AEFS_LOG_FIRST_BLOCK + g->log_blocks;
    g->data_blocks = g->pool_blocks > g->data_first_block
                     ? g->pool_blocks - g->data_first_block : 0;
    return 1;
}

/* ------------------------------------------------------------------ *
 * 分区表项
 * ------------------------------------------------------------------ */

void adl_entry_zero(AdlEntry *e) { memset(e, 0, sizeof(*e)); }

void adl_entry_serialize(const AdlEntry *e, u8 out[ADL_ENTRY_SIZE])
{
    u32 i;
    memset(out, 0, ADL_ENTRY_SIZE);
    put_bytes(out, ADL_ENTRY_OFF_ID, e->id.b, AETHEL_ID_SIZE);
    put_bytes(out, ADL_ENTRY_OFF_TYPE, e->type.b, AETHEL_ID_SIZE);
    put_u64(out, ADL_ENTRY_OFF_START_LBA, e->start_lba);
    put_u64(out, ADL_ENTRY_OFF_END_LBA, e->end_lba);
    put_u64(out, ADL_ENTRY_OFF_FLAGS, e->flags);
    put_u8(out, ADL_ENTRY_OFF_RESILIENCE, e->resilience);
    put_u8(out, ADL_ENTRY_OFF_MEMBER_COUNT, e->member_count);
    /* 0x05A 两字节 reserved0：契约要求必须为 0，memset 已保证 */
    for (i = 0; i < ADL_ENTRY_MEMBER_SLOTS; i++) {
        size_t base = ADL_ENTRY_OFF_MEMBERS + i * ADL_ENTRY_MEMBER_SIZE;
        put_bytes(out, base + ADL_OFF_MEMBER_ID, e->members[i].id.b, AETHEL_ID_SIZE);
        put_u64(out, base + ADL_OFF_MEMBER_LBA_START, e->members[i].start_lba);
        put_u64(out, base + ADL_OFF_MEMBER_LBA_END, e->members[i].end_lba);
    }
    put_cstr(out, ADL_ENTRY_OFF_NAME, 256, e->name);
    /* 同上：entry/checksum 字段按 0 参与哈希，整表项（1120 字节）算一次 */
    put_u32(out, ADL_ENTRY_OFF_CHECKSUM,
            aef_block_checksum_field(out, ADL_ENTRY_SIZE, ADL_ENTRY_OFF_CHECKSUM));
}

int adl_entry_verify_checksum(const u8 in[ADL_ENTRY_SIZE], char *err, size_t errlen)
{
    u32 stored = get_u32(in, ADL_ENTRY_OFF_CHECKSUM);
    u32 actual = aef_block_checksum_field(in, ADL_ENTRY_SIZE, ADL_ENTRY_OFF_CHECKSUM);
    if (stored != actual) {
        snprintf(err, errlen, "分区表项 XXH3-32 校验失败：存储 0x%08X，实算 0x%08X",
                 stored, actual);
        return 0;
    }
    return 1;
}

int adl_entry_deserialize(const u8 in[ADL_ENTRY_SIZE], AdlEntry *e,
                          char *err, size_t errlen)
{
    u32 i;
    memset(e, 0, sizeof(*e));
    get_bytes(in, ADL_ENTRY_OFF_ID, e->id.b, AETHEL_ID_SIZE);
    get_bytes(in, ADL_ENTRY_OFF_TYPE, e->type.b, AETHEL_ID_SIZE);
    e->start_lba = get_u64(in, ADL_ENTRY_OFF_START_LBA);
    e->end_lba = get_u64(in, ADL_ENTRY_OFF_END_LBA);
    e->flags = get_u64(in, ADL_ENTRY_OFF_FLAGS);
    e->resilience = get_u8(in, ADL_ENTRY_OFF_RESILIENCE);
    e->member_count = get_u8(in, ADL_ENTRY_OFF_MEMBER_COUNT);
    for (i = 0; i < ADL_ENTRY_MEMBER_SLOTS; i++) {
        size_t base = ADL_ENTRY_OFF_MEMBERS + i * ADL_ENTRY_MEMBER_SIZE;
        get_bytes(in, base + ADL_OFF_MEMBER_ID, e->members[i].id.b, AETHEL_ID_SIZE);
        e->members[i].start_lba = get_u64(in, base + ADL_OFF_MEMBER_LBA_START);
        e->members[i].end_lba = get_u64(in, base + ADL_OFF_MEMBER_LBA_END);
    }
    get_cstr(in, ADL_ENTRY_OFF_NAME, 256, e->name);

    e->used = !aid_is_zero(&e->id);
    if (e->used) {
        if (!adl_entry_verify_checksum(in, err, errlen)) return 0;
        if (e->member_count > ADL_ENTRY_MEMBER_SLOTS) {
            snprintf(err, errlen, "分区表项 member/count = %u 超过上限 %u",
                     e->member_count, ADL_ENTRY_MEMBER_SLOTS);
            return 0;
        }
        if (in[0x5A] || in[0x5B]) {
            snprintf(err, errlen, "分区表项 reserved0（0x05A..0x05C）非 0：%02X %02X",
                     in[0x5A], in[0x5B]);
            return 0;
        }
        if (e->end_lba < e->start_lba) {
            snprintf(err, errlen, "分区表项区间非正：start=%llu end=%llu",
                     (unsigned long long)e->start_lba, (unsigned long long)e->end_lba);
            return 0;
        }
    }
    return 1;
}

int adl_table_read_entry(Image *im, u64 table_lba, u32 entry_size, u32 index,
                         u8 *out)
{
    u64 off;
    if (entry_size == 0 || entry_size > 65536) {
        aef_fail("分区表项宽度 %u 非法", entry_size);
        return 0;
    }
    if (index >= ADL_ENTRY_COUNT) {
        aef_fail("分区表项下标 %u 越界（上限 %u）", index, ADL_ENTRY_COUNT);
        return 0;
    }
    off = table_lba * AEFS_SECTOR_SIZE + (u64)index * entry_size;
    return img_read_at(im, off, out, entry_size);
}

int adl_table_write_entry(Image *im, u64 table_lba, u32 entry_size, u32 index,
                          const u8 *in)
{
    u64 off;
    if (entry_size == 0 || entry_size > 65536) {
        aef_fail("分区表项宽度 %u 非法", entry_size);
        return 0;
    }
    if (index >= ADL_ENTRY_COUNT) {
        aef_fail("分区表项下标 %u 越界（上限 %u）", index, ADL_ENTRY_COUNT);
        return 0;
    }
    off = table_lba * AEFS_SECTOR_SIZE + (u64)index * entry_size;
    return img_write_at(im, off, in, entry_size);
}

int adl_table_find_free(Image *im, u64 table_lba, u32 entry_size, u32 *out_index,
                        char *err, size_t errlen)
{
    u32 i;
    u8 raw[ADL_ENTRY_SIZE];
    for (i = 0; i < ADL_ENTRY_COUNT; i++) {
        AdlEntry e;
        if (!adl_table_read_entry(im, table_lba, entry_size, i, raw)) {
            snprintf(err, errlen, "读取分区表项 %u 失败", i);
            return 0;
        }
        if (!adl_entry_deserialize(raw, &e, err, errlen)) {
            char inner[512];
            snprintf(inner, sizeof(inner), "%s", err);
            snprintf(err, errlen, "分区表项 %u 非法：%s", i, inner);
            return 0;
        }
        if (!e.used) { *out_index = i; return 1; }
    }
    snprintf(err, errlen, "Aethel 分区表已满（%u 项全部占用）", ADL_ENTRY_COUNT);
    return 0;
}

int adl_table_write_both(Image *im, const DiskGeom *g, u32 entry_size, u32 index,
                         const u8 *in)
{
    if (!adl_table_write_entry(im, g->adl_primary_table, entry_size, index, in)) return 0;
    if (!adl_table_write_entry(im, g->adl_backup_table, entry_size, index, in)) return 0;
    if (!img_flush(im)) return 0;
    return 1;
}

int adl_table_scan(Image *im, u64 table_lba, u32 entry_size, AdlEntry *out, u32 max,
                   u32 *out_count, char *err, size_t errlen)
{
    u32 i, n = 0;
    u8 raw[ADL_ENTRY_SIZE];
    for (i = 0; i < ADL_ENTRY_COUNT; i++) {
        AdlEntry e;
        if (!adl_table_read_entry(im, table_lba, entry_size, i, raw)) {
            snprintf(err, errlen, "读取分区表项 %u 失败", i);
            return 0;
        }
        if (!adl_entry_deserialize(raw, &e, err, errlen)) {
            char inner[512];
            snprintf(inner, sizeof(inner), "%s", err);
            snprintf(err, errlen, "分区表项 %u 非法：%s", i, inner);
            return 0;
        }
        if (e.used) {
            if (n < max) out[n] = e;
            n++;
        }
    }
    *out_count = n;
    if (n > max) {
        snprintf(err, errlen, "分区表中有 %u 个非空表项，超过调用方缓冲 %u", n, max);
        return 0;
    }
    return 1;
}

int adl_table_count(Image *im, u64 table_lba, u32 entry_size, u32 *out_count,
                    char *err, size_t errlen)
{
    /* 只数非空表项，不需要把内容带出来；逐项解析以复用同一套校验 */
    u32 i, n = 0;
    u8 raw[ADL_ENTRY_SIZE];
    for (i = 0; i < ADL_ENTRY_COUNT; i++) {
        AdlEntry e;
        if (!adl_table_read_entry(im, table_lba, entry_size, i, raw)) {
            snprintf(err, errlen, "读取分区表项 %u 失败", i);
            return 0;
        }
        if (!adl_entry_deserialize(raw, &e, err, errlen)) {
            char inner[512];
            snprintf(inner, sizeof(inner), "%s", err);
            snprintf(err, errlen, "分区表项 %u 非法：%s", i, inner);
            return 0;
        }
        if (e.used) n++;
    }
    *out_count = n;
    return 1;
}

void adl_entry_make_pool(AdlEntry *e, const AethelId *id, const AethelId *type,
                         u64 start_lba, u64 end_lba, const char *name,
                         u8 resilience)
{
    adl_entry_zero(e);
    aid_copy(&e->id, id);
    if (type) aid_copy(&e->type, type);
    e->start_lba = start_lba;
    e->end_lba = end_lba;
    e->flags = 0;
    e->resilience = resilience;
    e->member_count = 1;
    aid_copy(&e->members[0].id, id);
    e->members[0].start_lba = start_lba;
    e->members[0].end_lba = end_lba;
    snprintf(e->name, sizeof(e->name), "%s", name ? name : "");
    e->used = 1;
}
