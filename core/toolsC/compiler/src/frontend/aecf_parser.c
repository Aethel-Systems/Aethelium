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

#include "aecf_parser.h"
#include "unix_strike.h" /* 融合罢工检测系统 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#ifdef _WIN32
#include <windows.h>
#endif

typedef enum {
    SEC_NONE,
    SEC_BASIC,
    SEC_PROJECT,
    SEC_EXPAND,
    SEC_WEAVE,
    SEC_LIBRARY,
    SEC_AECB,
    SEC_EXTERNAL,
    SEC_BUILD
} SectionType;

typedef enum {
    STATE_EXPECT_ANY,
    STATE_EXPECT_VALUE
} ParserState;

/* AECF 配置文件罢工自毁程序 */
static void aecf_strike_on_invalid_paradigm(const char *offender, int line, const char *reason, const char *correction) {
    fprintf(stderr, "\n");
    fprintf(stderr, "================================================================================\n");
    fprintf(stderr, "[COMPILER STRIKE] 编译器拒绝工作 (AECF 配置文件违规)\n");
    fprintf(stderr, "================================================================================\n");
    fprintf(stderr, "违规类型: AECF 配置文件参数污染\n");
    fprintf(stderr, "检测位置: 在配置文件第 %d 行\n", line);
    fprintf(stderr, "违规特征: '%s'\n", offender);
    fprintf(stderr, "罢工理由: %s\n", reason);
    fprintf(stderr, "修正方案: %s\n", correction);
    fprintf(stderr, "================================================================================\n");
    fprintf(stderr, "返回码: %d\n", COMPILER_STRIKE_CODE);
    fprintf(stderr, "范式壁垒，从编译器配置开始。\n");
    fprintf(stderr, "================================================================================\n\n");
    exit(COMPILER_STRIKE_CODE);
}

static char *trim_whitespace(char *str) {
    char *end;
    if (!str) return NULL;
    while (isspace((unsigned char)*str)) str++;
    if (*str == 0) return str;
    end = str + strlen(str) - 1;
    while (end > str && isspace((unsigned char)*end)) end--;
    end[1] = '\0';
    return str;
}

static char *extract_bracketed_value(char *str) {
    str = trim_whitespace(str);
    if (!str) return NULL;
    size_t len = strlen(str);
    if (len >= 2 && str[0] == '[' && str[len - 1] == ']') {
        str[len - 1] = '\0';
        return trim_whitespace(str + 1);
    }
    return str;
}

static void strip_comments(char *line) {
    char *p;
    if (!line) return;
    /* Only a comment at line start or after whitespace; paths may contain //. */
    for (p = line; (p = strstr(p, "//")) != NULL; p += 2) {
        if (p == line || isspace((unsigned char)p[-1])) { *p = '\0'; return; }
    }
}

static int aecf_path_is_url(const char *s) {
    if (!s) return 0;
    if (strstr(s, "://") != NULL) return 1;
    if (strncmp(s, "git@", 4) == 0) return 1;
    if (strncmp(s, "ssh:", 4) == 0) return 1;
    return 0;
}

static int aecf_path_is_absolute(const char *s) {
    if (!s || !s[0]) return 0;
    if (s[0] == '/' || s[0] == '\\') return 1;
    if (isalpha((unsigned char)s[0]) && s[1] == ':') return 1;
    return 0;
}

