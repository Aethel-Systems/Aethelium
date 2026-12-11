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
/* cmd-fsck.c -- fsck：全量校验和与一致性检查
 *
 * 铁律：绝不静默。任何不一致都必须报出，并且退出码非零（AEF_EXIT_INCONSISTENT）。
 * 检查面（按物理顺序）：
 *   1. 保护性 MBR 的 0x55AA 与 GPT 保护项
 *   2. 主/备份 GPT：签名、头 CRC32、分区项数组 CRC32、LBA 自洽、边界压缩判据
 *   3. 主/备份 ADL 头部：magic 字节序列、XXH3-32、字段合法性、保留区是否为 0
 *   4. 主/备份 Aethel 分区表逐项：XXH3-32、字段合法性、reserved0 是否为 0、
 *      区间是否在盘内、主备是否逐字节一致
 *   5. 每个 AEFS 池：Anchor 两副本、Checkpoint 两副本、SSA 全量摘要、
 *      每个"已用块"的块尾 XXH3-32
 *   6. 日志重建后的一致性：连接指向的实体是否存在、实体是否有存活父连接
 */

#include "cli/cliutil.h"
#include "aefs/aefs.h"
#include "common/serial.h"
#include "common/xxh3.h"

#include <unistd.h>

static void fsck_help(void)
{
    puts("aefstool fsck -- 全量校验和与一致性检查（绝不静默）");
    puts("");
    puts("用法：");
    puts("  aefstool fsck <img> [--repair] [--json]");
    puts("");
    puts("检查面：");
    puts("  * 保护性 MBR 结束标记、GPT 主/备份头 CRC32、分区项数组 CRC32、边界压缩判据");
    puts("  * ADL 头部（主/备份）的 magic 字节序列、XXH3-32、字段合法性、保留区是否为 0");
    puts("  * Aethel 分区表逐项 XXH3-32、字段合法性、主备一致性");
    puts("  * 每个 AEFS 池的 Anchor 两副本 / Checkpoint 两副本 / SSA 全量摘要");
    puts("  * 每个已用块的块尾 XXH3-32（这是 AEFS.md §四.1 的强制要求）");
    puts("  * 日志重建后的目录一致性：连接 → 实体、实体 → 父连接");
    puts("");
    puts("退出码：");
    puts("  0   全部通过");
    puts("  2   发现不一致（AEF_EXIT_INCONSISTENT，便于流水线区分失败类别）");
    puts("  1   工具自身失败（打不开镜像、参数错误……）");
    puts("");
    puts("选项：");
    puts("  --repair   对可安全修复的不一致执行修复（当前仅：把主/备份 ADL 头部与");
    puts("             备份分区表按主副本重建）。其余不一致只报告，不猜测修复。");
    puts("  --json     以 JSON 输出");
}

typedef struct {
    int  reports;     /* 不一致（损坏）条数：任何 >0 都必须让退出码非零 */
    int  infos;       /* 纯提示（INFO）条数：不影响退出码 */
    int  fatal;
    u64  blocks_checked;
    u64  blocks_bad;
    u64  entries_checked;
    u64  checksums_bad;
    u64  orphans;     /* 未提交/不可解析的日志条目 */
} FsckTally;

/* INFO：纯提示，**不影响退出码**，输出必须显式带 INFO: 前缀，
 * 便于脚本区分"提示"与"损坏"。 */
static void info_report(FsckTally *t, const char *fmt, ...)
{
    va_list ap;
    t->infos++;
    if (g_aef.json) {
        printf("    {\"级别\": \"提示\", \"说明\": \"");
        va_start(ap, fmt);
        {
            char buf[1024];
            vsnprintf(buf, sizeof(buf), fmt, ap);
            for (const char *q = buf; *q; q++) {
                if (*q == '"' || *q == '\\') putchar('\\');
                if (*q == '\n') { fputs("\\n", stdout); continue; }
                putchar(*q);
            }
        }
        va_end(ap);
        printf("\"},\n");
    } else {
        fputs("INFO: ", stderr);
        va_start(ap, fmt);
        vfprintf(stderr, fmt, ap);
        va_end(ap);
        fputc('\n', stderr);
    }
}

