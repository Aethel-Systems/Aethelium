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
/* cmd-show.c -- ls / cat / info / dump：只读命令 */

#include "cli/cliutil.h"
#include "aefs/aefs.h"
#include "aefs/path.h"
#include "common/serial.h"
#include "common/xxh3.h"

#include <unistd.h>

/* ------------------------------------------------------------------ *
 * ls
 * ------------------------------------------------------------------ */

static void ls_help(void)
{
    puts("aefstool ls -- 列出存储池 / 卷 / 卷内实体");
    puts("");
    puts("用法：");
    puts("  aefstool ls <img> [<路径>] [--long] [--json] [--blocks]");
    puts("");
    puts("路径语法（AEFS-LAYOUT.md P7 规范形态；'-' 是唯一推进手段）：");
    puts("  >|                             起源锚点（内存合成，非磁盘）");
    puts("  >|-main/pool                   存储池（'/' 是普通字符，池名可含 /）");
    puts("  >|-main/pool->:SYS             进入卷 SYS");
    puts("  >:SYS-CORE-config-system.regf  卷内推进（简写形态）");
    puts("  >:SYS-CORE                     卷中卷简写形态");
    puts("  （'>:SYS->:CORE-...' 是已废止的冗余写法，本工具显式报错）");
    puts("");
    puts("无路径时列出镜像上全部存储池与卷。");
    puts("");
    puts("选项：");
    puts("  --long    显示 AethelID、大小、内容块区间、日志序号");
    puts("  --blocks  只显示实体内容的池内块号与镜像 LBA 区间");
    puts("  --json    以 JSON 输出（机器可读）");
}

static const char *kind_name(u8 k)
{
    switch (k) {
    case AEFS_KIND_HUB:    return "枢纽";
    case AEFS_KIND_ENTITY: return "数字实体";
    case AEFS_KIND_VOLUME: return "卷容器";
    default:               return "未知";
    }
}

