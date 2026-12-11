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
/* main.c -- aefstool 入口
 *
 * 形态与易用性对齐 mtools / gdisk：直接操作镜像文件，不需要在宿主上做任何接入。
 * 每条命令都有 --help；未知命令打印总览并返回 AEF_EXIT_USAGE。 */

#include "cli/cli.h"
#include "cli/cliutil.h"
#include "common/xxh3.h"

#include <string.h>

/* 各命令对象定义在 cmd-*.c */
extern const AefCommand AEF_CMD_FORMAT;
extern const AefCommand AEF_CMD_MKPOOL;
extern const AefCommand AEF_CMD_MKVOL;
extern const AefCommand AEF_CMD_LS;
extern const AefCommand AEF_CMD_CP;
extern const AefCommand AEF_CMD_RM;
extern const AefCommand AEF_CMD_MKDIR;
extern const AefCommand AEF_CMD_CAT;
extern const AefCommand AEF_CMD_INFO;
extern const AefCommand AEF_CMD_FSCK;
extern const AefCommand AEF_CMD_DUMP;
extern const AefCommand AEF_CMD_BAKE;

const AefCommand AEF_COMMANDS[] = {
    { "format", "aefstool format <img> [--size-mb N]", "创建 GPT + ESP + 边界压缩 + ADL + 空 AEFS 池", NULL },
    { "mkpool", "aefstool mkpool <img> --label <池名>", "创建/追加 AEFS 存储池分区", NULL },
    { "mkvol",  "aefstool mkvol <img> --pool <池名> --label <卷名>", "创建卷容器", NULL },
    { "ls",     "aefstool ls <img> [<路径>] [--long]", "列卷/实体（含 AethelID、大小、校验状态）", NULL },
    { "cp",     "aefstool cp <img> <宿主文件> <AEFS路径>", "注入 / --to-host 反向取出", NULL },
    { "rm",     "aefstool rm <img> <AEFS路径>", "追加墓碑删除", NULL },
    { "mkdir",  "aefstool mkdir <img> <AEFS路径>", "创建枢纽", NULL },
    { "cat",    "aefstool cat <img> <AEFS路径>", "取出实体内容到标准输出", NULL },
    { "info",   "aefstool info <img> [--json]", "打印完整物理拓扑与校验结论", NULL },
    { "dump",   "aefstool dump <img> --json [<out.json>]", "机器可读完整结构转储", NULL },
    { "fsck",   "aefstool fsck <img> [--repair]", "全量校验与一致性检查", NULL },
    { "bake",   "aefstool bake <img> <manifest>", "按清单批量注入", NULL },
};
const int AEF_COMMAND_COUNT = (int)(sizeof(AEF_COMMANDS) / sizeof(AEF_COMMANDS[0]));

/* 命令分发：把 AEF_CMD_* 对象的 run 接进 AEF_COMMANDS */
static int (*cmd_run(const char *name))(int, char **)
{
    if (!strcmp(name, "format")) return AEF_CMD_FORMAT.run;
    if (!strcmp(name, "mkpool")) return AEF_CMD_MKPOOL.run;
    if (!strcmp(name, "mkvol"))  return AEF_CMD_MKVOL.run;
    if (!strcmp(name, "ls"))     return AEF_CMD_LS.run;
    if (!strcmp(name, "cp"))     return AEF_CMD_CP.run;
    if (!strcmp(name, "rm"))     return AEF_CMD_RM.run;
    if (!strcmp(name, "mkdir"))  return AEF_CMD_MKDIR.run;
    if (!strcmp(name, "cat"))    return AEF_CMD_CAT.run;
    if (!strcmp(name, "info"))   return AEF_CMD_INFO.run;
    if (!strcmp(name, "dump"))   return AEF_CMD_DUMP.run;
    if (!strcmp(name, "fsck"))   return AEF_CMD_FSCK.run;
    if (!strcmp(name, "bake"))   return AEF_CMD_BAKE.run;
    return NULL;
}

