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
/* cmd-format.c -- format / mkpool / mkvol：把介质结构建起来 */

#include "cli/cliutil.h"
#include "aefs/aefs.h"
#include "aefs/path.h"
#include "common/serial.h"
#include "common/xxh3.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

/* 池内相对块号 -> 镜像字节偏移（块 = 4096 字节）。
 * 用字节偏移而不是"绝对 4KB 块号"，避免任何对齐假设。 */
#define POOL_BYTE_OFF(first_lba, pb) \
    (((first_lba) + (pb) * AEFS_SECTORS_PER_BLOCK) * (u64)AEFS_SECTOR_SIZE)
#define POOL_WRITE_BLK(im, first_lba, pb, buf, err, errlen) \
    img_write_at((im), POOL_BYTE_OFF((first_lba), (pb)), (buf), AEFS_BLOCK_SIZE)
#define POOL_READ_BLK(im, first_lba, pb, buf) \
    img_read_at((im), POOL_BYTE_OFF((first_lba), (pb)), (buf), AEFS_BLOCK_SIZE)

/* ------------------------------------------------------------------ */

static int image_create(const char *path, u64 bytes, char *err, size_t errlen)
{
    int fd;
    if (bytes % AEFS_SECTOR_SIZE) {
        snprintf(err, errlen, "镜像尺寸 %llu 字节不是 %u 的整数倍",
                 (unsigned long long)bytes, AEFS_SECTOR_SIZE);
        return 0;
    }
    fd = open(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) {
        snprintf(err, errlen, "无法创建/打开镜像 \"%s\": %s", path, strerror(errno));
        return 0;
    }
    if (ftruncate(fd, (off_t)bytes) != 0) {
        snprintf(err, errlen, "无法把镜像 \"%s\" 扩展到 %llu 字节: %s",
                 path, (unsigned long long)bytes, strerror(errno));
        close(fd);
        return 0;
    }
    close(fd);
    return 1;
}

static int media_profile_from_opt(const char *s, u32 *out, char *err, size_t errlen)
{
    if (!s || !*s) { *out = ADL_MEDIA_NVME; return 1; }
    if (!strcmp(s, "nvme"))  { *out = ADL_MEDIA_NVME; return 1; }
    if (!strcmp(s, "ssd"))   { *out = ADL_MEDIA_SATA_SSD; return 1; }
    if (!strcmp(s, "hdd"))   { *out = ADL_MEDIA_HDD; return 1; }
    if (!strcmp(s, "ram"))   { *out = ADL_MEDIA_RAM; return 1; }
    snprintf(err, errlen, "--media-profile 只接受 nvme / ssd / hdd / ram，实得 \"%s\"", s);
    return 0;
}

/* ------------------------------------------------------------------ *
 * 在一个池分区里建立 AEFS 池：Anchor / Checkpoint / SSA / 区段表 / 卷清单
 *
 * 池级元数据块（池内相对块号，aefs_layout.h）：
 *   0  主 Anchor 副本
 *   1  备份 Anchor 副本
 *   2  检查点副本 0
 *   3  检查点副本 1
 *   4  SSA 区首块（每 63 条段的摘要占 1 个 4092 字节块）
 *   5  内容块区段分配表
 *   6  卷清单块
 *   7..127 保留（写 0）
 *   128 起是"池级固定元数据区"上界；段 0 与段 1 保留，日志段自段 2 起。
 * ------------------------------------------------------------------ */