static int ls_pool_volumes(const char *img, const char *want_pool, int longfmt, int blocks)
{
    /* 列出镜像上全部 AEFS/POOL 分区及其中的卷 */
    Image *im = NULL;
    DiskGeom g;
    AdlHeader hdr;
    AdlEntry entries[ADL_ENTRY_COUNT];
    u32 count = 0, i;
    char err[512];
    int first = 1;

    if (!aef_load_geometry(img, &im, &g, &hdr, err, sizeof(err))) return aef_fail("%s", err);
    if (!adl_table_scan(im, hdr.table_lba, hdr.table_entry_size, entries,
                        ADL_ENTRY_COUNT, &count, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    if (g_aef.json) printf("{\n  \"命令\": \"ls\",\n  \"池\": [\n");
    for (i = 0; i < count; i++) {
        char tn[AETHEL_ID_SIZE + 1];
        AefPool *p;
        AefVolumeRec *vols = NULL;
        size_t nv = 0, v;
        aid_type_name(&entries[i].type, tn);
        if (strcmp(tn, ADL_TYPE_POOL) != 0) continue;
        if (want_pool && strcmp(entries[i].name, want_pool) != 0) continue;
        p = aef_pool_open(img, entries[i].name, err, sizeof(err));
        if (!p) {
            img_close(im);
            return aef_fail("%s", err);
        }
        nv = aef_volumes(p, &vols);
        if (g_aef.json) {
            if (!first) printf(",\n");
            first = 0;
            printf("    {\"池标签\": ");
            aef_json_str(entries[i].name);
            printf(", \"池AethelID\": ");
            { char hex[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&p->pool_id, hex); aef_json_str(hex); }
            printf(", \"起始LBA\": %llu, \"结束LBA\": %llu, \"块数\": %llu, \"段数\": %llu, \"日志段数\": %llu,\n",
                   (unsigned long long)entries[i].start_lba,
                   (unsigned long long)entries[i].end_lba,
                   (unsigned long long)p->pool_blocks,
                   (unsigned long long)p->segment_count,
                   (unsigned long long)p->log_segments);
            printf("     \"卷\": [");
            for (v = 0; v < nv; v++) {
                char hex[AETHEL_ID_HEX_SIZE + 1];
                aid_to_hex(&vols[v].id, hex);
                if (v) printf(", ");
                printf("{\"标签\": ");
                aef_json_str(vols[v].label);
                printf(", \"AethelID\": \"%s\"", hex);
                if (vols[v].alias_bytes) { printf(", \"别名\": "); aef_json_str(vols[v].alias); }
                printf("}");
            }
            printf("]}");
        } else {
            printf("池 %s  （AethelID ", entries[i].name);
            { char hex[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&p->pool_id, hex); printf("%s", hex); }
            printf("）\n");
            printf("  LBA %llu..%llu  %llu 块  %llu 段（日志段 %llu）\n",
                   (unsigned long long)entries[i].start_lba,
                   (unsigned long long)entries[i].end_lba,
                   (unsigned long long)p->pool_blocks,
                   (unsigned long long)p->segment_count,
                   (unsigned long long)p->log_segments);
            if (nv == 0) printf("  （无卷）\n");
            for (v = 0; v < nv; v++) {
                char hex[AETHEL_ID_HEX_SIZE + 1];
                aid_to_hex(&vols[v].id, hex);
                printf("  卷 >:%-20s AethelID %s", vols[v].label, hex);
                if (vols[v].alias_bytes) printf("  别名 >:%s", vols[v].alias);
                if (longfmt && !aid_is_zero(&vols[v].parent_id)) {
                    char ph[AETHEL_ID_HEX_SIZE + 1];
                    aid_to_hex(&vols[v].parent_id, ph);
                    printf("  上级卷 %s", ph);
                }
                printf("\n");
                (void)blocks;
            }
            printf("\n");
        }
        free(vols);
        aef_pool_close(p);
    }
    if (g_aef.json) printf("\n  ]\n}\n");
    img_close(im);
    return AEF_EXIT_OK;
}

static int cmd_ls(int argc, char **argv)
{
    AefOpt opts[] = {
        { "long", 0, NULL, 0 }, { "json", 0, NULL, 0 },
        { "blocks", 0, NULL, 0 }, { "help", 0, NULL, 0 },
    };
    const int NO = (int)(sizeof(opts) / sizeof(opts[0]));
    const char *pos[4];
    int npos = 0;
    int longfmt, blocks;
    AefResolved r;
    char err[512];

    if (!aef_opts_parse("ls", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { ls_help(); return AEF_EXIT_OK; }
    if (npos < 1) { ls_help(); return AEF_EXIT_USAGE; }

    longfmt = aef_opt_flag(opts, NO, "long");
    blocks = aef_opt_flag(opts, NO, "blocks");

    /* 无路径：列池与卷 */
    if (npos < 2) return ls_pool_volumes(pos[0], NULL, longfmt, blocks);

    {
        AefPath ap;
        if (!aef_path_parse(pos[1], &ap, err, sizeof(err))) return aef_fail("%s", err);
        /* 只到池：列该池的卷 */
        if (ap.has_pool && !ap.has_vol && ap.part_count == 0)
            return ls_pool_volumes(pos[0], ap.pool, longfmt, blocks);
    }

    if (!aef_resolve(pos[0], pos[1], &r, err, sizeof(err))) return aef_fail("%s", err);

    if (!r.has_ent ||
        (r.has_ent && (r.ent.kind == AEFS_KIND_HUB || r.ent.kind == AEFS_KIND_VOLUME))) {
        /* 路径落在枢纽/卷上：列出其子实体 */
        if (r.has_ent) {
            aid_copy(&r.hub, &r.ent.id);
            snprintf(r.hub_label, sizeof(r.hub_label), "%s", r.ent.name);
        }
        AefLinkRec *kids = NULL;
        size_t n = aef_children_of(r.pool, &r.hub, &kids), i;
        if (g_aef.json) {
            printf("{\n  \"命令\": \"ls\",\n  \"路径\": ");
            aef_json_str(pos[1]);
            printf(",\n  \"枢纽\": ");
            aef_json_str(r.hub_label);
            printf(",\n  \"实体\": [");
        } else {
            printf("%s/  （枢纽 %s）\n", r.hub_label, r.hub_label);
            if (n == 0) printf("  （空）\n");
        }
        for (i = 0; i < n; i++) {
            AefEntity *e = aef_entity_by_id(r.pool, &kids[i].child);
            char hex[AETHEL_ID_HEX_SIZE + 1];
            if (!e) continue;
            aid_to_hex(&e->id, hex);
            if (g_aef.json) {
                if (i) printf(", ");
                printf("{\"名字\": "); aef_json_str(e->name);
                printf(", \"种类\": "); aef_json_str(kind_name(e->kind));
                printf(", \"AethelID\": \"%s\", \"字节数\": %llu", hex,
                       (unsigned long long)e->size_bytes);
                if (e->content_blocks) {
                    printf(", \"内容首块\": %llu, \"内容块数\": %llu",
                           (unsigned long long)e->first_block,
                           (unsigned long long)e->content_blocks);
                }
                printf("}");
            } else {
                char suffix = (e->kind == AEFS_KIND_HUB) ? '/' : ' ';
                if (longfmt) {
                    if (e->content_blocks) {
                        u64 lba0 = aef_pool_block_lba(r.pool, e->first_block);
                        u64 lba1 = aef_pool_block_lba(r.pool, e->first_block + e->content_blocks) - 1;
                        printf("  %-32s%c %12llu  %-8s %s  LBA %llu..%llu  首块 %llu\n",
                               e->name, suffix, (unsigned long long)e->size_bytes,
                               kind_name(e->kind), hex,
                               (unsigned long long)lba0, (unsigned long long)lba1,
                               (unsigned long long)e->first_block);
                    } else {
                        printf("  %-32s%c %12llu  %-8s %s\n",
                               e->name, suffix, (unsigned long long)e->size_bytes,
                               kind_name(e->kind), hex);
                    }
                } else if (blocks) {
                    if (e->content_blocks) {
                        u64 lba0 = aef_pool_block_lba(r.pool, e->first_block);
                        u64 lba1 = aef_pool_block_lba(r.pool, e->first_block + e->content_blocks) - 1;
                        printf("  %-32s%c 池内块 %llu..%llu  镜像 LBA %llu..%llu\n",
                               e->name, suffix,
                               (unsigned long long)e->first_block,
                               (unsigned long long)(e->first_block + e->content_blocks - 1),
                               (unsigned long long)lba0, (unsigned long long)lba1);
                    } else {
                        printf("  %-32s%c 内联（在日志条目内）%llu 字节\n",
                               e->name, suffix, (unsigned long long)e->size_bytes);
                    }
                } else {
                    printf("  %-32s%c %12llu\n", e->name, suffix,
                           (unsigned long long)e->size_bytes);
                }
            }
        }
        if (g_aef.json) printf("]\n}\n");
        free(kids);
    } else {
        /* 路径落在一个实体上 */
        AefEntity *e = &r.ent;
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&e->id, hex);
        if (g_aef.json) {
            printf("{\n  \"命令\": \"ls\",\n  \"路径\": "); aef_json_str(pos[1]);
            printf(",\n  \"名字\": "); aef_json_str(e->name);
            printf(",\n  \"种类\": "); aef_json_str(kind_name(e->kind));
            printf(",\n  \"AethelID\": \"%s\",\n  \"字节数\": %llu,\n",
                   hex, (unsigned long long)e->size_bytes);
            printf("  \"内容首块\": %llu,\n  \"内容块数\": %llu,\n",
                   (unsigned long long)e->first_block, (unsigned long long)e->content_blocks);
            printf("  \"墓碑\": %s\n}\n",
                   (e->flags & AEFS_ENT_FLAG_TOMBSTONE) ? "true" : "false");
        } else {
            printf("%s    %s\n", e->name, kind_name(e->kind));
            printf("  AethelID      %s\n", hex);
            printf("  字节数        %llu\n", (unsigned long long)e->size_bytes);
            printf("  内容首块      %llu（池内块号）\n", (unsigned long long)e->first_block);
            printf("  内容块数      %llu\n", (unsigned long long)e->content_blocks);
            if (e->content_blocks) {
                u64 lba0 = aef_pool_block_lba(r.pool, e->first_block);
                u64 lba1 = aef_pool_block_lba(r.pool, e->first_block + e->content_blocks) - 1;
                printf("  镜像 LBA      %llu..%llu\n",
                       (unsigned long long)lba0, (unsigned long long)lba1);
            } else if (e->flags & AEFS_ENT_FLAG_INLINE) {
                printf("  存放方式      内联于日志条目（首块 %llu）\n",
                       (unsigned long long)e->first_block);
            }
        }
    }
    aef_pool_close(r.pool);
    return AEF_EXIT_OK;
}

/* ------------------------------------------------------------------ *
 * cat
 * ------------------------------------------------------------------ */

static void cat_help(void)
{
    puts("aefstool cat -- 把 AEFS 里一个数字实体的内容写到标准输出");
    puts("");
    puts("用法：");
    puts("  aefstool cat <img> <AEFS路径>");
    puts("");
    puts("说明：读取时逐块校验块尾 XXH3-32；任何一块校验失败都立即报错并非零退出。");
    puts("路径语法见 \"aefstool ls --help\"。");
}

static int cmd_cat(int argc, char **argv)
{
    AefOpt opts[] = { { "help", 0, NULL, 0 } };
    const char *pos[4];
    int npos = 0;
    AefResolved r;
    char err[512];
    u8 *buf = NULL;
    u64 len = 0;

    if (!aef_opts_parse("cat", argc - 2, argv + 2, opts, 1, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, 1, "help")) { cat_help(); return AEF_EXIT_OK; }
    if (npos < 2) { cat_help(); return AEF_EXIT_USAGE; }

    if (!aef_resolve(pos[0], pos[1], &r, err, sizeof(err))) return aef_fail("%s", err);
    if (!r.has_ent) {
        aef_pool_close(r.pool);
        return aef_fail("路径 \"%s\" 指向枢纽而不是数字实体，无法取出内容", pos[1]);
    }
    if (!aef_read_entity(r.pool, &r.ent, &buf, &len, err, sizeof(err))) {
        aef_pool_close(r.pool);
        return aef_fail("%s", err);
    }
    if (len && fwrite(buf, 1, (size_t)len, stdout) != (size_t)len) {
        free(buf);
        aef_pool_close(r.pool);
        return aef_fail("写标准输出失败");
    }
    if (fflush(stdout) != 0) {
        free(buf);
        aef_pool_close(r.pool);
        return aef_fail("刷新标准输出失败");
    }
    free(buf);
    aef_pool_close(r.pool);
    return AEF_EXIT_OK;
}

/* ------------------------------------------------------------------ *
 * info
 * ------------------------------------------------------------------ */

static void info_help(void)
{
    puts("aefstool info -- 打印完整物理拓扑（GPT / ADL / 池 / 卷 / Anchor / Checkpoint 位置与校验结果）");
    puts("              --minimal 时不读镜像，只给出由布局推导的最小镜像尺寸");
    puts("");
    puts("用法：");
    puts("  aefstool info <img> [--json]");
    puts("");
    puts("输出内容：");
    puts("  * GPT 判定的逻辑终点 M（边界压缩是否生效）、ESP 区间、主/备份 GPT 的 CRC32 结论");
    puts("  * ADL Header 全字段（含 header/checksum 结论、保留区是否为 0）");
    puts("  * 全部有效分区表项（含 entry/checksum 结论）");
    puts("  * 每个 AEFS 池的 Anchor / Checkpoint 位置与 XXH3-32 结论");
    puts("  * 每个卷的 AethelID / 标签 / 上级卷");
    puts("  * 实体总数、内容块总数");
    puts("");
    puts("选项：");
    puts("  --json     以 JSON 输出（机器可读；schema 见 LAYOUT.md §7）");
    puts("  --minimal  只打印由布局推导出的最小可用镜像尺寸与推导过程（不读镜像）");
    puts("  --esp-mb N 配合 --minimal：按 ESP = N MiB 推导最小镜像（默认 64，下限 34）");
}

static void print_aid_field(const char *indent, const char *name, const AethelId *id, int comma)
{
    char hex[AETHEL_ID_HEX_SIZE + 1];
    char typ[AETHEL_ID_SIZE + 1];
    aid_to_hex(id, hex);
    aid_type_name(id, typ);
    if (g_aef.json) {
        printf("%s\"%s\": \"%s\"%s\n", indent, name, hex, comma ? "," : "");
        if (typ[0]) printf("%s\"%s/type\": \"%s\"%s\n", indent, name, typ, comma ? "," : "");
    } else {
        printf("%s%-22s %s%s\n", indent, name, hex, typ[0] ? "（类型形态）" : "");
    }
}

static int cmd_info(int argc, char **argv)
{
    AefOpt opts[] = { { "json", 0, NULL, 0 }, { "minimal", 0, NULL, 0 },
                      { "esp-mb", 1, NULL, 0 }, { "help", 0, NULL, 0 } };
    const int NO = 4;
    int ok = 0;
    const char *pos[4];
    int npos = 0;
    Image *im = NULL;
    DiskGeom g;
    AdlHeader hdr;
    char err[512];
    GptVerify gv;
    u8 sec[ADL_HEADER_SIZE];
    u32 nonzero = 0;
    AdlEntry entries[ADL_ENTRY_COUNT];
    u32 count = 0, i;

    if (!aef_opts_parse("info", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { info_help(); return AEF_EXIT_OK; }

    /* --minimal：只打印由布局推导出的最小可用镜像尺寸与推导过程，不读镜像 */
    if (aef_opt_flag(opts, NO, "minimal")) {
        char der[1024];
        u64 esp_mb = aef_opt_u64(opts, NO, "esp-mb", ADL_DEFAULT_ESP_MB, &ok);
        u64 mb;
        if (!ok) return aef_fail("--esp-mb 需要十进制整数");
        if (esp_mb < ADL_MIN_ESP_MB)
            return aef_fail("--esp-mb 至少为 %llu MB", (unsigned long long)ADL_MIN_ESP_MB);
        mb = geom_min_image_bytes_for_esp(esp_mb * 1024ull * 1024ull / AEFS_SECTOR_SIZE,
                                         der, sizeof(der));
        if (!mb) return aef_fail("无法推导最小镜像尺寸");
        if (g_aef.json) {
            printf("{\n  \"命令\": \"info\",\n  \"模式\": \"minimal\",\n");
            printf("  \"最小镜像字节数\": %llu,\n", (unsigned long long)mb);
            printf("  \"最小镜像MiB\": %llu,\n",
                   (unsigned long long)((mb + 1024 * 1024 - 1) / (1024 * 1024)));
            printf("  \"ESP MiB\": %llu,\n", (unsigned long long)esp_mb);
            printf("  \"ESP下限MiB\": %llu,\n", (unsigned long long)ADL_MIN_ESP_MB);
            printf("  \"推导\": "); aef_json_str(der); printf("\n}\n");
        } else {
            printf("最小可用镜像尺寸（由 AEFS-LAYOUT.md 配置 A 推导，非硬编码）：\n");
            printf("  %llu 字节（用 --size-mb 时向上取整到 %llu MiB，因为 --size-mb 只接受整 MiB）\n",
                   (unsigned long long)mb,
                   (unsigned long long)((mb + 1024 * 1024 - 1) / (1024 * 1024)));
            printf("  本结果按 ESP = %llu MiB 推导；加 --esp-mb N 可算其他 ESP 下的最小值。\n",
                   (unsigned long long)esp_mb);
            printf("  ESP 下限 %llu MiB 来自 FAT32 本身（要求簇数 >= 65525），不是我们的选择。\n",
                   (unsigned long long)ADL_MIN_ESP_MB);
            printf("  推导：%s\n", der);
        }
        return AEF_EXIT_OK;
    }
    if (npos < 1) { info_help(); return AEF_EXIT_USAGE; }

    if (!aef_load_geometry(pos[0], &im, &g, &hdr, err, sizeof(err)))
        return aef_fail("%s", err);
    if (!adl_derive_geometry(img_size(im), &hdr, &g, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }
    if (!gpt_verify(im, &g, &gv)) {
        img_close(im);
        return aef_fail("GPT 校验过程本身失败");
    }
    img_read_sector(im, g.adl_primary_header, sec);
    {
        int rz = adl_header_reserved_is_zero(sec, &nonzero);
        (void)rz;
    }
    if (!adl_table_scan(im, hdr.table_lba, hdr.table_entry_size, entries,
                        ADL_ENTRY_COUNT, &count, err, sizeof(err))) {
        img_close(im);
        return aef_fail("%s", err);
    }

    if (g_aef.json) {
        printf("{\n  \"命令\": \"info\",\n  \"镜像\": "); aef_json_str(pos[0]);
        printf(",\n  \"镜像字节数\": %llu,\n", (unsigned long long)img_size(im));
        printf("  \"扇区字节数\": %u,\n  \"块字节数\": %u,\n  \"段字节数\": %u,\n",
               AEFS_SECTOR_SIZE, AEFS_BLOCK_SIZE, AEFS_SEGMENT_SIZE);
        /* GPT */
        printf("  \"GPT\": {\n");
        printf("    \"逻辑终点M\": %llu,\n", (unsigned long long)g.m);
        printf("    \"主头结论\": \"%s\",\n", gv.primary_ok ? "通过" : "失败");
        printf("    \"备份头结论\": \"%s\",\n", gv.backup_ok ? "通过" : "失败");
        printf("    \"分区项数组CRC32一致\": %s,\n", gv.entries_crc_ok ? "true" : "false");
        printf("    \"ESP存在\": %s,\n", gv.esp_present ? "true" : "false");
        printf("    \"ESP区间\": [%llu, %llu],\n",
               (unsigned long long)gv.esp_first, (unsigned long long)gv.esp_last);
        printf("    \"last_usable_lba\": %llu,\n", (unsigned long long)gv.declared_last_usable);
        if (gv.primary_err[0]) { printf("    \"主头诊断\": "); aef_json_str(gv.primary_err); printf(",\n"); }
        if (gv.backup_err[0]) { printf("    \"备份头诊断\": "); aef_json_str(gv.backup_err); printf(",\n"); }
        printf("    \"pool-first-lba\": %llu,\n", (unsigned long long)g.pool_first_lba);
        printf("    \"pool-last-lba\": %llu,\n", (unsigned long long)g.pool_last_lba);
        printf("    \"adl-primary-header-lba\": %llu,\n",
               (unsigned long long)g.adl_primary_header);
        printf("    \"adl-backup-header-lba\": %llu,\n",
               (unsigned long long)g.adl_backup_header);
        printf("    \"adl-primary-table-lba\": %llu,\n",
               (unsigned long long)g.adl_primary_table);
        printf("    \"adl-table-sectors\": %llu,\n", (unsigned long long)g.adl_table_sectors);
        printf("    \"边界压缩判定\": ");
        aef_json_str((gv.declared_last_usable == g.m - ADL_BACKUP_GPT_TABLE_FROM_M)
                     ? "last_usable_lba 条件成立" : "仅备份头 MyLBA 条件成立");
        printf("\n  },\n");
        /* ADL */
        printf("  \"ADL\": {\n");
        printf("    \"主头LBA\": %llu,\n", (unsigned long long)g.adl_primary_header);
        printf("    \"备份头LBA\": %llu,\n", (unsigned long long)g.adl_backup_header);
        printf("    \"version\": %u,\n", hdr.version);
        printf("    \"block/size\": %u,\n", hdr.block_size);
        printf("    \"total/blocks\": %llu,\n", (unsigned long long)hdr.total_blocks);
        printf("    \"partition/table/lba\": %llu,\n", (unsigned long long)hdr.table_lba);
        printf("    \"partition/table/backup/lba\": %llu,\n", (unsigned long long)hdr.table_backup_lba);
        printf("    \"media/profile\": %u,\n", hdr.media_profile);
        printf("    \"partition/count\": %u,\n", hdr.partition_count);
        printf("    \"partition/entry/size\": %u,\n", hdr.table_entry_size);
        printf("    \"partition/table/sectors\": %u,\n", hdr.table_sectors);
        printf("    \"header/checksum结论\": \"通过（已由读取路径校验）\",\n");
        printf("    \"保留区是否全0\": %s", nonzero ? "false" : "true");
        if (nonzero) printf(",\n    \"保留区首个非0偏移\": %u", nonzero);
        printf("\n  },\n");
        /* 分区表 */
        printf("  \"分区表\": [");
        for (i = 0; i < count; i++) {
            char hex[AETHEL_ID_HEX_SIZE + 1];
            char tn[AETHEL_ID_SIZE + 1];
            aid_to_hex(&entries[i].id, hex);
            aid_type_name(&entries[i].type, tn);
            if (i) printf(",");
            printf("\n    {\"表项下标\": %u, \"类型\": ", i);
            aef_json_str(tn[0] ? tn : "（非类型形态）");
            printf(", \"AethelID\": \"%s\", \"名字\": ", hex);
            aef_json_str(entries[i].name);
            printf(",\n     \"start/lba\": %llu, \"end/lba\": %llu, \"flags\": %llu,"
                   " \"resilience/policy\": %u, \"member/count\": %u}",
                   (unsigned long long)entries[i].start_lba,
                   (unsigned long long)entries[i].end_lba,
                   (unsigned long long)entries[i].flags,
                   entries[i].resilience, entries[i].member_count);
        }
        printf("\n  ],\n");
        /* 池 */
        printf("  \"池\": [");
        {
            int first = 1;
            for (i = 0; i < count; i++) {
                char tn[AETHEL_ID_SIZE + 1];
                AefPool *p;
                AefLocations loc;
                u8 blk[AEFS_BLOCK_SIZE];
                int a0 = 0, a1 = 0, ck = 0;
                AefVolumeRec *vols = NULL;
                size_t nv, v;
                char e2[512];
                aid_type_name(&entries[i].type, tn);
                if (strcmp(tn, ADL_TYPE_POOL) != 0) continue;
                p = aef_pool_open(pos[0], entries[i].name, e2, sizeof(e2));
                if (!p) { printf("%s\n    {\"池标签\": ", first ? "" : ","); aef_json_str(entries[i].name);
                          printf(", \"错误\": "); aef_json_str(e2); printf("}"); first = 0; continue; }
                aef_pool_locations(p, &loc);
                {
                    /* 逐副本独立校验结论 */
                    AefPool dummy = *p;
                    u64 s0 = 0, s1 = 0;
                    if (img_read_block(im, aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_0), blk))
                        a0 = aef_anchor_verify(blk, &dummy, &s0, e2, sizeof(e2));
                    if (img_read_block(im, aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_1), blk))
                        a1 = aef_anchor_verify(blk, &dummy, &s1, e2, sizeof(e2));
                }
                ck = aef_checkpoint_verify_at(p, &loc.checkpoint_block, &loc.checkpoint_seq);
                nv = aef_volumes(p, &vols);
                if (!first) printf(",");
                first = 0;
                printf("\n    {\"池标签\": "); aef_json_str(entries[i].name);
                printf(", \"池AethelID\": ");
                { char hex[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&p->pool_id, hex); aef_json_str(hex); }
                printf(",\n     \"分区项下标\": %u, \"起始LBA\": %llu, \"结束LBA\": %llu,"
                       " \"池块数\": %llu, \"段数\": %llu, \"日志段数\": %llu,\n",
                       i, (unsigned long long)entries[i].start_lba,
                       (unsigned long long)entries[i].end_lba,
                       (unsigned long long)p->pool_blocks,
                       (unsigned long long)p->segment_count,
                       (unsigned long long)p->log_segments);
                printf("     \"Anchor主\": {\"镜像块\": %llu, \"LBA\": %llu, \"校验\": \"%s\", \"序号\": %u},\n",
                       (unsigned long long)aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_0),
                       (unsigned long long)aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_0),
                       a0 ? "通过" : "失败", loc.anchor_seq_0);
                printf("     \"Anchor备\": {\"镜像块\": %llu, \"LBA\": %llu, \"校验\": \"%s\", \"序号\": %u},\n",
                       (unsigned long long)aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_1),
                       (unsigned long long)aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_1),
                       a1 ? "通过" : "失败", loc.anchor_seq_1);
                printf("     \"Checkpoint块\": %llu, \"Checkpoint镜像块\": %llu,"
                       " \"CheckpointLBA\": %llu, \"Checkpoint校验\": \"%s\", \"Checkpoint序号\": %llu,\n",
                       (unsigned long long)loc.checkpoint_block,
                       (unsigned long long)aef_pool_block_abs(p, loc.checkpoint_block),
                       (unsigned long long)aef_pool_block_lba(p, loc.checkpoint_block),
                       ck ? "通过" : "失败", (unsigned long long)loc.checkpoint_seq);
                printf("     \"活跃段序号\": %llu, \"追加游标\": %llu, \"日志序号\": %llu,\n",
                       (unsigned long long)loc.active_segment_index,
                       (unsigned long long)loc.append_cursor,
                       (unsigned long long)loc.log_sequence);
                printf("     \"实体数\": %llu, \"卷\": [",
                       (unsigned long long)p->live_entities);
                for (v = 0; v < nv; v++) {
                    char hex[AETHEL_ID_HEX_SIZE + 1];
                    aid_to_hex(&vols[v].id, hex);
                    if (v) printf(", ");
                    printf("{\"标签\": "); aef_json_str(vols[v].label);
                    printf(", \"AethelID\": \"%s\"", hex);
                    printf(", \"上级卷\": ");
                    if (aid_is_zero(&vols[v].parent_id)) printf("null");
                    else { char ph[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&vols[v].parent_id, ph);
                           printf("\"%s\"", ph); }
                    printf("}");
                }
                printf("]}");
                free(vols);
                aef_pool_close(p);
            }
            (void)first;
        }
        printf("\n  ]\n}\n");
    } else {
        printf("镜像                %s（%llu 字节，%llu 个 512B 块）\n", pos[0],
               (unsigned long long)img_size(im),
               (unsigned long long)(img_size(im) / AEFS_SECTOR_SIZE));
        printf("扇区 / 块 / 段      %u / %u / %u 字节\n",
               AEFS_SECTOR_SIZE, AEFS_BLOCK_SIZE, AEFS_SEGMENT_SIZE);
        printf("\n");
        printf("── GPT（边界压缩）──────────────────────────────\n");
        printf("  逻辑终点 M        %llu（LBA 1 主头声明；边界压缩%s）\n",
               (unsigned long long)g.m, gv.primary_ok ? "生效" : "有问题");
        printf("  主 GPT 头         LBA 1     %s\n", gv.primary_ok ? "CRC32 通过" : gv.primary_err);
        printf("  备份 GPT 头       LBA %-6llu %s\n", (unsigned long long)g.backup_gpt_header,
               gv.backup_ok ? "CRC32 通过" : gv.backup_err);
        printf("  分区项数组 CRC32  %s\n", gv.entries_crc_ok ? "主备一致" : "主备不一致");
        printf("  ESP               LBA %llu..%llu（%s）\n",
               (unsigned long long)gv.esp_first, (unsigned long long)gv.esp_last,
               gv.esp_present ? "存在" : "缺失");
        printf("\n");
        printf("── ADL Header ─────────────────────────────────\n");
        printf("  主 / 备份位置     LBA %llu / %llu\n",
               (unsigned long long)g.adl_primary_header, (unsigned long long)g.adl_backup_header);
        printf("  version           %u\n", hdr.version);
        printf("  block/size        %u\n", hdr.block_size);
        printf("  total/blocks      %llu\n", (unsigned long long)hdr.total_blocks);
        printf("  partition/table/lba        %llu\n", (unsigned long long)hdr.table_lba);
        printf("  partition/table/backup/lba %llu\n", (unsigned long long)hdr.table_backup_lba);
        printf("  media/profile     %u\n", hdr.media_profile);
        printf("  partition/count   %u\n", hdr.partition_count);
        printf("  partition/entry/size %u\n", hdr.table_entry_size);
        printf("  partition/table/sectors %u\n", hdr.table_sectors);
        printf("  保留区             %s\n", nonzero ? "含非 0 字节（不一致）" : "全 0");
        print_aid_field("  ", "disk/aethel/id", &hdr.disk_id, 0);
        printf("\n");
        printf("── Aethel 分区表（%u 个非空表项）───────────────\n", count);
        for (i = 0; i < count; i++) {
            char hex[AETHEL_ID_HEX_SIZE + 1];
            char tn[AETHEL_ID_SIZE + 1];
            aid_to_hex(&entries[i].id, hex);
            aid_type_name(&entries[i].type, tn);
            printf("  表项 %-3u 类型 %-12s 名字 %s\n", i, tn[0] ? tn : "?", entries[i].name);
            printf("           AethelID %s\n", hex);
            printf("           LBA %llu..%llu  flags 0x%llX  resilience %u  members %u\n",
                   (unsigned long long)entries[i].start_lba,
                   (unsigned long long)entries[i].end_lba,
                   (unsigned long long)entries[i].flags, entries[i].resilience,
                   entries[i].member_count);
        }
        printf("\n");
        printf("── AEFS 池 ────────────────────────────────────\n");
        for (i = 0; i < count; i++) {
            char tn[AETHEL_ID_SIZE + 1];
            AefPool *p;
            AefLocations loc;
            u8 blk[AEFS_BLOCK_SIZE];
            int a0 = 0, a1 = 0, ck = 0;
            AefVolumeRec *vols = NULL;
            size_t nv, v;
            char e2[512];
            aid_type_name(&entries[i].type, tn);
            if (strcmp(tn, ADL_TYPE_POOL) != 0) continue;
            p = aef_pool_open(pos[0], entries[i].name, e2, sizeof(e2));
            if (!p) { printf("  池 %s 无法打开：%s\n", entries[i].name, e2); continue; }
            aef_pool_locations(p, &loc);
            {
                AefPool dummy = *p;
                u64 s0 = 0, s1 = 0;
                if (img_read_block(im, aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_0), blk))
                    a0 = aef_anchor_verify(blk, &dummy, &s0, e2, sizeof(e2));
                if (img_read_block(im, aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_1), blk))
                    a1 = aef_anchor_verify(blk, &dummy, &s1, e2, sizeof(e2));
            }
            ck = aef_checkpoint_verify_at(p, &loc.checkpoint_block, &loc.checkpoint_seq);
            printf("  池 %s\n", entries[i].name);
            printf("    AethelID          ");
            { char hex[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&p->pool_id, hex); printf("%s\n", hex); }
            printf("    池块数 / 段数     %llu / %llu（日志段 %llu）\n",
                   (unsigned long long)p->pool_blocks, (unsigned long long)p->segment_count,
                   (unsigned long long)p->log_segments);
            printf("    Anchor 主         镜像块 %llu（LBA %llu）%s 序号 %u\n",
                   (unsigned long long)aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_0),
                   (unsigned long long)aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_0),
                   a0 ? "XXH3-32 通过" : "XXH3-32 失败", loc.anchor_seq_0);
            printf("    Anchor 备         镜像块 %llu（LBA %llu）%s 序号 %u\n",
                   (unsigned long long)aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_1),
                   (unsigned long long)aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_1),
                   a1 ? "XXH3-32 通过" : "XXH3-32 失败", loc.anchor_seq_1);
            printf("    Checkpoint        池内块 %llu（LBA %llu）%s 序号 %llu\n",
                   (unsigned long long)loc.checkpoint_block,
                   (unsigned long long)aef_pool_block_lba(p, loc.checkpoint_block),
                   ck ? "XXH3-32 通过" : "XXH3-32 失败",
                   (unsigned long long)loc.checkpoint_seq);
            printf("    活跃段 / 游标     %llu / %llu\n",
                   (unsigned long long)loc.active_segment_index,
                   (unsigned long long)loc.append_cursor);
            printf("    日志序号           %llu\n", (unsigned long long)loc.log_sequence);
            printf("    实体数             %llu\n", (unsigned long long)p->live_entities);
            nv = aef_volumes(p, &vols);
            for (v = 0; v < nv; v++) {
                char hex[AETHEL_ID_HEX_SIZE + 1];
                aid_to_hex(&vols[v].id, hex);
                printf("    卷 >:%-14s AethelID %s", vols[v].label, hex);
                if (vols[v].alias_bytes) printf("  别名 >:%s", vols[v].alias);
                printf("\n");
            }
            free(vols);
            aef_pool_close(p);
        }
    }
    img_close(im);
    return AEF_EXIT_OK;
}