static void global_help(void)
{
    int i;
    puts("aefstool -- AethelOS 宿主侧磁盘工具（直接操作镜像文件，不需要在宿主上做任何接入）");
    puts("");
    puts("用法：");
    puts("  aefstool <命令> [参数...]");
    puts("  aefstool <命令> --help");
    puts("  aefstool --help");
    puts("");
    puts("命令：");
    for (i = 0; i < AEF_COMMAND_COUNT; i++) {
        printf("  %-8s %s\n", AEF_COMMANDS[i].name, AEF_COMMANDS[i].summary);
        printf("           %s\n", AEF_COMMANDS[i].usage);
    }
    puts("");
    puts("全局选项（可出现在任意命令位置）：");
    puts("  --json    机器可读输出（info / dump / fsck / ls / cp / rm / mkdir / mkpool / mkvol / format / bake）");
    puts("  --seed N  确定性 AethelID 生成，使同一命令序列产出同一镜像（构建流水线需要）");
    puts("  --force   允许覆盖（format 覆盖已含 ADL 的镜像；cp 覆盖已存在的实体）");
    puts("  --help    打印该命令的完整帮助");
    puts("");
    puts("权威依据：");
    puts("  AethelOS/docs/design/AEFS.md（唯一权威设计）");
    puts("  AethelOS/docs/AEFS-LAYOUT.md（字节级契约：盘布局、ADL Header、分区表、引导链）");
    puts("  Aethelium/core/toolsC/aefstool/LAYOUT.md（Anchor/Checkpoint/SSA/Æ-Node 位级冻结）");
    puts("");
    puts("术语纪律：本工具不使用 driver / inode / mount / umount / partition（Unix 概念）/");
    puts("  block device / filesystem / superblock / task / thread / process / fd / syscall");
    puts("  这些旧时代词汇；路径与标签里禁止下划线。");
}

int aef_cli_main(int argc, char **argv)
{
    const char *cmd;
    int i;

    if (argc < 2) { global_help(); return AEF_EXIT_USAGE; }
    if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h") || !strcmp(argv[1], "help")) {
        global_help();
        return AEF_EXIT_OK;
    }
    if (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V")) {
        puts("aefstool 1.0（AEFS-LAYOUT.md v1 契约实现）");
        return AEF_EXIT_OK;
    }
    cmd = argv[1];

    for (i = 0; i < AEF_COMMAND_COUNT; i++) {
        if (strcmp(AEF_COMMANDS[i].name, cmd) != 0) continue;
        {
            int (*fn)(int, char **) = cmd_run(cmd);
            if (!fn) return aef_fail("命令 \"%s\" 没有绑定的实现（内部错误）", cmd);
            return fn(argc, argv);
        }
    }
    {
        char err[300];
        snprintf(err, sizeof(err), "未知命令 \"%s\"", cmd);
        aef_fail("%s", err);
    }
    global_help();
    return AEF_EXIT_USAGE;
}

int main(int argc, char **argv)
{
    /* 先用最小解析取全局开关（--json / --seed / --force 可出现在任意位置） */
    int i;
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--json")) g_aef.json = 1;
        else if (!strcmp(argv[i], "--force")) g_aef.force = 1;
        else if (!strcmp(argv[i], "--verbose")) g_aef.verbose = 1;
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            char *end = NULL;
            unsigned long long v = strtoull(argv[i + 1], &end, 10);
            if (end && *end == 0) { g_aef.seed = (u64)v; g_aef.seed_set = 1; }
            i++;
        } else if (!strncmp(argv[i], "--seed=", 7)) {
            char *end = NULL;
            unsigned long long v = strtoull(argv[i] + 7, &end, 10);
            if (end && *end == 0) { g_aef.seed = (u64)v; g_aef.seed_set = 1; }
        }
    }
    /* XXH3 自检：绝不静默地带着错误的校验和继续跑 */
    {
        char err[256];
        if (!aef_xxh3_selftest(err, sizeof(err))) {
            return aef_fail("XXH3 自检失败（%s）；工具拒绝在此状态下改动任何镜像", err);
        }
    }
    return aef_cli_main(argc, argv);
}