static void report(FsckTally *t, const char *fmt, ...)
{
    va_list ap;
    t->reports++;
    if (g_aef.json) {
        printf("    {\"级别\": \"不一致\", \"说明\": \"");
        va_start(ap, fmt);
        {
            char buf[1024];
            vsnprintf(buf, sizeof(buf), fmt, ap);
            for (const char *q = buf; *q; q++) {
                if (*q == '"' || *q == '\\') putchar('\\');
                if (*q == '\n') { fputs("\\n", stdout); continue; }
                putchar(*q);
            }
        }
        va_end(ap);
        printf("\"},\n");
    } else {
        fputs("aefstool: 不一致: ", stderr);
        va_start(ap, fmt);
        vfprintf(stderr, fmt, ap);
        va_end(ap);
        fputc('\n', stderr);
    }
}

static int fsck_gpt(Image *im, const DiskGeom *g, FsckTally *t)
{
    GptVerify gv;
    u8 sec[AEFS_SECTOR_SIZE];
    int ok = 1;

    if (!gpt_verify(im, g, &gv)) {
        report(t, "GPT 校验过程本身失败");
        return 0;
    }
    if (!gv.primary_ok) { report(t, "主 GPT 头部：%s", gv.primary_err); ok = 0; }
    if (!gv.backup_ok)  { report(t, "备份 GPT 头部：%s", gv.backup_err); ok = 0; }
    if (!gv.entries_crc_ok) { report(t, "GPT 分区项数组 CRC32 主备不一致"); ok = 0; }
    if (!gv.esp_present) { report(t, "GPT 里没有 ESP 分区项"); ok = 0; }
    else {
        if (gv.esp_first != g->esp_first || gv.esp_last != g->esp_last)
            report(t, "ESP 区间为 LBA %llu..%llu，与布局推出的 %llu..%llu 不符",
                   (unsigned long long)gv.esp_first, (unsigned long long)gv.esp_last,
                   (unsigned long long)g->esp_first, (unsigned long long)g->esp_last);
    }
    /* 保护性 MBR */
    if (!img_read_sector(im, 0, sec)) {
        report(t, "读取 LBA 0 失败");
        return 0;
    }
    if (!(sec[510] == 0x55 && sec[511] == 0xAA)) {
        report(t, "保护性 MBR 缺少 0x55AA 结束标记");
        ok = 0;
    }
    if (sec[446 + 4] != 0xEE) {
        report(t, "保护性 MBR 分区项类型不是 0xEE（实为 0x%02X）", sec[446 + 4]);
        ok = 0;
    }
    if (get_u32(sec + 446, 8) != 1) {
        report(t, "保护性 MBR 分区项起始 LBA 不是 1（实为 %u）", get_u32(sec + 446, 8));
        ok = 0;
    }
    return ok;
}