char *aecf_translate_path_at(const char *raw_path, const char *base_dir) {
    char tmp[4096];
    char joined[8192];
    const char *rest = NULL;
    size_t n = 0, i;
    if (!raw_path) return NULL;
    tmp[0] = '\0';

    if (strncmp(raw_path, ">:home-", 7) == 0) {
        const char *home = getenv("HOME");
        if (!home) home = getenv("USERPROFILE");
        if (!home) home = ".";
        snprintf(tmp, sizeof(tmp), "%s/", home);
        rest = raw_path + 7;
    } else if (strncmp(raw_path, ">|-", 3) == 0) {
#ifdef _WIN32
        snprintf(tmp, sizeof(tmp), "C:/");
#else
        snprintf(tmp, sizeof(tmp), "/");
#endif
        rest = raw_path + 3;
    } else if (strncmp(raw_path, ">:", 2) == 0) {
        rest = raw_path + 2;
    } else {
        if (aecf_path_is_url(raw_path) || aecf_path_is_absolute(raw_path)) {
            char *out = strdup(raw_path);
            return out;
        }
        if (base_dir && base_dir[0]) {
            snprintf(joined, sizeof(joined), "%s/%s", base_dir, raw_path);
            return strdup(joined);
        }
        return strdup(raw_path);
    }

    n = strlen(tmp);
    for (i = 0; rest[i] != '\0' && n + 1 < sizeof(tmp); i++) {
        tmp[n++] = (rest[i] == '-') ? '/' : rest[i];
    }
    tmp[n] = '\0';
    if (tmp[0] == '/' || aecf_path_is_absolute(tmp)) {
        return strdup(tmp);
    }
    if (base_dir && base_dir[0]) {
        snprintf(joined, sizeof(joined), "%s/%s", base_dir, tmp);
        return strdup(joined);
    }
    return strdup(tmp);
}

char *aecf_translate_path(const char *raw_path) {
    return aecf_translate_path_at(raw_path, NULL);
}

static void config_named_add(char ***names, char ***values, int *count, int *cap,
                             const char *name, const char *value) {
    int i;
    for (i = 0; i < *count; i++) {
        if (strcasecmp((*names)[i], name) == 0) {
            fprintf(stderr, "[AECF] Error: duplicate declaration '%s'\n", name);
            exit(1);
        }
    }
    if (*count >= *cap) {
        int next = *cap ? *cap * 2 : 8;
        char **nn = (char **)realloc(*names, (size_t)next * sizeof(char *));
        char **nv = (char **)realloc(*values, (size_t)next * sizeof(char *));
        if (!nn || !nv) {
            fprintf(stderr, "[FATAL] Out of memory extending AECF table\n");
            exit(1);
        }
        *names = nn;
        *values = nv;
        *cap = next;
    }
    (*names)[*count] = strdup(name);
    (*values)[*count] = strdup(value);
    if (!(*names)[*count] || !(*values)[*count]) {
        fprintf(stderr, "[FATAL] Out of memory storing AECF declaration\n");
        exit(1);
    }
    (*count)++;
}

void aecf_config_init(AecfConfig *config) {
    memset(config, 0, sizeof(AecfConfig));
    config->input_capacity = 32;
    config->input_files = malloc(sizeof(char*) * config->input_capacity);
    if (!config->input_files) {
        fprintf(stderr, "[FATAL] Out of memory initializing AECF config\n");
        exit(1);
    }
    config->opt_level = -1;
    /* E-0.4: -1 means "not given by the manifest" for the .srv inputs, so the
     * command line (or the documented default) can still win. */
    config->srv_privilege_level = -1;
    config->srv_mode_behavior = -1;
    config->aecb_capacity = 0;
    config->external_capacity = 0;
    config->active_build = NULL;
}

void aecf_config_destroy(AecfConfig *config) {
    if (!config) return;
    free(config->target_format);
    free(config->version);
    free(config->output_file);
    for (int i = 0; i < config->input_count; i++) {
        free(config->input_files[i]);
    }
    free(config->input_files);
    free(config->icon_path);
    free(config->isa);
    free(config->mode);
    free(config->lib_model);
    free(config->srv_domain);
    free(config->srv_function);
    free(config->weave_blueprint);
    free(config->config_dir);
    for (int i = 0; i < config->aecb_count; i++) {
        free(config->aecb_names[i]);
        free(config->aecb_paths[i]);
    }
    free(config->aecb_names);
    free(config->aecb_paths);
    for (int i = 0; i < config->external_count; i++) {
        free(config->external_names[i]);
        free(config->external_urls[i]);
    }
    free(config->external_names);
    free(config->external_urls);
    for (int i = 0; i < config->build_count; i++) {
        AecfBuildProfile *b = config->builds[i];
        if (!b) continue;
        free(b->name);
        free(b->format);
        free(b->output);
        free(b->isa);
        free(b->mode);
        free(b->blueprint);
        for (int j = 0; j < b->input_count; j++) free(b->inputs[j]);
        free(b->inputs);
        free(b);
    }
    free(config->builds);
}


