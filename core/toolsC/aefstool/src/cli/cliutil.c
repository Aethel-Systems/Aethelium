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
#include "cli/cliutil.h"

#include <string.h>

const char *aef_opt_get(const AefOpt *opts, int nopts, const char *name, int *present)
{
    int i;
    for (i = 0; i < nopts; i++) {
        if (strcmp(opts[i].name, name) == 0) {
            if (present) *present = opts[i].present;
            return opts[i].value;
        }
    }
    if (present) *present = 0;
    return NULL;
}

int aef_opt_flag(const AefOpt *opts, int nopts, const char *name)
{
    int present = 0;
    (void)aef_opt_get(opts, nopts, name, &present);
    return present;
}

u64 aef_opt_u64(const AefOpt *opts, int nopts, const char *name, u64 dflt, int *ok)
{
    int present = 0;
    const char *v = aef_opt_get(opts, nopts, name, &present);
    char *end = NULL;
    unsigned long long r;
    if (ok) *ok = 1;
    if (!present || !v) return dflt;
    r = strtoull(v, &end, 10);
    if (!end || *end != 0) {
        if (ok) *ok = 0;
        return dflt;
    }
    return (u64)r;
}

int aef_opts_parse(const char *cmd, int argc, char **argv,
                   AefOpt *opts, int nopts,
                   const char **pos, int max_pos, int *npos)
{
    int i;
    *npos = 0;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1] == '-') {
            const char *eq = strchr(a, '=');
            char key[128];
            const char *val = NULL;
            int j, matched = 0;
            if (eq) {
                size_t n = (size_t)(eq - a - 2);
                if (n >= sizeof(key)) n = sizeof(key) - 1;
                memcpy(key, a + 2, n);
                key[n] = 0;
                val = eq + 1;
            } else {
                size_t n = strlen(a + 2);
                if (n >= sizeof(key)) n = sizeof(key) - 1;
                memcpy(key, a + 2, n);
                key[n] = 0;
            }
            for (j = 0; j < nopts; j++) {
                if (strcmp(opts[j].name, key) != 0) continue;
                matched = 1;
                if (opts[j].has_value) {
                    if (!val) {
                        if (i + 1 >= argc) {
                            aef_fail("--%s 需要一个取值（如 --%s <值>）", key, key);
                            return 0;
                        }
                        val = argv[++i];
                    }
                    opts[j].value = val;
                } else if (val) {
                    aef_fail("--%s 不接受取值（实得 \"%s\"）", key, val);
                    return 0;
                }
                opts[j].present = 1;
                break;
            }
            if (!matched) {
                aef_fail("未知选项 \"--%s\"；运行 \"aefstool %s --help\" 查看可用选项",
                         key, cmd);
                return 0;
            }
        } else {
            if (*npos >= max_pos) {
                aef_fail("位置参数过多（上限 %d）；运行 \"aefstool %s --help\" 查看用法",
                         max_pos, cmd);
                return 0;
            }
            pos[(*npos)++] = a;
        }
    }
    return 1;
}

void aef_json_str(const char *s)
{
    putchar('"');
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"') fputs("\\\"", stdout);
        else if (c == '\\') fputs("\\\\", stdout);
        else if (c == '\n') fputs("\\n", stdout);
        else if (c == '\r') fputs("\\r", stdout);
        else if (c == '\t') fputs("\\t", stdout);
        else if (c < 0x20) printf("\\u%04X", c);
        else putchar(c);
    }
    putchar('"');
}

void aef_print_aid(const char *prefix, const AethelId *id)
{
    char hex[AETHEL_ID_HEX_SIZE + 1];
    char typ[AETHEL_ID_SIZE + 1];
    aid_to_hex(id, hex);
    aid_type_name(id, typ);
    if (g_aef.json) {
        printf("  \"%s\": ", prefix);
        aef_json_str(hex);
        if (typ[0]) { printf(",\n  \"%s/type\": ", prefix); aef_json_str(typ); printf("\n"); }
        else printf("\n");
    } else {
        if (typ[0]) printf("%-24s %s（类型形态）\n", prefix, typ);
        else        printf("%-24s %s\n", prefix, hex);
    }
}