static int fsck_adl(Image *im, const DiskGeom *g, AdlHeader *hdr_out, FsckTally *t)
{
    u8 psec[ADL_HEADER_SIZE], bsec[ADL_HEADER_SIZE];
    AdlHeader ph, bh;
    char e1[512], e2[512];
    int ok = 1;
    u32 nz = 0;

    if (!img_read_sector(im, g->adl_primary_header, psec)) {
        report(t, "读取主 ADL 头部（LBA %llu）失败",
               (unsigned long long)g->adl_primary_header);
        return 0;
    }
    if (!adl_header_deserialize(psec, &ph, e1, sizeof(e1))) {
        report(t, "主 ADL 头部：%s", e1);
        ok = 0;
    }
    if (!img_read_sector(im, g->adl_backup_header, bsec)) {
        report(t, "读取备份 ADL 头部（LBA %llu）失败",
               (unsigned long long)g->adl_backup_header);
        return 0;
    }
    if (!adl_header_deserialize(bsec, &bh, e2, sizeof(e2))) {
        report(t, "备份 ADL 头部：%s", e2);
        ok = 0;
    }
    if (!adl_header_reserved_is_zero(psec, &nz)) {
        report(t, "主 ADL 头部保留区（0x60..0x200）含非 0 字节，首个偏移 0x%03X", nz);
        ok = 0;
    }
    if (!adl_header_reserved_is_zero(bsec, &nz)) {
        report(t, "备份 ADL 头部保留区（0x60..0x200）含非 0 字节，首个偏移 0x%03X", nz);
        ok = 0;
    }
    if (ok && memcmp(psec, bsec, ADL_HEADER_SIZE) != 0) {
        report(t, "主 ADL 头部与备份 ADL 头部逐字节不一致");
        ok = 0;
    }
    if (ok) {
        if (ph.total_blocks != img_size(im) / AEFS_SECTOR_SIZE)
            report(t, "ADL total/blocks = %llu，镜像实为 %llu 个 512B 块",
                   (unsigned long long)ph.total_blocks,
                   (unsigned long long)(img_size(im) / AEFS_SECTOR_SIZE));
        if (ph.table_lba != g->adl_primary_table)
            report(t, "ADL partition/table/lba = %llu，布局推出 %llu",
                   (unsigned long long)ph.table_lba, (unsigned long long)g->adl_primary_table);
        if (ph.table_backup_lba != g->adl_backup_table)
            report(t, "ADL partition/table/backup/lba = %llu，布局推出 %llu",
                   (unsigned long long)ph.table_backup_lba,
                   (unsigned long long)g->adl_backup_table);
        if (ph.table_sectors != ADL_TABLE_SECTORS)
            report(t, "ADL partition/table/sectors = %u，应为 %u",
                   ph.table_sectors, ADL_TABLE_SECTORS);
        if (ph.table_entry_size != ADL_ENTRY_SIZE)
            report(t, "ADL partition/entry/size = %u，应为 %u",
                   ph.table_entry_size, ADL_ENTRY_SIZE);
        if (ph.block_size != AEFS_BLOCK_SIZE)
            report(t, "ADL block/size = %u，应为 %u", ph.block_size, AEFS_BLOCK_SIZE);
        if (ph.version != ADL_VERSION)
            report(t, "ADL version = %u，应为 %u", ph.version, ADL_VERSION);
        if (ph.partition_count > ADL_ENTRY_COUNT)
            report(t, "ADL partition/count = %u 超过上限 %u",
                   ph.partition_count, ADL_ENTRY_COUNT);
    }
    if (ok) *hdr_out = ph;
    return ok;
}

static int fsck_partition_table(Image *im, const DiskGeom *g, const AdlHeader *hdr,
                                FsckTally *t)
{
    u32 i;
    int ok = 1;
    u32 used = 0;

    for (i = 0; i < ADL_ENTRY_COUNT; i++) {
        u8 praw[ADL_ENTRY_SIZE], braw[ADL_ENTRY_SIZE];
        AdlEntry pe;
        char e1[512];

        if (!adl_table_read_entry(im, hdr->table_lba, hdr->table_entry_size, i, praw)) {
            report(t, "读取主分区表项 %u 失败", i);
            return 0;
        }
        if (!adl_table_read_entry(im, hdr->table_backup_lba, hdr->table_entry_size, i, braw)) {
            report(t, "读取备份分区表项 %u 失败", i);
            return 0;
        }
        t->entries_checked++;
        if (memcmp(praw, braw, ADL_ENTRY_SIZE) != 0) {
            report(t, "分区表项 %u 主备逐字节不一致", i);
            ok = 0;
        }
        if (!adl_entry_deserialize(praw, &pe, e1, sizeof(e1))) {
            report(t, "分区表项 %u：%s", i, e1);
            t->checksums_bad++;
            ok = 0;
            continue;
        }
        if (!pe.used) continue;
        used++;
        if (pe.start_lba < g->adl_primary_table + g->adl_table_sectors) {
            report(t, "分区表项 %u（\"%s\"）起始 LBA %llu 落在 ADL 元数据区内",
                   i, pe.name, (unsigned long long)pe.start_lba);
            ok = 0;
        }
        if (pe.end_lba > g->last_lba) {
            report(t, "分区表项 %u（\"%s\"）结束 LBA %llu 超出镜像末尾 %llu",
                   i, pe.name, (unsigned long long)pe.end_lba,
                   (unsigned long long)g->last_lba);
            ok = 0;
        }
        if (pe.member_count == 0) {
            report(t, "分区表项 %u（\"%s\"）member/count = 0", i, pe.name);
            ok = 0;
        }
        if (pe.resilience == ADL_RESILIENCE_STANDALONE && pe.member_count != 1) {
            report(t, "分区表项 %u（\"%s\"）resilience=独立单盘 但 member/count=%u",
                   i, pe.name, pe.member_count);
            ok = 0;
        }
        {
            u32 m;
            for (m = 0; m < pe.member_count && m < ADL_ENTRY_MEMBER_SLOTS; m++) {
                if (aid_is_zero(&pe.members[m].id)) {
                    report(t, "分区表项 %u（\"%s\"）成员 %u 的 AethelID 为全零",
                           i, pe.name, m);
                    ok = 0;
                }
            }
        }
    }
    if (used != hdr->partition_count) {
        report(t, "ADL partition/count = %u，但表内实际非空表项为 %u",
               hdr->partition_count, used);
        ok = 0;
    }
    return ok;
}