static AecfBuildProfile *build_profile_new(AecfConfig *config, const char *name) {
    AecfBuildProfile *b;
    int i;
    if (!config || !name || !name[0]) return NULL;
    for (i = 0; i < config->build_count; i++) {
        if (config->builds[i] && strcasecmp(config->builds[i]->name, name) == 0) {
            fprintf(stderr, "[AECF] Error: duplicate build profile '%s'\n", name);
            exit(1);
        }
    }
    if (config->build_count >= config->build_capacity) {
        int next = config->build_capacity ? config->build_capacity * 2 : 8;
        AecfBuildProfile **nb = (AecfBuildProfile **)realloc(
            config->builds, (size_t)next * sizeof(AecfBuildProfile *));
        if (!nb) {
            fprintf(stderr, "[FATAL] Out of memory extending build profiles\n");
            exit(1);
        }
        config->builds = nb;
        config->build_capacity = next;
    }
    b = (AecfBuildProfile *)calloc(1, sizeof(*b));
    if (!b) {
        fprintf(stderr, "[FATAL] Out of memory creating build profile\n");
        exit(1);
    }
    b->name = strdup(name);
    b->opt_level = -1;
    config->builds[config->build_count++] = b;
    return b;
}

static void build_profile_add_input(AecfBuildProfile *b, const char *path) {
    if (!b || !path) return;
    if (b->input_count >= b->input_capacity) {
        int next = b->input_capacity ? b->input_capacity * 2 : 4;
        char **ni = (char **)realloc(b->inputs, (size_t)next * sizeof(char *));
        if (!ni) {
            fprintf(stderr, "[FATAL] Out of memory extending build inputs\n");
            exit(1);
        }
        b->inputs = ni;
        b->input_capacity = next;
    }
    b->inputs[b->input_count++] = strdup(path);
}

