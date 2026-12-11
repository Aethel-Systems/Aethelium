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
#include "disk/gpt.h"
#include "common/serial.h"
#include "common/xxh3.h"

#include <string.h>

/* ------------------------------------------------------------------ *
 * CRC32（GPT 规范要求的 CRC-32/ISO-HDLC，反射多项式 0xEDB88320）
 * ------------------------------------------------------------------ */
static u32 crc_table[256];
static int crc_table_ready = 0;

static void crc_init(void)
{
    u32 i, j, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[i] = c;
    }
    crc_table_ready = 1;
}

u32 gpt_crc32(const u8 *data, size_t len)
{
    u32 c = 0xFFFFFFFFu;
    size_t i;
    if (!crc_table_ready) crc_init();
    for (i = 0; i < len; i++) c = crc_table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

/* ------------------------------------------------------------------ *
 * GPT 表项
 * ------------------------------------------------------------------ */

void gpt_entry_zero(GptEntry *e) { memset(e, 0, sizeof(*e)); }

int gpt_entry_is_empty(const GptEntry *e)
{
    size_t i;
    for (i = 0; i < 16; i++) if (e->type_guid[i]) return 0;
    return 1;
}

static void utf16le_from_ascii(const char *s, u8 *out, size_t chars)
{
    size_t i;
    memset(out, 0, chars * 2);
    for (i = 0; i < chars && s[i]; i++) {
        out[i * 2] = (u8)(unsigned char)s[i];
        out[i * 2 + 1] = 0;
    }
}

static void ascii_from_utf16le(const u8 *in, size_t chars, char *out, size_t outlen)
{
    size_t i, n = 0;
    for (i = 0; i < chars && n + 1 < outlen; i++) {
        u16 c = (u16)(in[i * 2] | (in[i * 2 + 1] << 8));
        if (!c) break;
        out[n++] = (c < 128) ? (char)c : '?';
    }
    out[n] = 0;
}

void gpt_entry_serialize(const GptEntry *e, u8 out[128])
{
    memset(out, 0, 128);
    put_bytes(out, GPT_ENTRY_OFF_TYPE_GUID, e->type_guid, 16);
    put_bytes(out, GPT_ENTRY_OFF_UNIQUE_GUID, e->unique_guid, 16);
    put_u64(out, GPT_ENTRY_OFF_FIRST_LBA, e->first_lba);
    put_u64(out, GPT_ENTRY_OFF_LAST_LBA, e->last_lba);
    put_u64(out, GPT_ENTRY_OFF_ATTRIBUTES, e->attributes);
    utf16le_from_ascii(e->name, out + GPT_ENTRY_OFF_NAME, 36);
}

int gpt_entry_deserialize(const u8 in[128], GptEntry *e, char *err, size_t errlen)
{
    memset(e, 0, sizeof(*e));
    get_bytes(in, GPT_ENTRY_OFF_TYPE_GUID, e->type_guid, 16);
    get_bytes(in, GPT_ENTRY_OFF_UNIQUE_GUID, e->unique_guid, 16);
    e->first_lba = get_u64(in, GPT_ENTRY_OFF_FIRST_LBA);
    e->last_lba = get_u64(in, GPT_ENTRY_OFF_LAST_LBA);
    e->attributes = get_u64(in, GPT_ENTRY_OFF_ATTRIBUTES);
    ascii_from_utf16le(in + GPT_ENTRY_OFF_NAME, 36, e->name, sizeof(e->name));

    if (!gpt_entry_is_empty(e)) {
        if (e->first_lba == 0 || e->last_lba < e->first_lba) {
            snprintf(err, errlen, "GPT 表项区间非法：first_lba=%llu last_lba=%llu",
                     (unsigned long long)e->first_lba, (unsigned long long)e->last_lba);
            return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ *
 * GPT 头部
 * ------------------------------------------------------------------ */

void gpt_header_serialize(const GptHeader *h, u8 out[GPT_HEADER_SIZE])
{
    u32 crc;
    memset(out, 0, GPT_HEADER_SIZE);
    put_bytes(out, 0, GPT_SIGNATURE, GPT_SIGNATURE_LEN);
    put_u32(out, GPT_HEADER_OFF_REVISION, 0x00010000u);
    put_u32(out, GPT_HEADER_OFF_HEADER_SIZE, GPT_HEADER_SIZE);
    put_u32(out, GPT_HEADER_OFF_CRC32, 0);        /* 计算时占位 0 */
    put_u32(out, GPT_HEADER_OFF_RESERVED, 0);
    put_u64(out, GPT_HEADER_OFF_CURRENT_LBA, h->current_lba);
    put_u64(out, GPT_HEADER_OFF_BACKUP_LBA, h->backup_lba);
    put_u64(out, GPT_HEADER_OFF_FIRST_USABLE, h->first_usable);
    put_u64(out, GPT_HEADER_OFF_LAST_USABLE, h->last_usable);
    put_bytes(out, GPT_HEADER_OFF_DISK_ID, h->disk_guid, GPT_HEADER_DISK_ID_SIZE);
    put_u64(out, GPT_HEADER_OFF_ENTRIES_LBA, h->entries_lba);
    put_u32(out, GPT_HEADER_OFF_ENTRY_COUNT, h->entry_count);
    put_u32(out, GPT_HEADER_OFF_ENTRY_SIZE, h->entry_size);
    put_u32(out, GPT_HEADER_OFF_ENTRIES_CRC32, h->entries_crc32);
    crc = gpt_crc32(out, GPT_HEADER_SIZE);
    put_u32(out, GPT_HEADER_OFF_CRC32, crc);
}

int gpt_header_deserialize(const u8 in[GPT_HEADER_SIZE], GptHeader *h,
                           char *err, size_t errlen)
{
    u32 stored, actual, hdr_size;
    memset(h, 0, sizeof(*h));

    if (memcmp(in, GPT_SIGNATURE, GPT_SIGNATURE_LEN) != 0) {
        snprintf(err, errlen, "GPT 头部签名不是 \"EFI PART\"");
        return 0;
    }
    hdr_size = get_u32(in, GPT_HEADER_OFF_HEADER_SIZE);
    if (hdr_size != GPT_HEADER_SIZE) {
        snprintf(err, errlen, "GPT 头部声明长度 %u，期望 %u", hdr_size, GPT_HEADER_SIZE);
        return 0;
    }
    stored = get_u32(in, GPT_HEADER_OFF_CRC32);
    /* GPT 规范：头 CRC32 覆盖 header_size 字节，且**计算时本字段按 0 处理** */
    {
        u8 tmp[GPT_HEADER_SIZE];
        memcpy(tmp, in, GPT_HEADER_SIZE);
        memset(tmp + GPT_HEADER_OFF_CRC32, 0, 4);
        actual = gpt_crc32(tmp, GPT_HEADER_SIZE);
    }
    if (stored != actual) {
        snprintf(err, errlen, "GPT 头部 CRC32 失败：存储 0x%08X，实算 0x%08X", stored, actual);
        return 0;
    }
    h->current_lba = get_u64(in, GPT_HEADER_OFF_CURRENT_LBA);
    h->backup_lba = get_u64(in, GPT_HEADER_OFF_BACKUP_LBA);
    h->first_usable = get_u64(in, GPT_HEADER_OFF_FIRST_USABLE);
    h->last_usable = get_u64(in, GPT_HEADER_OFF_LAST_USABLE);
    get_bytes(in, GPT_HEADER_OFF_DISK_ID, h->disk_guid, GPT_HEADER_DISK_ID_SIZE);
    h->entries_lba = get_u64(in, GPT_HEADER_OFF_ENTRIES_LBA);
    h->entry_count = get_u32(in, GPT_HEADER_OFF_ENTRY_COUNT);
    h->entry_size = get_u32(in, GPT_HEADER_OFF_ENTRY_SIZE);
    h->entries_crc32 = get_u32(in, GPT_HEADER_OFF_ENTRIES_CRC32);

    if (h->entry_count != ADL_GPT_ENTRY_COUNT || h->entry_size != ADL_GPT_ENTRY_SIZE) {
        snprintf(err, errlen, "GPT 表几何异常：count=%u size=%u（期望 %u x %u）",
                 h->entry_count, h->entry_size, ADL_GPT_ENTRY_COUNT, ADL_GPT_ENTRY_SIZE);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ *
 * 建立保护性 MBR + 主/备份 GPT
 * ------------------------------------------------------------------ */

/* 由 AethelID 派生介质本身的 16 字节 GPT GUID（mixed-endian 落盘）。
 * 这不是 AethelID 的替代：AethelID 在 ADL 里，GUID 只是 GPT 既有格式的
 * "占位唯一值"，其内容由 AethelID 派生以便 --seed 复现。 */
static void guid_from_aid(const AethelId *id, u8 out[16])
{
    memcpy(out, id->b, 16);
    out[7] = (u8)((out[7] & 0x0F) | 0x40);   /* version 4 外观 */
    out[8] = (u8)((out[8] & 0x3F) | 0x80);   /* variant 外观 */
}

int gpt_create(Image *im, const DiskGeom *g, const AethelId *disk_id,
               const char *esp_label, char *err, size_t errlen)
{
    u8 sec[AEFS_SECTOR_SIZE];
    u8 *table = NULL;
    u8 esp_type[16] = GPT_TYPE_ESP_BYTES;
    GptEntry esp;
    GptHeader ph, bh;
    u32 table_crc;
    u64 i;

    /* ---- 保护性 MBR ---- */
    memset(sec, 0, sizeof(sec));
    /* 引导代码：一条 INT 18h 之外的最小跳转，其余留 0（标准做法） */
    sec[0] = 0x33; sec[1] = 0xC0; sec[2] = 0xFA; sec[3] = 0x8E;
    sec[4] = 0xD0; sec[5] = 0xBC; sec[6] = 0x00; sec[7] = 0x7C;
    {
        u8 *pe = sec + 446;
        pe[0] = 0x00;               /* not bootable */
        pe[1] = 0x00; pe[2] = 0x02; pe[3] = 0x00;   /* CHS start */
        pe[4] = 0xEE;               /* type: GPT protective */
        pe[5] = 0xFF; pe[6] = 0xFF; pe[7] = 0xFF;   /* CHS end */
        put_u32(pe, 8, 1);          /* start LBA 1 */
        /* size: min(M, 0xFFFFFFFF) —— M 是 GPT 声明的逻辑终点，正好是被
         * 外部系统看到的容量，因此这里就是 M 个扇区 */
        put_u32(pe, 12, (g->m > 0xFFFFFFFFull) ? 0xFFFFFFFFu : (u32)g->m);
    }
    sec[510] = 0x55; sec[511] = 0xAA;
    if (!img_write_sector(im, 0, sec)) {
        snprintf(err, errlen, "写保护性 MBR 失败");
        return 0;
    }

    /* ---- GPT 分区表（主/备份内容相同） ---- */
    table = (u8 *)aef_alloc(ADL_GPT_TABLE_SECTORS * AEFS_SECTOR_SIZE);
    memset(table, 0, ADL_GPT_TABLE_SECTORS * AEFS_SECTOR_SIZE);

    gpt_entry_zero(&esp);
    memcpy(esp.type_guid, esp_type, 16);
    guid_from_aid(disk_id, esp.unique_guid);
    esp.unique_guid[15] ^= 0x5A;   /* 与介质 GUID 区分 */
    esp.first_lba = g->esp_first;
    esp.last_lba = g->esp_last;
    esp.attributes = 0;
    snprintf(esp.name, sizeof(esp.name), "%s", esp_label ? esp_label : "EFI System");
    gpt_entry_serialize(&esp, table);   /* 第 0 项 */

    table_crc = gpt_crc32(table, ADL_GPT_TABLE_SECTORS * AEFS_SECTOR_SIZE);

    memset(&ph, 0, sizeof(ph));
    ph.current_lba = ADL_PRIMARY_HEADER_LBA;
    ph.backup_lba = g->m;
    ph.first_usable = g->esp_first;
    ph.last_usable = g->esp_last;
    guid_from_aid(disk_id, ph.disk_guid);
    ph.entries_lba = g->primary_gpt_lba;
    ph.entry_count = ADL_GPT_ENTRY_COUNT;
    ph.entry_size = ADL_GPT_ENTRY_SIZE;
    ph.entries_crc32 = table_crc;

    memset(&bh, 0, sizeof(bh));
    bh.current_lba = g->m;
    bh.backup_lba = ADL_PRIMARY_HEADER_LBA;
    bh.first_usable = g->esp_first;
    bh.last_usable = g->esp_last;
    memcpy(bh.disk_guid, ph.disk_guid, 16);
    bh.entries_lba = g->backup_gpt_table;
    bh.entry_count = ADL_GPT_ENTRY_COUNT;
    bh.entry_size = ADL_GPT_ENTRY_SIZE;
    bh.entries_crc32 = table_crc;

    /* 写主 GPT 头 + 主表 */
    gpt_header_serialize(&ph, sec);
    if (!img_write_sector(im, ADL_PRIMARY_HEADER_LBA, sec)) {
        snprintf(err, errlen, "写主 GPT 头部失败");
        free(table);
        return 0;
    }
    for (i = 0; i < ADL_GPT_TABLE_SECTORS; i++) {
        if (!img_write_sector(im, g->primary_gpt_lba + i,
                              table + i * AEFS_SECTOR_SIZE)) {
            snprintf(err, errlen, "写主 GPT 分区表（扇区 %llu）失败", (unsigned long long)i);
            free(table);
            return 0;
        }
    }
    /* 写备份表 + 备份头 */
    for (i = 0; i < ADL_GPT_TABLE_SECTORS; i++) {
        if (!img_write_sector(im, g->backup_gpt_table + i,
                              table + i * AEFS_SECTOR_SIZE)) {
            snprintf(err, errlen, "写备份 GPT 分区表（扇区 %llu）失败", (unsigned long long)i);
            free(table);
            return 0;
        }
    }
    gpt_header_serialize(&bh, sec);
    if (!img_write_sector(im, g->backup_gpt_header, sec)) {
        snprintf(err, errlen, "写备份 GPT 头部失败");
        free(table);
        return 0;
    }
    free(table);
    if (!img_flush(im)) {
        snprintf(err, errlen, "同步 GPT 到介质失败");
        return 0;
    }
    return 1;
}

int gpt_verify(Image *im, const DiskGeom *g, GptVerify *v)
{
    u8 sec[AEFS_SECTOR_SIZE];
    u8 *table = NULL;
    GptHeader ph, bh;
    char e1[256], e2[256];
    u32 crc_pri, crc_bak;
    u64 i;

    memset(v, 0, sizeof(*v));
    v->primary_err[0] = v->backup_err[0] = 0;

    /* 主头 */
    if (!img_read_sector(im, ADL_PRIMARY_HEADER_LBA, sec)) {
        snprintf(v->primary_err, sizeof(v->primary_err), "读取 LBA 1 失败");
    } else if (!gpt_header_deserialize(sec, &ph, e1, sizeof(e1))) {
        snprintf(v->primary_err, sizeof(v->primary_err), "%s", e1);
    } else {
        v->primary_ok = 1;
        v->declared_last_usable = ph.last_usable;
        if (ph.current_lba != ADL_PRIMARY_HEADER_LBA) {
            snprintf(v->primary_err, sizeof(v->primary_err),
                     "current_lba 应为 %llu，实为 %llu",
                     (unsigned long long)ADL_PRIMARY_HEADER_LBA,
                     (unsigned long long)ph.current_lba);
            v->primary_ok = 0;
        }
        if (ph.backup_lba != g->m) {
            snprintf(v->primary_err, sizeof(v->primary_err),
                     "backup_lba 应为逻辑终点 M=%llu，实为 %llu（边界压缩未生效）",
                     (unsigned long long)g->m, (unsigned long long)ph.backup_lba);
            v->primary_ok = 0;
        }
        if (ph.last_usable != g->esp_last) {
            snprintf(v->primary_err, sizeof(v->primary_err),
                     "last_usable 应为 %llu，实为 %llu",
                     (unsigned long long)g->esp_last, (unsigned long long)ph.last_usable);
            v->primary_ok = 0;
        }
    }

    /* 备份头 */
    if (!img_read_sector(im, g->m, sec)) {
        snprintf(v->backup_err, sizeof(v->backup_err), "读取 LBA M=%llu 失败",
                 (unsigned long long)g->m);
    } else if (!gpt_header_deserialize(sec, &bh, e2, sizeof(e2))) {
        snprintf(v->backup_err, sizeof(v->backup_err), "%s", e2);
    } else {
        v->backup_ok = 1;
        if (bh.current_lba != g->m || bh.backup_lba != ADL_PRIMARY_HEADER_LBA) {
            snprintf(v->backup_err, sizeof(v->backup_err),
                     "备份头 LBA 自洽失败：current=%llu backup=%llu",
                     (unsigned long long)bh.current_lba, (unsigned long long)bh.backup_lba);
            v->backup_ok = 0;
        }
    }

    /* 表 CRC 与内容 */
    table = (u8 *)aef_alloc(ADL_GPT_TABLE_SECTORS * AEFS_SECTOR_SIZE);
    crc_pri = crc_bak = 0;
    for (i = 0; i < ADL_GPT_TABLE_SECTORS; i++) {
        if (!img_read_sector(im, g->primary_gpt_lba + i, table + i * AEFS_SECTOR_SIZE)) {
            free(table);
            return 0;
        }
    }
    crc_pri = gpt_crc32(table, ADL_GPT_TABLE_SECTORS * AEFS_SECTOR_SIZE);
    for (i = 0; i < ADL_GPT_TABLE_SECTORS; i++) {
        if (!img_read_sector(im, g->backup_gpt_table + i, table + i * AEFS_SECTOR_SIZE)) {
            free(table);
            return 0;
        }
    }
    crc_bak = gpt_crc32(table, ADL_GPT_TABLE_SECTORS * AEFS_SECTOR_SIZE);

    v->entries_crc_ok = (crc_pri == crc_bak);
    if (v->primary_ok && ph.entries_crc32 != crc_pri) {
        char m[256];
        snprintf(m, sizeof(m), "主表 CRC32 不匹配：头部 0x%08X，实算 0x%08X",
                 ph.entries_crc32, crc_pri);
        if (v->primary_err[0]) strncat(v->primary_err, " | ", 250);
        strncat(v->primary_err, m, 250);
        v->primary_ok = 0;
        v->entries_crc_ok = 0;
    }
    if (v->backup_ok && bh.entries_crc32 != crc_bak) {
        char m[256];
        snprintf(m, sizeof(m), "备份表 CRC32 不匹配：头部 0x%08X，实算 0x%08X",
                 bh.entries_crc32, crc_bak);
        if (v->backup_err[0]) strncat(v->backup_err, " | ", 250);
        strncat(v->backup_err, m, 250);
        v->backup_ok = 0;
        v->entries_crc_ok = 0;
    }

    /* ESP 表项 */
    for (i = 0; i < ADL_GPT_TABLE_SECTORS; i++) {
        if (!img_read_sector(im, g->primary_gpt_lba + i, table + i * AEFS_SECTOR_SIZE)) {
            free(table);
            return 0;
        }
    }
    {
        u8 esp_type[16] = GPT_TYPE_ESP_BYTES;
        u32 n;
        for (n = 0; n < ADL_GPT_ENTRY_COUNT; n++) {
            GptEntry e;
            if (!gpt_entry_deserialize(table + n * ADL_GPT_ENTRY_SIZE, &e, e1, sizeof(e1))) {
                continue;
            }
            if (gpt_entry_is_empty(&e)) continue;
            if (memcmp(e.type_guid, esp_type, 16) == 0) {
                v->esp_present = 1;
                v->esp_first = e.first_lba;
                v->esp_last = e.last_lba;
                if (e.first_lba < ADL_ESP_FIRST_LBA || e.last_lba > g->m) {
                    v->esp_present = 0;
                    snprintf(v->primary_err, sizeof(v->primary_err),
                             "ESP 区间 %llu..%llu 越出 GPT 逻辑终点 M=%llu",
                             (unsigned long long)e.first_lba,
                             (unsigned long long)e.last_lba,
                             (unsigned long long)g->m);
                    v->primary_ok = 0;
                }
            }
        }
    }
    free(table);
    return 1;
}

/* ------------------------------------------------------------------ *
 * FAT32 ESP
 *
 * 这是"应付过去"的部分：目标是产出一个标准固件可识别的 FAT32 卷，
 * 只实现建立与校验所需的最小集（引导扇区 / FSInfo / 两份 FAT /
 * 根目录 / 8.3 与 LFN 目录项）。不做 FAT32 的完整读写语义。
 * ------------------------------------------------------------------ */

#define FAT_EOC            0x0FFFFFF8u
#define FAT_EOC_MASK       0x0FFFFFFFu

typedef struct {
    u64 first_lba;
    u64 total_sectors;
    u32 bytes_per_sector;
    u32 sectors_per_cluster;
    u32 reserved_sectors;
    u32 num_fats;
    u32 fat_size_sectors;
    u32 root_cluster;
    u32 total_clusters;
    u64 fat1_lba;
    u64 fat2_lba;
    u64 data_lba;
} Fat32;

static int fat32_plan(u64 first_lba, u64 last_lba, Fat32 *fs,
                      char *err, size_t errlen)
{
    static const u32 spc_table[] = { 8, 4, 2, 1 };
    u64 total = last_lba - first_lba + 1;
    u32 spc_idx;
    int found = 0;

    memset(fs, 0, sizeof(*fs));
    fs->first_lba = first_lba;
    fs->total_sectors = total;
    fs->bytes_per_sector = AEFS_SECTOR_SIZE;
    fs->reserved_sectors = 32;
    fs->num_fats = 2;
    fs->root_cluster = 2;

    if (total > 0xFFFFFFFFull) {
        snprintf(err, errlen, "FAT32 区间 %llu 扇区超过 32 位寻址上限",
                 (unsigned long long)total);
        return 0;
    }

    for (spc_idx = 0; spc_idx < sizeof(spc_table) / sizeof(spc_table[0]); spc_idx++) {
        u32 spc = spc_table[spc_idx];
        u32 spf, clusters, iter;
        u64 data_sectors;
        int viable = 0;

        spf = (u32)((total / spc + 2) * 4 / fs->bytes_per_sector + 1);
        clusters = 0;
        for (iter = 0; iter < 64; iter++) {
            u32 fat_cap, need;
            data_sectors = total - fs->reserved_sectors - (u64)fs->num_fats * spf;
            if (data_sectors < spc) break;
            clusters = (u32)(data_sectors / spc);
            need = clusters + 2;                       /* 保留条目 0 与 1 */
            fat_cap = (u32)((u64)spf * fs->bytes_per_sector / 4);
            if (fat_cap >= need) { viable = 1; break; }
            /* FAT 不够大：按缺口补足扇区数再收敛一次 */
            {
                u32 deficit_entries = need - fat_cap;
                u32 extra = (deficit_entries * 4 + fs->bytes_per_sector - 1) /
                            fs->bytes_per_sector;
                if (extra == 0) extra = 1;
                spf += extra;
            }
        }
        if (!viable || clusters < 65525u) continue;
        fs->sectors_per_cluster = spc;
        fs->fat_size_sectors = spf;
        fs->total_clusters = clusters;
        fs->fat1_lba = first_lba + fs->reserved_sectors;
        fs->fat2_lba = fs->fat1_lba + spf;
        fs->data_lba = first_lba + fs->reserved_sectors + (u64)fs->num_fats * spf;
        found = 1;
        break;
    }
    if (!found) {
        snprintf(err, errlen,
                 "ESP 区间 %llu 扇区（%llu MB）无法构成合法 FAT32 卷："
                 "即使 1 扇区/簇也不足 65525 个簇",
                 (unsigned long long)total,
                 (unsigned long long)(total * AEFS_SECTOR_SIZE / (1024 * 1024)));
        return 0;
    }
    return 1;
}

static int fat32_write_boot(Image *im, const Fat32 *fs, const char *label,
                            char *err, size_t errlen)
{
    u8 sec[AEFS_SECTOR_SIZE];
    u8 *tail = NULL;
    u64 i;
    char lab[12];
    size_t k;

    /* 卷标：FAT32 的 11 字节定长 ASCII。禁止下划线（命名规范）。 */
    memset(lab, ' ', 11);
    lab[11] = 0;
    {
        const char *src = (label && *label) ? label : "AETHELOS";
        for (k = 0; k < 11 && src[k]; k++) {
            char c = src[k];
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (c == '_') c = '-';           /* 命名规范：下划线禁止 */
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) c = '-';
            lab[k] = c;
        }
    }

    memset(sec, 0, sizeof(sec));
    sec[0] = 0xEB; sec[1] = 0x58; sec[2] = 0x90;
    memcpy(sec + 3, "AETHELOS", 8);
    put_u16(sec, 11, (u16)fs->bytes_per_sector);
    sec[13] = (u8)fs->sectors_per_cluster;
    put_u16(sec, 14, (u16)fs->reserved_sectors);
    sec[16] = (u8)fs->num_fats;
    put_u16(sec, 17, 0);      /* root_entries = 0（FAT32） */
    put_u16(sec, 19, 0);      /* total_sectors_16 = 0 */
    sec[21] = 0xF8;           /* media descriptor: 固定介质 */
    put_u16(sec, 22, 0);      /* fat_size_16 = 0 */
    put_u16(sec, 24, 32);     /* sectors_per_track（几何信息，无实际约束） */
    put_u16(sec, 26, 64);     /* num_heads */
    put_u32(sec, 28, (u32)fs->first_lba);
    put_u32(sec, 32, (u32)fs->total_sectors);
    put_u32(sec, 36, fs->fat_size_sectors);
    put_u16(sec, 40, 0);      /* ext_flags */
    put_u16(sec, 42, 0);      /* fs_version 0.0 */
    put_u32(sec, 44, fs->root_cluster);
    put_u16(sec, 48, 1);      /* fsinfo */
    put_u16(sec, 50, 6);      /* backup boot sector */
    put_u8(sec, 64, 0x80);    /* drive number */
    put_u8(sec, 66, 0x29);    /* 扩展引导签名 */
    put_u32(sec, 67, 0xA37E1505u);  /* 卷序列号（固定值，便于复现） */
    memcpy(sec + 71, lab, 11);
    memcpy(sec + 82, "FAT32   ", 8);
    sec[510] = 0x55; sec[511] = 0xAA;

    if (!img_write_sector(im, fs->first_lba, sec)) {
        snprintf(err, errlen, "写 FAT32 引导扇区失败");
        return 0;
    }

    /* FSInfo */
    memset(sec, 0, sizeof(sec));
    put_u32(sec, 0, 0x41615252u);    /* lead signature "RRaA" */
    put_u32(sec, 484, 0x61417272u);  /* struct signature "rrAa" */
    put_u32(sec, 488, fs->total_clusters - 1);  /* 空闲簇数（根目录占 1） */
    put_u32(sec, 492, 0xFFFFFFFFu);  /* 未知下一个空闲簇 */
    sec[510] = 0x55; sec[511] = 0xAA;
    for (i = 1; i <= 8; i++) {
        if (!img_write_sector(im, fs->first_lba + i, sec)) {
            snprintf(err, errlen, "写 FAT32 FSInfo/备份引导扇区失败");
            return 0;
        }
    }
    /* 6..8 应是引导扇区的备份；我们上面写的是 FSInfo 内容，这里改回引导扇区 */
    memset(sec, 0, sizeof(sec));
    sec[0] = 0xEB; sec[1] = 0x58; sec[2] = 0x90;
    memcpy(sec + 3, "AETHELOS", 8);
    put_u16(sec, 11, (u16)fs->bytes_per_sector);
    sec[13] = (u8)fs->sectors_per_cluster;
    put_u16(sec, 14, (u16)fs->reserved_sectors);
    sec[16] = (u8)fs->num_fats;
    sec[21] = 0xF8;
    put_u32(sec, 28, (u32)fs->first_lba);
    put_u32(sec, 32, (u32)fs->total_sectors);
    put_u32(sec, 36, fs->fat_size_sectors);
    put_u32(sec, 44, fs->root_cluster);
    put_u16(sec, 48, 1);
    put_u16(sec, 50, 6);
    put_u8(sec, 66, 0x29);
    put_u32(sec, 67, 0xA37E1505u);
    memcpy(sec + 71, lab, 11);
    memcpy(sec + 82, "FAT32   ", 8);
    sec[510] = 0x55; sec[511] = 0xAA;
    for (i = 6; i <= 8; i++) {
        if (!img_write_sector(im, fs->first_lba + i, sec)) {
            snprintf(err, errlen, "写 FAT32 备份引导扇区失败");
            return 0;
        }
    }
    /* 12..31 保留扇区写 0，避免残留随机字节 */
    memset(sec, 0, sizeof(sec));
    for (i = 9; i < fs->reserved_sectors; i++) {
        if (!img_write_sector(im, fs->first_lba + i, sec)) {
            snprintf(err, errlen, "清理 FAT32 保留扇区失败");
            return 0;
        }
    }

    /* 两份 FAT：条目 0/1 为保留，条目 2（根目录）为链尾，其余 0（空闲） */
    tail = (u8 *)aef_alloc(fs->fat_size_sectors * AEFS_SECTOR_SIZE);
    memset(tail, 0, fs->fat_size_sectors * AEFS_SECTOR_SIZE);
    put_u32(tail, 0, 0x0FFFFFF8u);
    put_u32(tail, 4, 0xFFFFFFFFu);
    put_u32(tail, 8, FAT_EOC);
    for (i = 0; i < fs->fat_size_sectors; i++) {
        if (!img_write_sector(im, fs->fat1_lba + i, tail + i * AEFS_SECTOR_SIZE)) {
            snprintf(err, errlen, "写 FAT 副本 1 失败");
            free(tail);
            return 0;
        }
        if (!img_write_sector(im, fs->fat2_lba + i, tail + i * AEFS_SECTOR_SIZE)) {
            snprintf(err, errlen, "写 FAT 副本 2 失败");
            free(tail);
            return 0;
        }
    }
    free(tail);

    /* 根目录簇清零 */
    {
        u8 *zero = (u8 *)aef_alloc(fs->sectors_per_cluster * AEFS_SECTOR_SIZE);
        u64 root_lba = fs->data_lba;
        memset(zero, 0, fs->sectors_per_cluster * AEFS_SECTOR_SIZE);
        for (i = 0; i < fs->sectors_per_cluster; i++) {
            if (!img_write_sector(im, root_lba + i, zero)) {
                snprintf(err, errlen, "写 FAT32 根目录失败");
                free(zero);
                return 0;
            }
        }
        free(zero);
    }
    return 1;
}

int fat32_create(Image *im, u64 first_lba, u64 last_lba, const char *label,
                 char *err, size_t errlen)
{
    Fat32 fs;
    if (!fat32_plan(first_lba, last_lba, &fs, err, errlen)) return 0;
    if (!fat32_write_boot(im, &fs, label, err, errlen)) return 0;
    if (!img_flush(im)) {
        snprintf(err, errlen, "同步 FAT32 到介质失败");
        return 0;
    }
    return 1;
}

int fat32_verify(Image *im, u64 first_lba, u64 last_lba, char *err, size_t errlen)
{
    u8 sec[AEFS_SECTOR_SIZE];
    Fat32 fs;
    u32 bps, spc, spf;
    u64 total;

    if (!fat32_plan(first_lba, last_lba, &fs, err, errlen)) return 0;

    if (!img_read_sector(im, first_lba, sec)) {
        snprintf(err, errlen, "读取 FAT32 引导扇区失败");
        return 0;
    }
    if (!(sec[510] == 0x55 && sec[511] == 0xAA)) {
        snprintf(err, errlen, "FAT32 引导扇区缺少 0x55AA 结束标记");
        return 0;
    }
    bps = get_u16(sec, 11);
    spc = sec[13];
    total = get_u32(sec, 32);
    spf = get_u32(sec, 36);
    if (bps != AEFS_SECTOR_SIZE) {
        snprintf(err, errlen, "FAT32 bytes/sector = %u，期望 %u", bps, AEFS_SECTOR_SIZE);
        return 0;
    }
    if (spc != fs.sectors_per_cluster) {
        snprintf(err, errlen, "FAT32 sectors/cluster = %u，期望 %u",
                 spc, fs.sectors_per_cluster);
        return 0;
    }
    if (spf != fs.fat_size_sectors) {
        snprintf(err, errlen, "FAT32 FAT 大小 = %u 扇区，期望 %u",
                 spf, fs.fat_size_sectors);
        return 0;
    }
    if (total != fs.total_sectors) {
        snprintf(err, errlen, "FAT32 总扇区 = %llu，期望 %llu",
                 (unsigned long long)total, (unsigned long long)fs.total_sectors);
        return 0;
    }
    if (get_u32(sec, 44) != fs.root_cluster) {
        snprintf(err, errlen, "FAT32 根目录簇 = %u，期望 %u", get_u32(sec, 44), fs.root_cluster);
        return 0;
    }
    /* FAT 前三个条目 */
    if (!img_read_sector(im, fs.fat1_lba, sec)) {
        snprintf(err, errlen, "读取 FAT 副本 1 首扇区失败");
        return 0;
    }
    if (get_u32(sec, 0) != 0x0FFFFFF8u || get_u32(sec, 4) != 0xFFFFFFFFu) {
        snprintf(err, errlen, "FAT 保留条目被破坏（0x%08X 0x%08X）",
                 get_u32(sec, 0), get_u32(sec, 4));
        return 0;
    }
    if ((get_u32(sec, 8) & FAT_EOC_MASK) != (FAT_EOC & FAT_EOC_MASK)) {
        snprintf(err, errlen, "FAT 根目录条目不是链尾（0x%08X）", get_u32(sec, 8));
        return 0;
    }
    return 1;
}