/* ------------------------------------------------------------------ *
 * dump
 * ------------------------------------------------------------------ */

static void dump_help(void)
{
    puts("aefstool dump -- 输出机器可读的完整结构转储（JSON）");
    puts("");
    puts("用法：");
    puts("  aefstool dump <img> --json [<out.json>]");
    puts("");
    puts("用途：");
    puts("  运行期 AEFS 读取器对同一张镜像产出自己的转储，两份 JSON 必须一致 ——");
    puts("  这是保证宿主工具与运行期实现字节兼容的唯一手段。");
    puts("");
    puts("输出内容（schema 见 aefstool/LAYOUT.md §8）：");
    puts("  * GPT：逻辑终点 M、边界压缩判据、ESP 区间、CRC32 结论");
    puts("  * ADL：全部字段 + 保留区零性 + header/checksum 结论");
    puts("  * 分区表：每个有效表项的全部字段 + entry/checksum 结论");
    puts("  * 每个池：Anchor（两副本）与 Checkpoint 的镜像块 / LBA / 校验结论 / 序号");
    puts("  * 每个卷：Æ-Node 所在池内块与镜像 LBA、AethelID、标签、上级卷、别名");
    puts("  * 每个实体：AethelID、种类、字节数、日志条目位置、内容块池内块号与 LBA 列表");
    puts("");
    puts("选项：");
    puts("  --json         必填（dump 只产出 JSON）");
    puts("  --json-output  与位置参数 <out.json> 等价；给出则写入文件，否则写标准输出");
}

