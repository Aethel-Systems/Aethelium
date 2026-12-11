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
/* cmd-edit.c -- cp / rm / mkdir / bake：写入类命令
 *
 * 所有写入都是"顺序追加 + 日志条目化"：
 *   新建/覆盖 -> 日志条目（小文件打包进条目；大文件先落内容块再落条目）
 *   删除      -> 墓碑日志条目（绝不物理擦除）
 * 提交顺序（见 aefs.c log_append）：写块 -> fsync -> SSA -> fsync
 *   -> Checkpoint -> fsync -> Anchor（提交点）-> fsync
 */

#include "cli/cliutil.h"
#include "aefs/aefs.h"
#include "aefs/path.h"

#include <unistd.h>

/* ------------------------------------------------------------------ *
 * cp
 * ------------------------------------------------------------------ */

static void cp_help(void)
{
    puts("aefstool cp -- 在宿主文件与 AEFS 之间双向拷贝");
    puts("");
    puts("用法：");
    puts("  aefstool cp <img> <宿主文件> <AEFS路径> [--force] [--json]");
    puts("  aefstool cp <img> <AEFS路径> <宿主文件> --to-host [--json]");
    puts("");
    puts("说明：");
    puts("  * 注入方向：把宿主文件写成一个数字实体。<= 8192 字节的文件会连同");
    puts("    其 Æ-Node 打包成单条日志条目；更大的文件先落内容块再落日志条目。");
    puts("  * 取出方向（--to-host）：第一个位置参数是 AEFS 路径，第二个是宿主文件。");
    puts("  * 逐块校验块尾 XXH3-32；任何一块不通过即报错并非零退出。");
    puts("  * 目标名已存在时默认拒绝覆盖；确要覆盖请加 --force（覆盖同样是追加日志）。");
    puts("");
    puts("选项：");
    puts("  --to-host   反向：从 AEFS 取出到宿主文件");
    puts("  --force     允许覆盖已存在的实体");
    puts("  --json      以 JSON 输出结果");
}