/* 由已解析的路径构造"去掉后 n 段"的规范文本 */
static void path_prefix_text(const AefPath *ap, int keep_parts, char *out, size_t outlen)
{
    AefPath tmp = *ap;
    int i;
    tmp.part_count = keep_parts;
    for (i = keep_parts; i < ap->part_count; i++) tmp.parts[i][0] = 0;
    aef_path_canonical(&tmp, out, outlen);
}

/* 把 parts[from..] 用 '-' 拼接成一个名字 */
static int join_parts(const AefPath *ap, int from, char *out, size_t outlen)
{
    size_t off = 0;
    int k;
    out[0] = 0;
    for (k = from; k < ap->part_count; k++) {
        size_t dl = strlen(ap->parts[k]);
        if (off + dl + 2 >= outlen) return 0;
        if (k > from) out[off++] = '-';
        memcpy(out + off, ap->parts[k], dl);
        off += dl;
        out[off] = 0;
    }
    return 1;
}

int aef_split_parent(const char *img, const char *path,
                     char *parent_out, size_t parent_len,
                     char *leaf_out, size_t leaf_len,
                     char *err, size_t errlen)
{
    AefPath ap;
    int k;
    char e2[512];

    if (!aef_path_parse(path, &ap, e2, sizeof(e2))) {
        snprintf(err, errlen, "%s", e2);
        return 0;
    }
    if (ap.part_count < 1) {
        snprintf(err, errlen, "路径 \"%s\" 没有指名实体（最后一段必须是实体名）", path);
        return 0;
    }
    /* 从最长前缀往回找第一个"能解析成枢纽"的前缀 */
    for (k = ap.part_count - 1; k >= 0; k--) {
        char cand[AEF_PATH_MAX];
        AefResolved r;
        int is_hub;

        if (k == 0) {
            /* 前缀为空：父枢纽就是卷根（或池根） */
            if (ap.has_pool) snprintf(cand, sizeof(cand), ">|-%s", ap.pool);
            else cand[0] = 0;
            if (ap.has_vol) {
                char volpart[AEF_PATH_MAX];
                snprintf(volpart, sizeof(volpart), "%s:%s",
                         ap.has_pool ? "->" : "", ap.vol);
                if (ap.has_pool) snprintf(cand, sizeof(cand), ">|-%s->:%s", ap.pool, ap.vol);
                else snprintf(cand, sizeof(cand), ">:%s", ap.vol);
                (void)volpart;
            }
        } else {
            path_prefix_text(&ap, k, cand, sizeof(cand));
        }
        if (!cand[0]) continue;
        if (!aef_resolve(img, cand, &r, e2, sizeof(e2))) continue;
        /* 前缀必须是卷根或枢纽/卷，才算合法的父 */
        is_hub = (!r.has_ent) || r.ent.kind == AEFS_KIND_HUB || r.ent.kind == AEFS_KIND_VOLUME;
        aef_pool_close(r.pool);
        if (!is_hub) continue;
        if (!join_parts(&ap, k, leaf_out, leaf_len)) {
            snprintf(err, errlen, "末级实体名过长");
            return 0;
        }
        if (!aef_path_check_name(leaf_out, err, errlen)) return 0;
        if (k == 0) {
            /* 父枢纽路径 = 卷根（或池根）：用池+卷表达 */
            if (ap.has_pool && ap.has_vol) snprintf(cand, sizeof(cand), ">|-%s->:%s", ap.pool, ap.vol);
            else if (ap.has_vol) snprintf(cand, sizeof(cand), ">:%s", ap.vol);
            else if (ap.has_pool) snprintf(cand, sizeof(cand), ">|-%s", ap.pool);
        }
        snprintf(parent_out, parent_len, "%s", cand);
        return 1;
    }
    snprintf(err, errlen,
             "无法从 \"%s\" 分离出父枢纽：路径上没有任何一段能解析成枢纽", path);
    return 0;
}

