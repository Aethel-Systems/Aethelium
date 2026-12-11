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

/*
 * AethelOS AECF Configuration Parser
 * 工业级项目配置与依赖装配解析引擎
 */

#ifndef AECF_PARSER_H
#define AECF_PARSER_H

#include <stdint.h>
#include <stddef.h>

/* One `> [Build/<name>]` section: a complete, named compilation action.
 * `aethelc build` walks these in declaration order. */
typedef struct {
    char *name;
    char *format;           /* macos, exe, efi, rom, ... */
    char *output;
    char **inputs;
    int input_count;
    int input_capacity;
    char *isa;
    int machine_bits;
    char *mode;
    int opt_level;          /* -1 = inherit / default */
    char *blueprint;        /* optional [Blueprint] for --aecb */
} AecfBuildProfile;

typedef struct {
    char *target_format;    /* e.g., "exe", "aki", "rom" */
    char *version;
    char *output_file;
    
    char **input_files;
    int input_count;
    int input_capacity;
    
    char *icon_path;
    int require_admin;
    
    char *isa;              /* "x86_64", "aarch64" */
    int machine_bits;
    char *mode;             /* "sandbox", "architect" */
    int opt_level;
    
    int use_lib;
    char *lib_model;        /* "GUI", "Core", etc. */
    
    int bin_flat;
    int bin_with_map;
    int freestanding;
    int rom_mode;

    /* E-0.4 .srv 真实输入（与 --srv-* 命令行选项等价；AECF 优先由命令行覆盖） */
    char *srv_domain;       /* Expand/srv/domain   -> sphere/id 派生 */
    char *srv_function;     /* Expand/srv/function -> sphere/id 派生 */
    int  has_srv_sip_policy;/* Expand/srv/sip-policy 是否给出 */
    uint64_t srv_sip_policy;
    int  srv_privilege_level; /* -1 = 未给出 */
    int  srv_mode_behavior;   /* -1 = 未给出（0/1/2） */

    /* [Weave]/[Blueprint]: generic aecb blueprint path (AECF project key). */
    char *weave_blueprint;

    /* Directory of the manifest.  Every relative path in this AECF is resolved
     * against it, so a project can be built from any cwd. */
    char *config_dir;

    /* [AECB] name -> .aecb blueprint.  `use "name"` resolves through this
     * table before falling back to the legacy raw-artifact path form. */
    char **aecb_names;
    char **aecb_paths;
    int aecb_count;
    int aecb_capacity;

    /* [External] alias -> package root (directory or URL).  The root MUST hold
     * Package.aecf; that manifest owns the importable module names. */
    char **external_names;
    char **external_urls;
    int external_count;
    int external_capacity;

    /* `> [Build/<name>]` profiles for `aethelc build`. */
    AecfBuildProfile **builds;
    int build_count;
    int build_capacity;
    AecfBuildProfile *active_build;   /* parser state only */
} AecfConfig;

void aecf_config_init(AecfConfig *config);
int aecf_parse_file(const char *filename, AecfConfig *config);
void aecf_config_destroy(AecfConfig *config);
char *aecf_translate_path(const char *raw_path);
char *aecf_translate_path_at(const char *raw_path, const char *base_dir);

#endif /* AECF_PARSER_H */