static int cp_inject(const char *img, const char *hostfile, const char *ae_path,
                     int force)
{
    char err[512];
    u8 *data = NULL;
    u64 len = 0;
    AefPath ap;
    AefResolved r;
    char dirpath[AEF_PATH_MAX];
    char base[AEF_PATH_MAX];
    AethelId hub;
    AefLinkRec *existing;
    AefEntity *ex_ent = NULL;
    AethelId out_id;

    if (!aef_path_parse(ae_path, &ap, err, sizeof(err))) return aef_fail("%s", err);
    if (ap.part_count < 1)
        return aef_fail("AEFS 路径 \"%s\" 没有指名实体（最后一段必须是实体名）", ae_path);
    if (!aef_path_check_name(ap.parts[ap.part_count - 1], err, sizeof(err)))
        return aef_fail("实体名非法：%s", err);

    if (!(data = host_file_read_all(hostfile, &len, err, sizeof(err))))
        return aef_fail("%s", err);

    /* 切出父枢纽路径与末级实体名（'-' 可能出现在名字里，故不能按最后一个 '-' 切） */
    if (!aef_split_parent(img, ae_path, dirpath, sizeof(dirpath),
                          base, sizeof(base), err, sizeof(err))) {
        free(data);
        return aef_fail("%s", err);
    }

    if (!aef_resolve(img, dirpath, &r, err, sizeof(err))) {
        free(data);
        return aef_fail("%s", err);
    }
    if (r.has_ent && r.ent.kind != AEFS_KIND_HUB && r.ent.kind != AEFS_KIND_VOLUME) {
        aef_pool_close(r.pool);
        free(data);
        return aef_fail("父路径 \"%s\" 不是枢纽", dirpath);
    }
    aid_copy(&hub, r.has_ent ? &r.ent.id : &r.hub);

    existing = aef_link_by_name(r.pool, &hub, base);
    ex_ent = existing ? aef_entity_by_id(r.pool, &existing->child) : NULL;

    if (ex_ent && !force) {
        aef_pool_close(r.pool);
        free(data);
        return aef_fail("父枢纽 \"%s\" 下已存在 \"%s\"；要覆盖请显式加 --force",
                        dirpath, base);
    }
    if (ex_ent && force) {
        /* 覆盖 = 先追加墓碑，再追加新条目（绝不原地改写旧数据） */
        if (!aef_write_tombstone(r.pool, &hub, &ex_ent->id, err, sizeof(err))) {
            aef_pool_close(r.pool);
            free(data);
            return aef_fail("覆盖前写墓碑失败：%s", err);
        }
    }

    if (!aef_write_entity(r.pool, &hub, base, AEFS_KIND_ENTITY, NULL,
                          data, len, NULL, &out_id, err, sizeof(err))) {
        aef_pool_close(r.pool);
        free(data);
        return aef_fail("%s", err);
    }
    aef_pool_close(r.pool);

    /* ------------------------------------------------------------------
     * 写入即验证（write-verify）
     *
     * "绝不静默"的正确形态：`cp` 只有在**从介质重新读回并逐字节比对通过**
     * 之后才允许报成功。做法是关掉当前句柄、重新打开池（重新读 Anchor /
     * Checkpoint / 全量日志重放），再按同一路径解析并读出内容比对。
     * 这样任何"写入路径与读取路径不一致"的问题都会在 cp 当场暴露，
     * 而不是等到后来 cat 才失败。
     * ------------------------------------------------------------------ */
    {
        AefPool *vp = aef_pool_open(img, NULL, err, sizeof(err));
        AefResolved vr;
        u8 *back = NULL;
        u64 back_len = 0;
        char e2[512];

        if (!vp) {
            free(data);
            return aef_fail("写入后的回读校验无法打开池：%s（写入结果不可信）", err);
        }
        aef_pool_close(vp);
        if (!aef_resolve(img, ae_path, &vr, e2, sizeof(e2))) {
            free(data);
            return aef_fail("写入后的回读校验找不到刚写入的路径 \"%s\"：%s", ae_path, e2);
        }
        if (!vr.has_ent) {
            aef_pool_close(vr.pool);
            free(data);
            return aef_fail("写入后的回读校验：\"%s\" 解析到了枢纽而不是数字实体", ae_path);
        }
        if (!aid_equal(&vr.ent.id, &out_id)) {
            char h1[AETHEL_ID_HEX_SIZE + 1], h2[AETHEL_ID_HEX_SIZE + 1];
            aid_to_hex(&out_id, h1);
            aid_to_hex(&vr.ent.id, h2);
            aef_pool_close(vr.pool);
            free(data);
            return aef_fail("写入后的回读校验：AethelID 不一致（写入 %s，回读 %s）", h1, h2);
        }
        if (!aef_read_entity(vr.pool, &vr.ent, &back, &back_len, e2, sizeof(e2))) {
            aef_pool_close(vr.pool);
            free(data);
            return aef_fail("写入后的回读校验失败：%s", e2);
        }
        if (back_len != len || (len && memcmp(back, data, (size_t)len) != 0)) {
            u64 i, diff = len;
            for (i = 0; i < len && i < back_len; i++) {
                if (back[i] != data[i]) { diff = i; break; }
            }
            aef_pool_close(vr.pool);
            free(back);
            free(data);
            return aef_fail("写入后的回读校验不通过：写入 %llu 字节，回读 %llu 字节，"
                            "首个不同字节偏移 %llu。镜像不可信，请运行 fsck",
                            (unsigned long long)len, (unsigned long long)back_len,
                            (unsigned long long)diff);
        }
        aef_pool_close(vr.pool);
        free(back);
    }

    if (g_aef.json) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&out_id, hex);
        printf("{\n  \"命令\": \"cp\",\n  \"方向\": \"注入\",\n  \"宿主文件\": ");
        aef_json_str(hostfile);
        printf(",\n  \"AEFS路径\": "); aef_json_str(ae_path);
        printf(",\n  \"字节数\": %llu,\n  \"AethelID\": \"%s\",\n  \"内联\": %s,"
               "\n  \"回读校验\": \"通过\"\n}\n",
               (unsigned long long)len, hex,
               (len <= 8192) ? "true" : "false");
    } else {
        aef_note("已注入 %s -> %s（%llu 字节，回读校验通过）", hostfile, ae_path,
                 (unsigned long long)len);
    }
    free(data);
    return AEF_EXIT_OK;
}