static int pool_initialize(Image *im, u64 start_lba, u64 end_lba,
                           const AethelId *pool_id, const char *label,
                           u32 media_profile, AethelId *root_hub_out,
                           char *err, size_t errlen)
{
    u8 blk[AEFS_BLOCK_SIZE];
    u64 pool_blocks = (end_lba - start_lba + 1) / AEFS_SECTORS_PER_BLOCK;
    u64 segment_count = pool_blocks / AEFS_BLOCKS_PER_SEGMENT;
    u64 log_segments = segment_count > AEFS_LOG_SEGMENT_FIRST_INDEX
                       ? segment_count - AEFS_LOG_SEGMENT_FIRST_INDEX : 0;
    u64 i;
    AethelId root_hub;
    AefPool pv;

    if (log_segments < 1) {
        snprintf(err, errlen,
                 "池分区只有 %llu 块（%llu 段），不足以容纳 %llu 个元数据段 + 至少 1 个日志段",
                 (unsigned long long)pool_blocks, (unsigned long long)segment_count,
                 (unsigned long long)AEFS_LOG_SEGMENT_FIRST_INDEX);
        return 0;
    }
    if (segment_count > AEFS_SSA_MAX_SEGMENTS) {
        snprintf(err, errlen,
                 "池有 %llu 个段，超过 SSA 区容量 %llu；请缩小池分区或扩充分段元数据布局",
                 (unsigned long long)segment_count,
                 (unsigned long long)AEFS_SSA_MAX_SEGMENTS);
        return 0;
    }

    aid_derive(&root_hub, pool_id->b, "pool/root-hub", 0);

    memset(&pv, 0, sizeof(pv));
    pv.im = im;
    pv.pool_first_lba = start_lba;
    pv.pool_blocks = pool_blocks;
    aid_copy(&pv.pool_id, pool_id);
    aid_copy(&pv.root_hub_id, &root_hub);
    snprintf(pv.pool_label, sizeof(pv.pool_label), "%s", label);
    pv.media_profile = media_profile;
    pv.segment_count = segment_count;
    pv.log_segments = log_segments;
    pv.active_segment_index = AEFS_LOG_SEGMENT_FIRST_INDEX;
    pv.append_cursor = AEFS_SEGMENT_FIRST_DATA_BLOCK;
    pv.log_sequence = 0;
    pv.checkpoint_block = AEFS_CHECKPOINT_BLOCK_FIRST;
    pv.checkpoint_uses_first = 1;

    /* 1) 池级固定元数据区整块清零，避免残留随机字节 */
    memset(blk, 0, sizeof(blk));
    for (i = 0; i < AEFS_FIXED_META_BLOCKS; i++) {
        if (!POOL_WRITE_BLK(im, start_lba, i, blk, err, sizeof(err))) {
            snprintf(err, errlen, "清零池元数据块 %llu 失败", (unsigned long long)i);
            return 0;
        }
    }

    /* 2) 区段分配表（空） */
    memcpy(blk, "AEFS/EXT", AEFS_POOL_MAGIC_LEN);
    put_u32(blk, AEFS_EXT_OFF_VERSION_, 1);
    put_u64(blk, AEFS_EXT_OFF_NEXT_FREE_,
            AEFS_LOG_FIRST_BLOCK + log_segments * AEFS_BLOCKS_PER_SEGMENT);
    put_u64(blk, AEFS_EXT_OFF_USED_BLOCKS_, 0);
    put_u32(blk, AEFS_EXT_OFF_REC_COUNT_, 0);
    put_u32(blk, AEFS_EXT_OFF_CHECKSUM_,
            aef_block_checksum_field(blk, AEFS_BLOCK_SIZE, AEFS_EXT_OFF_CHECKSUM_));
    if (!POOL_WRITE_BLK(im, start_lba, AEFS_EXTENT_MAP_BLOCK, blk, err, sizeof(err))) {
        snprintf(err, errlen, "写入区段分配表失败");
        return 0;
    }

    /* 3) 卷清单块（空） */
    memset(blk, 0, sizeof(blk));
    memcpy(blk, "AEFS/VOL", AEFS_POOL_MAGIC_LEN);
    put_u32(blk, AEFS_VREG_OFF_VERSION_, 1);
    put_u32(blk, AEFS_VREG_OFF_COUNT_, 0);
    put_u32(blk, AEFS_VREG_OFF_CHECKSUM_,
            aef_block_checksum_field(blk, AEFS_BLOCK_SIZE, AEFS_VREG_OFF_CHECKSUM_));
    if (!POOL_WRITE_BLK(im, start_lba, AEFS_VOLUME_RECORD_BLOCK, blk, err, sizeof(err))) {
        snprintf(err, errlen, "写入卷清单块失败");
        return 0;
    }

    /* 4) SSA 区（块 4..127）：块 4 里写段 0/1/2 的摘要，其余写 0 */
    {
        u8 *sb = (u8 *)aef_alloc(AEFS_BLOCK_SIZE);
        u64 s;
        memset(sb, 0, AEFS_BLOCK_SIZE);
        for (s = 0; s < 3; s++) {
            u8 ssa[AEFS_SSA_ENTRY_SIZE];
            memset(ssa, 0, sizeof(ssa));
            memcpy(ssa, "AEFS/SSA", AEFS_POOL_MAGIC_LEN);
            put_u64(ssa, AEFS_SSA_OFF_GENERATION, 1);
            put_u64(ssa, AEFS_SSA_OFF_USED_BLOCKS, 1);
            put_u32(ssa, AEFS_SSA_OFF_STATE,
                    (s < AEFS_LOG_SEGMENT_FIRST_INDEX) ? AEFS_SSA_STATE_FREE
                                                       : AEFS_SSA_STATE_ACTIVE);
            put_u32(ssa, AEFS_SSA_OFF_CHECKSUM,
                    aef_block_checksum_field(ssa, AEFS_SSA_ENTRY_SIZE, AEFS_SSA_OFF_CHECKSUM));
            memcpy(sb + s * AEFS_SSA_ENTRY_SIZE, ssa, AEFS_SSA_ENTRY_SIZE);
        }
        put_u32(sb, AEFS_BLOCK_CHECKSUM_OFF,
                aef_block_checksum_field(sb, AEFS_BLOCK_SIZE, AEFS_BLOCK_CHECKSUM_OFF));
        if (!POOL_WRITE_BLK(im, start_lba, AEFS_SSA_FIRST_BLOCK, sb, err, sizeof(err))) {
            free(sb);
            snprintf(err, errlen, "写入 SSA 摘要块失败");
            return 0;
        }
        free(sb);
    }

    /* 5) Anchor 两个副本（序号 1 与 2） */
    {
        u8 a0[AEFS_BLOCK_SIZE], a1[AEFS_BLOCK_SIZE];
        aef_anchor_build_for_format(&pv, 1, AEFS_SEGMENT_FIRST_DATA_BLOCK, a0);
        aef_anchor_build_for_format(&pv, 2, AEFS_SEGMENT_FIRST_DATA_BLOCK, a1);
        put_u32(a0, AEFS_ANCHOR_OFF_CHECKSUM,
                aef_block_checksum_field(a0, AEFS_BLOCK_SIZE, AEFS_ANCHOR_OFF_CHECKSUM));
        put_u32(a1, AEFS_ANCHOR_OFF_CHECKSUM,
                aef_block_checksum_field(a1, AEFS_BLOCK_SIZE, AEFS_ANCHOR_OFF_CHECKSUM));
        if (!POOL_WRITE_BLK(im, start_lba, AEFS_ANCHOR_BLOCK_0, a0, err, sizeof(err)) ||
            !POOL_WRITE_BLK(im, start_lba, AEFS_ANCHOR_BLOCK_1, a1, err, sizeof(err))) {
            snprintf(err, errlen, "写入 Anchor 块失败");
            return 0;
        }
    }

    /* 6) 检查点两个副本 */
    {
        u8 c0[AEFS_BLOCK_SIZE];
        u64 c;
        for (c = 0; c < AEFS_CHECKPOINT_BLOCK_COUNT; c++) {
            memset(c0, 0, sizeof(c0));
            memcpy(c0, "AEFS/CKP", AEFS_POOL_MAGIC_LEN);
            put_u32(c0, AEFS_CKPT_OFF_VERSION, AEFS_POOL_VERSION);
            put_bytes(c0, AEFS_CKPT_OFF_POOL_ID, pool_id->b, AETHEL_ID_SIZE);
            put_u64(c0, AEFS_CKPT_OFF_SEQ, 0);
            put_u64(c0, AEFS_CKPT_OFF_ACTIVE_SEGMENT, AEFS_LOG_SEGMENT_FIRST_INDEX);
            put_u64(c0, AEFS_CKPT_OFF_APPEND_CURSOR, AEFS_SEGMENT_FIRST_DATA_BLOCK);
            put_u64(c0, AEFS_CKPT_OFF_LOG_SEQUENCE, 0);
            put_u32(c0, AEFS_CKPT_OFF_CHECKSUM,
                    aef_block_checksum_field(c0, AEFS_BLOCK_SIZE, AEFS_CKPT_OFF_CHECKSUM));
            if (!POOL_WRITE_BLK(im, start_lba, AEFS_CHECKPOINT_BLOCK_FIRST + c, c0, err, sizeof(err))) {
                snprintf(err, errlen, "写入 Checkpoint 块失败");
                return 0;
            }
        }
    }

    if (!img_flush(im)) {
        snprintf(err, errlen, "池初始化同步到介质失败");
        return 0;
    }
    aid_copy(root_hub_out, &root_hub);
    return 1;
}

