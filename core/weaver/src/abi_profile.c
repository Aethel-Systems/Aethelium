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

#include "abi_profile.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char *abi_trim(char *s) {
    char *end;
    if (!s) return NULL;
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '\0') return s;
    end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) end--;
    end[1] = '\0';
    return s;
}

static void abi_strip_comment(char *s) {
    char *p;
    if (!s) return;
    p = strstr(s, "//");
    if (p) *p = '\0';
}

/* [value] -> value, with surrounding whitespace removed. */
static char *abi_unbracket(char *s) {
    size_t len;
    s = abi_trim(s);
    if (!s) return NULL;
    len = strlen(s);
    if (len >= 2 && s[0] == '[' && s[len - 1] == ']') {
        s[len - 1] = '\0';
        s++;
        s = abi_trim(s);
    }
    return s;
}

static void abi_set_err(char *err, size_t err_size, const char *path, int line,
                        const char *fmt, const char *detail) {
    if (!err || err_size == 0) return;
    if (detail) {
        snprintf(err, err_size, "%s:%d: ", path ? path : "<abi>", line);
        {
            size_t used = strlen(err);
            if (used < err_size) {
                snprintf(err + used, err_size - used, fmt, detail);
            }
        }
    } else {
        snprintf(err, err_size, "%s:%d: %s", path ? path : "<abi>", line, fmt);
    }
}

static int abi_parse_u64(const char *s, uint64_t *out) {
    char *end = NULL;
    unsigned long long v;
    if (!s || !out || *s == '\0') return -1;
    errno = 0;
    v = strtoull(s, &end, 0);
    if (errno != 0 || !end || *abi_trim(end) != '\0') return -1;
    *out = (uint64_t)v;
    return 0;
}

/* Find a `key=value` entry inside a comma-separated service value. */
static int abi_find_field(const char *value, const char *key,
                          char *out, size_t out_size) {
    const char *p = value;
    size_t key_len = strlen(key);
    while (p && *p) {
        const char *comma = strchr(p, ',');
        const char *end = comma ? comma : p + strlen(p);
        const char *eq = NULL;
        const char *q;
        for (q = p; q < end; q++) {
            if (*q == '=') { eq = q; break; }
        }
        if (eq) {
            const char *k0 = p;
            const char *k1 = eq;
            const char *v0 = eq + 1;
            const char *v1 = end;
            while (k0 < k1 && isspace((unsigned char)*k0)) k0++;
            while (k1 > k0 && isspace((unsigned char)k1[-1])) k1--;
            while (v0 < v1 && isspace((unsigned char)*v0)) v0++;
            while (v1 > v0 && isspace((unsigned char)v1[-1])) v1--;
            if ((size_t)(k1 - k0) == key_len &&
                strncasecmp(k0, key, key_len) == 0) {
                size_t n = (size_t)(v1 - v0);
                if (n >= out_size) n = out_size - 1;
                memcpy(out, v0, n);
                out[n] = '\0';
                /* AECF syntax often spells enum values with a leading '\'. */
                if (out[0] == '\\') {
                    memmove(out, out + 1, strlen(out));
                }
                return 0;
            }
        }
        p = comma ? comma + 1 : NULL;
    }
    return -1;
}

static int abi_first_word(const char *value, char *out, size_t out_size) {
    const char *p = value;
    const char *comma;
    size_t n;
    while (p && isspace((unsigned char)*p)) p++;
    comma = p ? strchr(p, ',') : NULL;
    n = comma ? (size_t)(comma - p) : (p ? strlen(p) : 0);
    while (n > 0 && isspace((unsigned char)p[n - 1])) n--;
    if (n == 0 || n >= out_size) return -1;
    memcpy(out, p, n);
    out[n] = '\0';
    if (out[0] == '\\') memmove(out, out + 1, strlen(out));
    return 0;
}