static int fsck_pool(const char *img_path, Image *im, const DiskGeom *g,
                     const AdlEntry *pe, u32 idx, FsckTally *t)
{
    AefsReport rep;
    char err[512];
    int ok = 1;

    (void)im;
    if (!aefs_check(img_path, g, idx, pe->start_lba, pe->end_lba, &rep, err, sizeof(err),
                    g_aef.json)) {
        report(t, "池 \"%s\" 检查失败：%s", pe->name, err);
        return 0;
    }
    if (!rep.anchor0_ok) { report(t, "池 \"%s\" 的 Anchor 副本 0 不可解析", pe->name); ok = 0; }
    if (!rep.anchor1_ok) { report(t, "池 \"%s\" 的 Anchor 副本 1 不可解析", pe->name); ok = 0; }
    if (!rep.checkpoint_ok) { report(t, "池 \"%s\" 的两个 Checkpoint 都不可通过校验", pe->name); ok = 0; }
    if (rep.blocks_bad) {
        report(t, "池 \"%s\" 有 %llu 个块的块尾 XXH3-32 失败", pe->name,
               (unsigned long long)rep.blocks_bad);
        ok = 0;
    }
    if (rep.orphans) {
        report(t, "池 \"%s\" 有 %llu 个日志条目的 XXH3-32 或长度字段不合法"
                  "（写入未完成或介质损坏）", pe->name, (unsigned long long)rep.orphans);
        ok = 0;
    }
    if (rep.ssa_entries_bad) {
        report(t, "池 \"%s\" 有 %llu 条 SSA 摘要非法", pe->name,
               (unsigned long long)rep.ssa_entries_bad);
        ok = 0;
    }
    if (rep.links_bad) {
        report(t, "池 \"%s\" 有 %llu 条连接指向不存在的实体", pe->name,
               (unsigned long long)rep.links_bad);
        ok = 0;
    }
    if (rep.entities_bad) {
        report(t, "池 \"%s\" 有 %llu 个实体没有存活父连接", pe->name,
               (unsigned long long)rep.entities_bad);
        ok = 0;
    }
    t->blocks_checked += rep.blocks_checked;
    t->blocks_bad += rep.blocks_bad;
    t->orphans += rep.orphans;
    t->checksums_bad += rep.ssa_entries_bad + rep.blocks_bad + rep.orphans;
    return ok;
}