int aef_load_geometry(const char *img, Image **im_out, DiskGeom *g_out,
                      AdlHeader *hdr_out, char *err, size_t errlen)
{
    Image *im = img_open(img, 0);
    char e2[512];
    if (!im) {
        snprintf(err, errlen, "无法打开镜像 \"%s\"", img);
        return 0;
    }
    /* M 的权威来源是主 GPT 头的 AlternateLBA，因此与 format 时用的 ESP 大小无关 */
    if (!geom_detect_from_gpt(im, g_out, e2, sizeof(e2))) {
        snprintf(err, errlen, "%s", e2);
        img_close(im);
        return 0;
    }
    if (!adl_read_header_at(im, g_out->adl_primary_header, hdr_out, e2, sizeof(e2))) {
        snprintf(err, errlen, "LBA %llu 处的主 ADL 头部不可用：%s",
                 (unsigned long long)g_out->adl_primary_header, e2);
        img_close(im);
        return 0;
    }
    *im_out = im;
    return 1;
}

AefPool *aef_open_pool_or_die(const char *img, const char *pool_label,
                              char *err, size_t errlen)
{
    return aef_pool_open(img, pool_label, err, errlen);
}

/* ------------------------------------------------------------------ *
 * 路径解析
 * ------------------------------------------------------------------ */