static int abi_parse_service(const char *value, AetheliumAbiService *svc,
                             const char *what, const char *path, int line,
                             int default_fd, char *err, size_t err_size) {
    char kind[32];
    char field[256];
    memset(svc, 0, sizeof(*svc));
    svc->fd = (uint64_t)default_fd;
    if (!value || value[0] == '\0') {
        abi_set_err(err, err_size, path, line,
                    "missing runtime service description for '%s'", what);
        return -1;
    }
    if (abi_first_word(value, kind, sizeof(kind)) != 0) {
        abi_set_err(err, err_size, path, line,
                    "malformed runtime service for '%s'", what);
        return -1;
    }
    if (strcasecmp(kind, "call") == 0) {
        svc->kind = AETHEL_ABI_RUNTIME_CALL;
        if (abi_find_field(value, "symbol", svc->symbol, sizeof(svc->symbol)) != 0 ||
            svc->symbol[0] == '\0') {
            abi_set_err(err, err_size, path, line,
                        "runtime service '%s' is a call but has no symbol", what);
            return -1;
        }
        if (abi_find_field(value, "dylib", svc->dylib, sizeof(svc->dylib)) != 0) {
            snprintf(svc->dylib, sizeof(svc->dylib), "System");
        }
        if (abi_find_field(value, "fd", field, sizeof(field)) == 0) {
            if (abi_parse_u64(field, &svc->fd) != 0) {
                abi_set_err(err, err_size, path, line,
                            "invalid fd for runtime service '%s'", what);
                return -1;
            }
        }
        return 0;
    }
    if (strcasecmp(kind, "syscall") == 0) {
        svc->kind = AETHEL_ABI_RUNTIME_SYSCALL;
        if (abi_find_field(value, "number", field, sizeof(field)) != 0 ||
            abi_parse_u64(field, &svc->number) != 0) {
            abi_set_err(err, err_size, path, line,
                        "runtime service '%s' is a syscall but has no valid number", what);
            return -1;
        }
        if (abi_find_field(value, "fd", field, sizeof(field)) == 0) {
            if (abi_parse_u64(field, &svc->fd) != 0) {
                abi_set_err(err, err_size, path, line,
                            "invalid fd for runtime service '%s'", what);
                return -1;
            }
        }
        return 0;
    }
    if (strcasecmp(kind, "none") == 0) {
        svc->kind = AETHEL_ABI_RUNTIME_NONE;
        return 0;
    }
    abi_set_err(err, err_size, path, line,
                "unsupported runtime service kind (expected call/syscall/none)", kind);
    return -1;
}

static int abi_parse_isa_from_name(const char *name, char *isa, size_t isa_size) {
    const char *slash;
    if (!name || !isa || isa_size == 0) return -1;
    slash = strrchr(name, '/');
    if (slash && slash[1] != '\0') {
        snprintf(isa, isa_size, "%s", slash + 1);
        return 0;
    }
    if (strcmp(name, "arm64") == 0 || strcmp(name, "aarch64") == 0) {
        snprintf(isa, isa_size, "arm64");
        return 0;
    }
    if (strcmp(name, "x86_64") == 0 || strcmp(name, "x86-64") == 0) {
        snprintf(isa, isa_size, "x86_64");
        return 0;
    }
    return -1;
}