static void process_key_value(SectionType current_section, const char *k, const char *v, AecfConfig *config, int line) {
    char keybuf[256];
    if (!k || !v) return;
    /* AECF keys are written `[Key]`; the root-level scanner preserves the
     * brackets, so normalize here.  Without this, every bracketed key was
     * silently ignored (including Output/Version and the new Blueprint). */
    if (k[0] == '[') {
        const char *close = strchr(k, ']');
        size_t n = close ? (size_t)(close - k - 1) : strlen(k + 1);
        if (n >= sizeof(keybuf)) n = sizeof(keybuf) - 1;
        memcpy(keybuf, k + 1, n);
        keybuf[n] = '\0';
        k = keybuf;
    }

    /* 检查键和值中是否包含下划线，彻底清洗不合规命名 */
    if (strchr(k, '_') != NULL) {
        aecf_strike_on_invalid_paradigm(k, line,
            "Identifiers containing underscores are strictly prohibited in AethelOS.",
            "Use leaning-tower slash paths (e.g. machine-bits instead of machine_bits).");
    }

    if (current_section == SEC_BASIC) {
        if (strcasecmp(k, "Version") == 0) {
            free(config->version);
            config->version = strdup(v);
        } else if (strcasecmp(k, "Output") == 0) {
            char *trans = aecf_translate_path_at(v, config->config_dir);
            free(config->output_file);
            config->output_file = trans ? trans : strdup(v);
        }
    } else if (current_section == SEC_PROJECT) {
        if (strcasecmp(k, "ico") == 0) {
            char *trans = aecf_translate_path_at(v, config->config_dir);
            free(config->icon_path);
            config->icon_path = trans ? trans : strdup(v);
        }
    } else if (current_section == SEC_LIBRARY) {
        if (strcasecmp(k, "lib") == 0) {
            if (strcasecmp(v, "yes") == 0 || strcasecmp(v, "true") == 0) {
                config->use_lib = 1;
            }
        } else if (strcasecmp(k, "model") == 0) {
            free(config->lib_model);
            config->lib_model = strdup(v);
        }
    } else if (current_section == SEC_WEAVE) {
        if (strcasecmp(k, "Blueprint") == 0) {
            char *trans = aecf_translate_path_at(v, config->config_dir);
            free(config->weave_blueprint);
            config->weave_blueprint = trans ? trans : strdup(v);
        }
    } else if (current_section == SEC_AECB) {
        char *trans = aecf_translate_path_at(v, config->config_dir);
        char *path = trans ? trans : strdup(v);
        if (!path) {
            fprintf(stderr, "[FATAL] Out of memory storing [AECB] entry\n");
            exit(1);
        }
        {
            FILE *probe = fopen(path, "rb");
            if (!probe) {
                fprintf(stderr, "[AECF] Error: [AECB] '%s' points to unreadable file '%s'\n",
                        k, path);
                free(path);
                exit(1);
            }
            fclose(probe);
        }
        config_named_add(&config->aecb_names, &config->aecb_paths,
                         &config->aecb_count, &config->aecb_capacity, k, path);
        free(path);
    } else if (current_section == SEC_EXTERNAL) {
        if (aecf_path_is_url(v)) {
            config_named_add(&config->external_names, &config->external_urls,
                             &config->external_count, &config->external_capacity, k, v);
        } else {
            char *trans = aecf_translate_path_at(v, config->config_dir);
            char *path = trans ? trans : strdup(v);
            if (!path) {
                fprintf(stderr, "[FATAL] Out of memory storing [External] entry\n");
                exit(1);
            }
            config_named_add(&config->external_names, &config->external_urls,
                             &config->external_count, &config->external_capacity, k, path);
            free(path);
        }
    } else if (current_section == SEC_BUILD) {
        AecfBuildProfile *b = config->active_build;
        if (!b) {
            fprintf(stderr, "[AECF] Error: build key '%s' outside a [Build/...] section\n", k);
            exit(1);
        }
        if (strcasecmp(k, "Format") == 0 || strcasecmp(k, "Emit") == 0 ||
            strcasecmp(k, "Target-Format") == 0) {
            char *trans = strdup(v);
            free(b->format);
            b->format = trans;
        } else if (strcasecmp(k, "Output") == 0) {
            char *trans = aecf_translate_path_at(v, config->config_dir);
            free(b->output);
            b->output = trans ? trans : strdup(v);
        } else if (strcasecmp(k, "File") == 0 || strcasecmp(k, "Input") == 0) {
            char *trans = aecf_translate_path_at(v, config->config_dir);
            build_profile_add_input(b, trans ? trans : v);
            free(trans);
        } else if (strcasecmp(k, "Isa") == 0) {
            free(b->isa);
            b->isa = strdup(v);
        } else if (strcasecmp(k, "Machine/Bits") == 0) {
            b->machine_bits = atoi(v);
        } else if (strcasecmp(k, "Mode") == 0) {
            free(b->mode);
            b->mode = strdup(v);
        } else if (strcasecmp(k, "Optimize") == 0) {
            b->opt_level = atoi(v);
        } else if (strcasecmp(k, "Blueprint") == 0) {
            char *trans = aecf_translate_path_at(v, config->config_dir);
            free(b->blueprint);
            b->blueprint = trans ? trans : strdup(v);
        } else {
            fprintf(stderr, "[AECF] Error: unknown [Build] key '%s'\n", k);
            exit(1);
        }
    } else if (current_section == SEC_EXPAND) {
        if (strcasecmp(k, "isa") == 0) config->isa = strdup(v);
        else if (strcasecmp(k, "machine/bits") == 0) config->machine_bits = atoi(v);
        else if (strcasecmp(k, "mode") == 0) config->mode = strdup(v);
        else if (strcasecmp(k, "optimize") == 0) config->opt_level = atoi(v);
        else if (strcasecmp(k, "bin/flat") == 0 || strcasecmp(k, "bin-flat") == 0) config->bin_flat = (strcasecmp(v, "true") == 0 || strcmp(v, "1") == 0);
        else if (strcasecmp(k, "freestanding") == 0) config->freestanding = (strcasecmp(v, "true") == 0 || strcmp(v, "1") == 0);
        else if (strcasecmp(k, "rom") == 0) config->rom_mode = (strcasecmp(v, "true") == 0 || strcmp(v, "1") == 0);
        /* E-0.4：.srv 的真实输入（缺任一项 → 生成器显式报错，不写占位） */
        else if (strcasecmp(k, "srv/domain") == 0) config->srv_domain = strdup(v);
        else if (strcasecmp(k, "srv/function") == 0) config->srv_function = strdup(v);
        else if (strcasecmp(k, "srv/sip-policy") == 0) {
            config->srv_sip_policy = strtoull(v, NULL, 0);
            config->has_srv_sip_policy = 1;
        }
        else if (strcasecmp(k, "srv/privilege") == 0) config->srv_privilege_level = atoi(v);
        else if (strcasecmp(k, "srv/mode") == 0) config->srv_mode_behavior = atoi(v);
    }
}