/* 打开输出流：位置参数或 --json-output 指到文件时写文件，否则写标准输出 */
static FILE *dump_out = NULL;

static int dump_pool_json(FILE *o, Image *im, const DiskGeom *g, const AdlEntry *pe,
                          u32 index, const char *img_path)
{
    AefPool *p;
    AefLocations loc;
    char err[512];
    u8 blk[AEFS_BLOCK_SIZE];
    int a0 = 0, a1 = 0;
    u64 s0 = 0, s1 = 0;
    char e0[256] = "", e1[256] = "";
    AefVolumeRec *vols = NULL;
    size_t nv = 0, v, i;

    (void)g; (void)index;
    p = aef_pool_open(img_path, pe->name, err, sizeof(err));
    if (!p) {
        fprintf(o, "    {\"池标签\": ");
        fprintf(o, "\"");
        for (const char *q = pe->name; *q; q++) {
            if (*q == '"' || *q == '\\') fputc('\\', o);
            fputc(*q, o);
        }
        fprintf(o, "\", \"错误\": \"%s\"}", err);
        return 1;
    }
    aef_pool_locations(p, &loc);
    {
        AefPool dummy = *p;
        if (img_read_block(im, aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_0), blk))
            a0 = aef_anchor_verify(blk, &dummy, &s0, e0, sizeof(e0));
        if (img_read_block(im, aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_1), blk))
            a1 = aef_anchor_verify(blk, &dummy, &s1, e1, sizeof(e1));
    }
    fprintf(o, "    {\n");
    fprintf(o, "      \"池标签\": \"%s\",\n", pe->name);
    { char hex[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&p->pool_id, hex);
      fprintf(o, "      \"池AethelID\": \"%s\",\n", hex); }
    { char hex[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&p->root_hub_id, hex);
      fprintf(o, "      \"池根枢纽AethelID\": \"%s\",\n", hex); }
    fprintf(o, "      \"分区项下标\": %u,\n", index);
    fprintf(o, "      \"分区起始LBA\": %llu,\n", (unsigned long long)pe->start_lba);
    fprintf(o, "      \"分区结束LBA\": %llu,\n", (unsigned long long)pe->end_lba);
    fprintf(o, "      \"池块数\": %llu,\n", (unsigned long long)p->pool_blocks);
    fprintf(o, "      \"段数\": %llu,\n", (unsigned long long)p->segment_count);
    fprintf(o, "      \"日志段数\": %llu,\n", (unsigned long long)p->log_segments);
    fprintf(o, "      \"media/profile\": %u,\n", p->media_profile);
    fprintf(o, "      \"Anchor\": [\n");
    fprintf(o, "        {\"副本\": 0, \"池内块\": %llu, \"镜像块\": %llu, \"LBA\": %llu,"
               " \"XXH3-32\": \"%s\", \"序号\": %u, \"诊断\": \"%s\"},\n",
            (unsigned long long)AEFS_ANCHOR_BLOCK_0,
            (unsigned long long)aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_0),
            (unsigned long long)aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_0),
            a0 ? "通过" : "失败", loc.anchor_seq_0, e0);
    fprintf(o, "        {\"副本\": 1, \"池内块\": %llu, \"镜像块\": %llu, \"LBA\": %llu,"
               " \"XXH3-32\": \"%s\", \"序号\": %u, \"诊断\": \"%s\"}\n",
            (unsigned long long)AEFS_ANCHOR_BLOCK_1,
            (unsigned long long)aef_pool_block_abs(p, AEFS_ANCHOR_BLOCK_1),
            (unsigned long long)aef_pool_block_lba(p, AEFS_ANCHOR_BLOCK_1),
            a1 ? "通过" : "失败", loc.anchor_seq_1, e1);
    fprintf(o, "      ],\n");
    {
        u64 ck_block = loc.checkpoint_block;
        u64 ck_seq = 0;
        int ck = aef_checkpoint_verify_at(p, &ck_block, &ck_seq);
        fprintf(o, "      \"Checkpoint\": {\"池内块\": %llu, \"镜像块\": %llu, \"LBA\": %llu,"
                   " \"XXH3-32\": \"%s\", \"序号\": %llu},\n",
                (unsigned long long)ck_block,
                (unsigned long long)aef_pool_block_abs(p, ck_block),
                (unsigned long long)aef_pool_block_lba(p, ck_block),
                ck ? "通过" : "失败", (unsigned long long)ck_seq);
    }
    fprintf(o, "      \"活跃段序号\": %llu,\n", (unsigned long long)loc.active_segment_index);
    fprintf(o, "      \"追加游标\": %llu,\n", (unsigned long long)loc.append_cursor);
    fprintf(o, "      \"日志序号\": %llu,\n", (unsigned long long)loc.log_sequence);
    fprintf(o, "      \"实体数\": %llu,\n", (unsigned long long)p->ent_count);
    /* 卷 */
    nv = aef_volumes(p, &vols);
    fprintf(o, "      \"卷\": [");
    for (v = 0; v < nv; v++) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&vols[v].id, hex);
        if (v) fprintf(o, ",");
        fprintf(o, "\n        {\"标签\": \"%s\", \"AethelID\": \"%s\"", vols[v].label, hex);
        fprintf(o, ", \"别名\": \"%s\"", vols[v].alias);
        fprintf(o, ", \"上级卷\": ");
        if (aid_is_zero(&vols[v].parent_id)) fprintf(o, "null");
        else { char ph[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&vols[v].parent_id, ph);
               fprintf(o, "\"%s\"", ph); }
        fprintf(o, "}");
    }
    fprintf(o, "%s],\n", nv ? "\n      " : "");
    /* 实体 */
    fprintf(o, "      \"实体\": [");
    for (i = 0; i < p->ent_count; i++) {
        AefEntity *e = &p->ents[i];
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&e->id, hex);
        if (i) fprintf(o, ",");
        fprintf(o, "\n        {\"名字\": \"%s\", \"AethelID\": \"%s\", \"种类\": %u",
                e->name, hex, e->kind);
        fprintf(o, ", \"字节数\": %llu", (unsigned long long)e->size_bytes);
        fprintf(o, ", \"内联\": %s", (e->flags & AEFS_ENT_FLAG_INLINE) ? "true" : "false");
        fprintf(o, ", \"墓碑\": %s", (e->flags & AEFS_ENT_FLAG_TOMBSTONE) ? "true" : "false");
        fprintf(o, ", \"日志序号\": %llu", (unsigned long long)e->tx);
        fprintf(o, ", \"Æ-Node所在池内块\": %llu", (unsigned long long)e->first_block);
        fprintf(o, ", \"Æ-Node所在镜像块\": %llu", (unsigned long long)aef_pool_block_abs(p, e->first_block));
        fprintf(o, ", \"Æ-Node所在LBA\": %llu", (unsigned long long)aef_pool_block_lba(p, e->first_block));
        fprintf(o, ", \"内容首块\": %llu, \"内容块数\": %llu",
                (unsigned long long)e->first_block, (unsigned long long)e->content_blocks);
        fprintf(o, ", \"数据块LBA列表\": [");
        {
            u64 k;
            for (k = 0; k < e->content_blocks; k++) {
                if (k) fprintf(o, ", ");
                fprintf(o, "%llu", (unsigned long long)aef_pool_block_lba(p, e->first_block + k));
            }
        }
        fprintf(o, "]");
        /* 连接（父枢纽下的名字） */
        fprintf(o, ", \"父枢纽\": ");
        if (aid_is_zero(&e->parent_hub)) fprintf(o, "null");
        else { char ph[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&e->parent_hub, ph);
               fprintf(o, "\"%s\"", ph); }
        fprintf(o, "}");
    }
    fprintf(o, "%s]\n", p->ent_count ? "\n      " : "");
    fprintf(o, "    }");
    free(vols);
    aef_pool_close(p);
    return 1;
}