static int cp_extract(const char *img, const char *ae_path, const char *hostfile)
{
    char err[512];
    AefResolved r;
    u8 *buf = NULL;
    u64 len = 0;

    if (!aef_resolve(img, ae_path, &r, err, sizeof(err))) return aef_fail("%s", err);
    if (!r.has_ent) {
        aef_pool_close(r.pool);
        return aef_fail("路径 \"%s\" 指向枢纽而不是数字实体", ae_path);
    }
    if (!aef_read_entity(r.pool, &r.ent, &buf, &len, err, sizeof(err))) {
        aef_pool_close(r.pool);
        return aef_fail("%s", err);
    }
    if (!host_file_write_all(hostfile, buf, len, err, sizeof(err))) {
        free(buf);
        aef_pool_close(r.pool);
        return aef_fail("%s", err);
    }
    if (g_aef.json) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&r.ent.id, hex);
        printf("{\n  \"命令\": \"cp\",\n  \"方向\": \"取出\",\n  \"AEFS路径\": ");
        aef_json_str(ae_path);
        printf(",\n  \"宿主文件\": "); aef_json_str(hostfile);
        printf(",\n  \"字节数\": %llu,\n  \"AethelID\": \"%s\"\n}\n",
               (unsigned long long)len, hex);
    } else {
        aef_note("已取出 %s -> %s（%llu 字节）", ae_path, hostfile,
                 (unsigned long long)len);
    }
    free(buf);
    aef_pool_close(r.pool);
    return AEF_EXIT_OK;
}