/* ------------------------------------------------------------------ *
 * format
 * ------------------------------------------------------------------ */

static void format_help(void)
{
    puts("aefstool format -- 在空白镜像上创建 GPT + ESP(FAT32) + 边界压缩 + ADL + 空 AEFS 池");
    puts("");
    puts("用法：");
    puts("  aefstool format <img> [--size-mb N] [--label <池名>] [--esp-label <ESP 卷标>]");
    puts("                        [--media-profile nvme|ssd|hdd|ram] [--force]");
    puts("                        [--seed N] [--json]");
    puts("");
    puts("盘布局（AEFS-LAYOUT.md §1 契约，AEFS.md「配置 A：运行时系统盘」）：");
    puts("  LBA 0            保护性 MBR");
    puts("  LBA 1            主 GPT 头部（声明逻辑终点 M；last_usable_lba = M-33）");
    puts("  LBA 2..33        主 GPT 分区项数组（128 x 128B）");
    puts("  LBA 34..M-33     ESP（FAT32）");
    puts("  LBA M-32..M-1    备份 GPT 分区项数组");
    puts("  LBA M            备份 GPT 头部（MyLBA = M、AlternateLBA = 1）");
    puts("  LBA M+1          主 ADL 头部（512B）");
    puts("  LBA M+2..M+281   主 Aethel 分区表（128 x 1120B = 280 扇区）");
    puts("  LBA M+282..      首个 AEFS 存储池");
    puts("  LBA Last-280..Last-1 备份 Aethel 分区表");
    puts("  LBA Last         备份 ADL 头部");
    puts("  （扇区 512B；AEFS 块 4096B；段 2 MiB = 512 块）");
    puts("");
    puts("选项：");
    puts("  --size-mb N         镜像大小（MB），默认 512；最小值由布局推导，见 info --minimal");
    puts("  --minimal           直接使用由布局推导的最小镜像尺寸（与 --size-mb 互斥）");
    puts("  --pool-mb N         首个 AEFS 池的大小（MB）；默认占满池区，");
    puts("                      留出空间可让后续 mkpool 追加更多池");
    puts("  --label <池名>      池语义标签，默认 main/pool（'/' 是普通字符）");
    puts("  --esp-label <名>    ESP 的 FAT32 卷标，默认 AETHELOS");
    puts("  --esp-mb N          ESP 大小（MB），默认 64，最小 34（FAT32 的硬下限）");
    puts("  --media-profile P   ADL Header 的 media/profile（默认 nvme）");
    puts("  --seed N            确定性 AethelID（构建流水线可复现）");
    puts("  --force             允许覆盖已含 ADL 的镜像");
    puts("  --json              以 JSON 输出结果");
}

/* 探测镜像是否已经含 ADL 头部。必须用**与实际布局同一套**几何推导来定位
 * 主 ADL 头所在 LBA —— 早期版本硬编码了"最小 M"，对更大的镜像会探测错位置，
 * 结果就是"已经格式化的镜像被静默覆盖"。 */
static int check_existing_adl(const char *path, int *has_adl, u64 *out_size)
{
    struct stat st;
    DiskGeom g;
    char e2[512];
    FILE *f;
    u8 probe[AEFS_SECTOR_SIZE];

    *has_adl = 0;
    *out_size = 0;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return 1;
    *out_size = (u64)st.st_size;
    if (geom_min_image_bytes(NULL, 0) &&
        (u64)st.st_size < geom_min_image_bytes(NULL, 0)) return 1;
    if (!geom_from_image((u64)st.st_size, &g, e2, sizeof(e2))) {
        /* 尺寸不足以按默认 ESP 推导也没关系：下面直接从 GPT 头取 M */
        memset(&g, 0, sizeof(g));
    }

    f = fopen(path, "rb");
    if (!f) return 1;
    /* M 的权威来源是主 GPT 头的 AlternateLBA（= 备份 GPT 头所在 LBA）。
     * 这样无论 ESP 取多大（--esp-mb），探测都不会找错位置。 */
    {
        u8 gpt[GPT_HEADER_SIZE];
        if (fseeko(f, (off_t)(ADL_PRIMARY_HEADER_LBA * AEFS_SECTOR_SIZE), SEEK_SET) == 0 &&
            fread(gpt, 1, GPT_HEADER_SIZE, f) == GPT_HEADER_SIZE &&
            memcmp(gpt, GPT_SIGNATURE, GPT_SIGNATURE_LEN) == 0) {
            u64 alt = get_u64(gpt, GPT_HEADER_OFF_BACKUP_LBA);
            if (alt > ADL_PRIMARY_HEADER_LBA && alt < (u64)st.st_size / AEFS_SECTOR_SIZE) {
                g.m = alt;
                g.adl_primary_header = alt + ADL_PRIMARY_HEADER_FROM_M;
                g.adl_backup_header = (u64)st.st_size / AEFS_SECTOR_SIZE - 1;
            }
        }
    }
    if (fseeko(f, (off_t)(g.adl_primary_header * AEFS_SECTOR_SIZE), SEEK_SET) == 0 &&
        fread(probe, 1, AEFS_SECTOR_SIZE, f) == AEFS_SECTOR_SIZE) {
        if (memcmp(probe + ADL_OFF_MAGIC, ADL_MAGIC_BYTES, ADL_MAGIC_LEN) == 0) {
            *has_adl = 1;
        }
    }
    /* 备份 ADL 头（LBA Last）也要看：主头被毁但备份仍在的镜像同样不能静默覆盖 */
    if (!*has_adl &&
        fseeko(f, (off_t)(g.adl_backup_header * AEFS_SECTOR_SIZE), SEEK_SET) == 0 &&
        fread(probe, 1, AEFS_SECTOR_SIZE, f) == AEFS_SECTOR_SIZE) {
        if (memcmp(probe + ADL_OFF_MAGIC, ADL_MAGIC_BYTES, ADL_MAGIC_LEN) == 0) {
            *has_adl = 1;
        }
    }
    fclose(f);
    return 1;
}