int aecf_parse_file(const char *filename, AecfConfig *config) {
    FILE *f;
    {
        char resolved[4096];
        char dirbuf[4096];
#ifdef _WIN32
        if (_fullpath(resolved, filename, sizeof(resolved))) {
            snprintf(dirbuf, sizeof(dirbuf), "%s", resolved);
        } else {
            snprintf(dirbuf, sizeof(dirbuf), "%s", filename);
        }
#else
        if (realpath(filename, resolved)) {
            snprintf(dirbuf, sizeof(dirbuf), "%s", resolved);
        } else {
            snprintf(dirbuf, sizeof(dirbuf), "%s", filename);
        }
#endif
        {
            char *slash = strrchr(dirbuf, '/');
            char *backslash = strrchr(dirbuf, '\\');
            if (backslash && (!slash || backslash > slash)) slash = backslash;
            if (slash) {
                if (slash == dirbuf) dirbuf[1] = '\0';
                else *slash = '\0';
            } else {
                snprintf(dirbuf, sizeof(dirbuf), ".");
            }
        }
        free(config->config_dir);
        config->config_dir = strdup(dirbuf);
    }
    f = fopen(filename, "r");
    if (!f) {
        fprintf(stderr, "[AECF] Error: Cannot open config file '%s'\n", filename);
        return -1;
    }

    char line[2048];
    SectionType current_section = SEC_NONE;
    int in_block = 0;
    char block_name[128] = {0};
    int line_num = 0;

    ParserState state = STATE_EXPECT_ANY;
    char pending_key[256] = {0};

    fprintf(stderr, "[AECF] Parsing configuration manifest: %s\n", filename);

    while (fgets(line, sizeof(line), f)) {
        line_num++;
        strip_comments(line);
        
        char *tline = trim_whitespace(line);
        if (tline[0] == '\0') continue;

        /* 检测 Unix 相对路径与黑名单符号污染 */
        if (strike_detect_path_literals(tline)) {
            aecf_strike_on_invalid_paradigm(tline, line_num,
                "Unix-style relative paths (../, ./) are prohibited in configuration matrices.",
                "Use AethelOS standard routing (>: or >|-) instead.");
        }

        /* 处理等待多行 Value 的状态 */
        if (state == STATE_EXPECT_VALUE) {
            char *v = extract_bracketed_value(tline);
            if (v && v[0] != '\0') {
                process_key_value(current_section, pending_key, v, config, line_num);
                state = STATE_EXPECT_ANY;
                pending_key[0] = '\0';
                continue;
            } else if (tline[0] == '>' || tline[0] == '}') {
                state = STATE_EXPECT_ANY;
                pending_key[0] = '\0';
            } else {
                continue;
            }
        }

        /* 识别 Section: > [SectionName] : \target
         * [关键修正]：必须验证 tline[1] 不是 ':' 或 '|'，防止将 Aethel 相对/物理路径误判为区段头部 */
        if (tline[0] == '>' && tline[1] != ':' && tline[1] != '|') {
            char *colon = strchr(tline, ':');
            char sec_name[128] = {0};

            if (colon) {
                *colon = '\0';
                char *s = extract_bracketed_value(trim_whitespace(tline + 1));
                if (s) strncpy(sec_name, s, sizeof(sec_name) - 1);
                
                char *target = trim_whitespace(colon + 1);
                if (target && target[0] == '\\') target++; /* 剔除反斜杠 */
                if (target && target[0] != '\0') {
                    config->target_format = strdup(target);
                }
            } else {
                char *s = extract_bracketed_value(trim_whitespace(tline + 1));
                if (s) strncpy(sec_name, s, sizeof(sec_name) - 1);
            }
            
            if (strcasecmp(sec_name, "Basic") == 0) current_section = SEC_BASIC;
            else if (strcasecmp(sec_name, "Project") == 0) current_section = SEC_PROJECT;
            else if (strcasecmp(sec_name, "Expand") == 0) current_section = SEC_EXPAND;
            else if (strcasecmp(sec_name, "Weave") == 0) current_section = SEC_WEAVE;
            else if (strcasecmp(sec_name, "Library") == 0) current_section = SEC_LIBRARY;
            else if (strcasecmp(sec_name, "AECB") == 0) current_section = SEC_AECB;
            else if (strcasecmp(sec_name, "External") == 0) current_section = SEC_EXTERNAL;
            else if (strcasecmp(sec_name, "Build") == 0 ||
                     (strncasecmp(sec_name, "Build/", 6) == 0 && sec_name[6] != '\0')) {
                const char *build_name = (sec_name[5] == '/') ? sec_name + 6 : "default";
                config->active_build = build_profile_new(config, build_name);
                current_section = SEC_BUILD;
            }
            else {
                fprintf(stderr, "[AECF] Warning: Unknown section '%s' at line %d\n", sec_name, line_num);
                current_section = SEC_NONE;
            }
            
            in_block = 0;
            continue;
        }

        /* 块的退出 */
        if (tline[0] == '}') {
            in_block = 0;
            block_name[0] = '\0';
            continue;
        }

        /* 块的进入: blockName { */
        char *brace = strchr(tline, '{');
        if (brace && !strchr(tline, ':')) {
            *brace = '\0';
            strncpy(block_name, trim_whitespace(tline), sizeof(block_name) - 1);
            in_block = 1;
            continue;
        }

        /* Block 内部逻辑解析 */
        if (in_block) {
            if (current_section == SEC_PROJECT && strcasecmp(block_name, "file") == 0) {
                /* Project/file 块下每一行都是一个文件路径 */
                char *trans = aecf_translate_path_at(tline, config->config_dir);
                char *final_path = trans ? trans : strdup(tline);
                if (final_path) {
                    if (config->input_count >= config->input_capacity) {
                        config->input_capacity *= 2;
                        config->input_files = realloc(config->input_files, sizeof(char*) * config->input_capacity);
                        if (!config->input_files) {
                            fprintf(stderr, "[FATAL] Out of memory expanding input files\n");
                            exit(1);
                        }
                    }
                    config->input_files[config->input_count++] = final_path;
                }
            } else if (current_section == SEC_EXPAND && strcasecmp(block_name, "Parameter") == 0) {
                /* Expand/Parameter 块内的键值对 */
                char *colon = strchr(tline, ':');
                if (colon) {
                    *colon = '\0';
                    char *k = trim_whitespace(tline);
                    char *v = extract_bracketed_value(trim_whitespace(colon + 1));
                    if (v && v[0] != '\0') {
                        process_key_value(SEC_EXPAND, k, v, config, line_num);
                    } else {
                        /* 如果值跨行，在此处拦截并转移状态 */
                        strncpy(pending_key, k, sizeof(pending_key) - 1);
                        state = STATE_EXPECT_VALUE;
                    }
                }
            }
            continue;
        }

        /* 根级 Key-Value 解析 */
        char *colon = strchr(tline, ':');
        if (colon) {
            *colon = '\0';
            char *k = trim_whitespace(tline);
            char *v_raw = trim_whitespace(colon + 1);

            if (v_raw[0] == '\0') {
                /* 跨行值 */
                strncpy(pending_key, k, sizeof(pending_key) - 1);
                state = STATE_EXPECT_VALUE;
            } else {
                /* 单行值 */
                char *v = extract_bracketed_value(v_raw);
                process_key_value(current_section, k, v, config, line_num);
            }
        }
    }

    if (state == STATE_EXPECT_VALUE) {
        fprintf(stderr, "[AECF] Warning: Expected value for key '%s' before EOF\n", pending_key);
    }

    fclose(f);
    return 0;
}