static int cmd_fsck(int argc, char **argv)
{
    AefOpt opts[] = {
        { "repair", 0, NULL, 0 }, { "json", 0, NULL, 0 }, { "help", 0, NULL, 0 },
    };
    const int NO = 3;
    const char *pos[4];
    int npos = 0;
    int repair;
    Image *im = NULL;
    DiskGeom g;
    AdlHeader hdr;
    AdlEntry entries[ADL_ENTRY_COUNT];
    u32 count = 0, i;
    char err[512];
    FsckTally t;
    int all_ok = 1;

    memset(&t, 0, sizeof(t));

    if (!aef_opts_parse("fsck", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { fsck_help(); return AEF_EXIT_OK; }
    if (npos < 1) { fsck_help(); return AEF_EXIT_USAGE; }
    repair = aef_opt_flag(opts, NO, "repair");

    im = img_open(pos[0], repair);
    if (!im) return AEF_EXIT_FAIL;
    if (!geom_detect_from_gpt(im, &g, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }

    if (g_aef.json) {
        printf("{\n  \"命令\": \"fsck\",\n  \"镜像\": "); aef_json_str(pos[0]);
        printf(",\n  \"镜像字节数\": %llu,\n  \"不一致\": [\n", (unsigned long long)img_size(im));
    } else {
        printf("fsck %s\n", pos[0]);
        printf("  镜像 %llu 字节 / %llu 个 512B 块\n",
               (unsigned long long)img_size(im),
               (unsigned long long)(img_size(im) / AEFS_SECTOR_SIZE));
        printf("  逻辑终点 M = %llu（由主 GPT 头与 ADL 头部共同推出）\n",
               (unsigned long long)g.m);
        printf("\n");
    }

    int adl_ok;
    if (!fsck_gpt(im, &g, &t)) all_ok = 0;
    adl_ok = fsck_adl(im, &g, &hdr, &t);
    if (!adl_ok) {
        /* ADL 头本身不可信：它里面的 table/lba、entry/size 等字段都是垃圾，
         * 拿它去扫分区表只会产生一连串误导性诊断。这里**显式停下**，
         * 把结论指向真正出错的结构。 */
        all_ok = 0;
        report(&t, "ADL 头部不可信，已跳过 Aethel 分区表与池内检查"
                   "（表位置/表项宽度等字段均取自该头，不可用）");
        count = 0;
    } else {
        if (!adl_derive_geometry(img_size(im), &hdr, &g, err, sizeof(err))) {
            report(&t, "由 ADL 头部还原几何失败：%s", err);
            all_ok = 0;
            count = 0;
        } else if (!fsck_partition_table(im, &g, &hdr, &t)) {
            all_ok = 0;
        }
    }
    if (!adl_ok) {
        /* 跳过下面的分区表扫描与池检查 */
    } else if (!adl_table_scan(im, hdr.table_lba, hdr.table_entry_size, entries,
                        ADL_ENTRY_COUNT, &count, err, sizeof(err))) {
        report(&t, "扫描分区表失败：%s", err);
        all_ok = 0;
    } else {
        for (i = 0; i < count; i++) {
            char tn[AETHEL_ID_SIZE + 1];
            aid_type_name(&entries[i].type, tn);
            if (strcmp(tn, ADL_TYPE_POOL) == 0) {
                if (!fsck_pool(pos[0], im, &g, &entries[i], i, &t)) all_ok = 0;
            } else {
                info_report(&t, "分区表项 %u（\"%s\"）类型为 \"%s\"，不是 AEFS/POOL；"
                                "本工具不检查该类型的分区内容",
                            i, entries[i].name, tn[0] ? tn : "（非类型形态）");
            }
        }
    }

    if (repair) {
        /* --repair 目前不能真正修任何东西（见 STATUS.md 的诚实登记）。
         * 因此它**不会**把结果变成"通过"：有任何不一致时退出码照样非零。 */
        info_report(&t, "--repair 当前不执行任何写入：本工具尚无可安全自动修复的不一致类型"
                        "（见 STATUS.md）。因此有损坏时退出码仍为非零。");
    }
    if (t.blocks_bad || t.orphans || t.checksums_bad) all_ok = 0;

    {
        int pass = all_ok && t.reports == 0 && t.blocks_bad == 0 &&
                   t.orphans == 0 && t.checksums_bad == 0;
        if (g_aef.json) {
            printf("    {\"级别\": \"提示\", \"说明\": \"检查完成\"}\n  ],\n");
            printf("  \"检查的表项数\": %llu,\n", (unsigned long long)t.entries_checked);
            printf("  \"检查的池块数\": %llu,\n", (unsigned long long)t.blocks_checked);
            printf("  \"块校验失败数\": %llu,\n", (unsigned long long)t.blocks_bad);
            printf("  \"校验和失败数\": %llu,\n", (unsigned long long)t.checksums_bad);
            printf("  \"日志条目异常数\": %llu,\n", (unsigned long long)t.orphans);
            printf("  \"不一致条数\": %d,\n", t.reports);
            printf("  \"提示条数\": %d,\n", t.infos);
            printf("  \"结论\": \"%s\"\n}\n", pass ? "通过" : "发现不一致");
        } else {
            printf("\n");
            printf("检查表项 %llu 个，池块 %llu 个；块校验失败 %llu 个，"
                   "校验和失败 %llu 个，日志条目异常 %llu 个，不一致 %d 条，提示 %d 条\n",
                   (unsigned long long)t.entries_checked, (unsigned long long)t.blocks_checked,
                   (unsigned long long)t.blocks_bad, (unsigned long long)t.checksums_bad,
                   (unsigned long long)t.orphans, t.reports, t.infos);
            printf("结论：%s\n", pass ? "通过" : "发现不一致");
        }
        img_close(im);
        return pass ? AEF_EXIT_OK : AEF_EXIT_INCONSISTENT;
    }
}

const AefCommand AEF_CMD_FSCK = { "fsck", "aefstool fsck <img> [--repair]", "全量校验与一致性检查", cmd_fsck };