static int cmd_format(int argc, char **argv)
{
    AefOpt opts[] = {
        { "size-mb", 1, NULL, 0 }, { "label", 1, NULL, 0 }, { "esp-label", 1, NULL, 0 },
        { "media-profile", 1, NULL, 0 }, { "seed", 1, NULL, 0 }, { "pool-mb", 1, NULL, 0 },
        { "esp-mb", 1, NULL, 0 },
        { "force", 0, NULL, 0 }, { "json", 0, NULL, 0 },
        { "minimal", 0, NULL, 0 }, { "help", 0, NULL, 0 },
    };
    const int NO = (int)(sizeof(opts) / sizeof(opts[0]));
    const char *pos[4];
    int npos = 0, ok = 0;
    u64 size_mb, pool_mb = 0, pool_end_lba;
    int size_mb_given = 0;
    const char *label, *esp_label, *media;
    char err[512], e2[512];
    Image *im;
    DiskGeom g;
    AethelId disk_id, pool_id, root_hub;
    AdlHeader hdr;
    AdlEntry pe;
    u8 root_seed[32];
    u8 sec[AEFS_SECTOR_SIZE];
    u32 media_profile;
    int has_adl = 0;
    u64 old_size = 0;
    u64 chosen_esp_sectors = ADL_DEFAULT_ESP_SECTORS;

    if (!aef_opts_parse("format", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { format_help(); return AEF_EXIT_OK; }
    if (npos < 1) { format_help(); return AEF_EXIT_USAGE; }

    size_mb_given = aef_opt_flag(opts, NO, "size-mb");
    size_mb = aef_opt_u64(opts, NO, "size-mb", 512, &ok);
    if (!ok) return aef_fail("--size-mb 需要十进制整数");
    label = aef_opt_get(opts, NO, "label", NULL);
    if (!label) label = "main/pool";
    esp_label = aef_opt_get(opts, NO, "esp-label", NULL);
    if (!esp_label) esp_label = "AETHELOS";
    media = aef_opt_get(opts, NO, "media-profile", NULL);
    if (!media_profile_from_opt(media, &media_profile, err, sizeof(err))) return aef_fail("%s", err);
    if (!aef_path_check_name(label, err, sizeof(err))) return aef_fail("池名非法：%s", err);
    {
        char der[1024];
        u64 esp_mb = aef_opt_u64(opts, NO, "esp-mb", ADL_DEFAULT_ESP_MB, &ok);
        u64 minb;
        if (!ok) return aef_fail("--esp-mb 需要十进制整数");
        if (esp_mb < ADL_MIN_ESP_MB)
            return aef_fail("--esp-mb 至少为 %llu MB（FAT32 要求簇数 >= 65525 的硬下限）",
                            (unsigned long long)ADL_MIN_ESP_MB);
        chosen_esp_sectors = esp_mb * 1024ull * 1024ull / AEFS_SECTOR_SIZE;
        /* --minimal：直接用布局推导出的最小尺寸，让构建流水线不必硬编码数字 */
        if (aef_opt_flag(opts, NO, "minimal")) {
            if (size_mb_given)
                return aef_fail("--minimal 与 --size-mb 不能同时给出");
            minb = geom_min_image_bytes_for_esp(chosen_esp_sectors, der, sizeof(der));
            size_mb = (minb + 1024 * 1024 - 1) / (1024 * 1024);
            aef_note("--minimal：按 ESP=%llu MiB 推导出最小镜像 %llu MiB",
                     (unsigned long long)esp_mb, (unsigned long long)size_mb);
        }
        /* 最小尺寸必须按**本次实际使用的 ESP 大小**推导，否则会用小 ESP 的门槛
         * 放过一个大 ESP 的镜像，然后在下一步以"镜像太小"失败。 */
        minb = geom_min_image_bytes_for_esp(chosen_esp_sectors, der, sizeof(der));
        if (size_mb * 1024ull * 1024ull < minb)
            return aef_fail("--size-mb %llu 小于由布局推导的最小值 %llu MiB"
                            "（%llu 字节）。\n"
                            "  推导：%s\n"
                            "  用 \"aefstool info --minimal\" 可复算",
                            (unsigned long long)size_mb,
                            (unsigned long long)((minb + 1024 * 1024 - 1) / (1024 * 1024)),
                            (unsigned long long)minb, der);
        if (!geom_from_image_ex(size_mb * 1024ull * 1024ull, chosen_esp_sectors,
                                &g, err, sizeof(err)))
            return aef_fail("%s", err);
    }

    /* 首个 AEFS 池的大小：默认占满池区；给出 --pool-mb 时只占前 N MB，
     * 余下的池区留给后续 mkpool 追加更多池。 */
    pool_mb = aef_opt_u64(opts, NO, "pool-mb", 0, &ok);
    if (!ok) return aef_fail("--pool-mb 需要十进制整数");
    pool_end_lba = g.pool_last_lba;
    if (pool_mb) {
        u64 want = pool_mb * 1024ull * 1024ull / AEFS_SECTOR_SIZE;
        if (want < AEFS_FIXED_META_BLOCKS * AEFS_SECTORS_PER_BLOCK + AEFS_BLOCKS_PER_SEGMENT * AEFS_SECTORS_PER_BLOCK) {
            return aef_fail("--pool-mb 至少需要 %llu MB（池级元数据区 + 至少 1 个日志段）",
                            (unsigned long long)((AEFS_FIXED_META_BLOCKS + AEFS_BLOCKS_PER_SEGMENT)
                                                 * AEFS_BLOCK_SIZE / (1024 * 1024) + 1));
        }
        if (want > g.pool_sectors) {
            return aef_fail("--pool-mb %llu 超过池区可用容量 %llu MB",
                            (unsigned long long)pool_mb,
                            (unsigned long long)(g.pool_sectors * AEFS_SECTOR_SIZE / (1024 * 1024)));
        }
        /* 池末必须与池首同余（4KB 对齐） */
        pool_end_lba = g.pool_first_lba + (want / AEFS_SECTORS_PER_BLOCK) * AEFS_SECTORS_PER_BLOCK - 1;
    }

    if (aef_opt_flag(opts, NO, "seed")) {
        u64 seed = aef_opt_u64(opts, NO, "seed", 0, &ok);
        if (!ok) return aef_fail("--seed 需要十进制整数");
        g_aef.seed = seed;
        g_aef.seed_set = 1;
        aid_root_seed_from_u64(root_seed, seed);
    } else {
        aid_root_seed_random(root_seed);
    }

    /* 幂等与安全：已含 ADL 则拒绝 */
    check_existing_adl(pos[0], &has_adl, &old_size);
    if (has_adl && !g_aef.force)
        return aef_fail("镜像 \"%s\" 已含 ADL 头部（LBA %llu）；要覆盖请显式加 --force",
                        pos[0], (unsigned long long)g.adl_primary_header);
    if (old_size && old_size > size_mb * 1024ull * 1024ull && !g_aef.force)
        aef_warn("镜像当前 %llu MB，大于请求的 %llu MB；"
                 "本工具不会缩小镜像（尾部旧数据保留）",
                 (unsigned long long)(old_size / (1024 * 1024)), (unsigned long long)size_mb);

    if (!image_create(pos[0], size_mb * 1024ull * 1024ull, err, sizeof(err)))
        return aef_fail("%s", err);
    im = img_open(pos[0], 1);
    if (!im) return AEF_EXIT_FAIL;
    /* 必须用与上面相同的 ESP 大小重算，否则 --esp-mb 会被静默忽略 */
    if (!geom_from_image_ex(img_size(im), chosen_esp_sectors, &g, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }

    if (g_aef.seed_set) {
        aid_derive(&disk_id, root_seed, "disk", 0);
        aid_derive(&pool_id, root_seed, "pool", 0);
    } else {
        aid_random(&disk_id);
        aid_random(&pool_id);
    }

    /* 保护性 MBR + 主/备份 GPT（含 ESP 表项），边界压缩口径见 gpt.c */
    if (!gpt_create(im, &g, &disk_id, esp_label, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    if (!fat32_create(im, g.esp_first, g.esp_last, esp_label, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    /* ADL 头部：partition/count 先按 1 写，建完分区项后重写为真实计数 */
    adl_header_init(&hdr, &g, &disk_id, media_profile, 1);
    if (!adl_write_headers(im, &g, &hdr)) {
        img_close(im);
        return aef_fail("写入 ADL 头部失败");
    }
    /* 主/备份 Aethel 分区表全零 */
    memset(sec, 0, sizeof(sec));
    {
        u64 i;
        for (i = 0; i < g.adl_table_sectors; i++) {
            if (!img_write_sector(im, g.adl_primary_table + i, sec) ||
                !img_write_sector(im, g.adl_backup_table + i, sec)) {
                img_close(im);
                return aef_fail("清零 Aethel 分区表失败（扇区 %llu）", (unsigned long long)i);
            }
        }
    }
    /* 首个 AEFS 池分区项 */
    {
        AethelId type;
        u8 raw[ADL_ENTRY_SIZE];
        aid_from_type_name(&type, ADL_TYPE_POOL);
        adl_entry_make_pool(&pe, &pool_id, &type, g.pool_first_lba, pool_end_lba,
                            label, ADL_RESILIENCE_STANDALONE);
        adl_entry_serialize(&pe, raw);
        if (!adl_table_write_both(im, &g, ADL_ENTRY_SIZE, 0, raw)) {
            img_close(im);
            return aef_fail("写入首个 AEFS 池分区项失败");
        }
    }
    if (!pool_initialize(im, g.pool_first_lba, pool_end_lba, &pool_id,
                         label, media_profile, &root_hub, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    /* 重写 ADL 头部，记录真实有效表项数 */
    {
        u32 cnt = 0;
        if (!adl_table_count(im, g.adl_primary_table, ADL_ENTRY_SIZE, &cnt, e2, sizeof(e2))) {
            img_close(im);
            return aef_fail("%s", e2);
        }
        adl_header_init(&hdr, &g, &disk_id, media_profile, cnt);
        if (!adl_write_headers(im, &g, &hdr)) {
            img_close(im);
            return aef_fail("重写 ADL 头部失败");
        }
    }
    if (!img_flush(im)) {
        img_close(im);
        return aef_fail("format 同步到介质失败");
    }

    if (g_aef.json) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        printf("{\n  \"命令\": \"format\",\n  \"镜像\": ");
        aef_json_str(pos[0]);
        printf(",\n  \"镜像字节数\": %llu,\n", (unsigned long long)img_size(im));
        printf("  \"逻辑扇区字节数\": %u,\n", AEFS_SECTOR_SIZE);
        printf("  \"AEFS块字节数\": %u,\n", AEFS_BLOCK_SIZE);
        printf("  \"段字节数\": %u,\n", AEFS_SEGMENT_SIZE);
        printf("  \"逻辑终点LBA(\\u03bc)\": %llu,\n", (unsigned long long)g.m);
        printf("  \"ESP区间\": [%llu, %llu],\n",
               (unsigned long long)g.esp_first, (unsigned long long)g.esp_last);
        printf("  \"主ADL头LBA\": %llu,\n", (unsigned long long)g.adl_primary_header);
        printf("  \"主分区表LBA\": %llu,\n", (unsigned long long)g.adl_primary_table);
        printf("  \"主分区表扇区数\": %llu,\n", (unsigned long long)g.adl_table_sectors);
        printf("  \"备份分区表LBA\": %llu,\n", (unsigned long long)g.adl_backup_table);
        printf("  \"备份ADL头LBA\": %llu,\n", (unsigned long long)g.adl_backup_header);
        printf("  \"池首LBA\": %llu,\n", (unsigned long long)g.pool_first_lba);
        printf("  \"池末LBA\": %llu,\n", (unsigned long long)g.pool_last_lba);
        printf("  \"池块数\": %llu,\n", (unsigned long long)g.pool_blocks);
        printf("  \"段数\": %llu,\n", (unsigned long long)g.segment_count);
        printf("  \"日志段数\": %llu,\n", (unsigned long long)g.log_segments);
        aid_to_hex(&disk_id, hex); printf("  \"disk/aethel/id\": \"%s\",\n", hex);
        aid_to_hex(&pool_id, hex); printf("  \"pool/aethel/id\": \"%s\",\n", hex);
        aid_to_hex(&root_hub, hex); printf("  \"pool/root-hub\": \"%s\"\n", hex);
        printf("}\n");
    } else {
        aef_note("已创建镜像 %s（%llu MB）", pos[0], (unsigned long long)size_mb);
        aef_note("  保护性 MBR        LBA 0");
        aef_note("  主 GPT 头         LBA 1（声明逻辑终点 M=%llu，last_usable_lba=%llu）",
                 (unsigned long long)g.m, (unsigned long long)g.esp_last);
        aef_note("  主 GPT 分区项数组 LBA 2..%u", ADL_GPT_TABLE_SECTORS + 1);
        aef_note("  ESP(FAT32)        LBA %llu..%llu（%llu MB）",
                 (unsigned long long)g.esp_first, (unsigned long long)g.esp_last,
                 (unsigned long long)(g.esp_sectors * AEFS_SECTOR_SIZE / (1024 * 1024)));
        aef_note("  备份 GPT 表/头    LBA %llu..%llu",
                 (unsigned long long)g.backup_gpt_table, (unsigned long long)g.backup_gpt_header);
        aef_note("  主 ADL 头         LBA %llu", (unsigned long long)g.adl_primary_header);
        aef_note("  主 Aethel 分区表  LBA %llu..%llu（%u 项 x %u 字节 = %llu 扇区）",
                 (unsigned long long)g.adl_primary_table,
                 (unsigned long long)(g.adl_primary_table + g.adl_table_sectors - 1),
                 ADL_ENTRY_COUNT, ADL_ENTRY_SIZE, (unsigned long long)g.adl_table_sectors);
        aef_note("  AEFS 池           LBA %llu..%llu（%llu 块 / %llu 段 / 日志段 %llu）",
                 (unsigned long long)g.pool_first_lba, (unsigned long long)pool_end_lba,
                 (unsigned long long)((pool_end_lba - g.pool_first_lba + 1) / AEFS_SECTORS_PER_BLOCK),
                 (unsigned long long)(((pool_end_lba - g.pool_first_lba + 1) / AEFS_SECTORS_PER_BLOCK)
                                      / AEFS_BLOCKS_PER_SEGMENT),
                 (unsigned long long)(((pool_end_lba - g.pool_first_lba + 1) / AEFS_SECTORS_PER_BLOCK)
                                      / AEFS_BLOCKS_PER_SEGMENT - AEFS_LOG_SEGMENT_FIRST_INDEX));
        if (pool_end_lba < g.pool_last_lba)
            aef_note("  池区剩余          LBA %llu..%llu（可用 mkpool 追加）",
                     (unsigned long long)(pool_end_lba + 1),
                     (unsigned long long)g.pool_last_lba);
        aef_note("  备份 Aethel 分区表 LBA %llu..%llu",
                 (unsigned long long)g.adl_backup_table,
                 (unsigned long long)(g.adl_backup_header - 1));
        aef_note("  备份 ADL 头       LBA %llu", (unsigned long long)g.adl_backup_header);
        aef_note("  池标签            %s", label);
    }
    img_close(im);
    return AEF_EXIT_OK;
}

/* ------------------------------------------------------------------ *
 * mkpool
 * ------------------------------------------------------------------ */

static void mkpool_help(void)
{
    puts("aefstool mkpool -- 在已有 ADL 的镜像上创建/追加一个 AEFS 存储池分区");
    puts("");
    puts("用法：");
    puts("  aefstool mkpool <img> --label <池名> [--from-mb N] [--size-mb N]");
    puts("                        [--media-profile nvme|ssd|hdd|ram] [--seed N] [--json]");
    puts("");
    puts("说明：");
    puts("  * 默认从池区起点开始，找第一个与已有分区项不重叠的区间。");
    puts("  * 新分区项写入第一个空表项下标；主表与备份表同时写入，已有项一字不动。");
    puts("  * 一个镜像上可同时存在多个 AEFS/POOL 分区，各自是独立的 AEFS 实例。");
    puts("  * 池区间端点必须按 4096 字节（8 个扇区）对齐。");
    puts("");
    puts("选项：");
    puts("  --label <池名>      必填；'/' 是普通字符（如 data/pool），禁止下划线");
    puts("  --size-mb N         新池大小（MB）；默认取到池区末尾");
    puts("  --from-mb N         新池起始偏移（相对池区起点，MB）；默认自动定位");
    puts("  --media-profile P   新池的 AASL 档案（nvme/ssd/hdd/ram）");
    puts("  --seed N            确定性 AethelID");
    puts("  --json              以 JSON 输出结果");
}

static int cmd_mkpool(int argc, char **argv)
{
    AefOpt opts[] = {
        { "label", 1, NULL, 0 }, { "size-mb", 1, NULL, 0 }, { "from-mb", 1, NULL, 0 },
        { "media-profile", 1, NULL, 0 }, { "seed", 1, NULL, 0 },
        { "json", 0, NULL, 0 }, { "help", 0, NULL, 0 },
    };
    const int NO = (int)(sizeof(opts) / sizeof(opts[0]));
    const char *pos[4];
    int npos = 0, ok = 0, present = 0;
    const char *label;
    char err[512], e2[512];
    Image *im;
    DiskGeom g;
    AdlHeader hdr;
    AdlEntry existing[ADL_ENTRY_COUNT];
    u32 count = 0, free_index = 0;
    u64 start_lba, end_lba, from_mb, size_mb;
    AethelId pool_id, root_hub;
    u8 root_seed[32];
    u32 media_profile;
    int i;

    if (!aef_opts_parse("mkpool", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { mkpool_help(); return AEF_EXIT_OK; }
    if (npos < 1) { mkpool_help(); return AEF_EXIT_USAGE; }

    label = aef_opt_get(opts, NO, "label", &present);
    if (!present || !label || !*label) return aef_fail("mkpool 必须提供 --label <池名>");
    if (!aef_path_check_name(label, err, sizeof(err))) return aef_fail("池名非法：%s", err);

    im = img_open(pos[0], 1);
    if (!im) return AEF_EXIT_FAIL;
    /* M 的权威来源是主 GPT 头的 AlternateLBA：这样无论 format 时用了多大的 ESP，
     * 都能正确定位到主 ADL 头部。 */
    if (!geom_detect_from_gpt(im, &g, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    if (!adl_read_header_at(im, g.adl_primary_header, &hdr, err, sizeof(err))) {
        char e3[512];
        snprintf(e2, sizeof(e2), "%s", err);
        if (!adl_read_header_at(im, g.adl_backup_header, &hdr, e3, sizeof(e3))) {
            img_close(im);
            return aef_fail("镜像上没有可用的 ADL 头部。主头(LBA %llu)：%s；备份头(LBA %llu)：%s",
                            (unsigned long long)g.adl_primary_header, e2,
                            (unsigned long long)g.adl_backup_header, e3);
        }
        aef_warn("主 ADL 头部不可用，改用备份 ADL 头部：%s", e2);
    }
    if (!adl_derive_geometry(img_size(im), &hdr, &g, err, sizeof(err))) {
        img_close(im);
        return aef_fail("由 ADL 头部还原几何失败：%s", err);
    }
    if (!adl_table_scan(im, hdr.table_lba, hdr.table_entry_size, existing,
                        ADL_ENTRY_COUNT, &count, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    if (!adl_table_find_free(im, hdr.table_lba, hdr.table_entry_size, &free_index,
                             err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    for (i = 0; i < (int)count; i++) {
        if (strcmp(existing[i].name, label) == 0) {
            char hex[AETHEL_ID_HEX_SIZE + 1];
            aid_to_hex(&existing[i].id, hex);
            img_close(im);
            return aef_fail("镜像上已存在名为 \"%s\" 的池（AethelID %s）；"
                            "池名在同一镜像内必须唯一", label, hex);
        }
    }

    from_mb = aef_opt_u64(opts, NO, "from-mb", 0, &ok);
    if (!ok) { img_close(im); return aef_fail("--from-mb 需要十进制整数"); }
    size_mb = aef_opt_u64(opts, NO, "size-mb", 0, &ok);
    if (!ok) { img_close(im); return aef_fail("--size-mb 需要十进制整数"); }

    {
        u64 cursor = g.pool_first_lba;
        if (from_mb) {
            cursor = g.pool_first_lba + from_mb * 1024ull * 1024ull / AEFS_SECTOR_SIZE;
        } else {
            /* 找第一个不与任何已有区间重叠的起点 */
            int changed = 1;
            while (changed) {
                changed = 0;
                for (i = 0; i < (int)count; i++) {
                    if (cursor >= existing[i].start_lba && cursor <= existing[i].end_lba) {
                        cursor = existing[i].end_lba + 1;
                        changed = 1;
                    }
                }
            }
        }
        start_lba = cursor;
    }
    end_lba = size_mb ? (start_lba + size_mb * 1024ull * 1024ull / AEFS_SECTOR_SIZE - 1)
                      : g.pool_last_lba;

    if (start_lba > g.pool_last_lba) {
        img_close(im);
        return aef_fail("池区已被已有分区占满（LBA %llu..%llu 全部在用）；"
                        "本工具不会改写已有分区。请改用 "
                        "\"aefstool format <img> --pool-mb N\" 预留空间，"
                        "或把新池建在另一张镜像上",
                        (unsigned long long)g.pool_first_lba,
                        (unsigned long long)g.pool_last_lba);
    }
    if (start_lba < g.pool_first_lba || end_lba > g.pool_last_lba) {
        img_close(im);
        return aef_fail("请求的池区间 LBA %llu..%llu 越出可用池区 LBA %llu..%llu",
                        (unsigned long long)start_lba, (unsigned long long)end_lba,
                        (unsigned long long)g.pool_first_lba,
                        (unsigned long long)g.pool_last_lba);
    }
    for (i = 0; i < (int)count; i++) {
        if (!(end_lba < existing[i].start_lba || start_lba > existing[i].end_lba)) {
            img_close(im);
            return aef_fail("请求的池区间 LBA %llu..%llu 与已有分区 \"%s\"（LBA %llu..%llu）重叠",
                            (unsigned long long)start_lba, (unsigned long long)end_lba,
                            existing[i].name,
                            (unsigned long long)existing[i].start_lba,
                            (unsigned long long)existing[i].end_lba);
        }
    }
    if ((start_lba % AEFS_SECTORS_PER_BLOCK) || ((end_lba + 1) % AEFS_SECTORS_PER_BLOCK)) {
        img_close(im);
        return aef_fail("池区间端点必须按 %u 个扇区（%u 字节）对齐：收到 LBA %llu..%llu",
                        AEFS_SECTORS_PER_BLOCK, AEFS_BLOCK_SIZE,
                        (unsigned long long)start_lba, (unsigned long long)end_lba);
    }

    {
        const char *media = aef_opt_get(opts, NO, "media-profile", NULL);
        AethelId type;
        AdlEntry pe;
        u8 raw[ADL_ENTRY_SIZE];
        u32 cnt = 0;

        if (!media_profile_from_opt(media, &media_profile, err, sizeof(err))) {
            img_close(im);
            return aef_fail("%s", err);
        }
        if (aef_opt_flag(opts, NO, "seed")) {
            u64 seed = aef_opt_u64(opts, NO, "seed", 0, &ok);
            if (!ok) { img_close(im); return aef_fail("--seed 需要十进制整数"); }
            aid_root_seed_from_u64(root_seed, seed);
            aid_derive(&pool_id, root_seed, "pool", free_index);
        } else {
            aid_random(&pool_id);
        }
        aid_from_type_name(&type, ADL_TYPE_POOL);
        adl_entry_make_pool(&pe, &pool_id, &type, start_lba, end_lba, label,
                            ADL_RESILIENCE_STANDALONE);
        adl_entry_serialize(&pe, raw);
        if (!adl_table_write_both(im, &g, hdr.table_entry_size, free_index, raw)) {
            img_close(im);
            return aef_fail("写入分区表项 %u 失败", free_index);
        }
        if (!pool_initialize(im, start_lba, end_lba, &pool_id, label,
                             media_profile, &root_hub, err, sizeof(err))) {
            img_close(im);
            return aef_fail("%s", err);
        }
        if (!adl_table_count(im, hdr.table_lba, hdr.table_entry_size, &cnt, e2, sizeof(e2))) {
            img_close(im);
            return aef_fail("%s", e2);
        }
        {
            AdlHeader nh = hdr;
            nh.partition_count = cnt;
            if (!adl_write_headers(im, &g, &nh)) {
                img_close(im);
                return aef_fail("更新 ADL 头的 partition/count 失败");
            }
        }
        if (g_aef.json) {
            char hex[AETHEL_ID_HEX_SIZE + 1];
            printf("{\n  \"命令\": \"mkpool\",\n  \"镜像\": ");
            aef_json_str(pos[0]);
            printf(",\n  \"表项下标\": %u,\n  \"池标签\": ", free_index);
            aef_json_str(label);
            printf(",\n  \"起始LBA\": %llu,\n  \"结束LBA\": %llu,\n",
                   (unsigned long long)start_lba, (unsigned long long)end_lba);
            aid_to_hex(&pool_id, hex);
            printf("  \"pool/aethel/id\": \"%s\",\n", hex);
            aid_to_hex(&root_hub, hex);
            printf("  \"pool/root-hub\": \"%s\"\n}\n", hex);
        } else {
            aef_note("已在分区表项 %u 建立 AEFS 池 \"%s\"：LBA %llu..%llu（%llu MB）",
                     free_index, label, (unsigned long long)start_lba,
                     (unsigned long long)end_lba,
                     (unsigned long long)((end_lba - start_lba + 1) *
                                          AEFS_SECTOR_SIZE / (1024 * 1024)));
        }
    }
    img_close(im);
    return AEF_EXIT_OK;
}

/* ------------------------------------------------------------------ *
 * mkvol
 * ------------------------------------------------------------------ */

static void mkvol_help(void)
{
    puts("aefstool mkvol -- 在指定 AEFS 存储池内创建一个卷容器");
    puts("");
    puts("用法：");
    puts("  aefstool mkvol <img> --pool <池名> --label <卷名> [--alias <别名>]");
    puts("                      [--parent <上级卷名>] [--seed N] [--json]");
    puts("");
    puts("说明：");
    puts("  * 卷的绝对物理身份是 256 位 AethelID；卷名是其所属存储池内的局部语义标签。");
    puts("  * 卷可以套卷：--parent 指定上级卷名即在卷内建卷（AEFS-LAYOUT.md P8）。");
    puts("  * 别名是软指针：>:别名 可直接游走到本卷。");
    puts("");
    puts("选项：");
    puts("  --pool <池名>     必填；池名是本镜像内 AEFS/POOL 分区的 name 字段");
    puts("  --label <卷名>    必填；禁止下划线，'/' 是普通字符");
    puts("  --alias <别名>    可选；同样禁止下划线");
    puts("  --parent <卷名>   可选；卷中卷场景下指定上级卷");
    puts("  --seed N          确定性 AethelID");
    puts("  --json            以 JSON 输出结果");
}

static int cmd_mkvol(int argc, char **argv)
{
    AefOpt opts[] = {
        { "pool", 1, NULL, 0 }, { "label", 1, NULL, 0 }, { "alias", 1, NULL, 0 },
        { "parent", 1, NULL, 0 }, { "seed", 1, NULL, 0 },
        { "json", 0, NULL, 0 }, { "help", 0, NULL, 0 },
    };
    const int NO = (int)(sizeof(opts) / sizeof(opts[0]));
    const char *pos[4];
    int npos = 0, present = 0;
    const char *pool_label, *label, *alias, *parent;
    char err[512];
    AefPool *p;
    AefVolumeRec v;

    if (!aef_opts_parse("mkvol", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { mkvol_help(); return AEF_EXIT_OK; }
    if (npos < 1) { mkvol_help(); return AEF_EXIT_USAGE; }

    pool_label = aef_opt_get(opts, NO, "pool", &present);
    if (!present || !pool_label) return aef_fail("mkvol 必须提供 --pool <池名>");
    label = aef_opt_get(opts, NO, "label", &present);
    if (!present || !label) return aef_fail("mkvol 必须提供 --label <卷名>");
    alias = aef_opt_get(opts, NO, "alias", NULL);
    parent = aef_opt_get(opts, NO, "parent", NULL);

    if (!aef_path_check_name(label, err, sizeof(err))) return aef_fail("卷名非法：%s", err);
    if (alias && !aef_path_check_name(alias, err, sizeof(err)))
        return aef_fail("别名非法：%s", err);
    if (parent && !aef_path_check_name(parent, err, sizeof(err)))
        return aef_fail("上级卷名非法：%s", err);
    if (strlen(label) > AEFS_VREC_LABEL_MAX)
        return aef_fail("卷名超过 %u 字节", AEFS_VREC_LABEL_MAX);
    if (alias && strlen(alias) > AEFS_VREC_ALIAS_MAX)
        return aef_fail("别名超过 %u 字节", AEFS_VREC_ALIAS_MAX);

    p = aef_pool_open(pos[0], pool_label, err, sizeof(err));
    if (!p) return aef_fail("%s", err);

    aef_vrec_zero(&v);
    snprintf(v.label, sizeof(v.label), "%s", label);
    v.label_bytes = (u32)strlen(label);
    if (alias) {
        snprintf(v.alias, sizeof(v.alias), "%s", alias);
        v.alias_bytes = (u32)strlen(alias);
    }
    if (parent) {
        AefVolumeRec *pv = aef_volume_by_label(p, parent);
        if (!pv) {
            aef_pool_close(p);
            return aef_fail("池 \"%s\" 内不存在上级卷 \"%s\"", pool_label, parent);
        }
        aid_copy(&v.parent_id, &pv->id);
    }
    if (aef_opt_flag(opts, NO, "seed")) {
        int ok = 0;
        u64 seed = aef_opt_u64(opts, NO, "seed", 0, &ok);
        u8 root_seed[32];
        if (!ok) { aef_pool_close(p); return aef_fail("--seed 需要十进制整数"); }
        aid_root_seed_from_u64(root_seed, seed);
        aid_derive(&v.id, root_seed, label, p->vol_count);
    }
    if (!aef_write_volume(p, &v, err, sizeof(err))) {
        aef_pool_close(p);
        return aef_fail("%s", err);
    }
    if (g_aef.json) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        printf("{\n  \"命令\": \"mkvol\",\n  \"镜像\": ");
        aef_json_str(pos[0]);
        printf(",\n  \"池\": "); aef_json_str(pool_label);
        printf(",\n  \"卷标签\": "); aef_json_str(label);
        aid_to_hex(&v.id, hex);
        printf(",\n  \"卷AethelID\": \"%s\"", hex);
        if (alias) { printf(",\n  \"别名\": "); aef_json_str(alias); }
        printf("\n}\n");
    } else {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&v.id, hex);
        aef_note("已在池 \"%s\" 建立卷 \"%s\"", pool_label, label);
        aef_note("  卷 AethelID  %s", hex);
        if (alias) aef_note("  别名         >:%s", alias);
        aef_note("  规范路径     >|-%s->:%s", pool_label, label);
    }
    aef_pool_close(p);
    return AEF_EXIT_OK;
}

const AefCommand AEF_CMD_FORMAT = { "format", "aefstool format <img> [--size-mb N]", "创建完整盘布局", cmd_format };
const AefCommand AEF_CMD_MKPOOL = { "mkpool", "aefstool mkpool <img> --label <池名>", "创建/追加存储池", cmd_mkpool };
const AefCommand AEF_CMD_MKVOL  = { "mkvol",  "aefstool mkvol <img> --pool <池名> --label <卷名>", "创建卷容器", cmd_mkvol };
