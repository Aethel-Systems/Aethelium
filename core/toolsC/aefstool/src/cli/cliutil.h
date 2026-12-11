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
/* cliutil.h -- 命令共用的工具：选项解析、路径解析到实体、输出辅助 */

#ifndef AEFSTOOL_CLIUTIL_H
#define AEFSTOOL_CLIUTIL_H

#include "aefs/aefs.h"
#include "aefs/path.h"
#include "cli/cli.h"
#include "disk/gpt.h"

/* 轻量选项解析：同时接受 "--opt value" 与 "--opt=value" */
typedef struct {
    const char *name;
    int         has_value;    /* 1 = 需要取值 */
    const char *value;
    int         present;
} AefOpt;

/* 解析 argv[2..] 中的选项与非选项。非选项按出现顺序写入 pos[]。
 * 未知选项 -> 返回 0 并打印原因（含该命令的 --help 提示）。 */
int aef_opts_parse(const char *cmd, int argc, char **argv,
                   AefOpt *opts, int nopts,
                   const char **pos, int max_pos, int *npos);

/* 常用选项查询 */
const char *aef_opt_get(const AefOpt *opts, int nopts, const char *name, int *present);
int         aef_opt_flag(const AefOpt *opts, int nopts, const char *name);
u64         aef_opt_u64(const AefOpt *opts, int nopts, const char *name, u64 dflt, int *ok);

/* JSON 字符串转义输出 */
void aef_json_str(const char *s);

/* 解析路径并定位到池 + 卷 + 卷内实体。
 *   pool_out  必填（返回值）
 *   vol_out   若路径带卷标识符则填，否则为零
 *   ent_out   若路径落在某个实体上则填
 *   parent_out 该实体的父枢纽（写操作用）
 * 返回 1 成功；0 失败（err 里有明确原因，已考虑"池/卷不存在"）。 */
typedef struct {
    AefPool     *pool;
    AefVolumeRec vol;
    int          has_vol;
    AefEntity    ent;
    int          has_ent;
    AethelId     hub;          /* 解析结束时的枢纽（卷根或末级枢纽） */
    char         hub_label[128];
} AefResolved;

int aef_resolve(const char *img, const char *path, AefResolved *r,
                char *err, size_t errlen);

/* 把一个 AEFS 路径切成"父枢纽路径 + 末级实体名"。
 *
 * GAP/LAYOUT：'-' 既是推进符又可能出现在名字里，纯语法无法消歧。
 * 本函数按"能解析到的、最长的父枢纽前缀"来切：
 *   从最长的前缀开始往前试，第一个能解析成枢纽的前缀即为父枢纽，
 *   其余部分用 '-' 重新拼接作为末级实体名。
 * 这样 >:SYS-CORE-config-system.regf 会切成
 *   父枢纽 >:SYS-CORE   末级名 config-system.regf
 * 返回 1 成功；0 失败（err 说明原因）。 */
int aef_split_parent(const char *img, const char *path,
                     char *parent_out, size_t parent_len,
                     char *leaf_out, size_t leaf_len,
                     char *err, size_t errlen);

/* 打开镜像上第一个（或指定标签的）AEFS 池 */
AefPool *aef_open_pool_or_die(const char *img, const char *pool_label,
                              char *err, size_t errlen);

/* 打开镜像的 ADL 与几何；成功返回 1 */
int aef_load_geometry(const char *img, Image **im_out, DiskGeom *g_out,
                      AdlHeader *hdr_out, char *err, size_t errlen);

/* 打印一个 AethelID 的机器可读/人类可读形态 */
void aef_print_aid(const char *prefix, const AethelId *id);

#endif /* AEFSTOOL_CLIUTIL_H */