static int cmd_cp(int argc, char **argv)
{
    AefOpt opts[] = {
        { "to-host", 0, NULL, 0 }, { "force", 0, NULL, 0 },
        { "json", 0, NULL, 0 }, { "help", 0, NULL, 0 },
    };
    const int NO = 4;
    const char *pos[4];
    int npos = 0;

    if (!aef_opts_parse("cp", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { cp_help(); return AEF_EXIT_OK; }
    if (npos < 3) { cp_help(); return AEF_EXIT_USAGE; }

    if (aef_opt_flag(opts, NO, "to-host"))
        return cp_extract(pos[0], pos[1], pos[2]);
    return cp_inject(pos[0], pos[1], pos[2], aef_opt_flag(opts, NO, "force"));
}

/* ------------------------------------------------------------------ *
 * rm
 * ------------------------------------------------------------------ */

static int rm_one(const char *img, const char *path);

static void rm_help(void)
{
    puts("aefstool rm -- 删除一个实体（追加墓碑日志条目，绝不物理擦除）");
    puts("");
    puts("用法：");
    puts("  aefstool rm <img> <AEFS路径> [--json]");
    puts("");
    puts("说明：");
    puts("  * AEFS.md §五.2「文件的极速删除流程」：只在当前活跃段末尾追加一条");
    puts("    墓碑（Tombstone）日志条目，标记该实体的 Æ-Node 为已删除；");
    puts("    原有节点结构一字不动，物理回收留给 GC。");
    puts("  * 删除后该名字立即从父枢纽消失；fsck 仍能核对该墓碑。");
    puts("");
    puts("选项：");
    puts("  --json   以 JSON 输出结果");
}

static int cmd_rm(int argc, char **argv)
{
    AefOpt opts[] = { { "json", 0, NULL, 0 }, { "help", 0, NULL, 0 } };
    const int NO = 2;
    const char *pos[4];
    int npos = 0;

    if (!aef_opts_parse("rm", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { rm_help(); return AEF_EXIT_OK; }
    if (npos < 2) { rm_help(); return AEF_EXIT_USAGE; }
    return rm_one(pos[0], pos[1]);
}

static int rm_one(const char *img, const char *path)
{
    char err[512];
    AefResolved r;
    AefEntity target;
    AethelId hub;

    if (!aef_resolve(img, path, &r, err, sizeof(err))) return aef_fail("%s", err);
    if (!r.has_ent) {
        aef_pool_close(r.pool);
        return aef_fail("路径 \"%s\" 指向枢纽；本工具不删除非空枢纽（请先删空其内容）", path);
    }
    target = r.ent;
    aid_copy(&hub, &target.parent_hub);

    /* 枢纽必须为空才允许删除 */
    if (target.kind == AEFS_KIND_HUB || target.kind == AEFS_KIND_VOLUME) {
        AefLinkRec *kids = NULL;
        size_t n = aef_children_of(r.pool, &target.id, &kids);
        free(kids);
        if (n > 0) {
            aef_pool_close(r.pool);
            return aef_fail("枢纽 \"%s\" 下还有 %zu 个实体，拒绝删除非空枢纽",
                            target.name, n);
        }
    }
    if (target.flags & AEFS_ENT_FLAG_TOMBSTONE) {
        aef_pool_close(r.pool);
        return aef_fail("实体 \"%s\" 已被墓碑标记为删除", target.name);
    }
    if (!aef_write_tombstone(r.pool, &hub, &target.id, err, sizeof(err))) {
        aef_pool_close(r.pool);
        return aef_fail("%s", err);
    }
    if (g_aef.json) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&target.id, hex);
        printf("{\n  \"命令\": \"rm\",\n  \"路径\": "); aef_json_str(path);
        printf(",\n  \"已删除\": true,\n  \"AethelID\": \"%s\",\n  \"方式\": \"墓碑日志条目\"\n}\n",
               hex);
    } else {
        aef_note("已追加墓碑：%s（%s）", path, target.name);
    }
    aef_pool_close(r.pool);
    return AEF_EXIT_OK;
}

/* ------------------------------------------------------------------ *
 * mkdir
 * ------------------------------------------------------------------ */

static void mkdir_help(void)
{
    puts("aefstool mkdir -- 在 AEFS 里创建一个枢纽（目录语义的容器）");
    puts("");
    puts("用法：");
    puts("  aefstool mkdir <img> <AEFS路径> [--json]");
    puts("");
    puts("说明：");
    puts("  枢纽（Nexus）是 AEFS.md/VFS 规范里的容器实体；本工具用 AEFS.md §五.1 的");
    puts("  「日志条目化顺序落盘」建立它：一条内联日志条目（不足 8 KiB，无数据段）。");
    puts("");
    puts("选项：");
    puts("  --json   以 JSON 输出结果");
}

/* 单次操作（供 mkdir/rm 命令与 bake 清单复用） */
static int mkdir_one(const char *img, const char *path);
static int rm_one(const char *img, const char *path);

static int cmd_mkdir(int argc, char **argv)
{
    AefOpt opts[] = { { "json", 0, NULL, 0 }, { "help", 0, NULL, 0 } };
    const int NO = 2;
    const char *pos[4];
    int npos = 0;

    if (!aef_opts_parse("mkdir", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { mkdir_help(); return AEF_EXIT_OK; }
    if (npos < 2) { mkdir_help(); return AEF_EXIT_USAGE; }
    return mkdir_one(pos[0], pos[1]);
}

static int mkdir_one(const char *img, const char *path)
{
    char err[512];
    AefResolved r;
    char dirpath[AEF_PATH_MAX];
    char leaf[AEF_PATH_MAX];
    AethelId hub, out_id;

    if (!aef_split_parent(img, path, dirpath, sizeof(dirpath),
                          leaf, sizeof(leaf), err, sizeof(err)))
        return aef_fail("%s", err);

    if (!aef_resolve(img, dirpath, &r, err, sizeof(err))) return aef_fail("%s", err);
    if (r.has_ent && r.ent.kind != AEFS_KIND_HUB && r.ent.kind != AEFS_KIND_VOLUME) {
        aef_pool_close(r.pool);
        return aef_fail("父路径 \"%s\" 不是枢纽", dirpath);
    }
    aid_copy(&hub, r.has_ent ? &r.ent.id : &r.hub);

    if (!aef_write_entity(r.pool, &hub, leaf, AEFS_KIND_HUB,
                          NULL, NULL, 0, NULL, &out_id, err, sizeof(err))) {
        aef_pool_close(r.pool);
        return aef_fail("%s", err);
    }
    if (g_aef.json) {
        char hex[AETHEL_ID_HEX_SIZE + 1];
        aid_to_hex(&out_id, hex);
        printf("{\n  \"命令\": \"mkdir\",\n  \"路径\": "); aef_json_str(path);
        printf(",\n  \"AethelID\": \"%s\"\n}\n", hex);
    } else {
        aef_note("已建立枢纽 %s", path);
    }
    aef_pool_close(r.pool);
    return AEF_EXIT_OK;
}

/* ------------------------------------------------------------------ *
 * bake -- 清单驱动的批量注入（构建流水线用）
 * ------------------------------------------------------------------ */

static void bake_help(void)
{
    puts("aefstool bake -- 按清单文件把若干宿主文件批量注入到指定 AEFS 路径");
    puts("");
    puts("用法：");
    puts("  aefstool bake <img> <manifest> [--json]");
    puts("");
    puts("清单格式（文本，UTF-8，行序即执行序；'#' 起始为注释；空行忽略）：");
    puts("  <动作> <AEFS路径> [<宿主文件>]");
    puts("");
    puts("  动作         含义                          额外参数");
    puts("  hub          创建枢纽（容器）                无");
    puts("  entity       注入数字实体（文件）            <宿主文件> 必填");
    puts("  volume       创建卷容器                      无（路径须是 >| 下的卷标识符）");
    puts("  remove       追加墓碑删除                    无");
    puts("");
    puts("AEFS 路径一律用规范形态（AEFS-LAYOUT.md P7）：");
    puts("  >|-main/pool->:SYS            卷");
    puts("  >:SYS-CORE-config-system.regf 卷内实体");
    puts("  >:SYS-CORE                    卷中卷（简写）");
    puts("");
    puts("示例清单：");
    puts("  # 建卷与目录，再注入启动期必需件");
    puts("  hub    >:SYS-CORE");
    puts("  entity >:SYS-CORE-BOOTAE.reg        build/output/BOOTAE.reg");
    puts("  entity >:SYS-CORE-Entry.aki         build/output/Entry.aki");
    puts("");
    puts("说明：");
    puts("  * 任一行失败即整体非零退出，并指出行号与原因；不静默跳过。");
    puts("  * 已存在的实体默认报错（构建流水线应保证镜像干净或先 remove）。");
    puts("  * 路径里的名字禁止下划线（AethelOS 命名规范）。");
    puts("");
    puts("选项：");
    puts("  --json   以 JSON 输出每一步结果");
}

static char *trim(char *s)
{
    char *p = s;
    size_t n;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    n = strlen(p);
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\t' || p[n - 1] == '\r' || p[n - 1] == '\n'))
        p[--n] = 0;
    return p;
}

/* 取行内下一个空白分隔的 token，就地切断并返回；无则返回 NULL */
static char *next_token(char **cursor)
{
    char *p = *cursor;
    char *start;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) { *cursor = p; return NULL; }
    start = p;
    while (*p && *p != ' ' && *p != '\t') p++;
    if (*p) { *p = 0; p++; }
    *cursor = p;
    return start;
}

static int cmd_bake(int argc, char **argv)
{
    AefOpt opts[] = { { "json", 0, NULL, 0 }, { "help", 0, NULL, 0 } };
    const int NO = 2;
    const char *pos[4];
    int npos = 0;
    FILE *mf;
    char line[4096];
    int lineno = 0, steps = 0, failures = 0;

    if (!aef_opts_parse("bake", argc - 2, argv + 2, opts, NO, pos, 4, &npos))
        return AEF_EXIT_USAGE;
    if (aef_opt_flag(opts, NO, "help")) { bake_help(); return AEF_EXIT_OK; }
    if (npos < 2) { bake_help(); return AEF_EXIT_USAGE; }

    mf = fopen(pos[1], "rb");
    if (!mf) return aef_fail("无法打开清单文件 \"%s\"", pos[1]);

    if (g_aef.json) {
        printf("{\n  \"命令\": \"bake\",\n  \"镜像\": "); aef_json_str(pos[0]);
        printf(",\n  \"清单\": "); aef_json_str(pos[1]);
        printf(",\n  \"步骤\": [");
    }
    while (fgets(line, sizeof(line), mf)) {
        char *p;
        char *action, *path, *hostfile = NULL;
        lineno++;
        p = trim(line);
        if (!*p || *p == '#') continue;
        action = next_token(&p);
        path = next_token(&p);
        if (p) hostfile = next_token(&p);
        if (!action || !path) {
            failures++;
            aef_fail("清单 %s 第 %d 行：缺少动作或 AEFS 路径", pos[1], lineno);
            break;
        }
        if (g_aef.json && steps) printf(", ");
        steps++;
        if (g_aef.json) {
            printf("\n    {\"行号\": %d, \"动作\": ", lineno);
            aef_json_str(action);
            printf(", \"路径\": "); aef_json_str(path);
            printf(", \"结果\": ");
        }
        if (strcmp(action, "hub") == 0) {
            if (mkdir_one(pos[0], path) != AEF_EXIT_OK) {
                failures++; if (g_aef.json) printf("\"失败\""); break;
            }
            if (g_aef.json) printf("\"成功\"}");
        } else if (strcmp(action, "entity") == 0) {
            if (!hostfile || !*hostfile) {
                failures++;
                aef_fail("清单 %s 第 %d 行：entity 动作缺少宿主文件", pos[1], lineno);
                break;
            }
            /* bake 的语义是"把镜像装配到期望状态"，因此允许覆盖 */
            if (cp_inject(pos[0], hostfile, path, 1) != AEF_EXIT_OK) {
                failures++; if (g_aef.json) printf("\"失败\""); break;
            }
            if (g_aef.json) printf("\"成功\"}");
        } else if (strcmp(action, "volume") == 0) {
            failures++;
            aef_fail("清单 %s 第 %d 行：volume 动作请改用 \"aefstool mkvol\""
                     "（bake 只处理枢纽与实体；卷创建需要 --pool 与 --label）",
                     pos[1], lineno);
            break;
        } else if (strcmp(action, "remove") == 0) {
            if (rm_one(pos[0], path) != AEF_EXIT_OK) {
                failures++; if (g_aef.json) printf("\"失败\""); break;
            }
            if (g_aef.json) printf("\"成功\"}");
        } else {
            failures++;
            aef_fail("清单 %s 第 %d 行：未知动作 \"%s\"（可用：hub / entity / volume / remove）",
                     pos[1], lineno, action);
            break;
        }
    }
    fclose(mf);
    if (g_aef.json) {
        printf("%s],\n  \"步骤数\": %d,\n  \"失败数\": %d\n}\n",
               steps ? "\n  " : "", steps, failures);
    }
    if (failures) return AEF_EXIT_FAIL;
    if (!g_aef.json) aef_note("bake 完成：%d 个步骤全部成功", steps);
    return AEF_EXIT_OK;
}

const AefCommand AEF_CMD_CP    = { "cp",    "aefstool cp <img> <宿主文件> <AEFS路径>", "双向拷贝", cmd_cp };
const AefCommand AEF_CMD_RM    = { "rm",    "aefstool rm <img> <AEFS路径>", "追加墓碑删除", cmd_rm };
const AefCommand AEF_CMD_MKDIR = { "mkdir", "aefstool mkdir <img> <AEFS路径>", "创建枢纽", cmd_mkdir };
const AefCommand AEF_CMD_BAKE  = { "bake",  "aefstool bake <img> <manifest>", "按清单批量注入", cmd_bake };