int aef_resolve(const char *img, const char *path, AefResolved *r,
                char *err, size_t errlen)
{
    AefPath ap;
    char e2[512];
    AefPool *p;

    memset(r, 0, sizeof(*r));
    if (!aef_path_parse(path, &ap, e2, sizeof(e2))) {
        snprintf(err, errlen, "%s", e2);
        return 0;
    }
    if (!ap.has_pool) {
        /* 简写形态 >:SYS-... ：池取镜像上的第一个 AEFS/POOL */
        p = aef_pool_open(img, NULL, e2, sizeof(e2));
        if (!p) {
            snprintf(err, errlen, "路径 \"%s\" 未指明存储池，且无法自动选定：%s",
                     path, e2);
            return 0;
        }
    } else if (strncmp(ap.pool, "id:", 3) == 0) {
        /* 以池 AethelID 游走：本工具只支持按标签打开镜像上的池，
         * 因此先按标签打开后再核对身份 */
        AethelId want;
        p = aef_pool_open(img, NULL, e2, sizeof(e2));
        if (!p) {
            snprintf(err, errlen, "无法打开镜像上的存储池：%s", e2);
            return 0;
        }
        if (!aid_from_hex(&want, ap.pool + 3)) {
            aef_pool_close(p);
            snprintf(err, errlen, "池 AethelID 形态非法：\"%s\"", ap.pool + 3);
            return 0;
        }
        if (!aid_equal(&want, &p->pool_id)) {
            char hex[AETHEL_ID_HEX_SIZE + 1];
            aid_to_hex(&p->pool_id, hex);
            aef_pool_close(p);
            snprintf(err, errlen, "镜像上没有 AethelID 为 %s 的池（实为 %s）",
                     ap.pool + 3, hex);
            return 0;
        }
    } else {
        p = aef_pool_open(img, ap.pool, e2, sizeof(e2));
        if (!p) {
            snprintf(err, errlen, "%s", e2);
            return 0;
        }
    }
    r->pool = p;

    if (ap.has_vol) {
        AefVolumeRec *v = aef_volume_by_label(p, ap.vol);
        if (!v) {
            aef_pool_close(p);
            r->pool = NULL;
            snprintf(err, errlen, "池 \"%s\" 内不存在标签为 \"%s\" 的卷",
                     p->pool_label, ap.vol);
            return 0;
        }
        r->vol = *v;
        r->has_vol = 1;
        aid_copy(&r->hub, &v->id);
        snprintf(r->hub_label, sizeof(r->hub_label), "%s", v->label);
    } else {
        aid_copy(&r->hub, &p->root_hub_id);
        snprintf(r->hub_label, sizeof(r->hub_label), "%s", p->pool_label);
    }

    /* 卷内层级游走
     *
     * GAP/LAYOUT：'-' 同时是"推进符"和"名字里的普通字符"（AEFS.md:149 的
     * Documents-report.txt 与 AEFS-LAYOUT.md P12 的 config-system.regf 都是
     * 含 '-' 的名字）。纯语法无法消歧，因此解析采取：
     *   1) 从左到右尽量把每一段当作枢纽下沉；
     *   2) 当某一段在当前枢纽下找不到、或它已经不是枢纽时，
     *      把"从该段起的剩余部分用 '-' 重新拼接"当成一个实体名再查一次。
     * 两步都不成立才判为"找不到"，绝不静默。 */
    {
        int i = 0;
        while (i < ap.part_count) {
            AefLinkRec *l = aef_link_by_name(p, &r->hub, ap.parts[i]);
            AefEntity *e;
            char hex[AETHEL_ID_HEX_SIZE + 1];

            if (!l) {
                /* 2) 剩余部分拼成一个名字再查（处理名字里含 '-' 的形态） */
                char joined[AEF_PATH_MAX];
                size_t off = 0;
                int k;
                joined[0] = 0;
                for (k = i; k < ap.part_count; k++) {
                    size_t need = strlen(ap.parts[k]) + (k > i ? 1 : 0);
                    if (off + need + 1 >= sizeof(joined)) {
                        snprintf(err, errlen, "拼接后的实体名超过 %d 字节", AEF_PATH_MAX - 1);
                        aef_pool_close(p);
                        r->pool = NULL;
                        return 0;
                    }
                    if (k > i) joined[off++] = '-';
                    memcpy(joined + off, ap.parts[k], strlen(ap.parts[k]));
                    off += strlen(ap.parts[k]);
                    joined[off] = 0;
                }
                if (!aef_path_check_name(joined, err, errlen)) {
                    aef_pool_close(p);
                    r->pool = NULL;
                    return 0;
                }
                l = aef_link_by_name(p, &r->hub, joined);
                if (l) {
                    e = aef_entity_by_id(p, &l->child);
                    if (!e) {
                        aid_to_hex(&l->child, hex);
                        snprintf(err, errlen,
                                 "连接 \"%s\" 指向的实体 %s 在池内没有记录"
                                 "（介质不一致，请运行 fsck）", joined, hex);
                        aef_pool_close(p);
                        r->pool = NULL;
                        return 0;
                    }
                    r->ent = *e;
                    r->has_ent = 1;
                    break;
                }
                snprintf(err, errlen, "在 \"%s\" 之下找不到名为 \"%s\" 的实体",
                         r->hub_label, ap.parts[i]);
                aef_pool_close(p);
                r->pool = NULL;
                return 0;
            }
            e = aef_entity_by_id(p, &l->child);
            if (!e) {
                aid_to_hex(&l->child, hex);
                snprintf(err, errlen,
                         "连接 \"%s\" 指向的实体 %s 在池内没有记录（介质不一致，请运行 fsck）",
                         ap.parts[i], hex);
                aef_pool_close(p);
                r->pool = NULL;
                return 0;
            }
            if (i + 1 < ap.part_count &&
                (e->kind == AEFS_KIND_HUB || e->kind == AEFS_KIND_VOLUME)) {
                aid_copy(&r->hub, &e->id);
                snprintf(r->hub_label, sizeof(r->hub_label), "%s", e->name);
                i++;
                continue;
            }
            r->ent = *e;
            r->has_ent = 1;
            break;
        }
    }
    return 1;
}