static int cmd_dump(int argc, char **argv)
{
    AefOpt opts[] = {
        { "json", 0, NULL, 0 }, { "json-output", 1, NULL, 0 }, { "help", 0, NULL, 0 },
    };
    const int NO = 3;
    const char *pos[4];
    int npos = 0, present = 0;
    Image *im = NULL;
    DiskGeom g;
    AdlHeader hdr;
    char err[512];
    GptVerify gv;
    u8 sec[ADL_HEADER_SIZE];
    u32 nonzero = 0;
    AdlEntry entries[ADL_ENTRY_COUNT];
    u32 count = 0, i;
    const char *outpath;

    if (!aef_opts_parse("dump", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { dump_help(); return AEF_EXIT_OK; }
    if (npos < 1) { dump_help(); return AEF_EXIT_USAGE; }
    if (!aef_opt_flag(opts, NO, "json"))
        return aef_fail("dump 只产出 JSON，请显式加 --json（见 \"aefstool dump --help\"）");

    outpath = aef_opt_get(opts, NO, "json-output", &present);
    if (!present && npos >= 2) { outpath = pos[1]; present = 1; }
    if (present && outpath && *outpath) {
        dump_out = fopen(outpath, "wb");
        if (!dump_out) return aef_fail("无法创建输出文件 \"%s\"", outpath);
    } else {
        dump_out = stdout;
    }
    {
        FILE *o = dump_out;

        if (!aef_load_geometry(pos[0], &im, &g, &hdr, err, sizeof(err))) {
            if (dump_out != stdout) fclose(dump_out);
            return aef_fail("%s", err);
        }
        if (!adl_derive_geometry(img_size(im), &hdr, &g, err, sizeof(err))) {
            img_close(im);
            if (dump_out != stdout) fclose(dump_out);
            return aef_fail("%s", err);
        }
        if (!gpt_verify(im, &g, &gv)) {
            img_close(im);
            if (dump_out != stdout) fclose(dump_out);
            return aef_fail("GPT 校验过程本身失败");
        }
        img_read_sector(im, g.adl_primary_header, sec);
        adl_header_reserved_is_zero(sec, &nonzero);
        if (!adl_table_scan(im, hdr.table_lba, hdr.table_entry_size, entries,
                            ADL_ENTRY_COUNT, &count, err, sizeof(err))) {
            img_close(im);
            if (dump_out != stdout) fclose(dump_out);
            return aef_fail("%s", err);
        }

        fprintf(o, "{\n");
        fprintf(o, "  \"转储格式\": \"aefstool/dump\",\n");
        fprintf(o, "  \"转储版本\": 1,\n");
        fprintf(o, "  \"契约\": \"AethelOS/docs/AEFS-LAYOUT.md (v1) + aefstool/LAYOUT.md\",\n");
        fprintf(o, "  \"镜像\": \"%s\",\n", pos[0]);
        fprintf(o, "  \"镜像字节数\": %llu,\n", (unsigned long long)img_size(im));
        fprintf(o, "  \"逻辑扇区字节数\": %u,\n", AEFS_SECTOR_SIZE);
        fprintf(o, "  \"AEFS块字节数\": %u,\n", AEFS_BLOCK_SIZE);
        fprintf(o, "  \"段字节数\": %u,\n", AEFS_SEGMENT_SIZE);

        /* GPT */
        fprintf(o, "  \"GPT\": {\n");
        fprintf(o, "    \"逻辑终点M\": %llu,\n", (unsigned long long)g.m);
        fprintf(o, "    \"边界压缩判据\": {\"last_usable_lba\": %llu, \"期望\": %llu,"
                   " \"成立\": %s, \"备份头MyLBA\": %llu, \"成立\": %s},\n",
                (unsigned long long)gv.declared_last_usable,
                (unsigned long long)(g.m - ADL_BACKUP_GPT_TABLE_FROM_M),
                (gv.declared_last_usable == g.m - ADL_BACKUP_GPT_TABLE_FROM_M) ? "true" : "false",
                (unsigned long long)g.m,
                gv.backup_ok ? "true" : "false");
        fprintf(o, "    \"主头\": {\"LBA\": 1, \"CRC32\": \"%s\"},\n",
                gv.primary_ok ? "通过" : "失败");
        fprintf(o, "    \"备份头\": {\"LBA\": %llu, \"CRC32\": \"%s\"},\n",
                (unsigned long long)g.backup_gpt_header, gv.backup_ok ? "通过" : "失败");
        fprintf(o, "    \"主表\": {\"LBA\": %llu, \"扇区数\": %u},\n",
                (unsigned long long)g.primary_gpt_lba, ADL_GPT_TABLE_SECTORS);
        fprintf(o, "    \"备份表\": {\"LBA\": %llu, \"扇区数\": %u},\n",
                (unsigned long long)g.backup_gpt_table, ADL_GPT_TABLE_SECTORS);
        fprintf(o, "    \"分区项数组CRC32主备一致\": %s,\n",
                gv.entries_crc_ok ? "true" : "false");
        fprintf(o, "    \"pool-first-lba\": %llu,\n", (unsigned long long)g.pool_first_lba);
        fprintf(o, "    \"pool-last-lba\": %llu,\n", (unsigned long long)g.pool_last_lba);
        fprintf(o, "    \"adl-primary-header-lba\": %llu,\n",
                (unsigned long long)g.adl_primary_header);
        fprintf(o, "    \"adl-backup-header-lba\": %llu,\n",
                (unsigned long long)g.adl_backup_header);
        fprintf(o, "    \"adl-primary-table-lba\": %llu,\n",
                (unsigned long long)g.adl_primary_table);
        fprintf(o, "    \"adl-table-sectors\": %llu,\n", (unsigned long long)g.adl_table_sectors);
        fprintf(o, "    \"ESP\": {\"存在\": %s, \"起始LBA\": %llu, \"结束LBA\": %llu,"
                   " \"扇区数\": %llu}\n",
                gv.esp_present ? "true" : "false",
                (unsigned long long)gv.esp_first, (unsigned long long)gv.esp_last,
                (unsigned long long)(gv.esp_present ? gv.esp_last - gv.esp_first + 1 : 0));
        fprintf(o, "  },\n");

        /* ADL */
        fprintf(o, "  \"ADL\": {\n");
        fprintf(o, "    \"主头LBA\": %llu,\n", (unsigned long long)g.adl_primary_header);
        fprintf(o, "    \"备份头LBA\": %llu,\n", (unsigned long long)g.adl_backup_header);
        fprintf(o, "    \"magic\": \"2F 41 45 54 48 45 4C 2F\",\n");
        { char hex[AETHEL_ID_HEX_SIZE + 1]; aid_to_hex(&hdr.disk_id, hex);
          fprintf(o, "    \"disk/aethel/id\": \"%s\",\n", hex); }
        fprintf(o, "    \"version\": %u,\n", hdr.version);
        fprintf(o, "    \"block/size\": %u,\n", hdr.block_size);
        fprintf(o, "    \"total/blocks\": %llu,\n", (unsigned long long)hdr.total_blocks);
        fprintf(o, "    \"partition/table/lba\": %llu,\n", (unsigned long long)hdr.table_lba);
        fprintf(o, "    \"partition/table/backup/lba\": %llu,\n",
                (unsigned long long)hdr.table_backup_lba);
        fprintf(o, "    \"media/profile\": %u,\n", hdr.media_profile);
        fprintf(o, "    \"partition/count\": %u,\n", hdr.partition_count);
        fprintf(o, "    \"partition/entry/size\": %u,\n", hdr.table_entry_size);
        fprintf(o, "    \"partition/table/sectors\": %u,\n", hdr.table_sectors);
        fprintf(o, "    \"header/checksum\": \"通过\",\n");
        fprintf(o, "    \"保留区全0\": %s", nonzero ? "false" : "true");
        if (nonzero) fprintf(o, ",\n    \"保留区首个非0偏移\": %u", nonzero);
        fprintf(o, "\n  },\n");

        /* 分区表 */
        fprintf(o, "  \"分区表\": [");
        for (i = 0; i < count; i++) {
            char hex[AETHEL_ID_HEX_SIZE + 1], tn[AETHEL_ID_SIZE + 1];
            aid_to_hex(&entries[i].id, hex);
            aid_type_name(&entries[i].type, tn);
            if (i) fprintf(o, ",");
            fprintf(o, "\n    {\n");
            fprintf(o, "      \"表项下标\": %u,\n", i);
            fprintf(o, "      \"partition/aethel/id\": \"%s\",\n", hex);
            fprintf(o, "      \"partition/type/aethel/id\": \"%s\",\n",
                    tn[0] ? tn : "");
            fprintf(o, "      \"start/lba\": %llu,\n", (unsigned long long)entries[i].start_lba);
            fprintf(o, "      \"end/lba\": %llu,\n", (unsigned long long)entries[i].end_lba);
            fprintf(o, "      \"flags\": %llu,\n", (unsigned long long)entries[i].flags);
            fprintf(o, "      \"resilience/policy\": %u,\n", entries[i].resilience);
            fprintf(o, "      \"member/count\": %u,\n", entries[i].member_count);
            fprintf(o, "      \"name\": \"%s\",\n", entries[i].name);
            fprintf(o, "      \"entry/checksum\": \"通过\",\n");
            fprintf(o, "      \"members\": [");
            {
                u32 m;
                for (m = 0; m < entries[i].member_count && m < ADL_ENTRY_MEMBER_SLOTS; m++) {
                    char mh[AETHEL_ID_HEX_SIZE + 1];
                    aid_to_hex(&entries[i].members[m].id, mh);
                    if (m) fprintf(o, ", ");
                    fprintf(o, "{\"member/disk/aethel/id\": \"%s\","
                               " \"member/lba/start\": %llu, \"member/lba/end\": %llu}",
                            mh,
                            (unsigned long long)entries[i].members[m].start_lba,
                            (unsigned long long)entries[i].members[m].end_lba);
                }
            }
            fprintf(o, "]\n    }");
        }
        fprintf(o, "%s],\n", count ? "\n  " : "");

        /* 池 */
        fprintf(o, "  \"池\": [\n");
        {
            int first = 1;
            for (i = 0; i < count; i++) {
                char tn[AETHEL_ID_SIZE + 1];
                aid_type_name(&entries[i].type, tn);
                if (strcmp(tn, ADL_TYPE_POOL) != 0) continue;
                if (!first) fprintf(o, ",\n");
                first = 0;
                dump_pool_json(o, im, &g, &entries[i], i, pos[0]);
            }
            fprintf(o, "\n");
        }
        fprintf(o, "  ],\n");
        fprintf(o, "  \"转储完成\": true\n");
        fprintf(o, "}\n");
        if (dump_out != stdout) {
            if (fclose(dump_out) != 0) {
                dump_out = NULL;
                img_close(im);
                return aef_fail("写入 %s 失败", outpath);
            }
            dump_out = NULL;
            if (!g_aef.json) aef_note("已写入转储 %s", outpath);
        }
    }
    img_close(im);
    return AEF_EXIT_OK;
}

const AefCommand AEF_CMD_LS   = { "ls",   "aefstool ls <img> [<路径>] [--long]", "列卷/实体", cmd_ls };
const AefCommand AEF_CMD_CAT  = { "cat",  "aefstool cat <img> <AEFS路径>", "取出实体内容到标准输出", cmd_cat };
const AefCommand AEF_CMD_INFO = { "info", "aefstool info <img> [--json]", "打印完整物理拓扑", cmd_info };
const AefCommand AEF_CMD_DUMP = { "dump", "aefstool dump <img> --json [<out.json>]", "机器可读完整结构转储", cmd_dump };

/* 供 info/dump 使用：两个只做校验、不改状态的辅助（定义在 aefs.c） */