int aethel_abi_profile_load(const char *path, AetheliumAbiProfile *out,
                            char *err, size_t err_size) {
    FILE *f;
    char line[2048];
    int line_no = 0;
    int saw_abi = 0;
    int saw_write = 0;
    int saw_exit = 0;
    int saw_entry = 0;

    if (err && err_size) err[0] = '\0';
    if (!path || !out) {
        if (err && err_size) snprintf(err, err_size, "ABI profile: null path or output");
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->pointer_size = 8;
    out->stack_align = 16;
    snprintf(out->symbol_prefix, sizeof(out->symbol_prefix), "_");
    out->entry_kind = AETHEL_ABI_RUNTIME_NONE;
    out->write.kind = AETHEL_ABI_RUNTIME_NONE;
    out->exit.kind = AETHEL_ABI_RUNTIME_NONE;
    out->write.fd = 1;

    f = fopen(path, "r");
    if (!f) {
        if (err && err_size) snprintf(err, err_size, "cannot open ABI profile '%s': %s",
                                      path, strerror(errno));
        return -1;
    }

    while (fgets(line, sizeof(line), f)) {
        char *t;
        line_no++;
        abi_strip_comment(line);
        t = abi_trim(line);
        if (*t == '\0') continue;

        if (t[0] == '>') {
            char *colon = strchr(t, ':');
            char *name = NULL;
            if (!colon) {
                abi_set_err(err, err_size, path, line_no,
                            "ABI section header is missing ':'", NULL);
                fclose(f);
                return -1;
            }
            *colon = '\0';
            name = abi_unbracket(abi_trim(t + 1));
            if (!name || strcasecmp(name, "ABI") != 0) {
                abi_set_err(err, err_size, path, line_no,
                            "an ABI profile may only contain an [ABI] section", NULL);
                fclose(f);
                return -1;
            }
            {
                char *target = abi_trim(colon + 1);
                if (target && target[0] == '\\') target++;
                target = abi_trim(target);
                if (target && target[0] != '\0') {
                    snprintf(out->name, sizeof(out->name), "%s", target);
                    if (abi_parse_isa_from_name(out->name, out->isa, sizeof(out->isa)) != 0) {
                        abi_set_err(err, err_size, path, line_no,
                                    "cannot derive an ISA from ABI name '%s'", target);
                        fclose(f);
                        return -1;
                    }
                }
            }
            saw_abi = 1;
            continue;
        }

        {
            char *colon = strchr(t, ':');
            char *key;
            char *value;
            if (!colon) {
                abi_set_err(err, err_size, path, line_no,
                            "expected '[Key]: [Value]'", NULL);
                fclose(f);
                return -1;
            }
            *colon = '\0';
            key = abi_unbracket(abi_trim(t));
            value = abi_unbracket(abi_trim(colon + 1));
            if (!key || key[0] == '\0' || !value) {
                abi_set_err(err, err_size, path, line_no,
                            "empty ABI key or value", NULL);
                fclose(f);
                return -1;
            }

            if (strcasecmp(key, "Pointer/Size") == 0 ||
                strcasecmp(key, "pointer-size") == 0) {
                uint64_t v;
                if (abi_parse_u64(value, &v) != 0 || (v != 4 && v != 8)) {
                    abi_set_err(err, err_size, path, line_no,
                                "Pointer/Size must be 4 or 8", NULL);
                    fclose(f);
                    return -1;
                }
                out->pointer_size = (uint32_t)v;
            } else if (strcasecmp(key, "Stack/Align") == 0 ||
                       strcasecmp(key, "stack-align") == 0) {
                uint64_t v;
                if (abi_parse_u64(value, &v) != 0 || v == 0 || (v & (v - 1)) != 0) {
                    abi_set_err(err, err_size, path, line_no,
                                "Stack/Align must be a power of two", NULL);
                    fclose(f);
                    return -1;
                }
                out->stack_align = (uint32_t)v;
            } else if (strcasecmp(key, "Symbol/Prefix") == 0 ||
                       strcasecmp(key, "symbol-prefix") == 0) {
                snprintf(out->symbol_prefix, sizeof(out->symbol_prefix), "%s", value);
            } else if (strcasecmp(key, "Runtime/Write") == 0) {
                if (abi_parse_service(value, &out->write, "write", path, line_no, 1,
                                      err, err_size) != 0) {
                    fclose(f);
                    return -1;
                }
                saw_write = 1;
            } else if (strcasecmp(key, "Runtime/Exit") == 0) {
                if (abi_parse_service(value, &out->exit, "exit", path, line_no, 0,
                                      err, err_size) != 0) {
                    fclose(f);
                    return -1;
                }
                saw_exit = 1;
            } else if (strcasecmp(key, "Runtime/Entry") == 0) {
                char word[32];
                if (abi_first_word(value, word, sizeof(word)) != 0) {
                    abi_set_err(err, err_size, path, line_no,
                                "Runtime/Entry is empty", NULL);
                    fclose(f);
                    return -1;
                }
                if (strcasecmp(word, "call") == 0) {
                    out->entry_kind = AETHEL_ABI_RUNTIME_CALL;
                } else if (strcasecmp(word, "none") == 0) {
                    out->entry_kind = AETHEL_ABI_RUNTIME_NONE;
                } else {
                    abi_set_err(err, err_size, path, line_no,
                                "Runtime/Entry must be call or none", NULL);
                    fclose(f);
                    return -1;
                }
                saw_entry = 1;
            } else if (strcasecmp(key, "Syscall/Instruction") == 0) {
                if (strcasecmp(value, "svc") == 0) {
                    out->syscall_insn = AETHEL_ABI_SYSCALL_INSN_SVC;
                } else if (strcasecmp(value, "syscall") == 0) {
                    out->syscall_insn = AETHEL_ABI_SYSCALL_INSN_SYSCALL;
                } else {
                    abi_set_err(err, err_size, path, line_no,
                                "Syscall/Instruction must be svc or syscall", NULL);
                    fclose(f);
                    return -1;
                }
            } else if (strcasecmp(key, "Syscall/Number/Register") == 0) {
                snprintf(out->syscall_number_reg, sizeof(out->syscall_number_reg), "%s", value);
            } else if (strcasecmp(key, "Syscall/Return/Register") == 0) {
                snprintf(out->syscall_return_reg, sizeof(out->syscall_return_reg), "%s", value);
            } else if (strcasecmp(key, "Syscall/Argument/Registers") == 0) {
                const char *p = value;
                out->syscall_arg_count = 0;
                while (p && *p && out->syscall_arg_count < 6) {
                    const char *comma = strchr(p, ',');
                    const char *end = comma ? comma : p + strlen(p);
                    char reg[AETHEL_ABI_REG_MAX];
                    size_t n = (size_t)(end - p);
                    while (n > 0 && isspace((unsigned char)*p)) { p++; n--; }
                    while (n > 0 && isspace((unsigned char)p[n - 1])) n--;
                    if (n == 0 || n >= sizeof(reg)) {
                        abi_set_err(err, err_size, path, line_no,
                                    "invalid Syscall/Argument/Registers entry", NULL);
                        fclose(f);
                        return -1;
                    }
                    memcpy(reg, p, n);
                    reg[n] = '\0';
                    snprintf(out->syscall_arg_regs[out->syscall_arg_count],
                             sizeof(out->syscall_arg_regs[0]), "%s", reg);
                    out->syscall_arg_count++;
                    p = comma ? comma + 1 : NULL;
                }
            } else if (strncasecmp(key, "Dylib/", 6) == 0) {
                if (out->dylib_count >= AETHEL_ABI_MAX_DYLIBS) {
                    abi_set_err(err, err_size, path, line_no,
                                "too many Dylib/ entries", NULL);
                    fclose(f);
                    return -1;
                }
                snprintf(out->dylibs[out->dylib_count].name,
                         sizeof(out->dylibs[0].name), "%s", key + 6);
                snprintf(out->dylibs[out->dylib_count].path,
                         sizeof(out->dylibs[0].path), "%s", value);
                out->dylib_count++;
            } else {
                abi_set_err(err, err_size, path, line_no,
                            "unknown ABI key", key);
                fclose(f);
                return -1;
            }
        }
    }
    fclose(f);

    if (!saw_abi) {
        if (err && err_size) snprintf(err, err_size, "%s: missing [ABI] section", path);
        return -1;
    }
    if (!saw_write || !saw_exit) {
        if (err && err_size) snprintf(err, err_size,
                                      "%s: ABI profile must declare Runtime/Write and Runtime/Exit", path);
        return -1;
    }
    if (!saw_entry) {
        if (err && err_size) snprintf(err, err_size,
                                      "%s: ABI profile must declare Runtime/Entry", path);
        return -1;
    }
    if (out->name[0] == '\0' || out->isa[0] == '\0') {
        if (err && err_size) snprintf(err, err_size,
                                      "%s: ABI section is missing a name (e.g. \\darwin/arm64)", path);
        return -1;
    }
    if (out->write.kind == AETHEL_ABI_RUNTIME_CALL &&
        aethel_abi_profile_dylib_path(out, out->write.dylib) == NULL) {
        if (err && err_size) snprintf(err, err_size,
                                      "%s: runtime write names unknown dylib '%s'",
                                      path, out->write.dylib);
        return -1;
    }
    if (out->exit.kind == AETHEL_ABI_RUNTIME_CALL &&
        aethel_abi_profile_dylib_path(out, out->exit.dylib) == NULL) {
        if (err && err_size) snprintf(err, err_size,
                                      "%s: runtime exit names unknown dylib '%s'",
                                      path, out->exit.dylib);
        return -1;
    }
    if ((out->write.kind == AETHEL_ABI_RUNTIME_SYSCALL ||
         out->exit.kind == AETHEL_ABI_RUNTIME_SYSCALL) &&
        out->syscall_insn == AETHEL_ABI_SYSCALL_INSN_NONE) {
        if (err && err_size) snprintf(err, err_size,
                                      "%s: syscall runtime service requires Syscall/Instruction",
                                      path);
        return -1;
    }
    return 0;
}

const char *aethel_abi_profile_dylib_path(const AetheliumAbiProfile *profile,
                                          const char *name) {
    uint32_t i;
    if (!profile || !name) return NULL;
    for (i = 0; i < profile->dylib_count; i++) {
        if (strcasecmp(profile->dylibs[i].name, name) == 0) {
            return profile->dylibs[i].path;
        }
    }
    return NULL;
}

static int abi_file_exists(const char *path) {
    return path && access(path, R_OK) == 0;
}

int aethel_abi_profile_resolve_path(const char *profile_name,
                                    const char *argv0,
                                    char *out, size_t out_size) {
    const char *env;
    char candidate[AETHEL_ABI_PATH_MAX * 2];
    char exe_dir[AETHEL_ABI_PATH_MAX];
    char *slash;
    if (!profile_name || !out || out_size == 0) return -1;

    if (profile_name[0] == '/') {
        if (abi_file_exists(profile_name)) {
            snprintf(out, out_size, "%s", profile_name);
            return 0;
        }
        return -1;
    }

    env = getenv("AETHELIUM_ABI_DIR");
    if (env && env[0]) {
        snprintf(candidate, sizeof(candidate), "%s/%s", env, profile_name);
        if (abi_file_exists(candidate)) {
            snprintf(out, out_size, "%s", candidate);
            return 0;
        }
    }

    snprintf(candidate, sizeof(candidate), "core/abi/%s", profile_name);
    if (abi_file_exists(candidate)) {
        snprintf(out, out_size, "%s", candidate);
        return 0;
    }

    if (argv0 && argv0[0]) {
        snprintf(exe_dir, sizeof(exe_dir), "%s", argv0);
        slash = strrchr(exe_dir, '/');
        if (slash) {
            *slash = '\0';
        } else {
            snprintf(exe_dir, sizeof(exe_dir), ".");
        }
        snprintf(candidate, sizeof(candidate), "%s/../../core/abi/%s", exe_dir, profile_name);
        if (abi_file_exists(candidate)) {
            snprintf(out, out_size, "%s", candidate);
            return 0;
        }
        snprintf(candidate, sizeof(candidate), "%s/../share/aethelium/abi/%s", exe_dir, profile_name);
        if (abi_file_exists(candidate)) {
            snprintf(out, out_size, "%s", candidate);
            return 0;
        }
        snprintf(candidate, sizeof(candidate), "%s/abi/%s", exe_dir, profile_name);
        if (abi_file_exists(candidate)) {
            snprintf(out, out_size, "%s", candidate);
            return 0;
        }
    }
    return -1;
}
