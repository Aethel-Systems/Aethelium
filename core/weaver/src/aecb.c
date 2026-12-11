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
 *
 * AECB parser + expression evaluator + generic weaver.
 *
 * Supported document shape (AECF surface, Aethelium expressions):
 *
 *   > [Blueprint] : \linux/elf64
 *   [Output]: [>:build-hello]
 *   [Runtime]: [linux]
 *
 *   > [Image] { [Base]: [0x400000] [File/Align]: [0x1000] }
 *   > [Segment/text] { [File]: [0x1000] [Vaddr]: [0x401000]
 *                       [Zone/act/flow]: [align=0x10] }
 *   [Field]: [0x00, u32, 0x464C457F]
 *   [Bytes]: [0x00, 0x7F, "ELF", 2, 1, 1]
 *   > [Seal] { [Kind]: [crc32] [At]: [0x1C] [From]: [0x00] [To]: [image\size] }
 *   > [Assert] { [Expr]: [segment/text\size > 0] [Message]: ["text empty"] }
 *
 * Names: image\base, image\size, image\end, image\file/align,
 * segment/<name>\file|vaddr|size|memory/size|end|align,
 * zone/<name>\file|vaddr|size|end|align, genesis\offset|address,
 * build\epoch|version.  Division is `÷`.
 */

#include "aecb.h"
#include "sha256.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(_WIN32)
#  include <io.h>
#  include <direct.h>
#  define AECB_FSYNC(fd)     _commit(fd)
#  define AECB_Mkdir(p, m)   _mkdir(p)
#else
#  define AECB_FSYNC(fd)     fsync(fd)
#  define AECB_Mkdir(p, m)   mkdir(p, m)
#endif

#define MAX_SEG   32
#define MAX_ZONE  16
#define MAX_FIELD 1024
#define MAX_BYTES 128
#define MAX_SEAL  16
#define MAX_ASSERT 32
#define MAX_TABLE 16
#define MAX_ROW 64
#define MAX_ROW_FIELD 64
#define MAX_BLOB 32
#define MAX_AUTO_FIELD 64
#define MAX_BITFIELD 1024
#define MAX_LIBRARIES 32
#define MAX_EXPORTS 256

typedef struct {
    char *name;
    uint64_t file, vaddr, size, align, fill;
    int file_set, vaddr_set, bss;
} Zone;

typedef struct {
    char *name;
    uint64_t file, vaddr, align, file_size, mem_size;
    int file_set, vaddr_set;
    char *perm;
    Zone zones[MAX_ZONE];
    int zone_count;
} Segment;

typedef struct {
    uint64_t offset;
    uint8_t width;
    int be;
    char *expr;
} Field;

typedef struct {
    uint64_t offset;
    uint8_t *data;
    size_t size;
} Bytes;

typedef struct {
    uint64_t offset;
    uint8_t *data;
    size_t size;
} Blob;

typedef struct {
    char *at_expr;
    char *align_expr;
    char *stride_expr;
    Field fields[MAX_AUTO_FIELD];
    int field_count;
    uint64_t at, align, stride;
    int count;
} AutoTable;

typedef struct {
    char *at_expr;
    char *count_expr;
    char *stride_expr;
    char *align_expr;
    char *when_expr;
    Field fields[MAX_AUTO_FIELD];
    int field_count;
    uint64_t at, align, stride;
    int count;
} RepeatBlock;

typedef struct {
    uint64_t offset;
    uint8_t bit;
    uint8_t width;
    char *expr;
} BitField;

typedef struct {
    char *at_expr;
    char *align_expr;
    uint64_t at, align, size;
    uint8_t *data;
    uint32_t *symbol_name;
    uint32_t *import_symbol;
    uint32_t *import_dylib;
    uint32_t *library_name;
    uint32_t *library_path;
    uint32_t *export_symbol;
    size_t symbol_count;
    size_t import_count;
    size_t library_count;
    size_t export_count;
} AecbStringTable;

typedef struct {
    char *kind, *at, *from, *to;
} Seal;

typedef struct {
    char *name;
    char *when_expr;
    char *size_expr;
    Field fields[MAX_ROW_FIELD];
    int field_count;
    int emitted;
    uint64_t base;
} Row;

typedef struct {
    char *name;
    char *at_expr;
    char *stride_expr;
    char *align_expr;
    char *count_expr;
    Row rows[MAX_ROW];
    int row_count;
    uint64_t at, stride, align;
    int count;
    int nested;
    int parent_table;
    int parent_row;
} Table;

typedef struct {
    char *expr, *message;
} Assertion;

typedef struct {
    char *name;
    char *path;
    AecbLibraryKind kind;
} LibraryDecl;

typedef struct {
    char *library;
    char *name;
    char *symbol;
    uint64_t offset;
    int has_offset;
} ExportDecl;

struct AecbDocument {
    char *name, *output, *runtime, *abi, *isa;
    int bits, be;
    uint64_t base, file_align, mem_align, fill, image_size;
    int image_size_fixed;
    Segment segs[MAX_SEG];
    int seg_count;
    Field fields[MAX_FIELD];
    int field_count;
    Bytes bytes[MAX_BYTES];
    int bytes_count;
    Blob blobs[MAX_BLOB];
    int blob_count;
    char *source_dir;
    const AecbArtifact *artifacts;
    size_t artifact_count;
    Seal seals[MAX_SEAL];
    int seal_count;
    Assertion asserts[MAX_ASSERT];
    int assert_count;
    Table tables[MAX_TABLE];
    int table_count;
    AutoTable symbols;
    AutoTable imports;
    RepeatBlock repeat;
    int has_repeat;
    BitField bitfields[MAX_BITFIELD];
    int bit_count;
    AecbStringTable strings;
    int has_symbols;
    int has_imports;
    int has_strings;
    LibraryDecl libraries[MAX_LIBRARIES];
    int library_count;
    ExportDecl exports[MAX_EXPORTS];
    int export_count;
};

/* ------------------------------------------------------------------------- */
/* helpers                                                                   */
/* ------------------------------------------------------------------------- */

static char *dupstr(const char *s) {
    size_t n;
    char *p;
    if (!s) return NULL;
    n = strlen(s) + 1;
    p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static char *trim(char *s) {
    char *e;
    if (!s) return NULL;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return s;
    e = s + strlen(s) - 1;
    while (e > s && isspace((unsigned char)*e)) e--;
    e[1] = 0;
    return s;
}

static void strip_comment(char *s) {
    char *p;
    if (!s) return;
    /* `//` starts a comment only at line start or after whitespace.  A path
     * such as TMPDIR ending in `//` must not be truncated. */
    for (p = s; (p = strstr(p, "//")) != NULL; p += 2) {
        if (p == s || isspace((unsigned char)p[-1])) { *p = 0; return; }
    }
}

static uint64_t align_up(uint64_t v, uint64_t a) {
    return a ? ((v + a - 1u) & ~(a - 1u)) : v;
}

static int parse_u64(const char *s, uint64_t *out) {
    char *end = NULL;
    unsigned long long v;
    if (!s || !out) return -1;
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return -1;
    errno = 0;
    v = strtoull(s, &end, 0);
    if (errno || !end) return -1;
    while (*end && isspace((unsigned char)*end)) end++;
    if (*end) return -1;
    *out = (uint64_t)v;
    return 0;
}

static char *translate_path(const char *raw) {
    const char *rest = NULL;
    char *out;
    size_t i, n;
    if (!raw) return NULL;
    out = (char *)malloc(4096);
    if (!out) return NULL;
    out[0] = 0;
    if (strncmp(raw, ">:home-", 7) == 0) {
        const char *home = getenv("HOME");
        if (!home) home = getenv("USERPROFILE");
        if (!home) home = ".";
        snprintf(out, 4096, "%s/", home);
        rest = raw + 7;
    } else if (strncmp(raw, ">|-", 3) == 0) {
        snprintf(out, 4096, "/");
        rest = raw + 3;
    } else if (strncmp(raw, ">:", 2) == 0) {
        rest = raw + 2;
    } else {
        snprintf(out, 4096, "%s", raw);
        return out;
    }
    n = strlen(out);
    for (i = 0; rest[i] && n + 1 < 4096; i++) out[n++] = rest[i] == '-' ? '/' : rest[i];
    out[n] = 0;
    return out;
}

static char *join_dir(const char *dir, const char *path) {
    char *out;
    if (!path) return NULL;
    if (path[0] == '/' || !dir || !dir[0]) return dupstr(path);
    out = (char *)malloc(strlen(dir) + strlen(path) + 2);
    if (!out) return NULL;
    sprintf(out, "%s/%s", dir, path);
    return out;
}

static char *unbracket(char *s) {
    size_t n;
    s = trim(s);
    if (!s) return NULL;
    n = strlen(s);
    if (n >= 2 && s[0] == '[' && s[n - 1] == ']') {
        s[n - 1] = 0;
        return trim(s + 1);
    }
    return s;
}

static int split_commas(char *s, char **out, int max) {
    int count = 0, depth = 0, instr = 0;
    char *p = s, *start = s;
    while (p && *p) {
        char c = *p;
        if (instr) {
            if (c == '\\' && p[1]) { p += 2; continue; }
            if (c == '"') instr = 0;
        } else if (c == '"') instr = 1;
        else if (c == '(') depth++;
        else if (c == ')') { if (depth) depth--; }
        else if (c == ',' && depth == 0) {
            *p = 0;
            if (count < max) out[count++] = trim(start);
            start = p + 1;
        }
        p++;
    }
    if (count < max) out[count++] = trim(start);
    return count;
}

static int leading_bracket(const char *s, char *out, size_t out_size, const char **after) {
    const char *close;
    size_t n;
    if (!s || s[0] != '[') return -1;
    close = strchr(s, ']');
    if (!close) return -1;
    n = (size_t)(close - s - 1);
    if (n >= out_size) n = out_size - 1;
    memcpy(out, s + 1, n);
    out[n] = 0;
    if (after) *after = close + 1;
    return 0;
}

static int parse_kv(const char *line, char *key, size_t key_size,
                    char *value, size_t value_size) {
    const char *after = NULL, *colon, *v;
    size_t n;
    if (leading_bracket(line, key, key_size, &after)) return -1;
    while (*after && isspace((unsigned char)*after)) after++;
    if (*after != ':') return -1;
    after++;
    while (*after && isspace((unsigned char)*after)) after++;
    v = after;
    if (*v == '[') {
        const char *close = strrchr(v, ']');
        if (!close) return -1;
        v++;
        n = (size_t)(close - v);
    } else {
        n = strlen(v);
    }
    if (n >= value_size) n = value_size - 1;
    memcpy(value, v, n);
    value[n] = 0;
    memmove(value, trim(value), strlen(trim(value)) + 1);
    return 0;
}

static int parse_type(const char *s, uint8_t *width, int *be) {
    char t[16];
    size_t n = strlen(s);
    int big = 0;
    if (n >= 2 && (strcasecmp(s + n - 2, "be") == 0)) { big = 1; n -= 2; }
    else if (n >= 2 && (strcasecmp(s + n - 2, "le") == 0)) n -= 2;
    if (n >= sizeof(t)) return -1;
    memcpy(t, s, n);
    t[n] = 0;
    if (!strcasecmp(t, "u8") || !strcasecmp(t, "i8")) *width = 1;
    else if (!strcasecmp(t, "u16") || !strcasecmp(t, "i16")) *width = 2;
    else if (!strcasecmp(t, "u32") || !strcasecmp(t, "i32")) *width = 4;
    else if (!strcasecmp(t, "u64") || !strcasecmp(t, "i64")) *width = 8;
    else return -1;
    *be = big;
    return 0;
}

static void put_int(uint8_t *p, uint64_t v, uint8_t width, int be) {
    uint8_t i;
    for (i = 0; i < width; i++) {
        uint8_t sh = be ? (uint8_t)(width - 1 - i) : i;
        p[i] = (uint8_t)(v >> (sh * 8));
    }
}

static uint32_t crc32_ieee(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    int j;
    for (i = 0; i < len; i++) {
        crc ^= data[i];
        for (j = 0; j < 8; j++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

/* ------------------------------------------------------------------------- */
/* expression evaluator                                                      */
/* ------------------------------------------------------------------------- */

typedef struct {
    AecbDocument *doc;
    const char *p;
    const char *err;
    char errbuf[256];
    uint64_t image_size, genesis_offset, genesis_address;
    Table *table;
    Row *row;
    uint64_t row_index, row_offset, row_size;
    uint64_t act_va, mirror_va, truth_va, pulse_va;
    const CodegenSymbol *symbols;
    size_t symbol_count;
    const CodegenImport *imports;
    size_t import_count;
    size_t cur_symbol, cur_import;
    uint32_t *symbol_name_off;
    uint32_t *import_symbol_off;
    uint32_t *import_dylib_off;
    uint64_t strings_size;
    uint64_t loop_index, loop_count;
} Eval;

static uint64_t parse_or(Eval *e, int *ok);

static void eerr(Eval *e, const char *fmt, ...) {
    va_list ap;
    if (!e || e->err) return;
    va_start(ap, fmt);
    vsnprintf(e->errbuf, sizeof(e->errbuf), fmt, ap);
    va_end(ap);
    e->err = e->errbuf;
}

static void ws(Eval *e) { while (e->p && *e->p && isspace((unsigned char)*e->p)) e->p++; }

static int take(Eval *e, const char *t) {
    size_t n;
    ws(e);
    n = strlen(t);
    if (strncmp(e->p, t, n) == 0) { e->p += n; return 1; }
    return 0;
}

static int ident_char(int c) {
    return isalnum((unsigned char)c) || c == '/' || c == '\\' || c == '_';
}

static int parse_ident(Eval *e, char *out, size_t out_size) {
    size_t n = 0;
    ws(e);
    while (e->p && *e->p && ident_char((unsigned char)*e->p)) {
        if (n + 1 < out_size) out[n++] = *e->p;
        e->p++;
    }
    out[n] = 0;
    return n ? 0 : -1;
}

static uint64_t seg_value(Eval *e, const char *base, const char *member, int *found) {
    int i;
    for (i = 0; i < e->doc->seg_count; i++) {
        Segment *s = &e->doc->segs[i];
        if (strcmp(s->name, base)) continue;
        *found = 1;
        if (!strcmp(member, "file")) return s->file;
        if (!strcmp(member, "vaddr")) return s->vaddr;
        if (!strcmp(member, "size")) return s->file_size;
        if (!strcmp(member, "memory/size")) return s->mem_size;
        if (!strcmp(member, "end")) return s->file + s->file_size;
        if (!strcmp(member, "align")) return s->align;
        eerr(e, "unknown segment member '%s\\%s'", base, member);
        *found = -1;
        return 0;
    }
    *found = 0;
    return 0;
}

static uint64_t zone_value(Eval *e, const char *base, const char *member, int *found) {
    int i, j;
    for (i = 0; i < e->doc->seg_count; i++) {
        for (j = 0; j < e->doc->segs[i].zone_count; j++) {
            Zone *z = &e->doc->segs[i].zones[j];
            if (strcmp(z->name, base)) continue;
            *found = 1;
            if (!strcmp(member, "file")) return z->file;
            if (!strcmp(member, "vaddr")) return z->vaddr;
            if (!strcmp(member, "size")) return z->size;
            if (!strcmp(member, "end")) return z->file + z->size;
            if (!strcmp(member, "align")) return z->align;
            eerr(e, "unknown zone member '%s\\%s'", base, member);
            *found = -1;
            return 0;
        }
    }
    *found = 0;
    return 0;
}

static uint64_t resolve(Eval *e, const char *name, int *ok) {
    char base[256];
    const char *bs;
    size_t n;
    int found = 0;
    uint64_t v = 0;
    if (!strcmp(name, "true")) return 1;
    if (!strcmp(name, "false")) return 0;
    if (!strcmp(name, "image\\base")) return e->doc->base;
    if (!strcmp(name, "image\\size")) return e->image_size;
    if (!strcmp(name, "image\\end")) return e->doc->base + e->image_size;
    if (!strcmp(name, "image\\file/align")) return e->doc->file_align;
    if (!strcmp(name, "image\\memory/align")) return e->doc->mem_align;
    if (!strcmp(name, "image\\fill")) return e->doc->fill;
    if (!strcmp(name, "genesis\\offset")) return e->genesis_offset;
    if (!strcmp(name, "genesis\\address")) return e->genesis_address;
    if (!strcmp(name, "loop\\index")) return e->loop_index;
    if (!strcmp(name, "loop\\count")) return e->loop_count;
    if (!strcmp(name, "symbols\\count")) return (uint64_t)e->symbol_count;
    if (!strcmp(name, "imports\\count")) return (uint64_t)e->import_count;
    if (!strcmp(name, "libraries\\count")) return (uint64_t)e->doc->library_count;
    if (!strcmp(name, "exports\\count")) return (uint64_t)e->doc->export_count;
    if (!strcmp(name, "strings\\size")) return e->strings_size;
    if (!strncmp(name, "library\\", 8)) {
        const char *rest = name + 8;
        const char *bs = strchr(rest, '\\');
        char libname[128];
        const char *member;
        int i;
        size_t n;
        if (!bs) { eerr(e, "malformed library expression"); *ok = 0; return 0; }
        n = (size_t)(bs - rest);
        if (n >= sizeof(libname)) n = sizeof(libname) - 1;
        memcpy(libname, rest, n);
        libname[n] = '\0';
        member = bs + 1;
        for (i = 0; i < e->doc->library_count; i++) {
            LibraryDecl *lib = &e->doc->libraries[i];
            if (strcasecmp(lib->name, libname)) continue;
            /* Path/name are materialized by [Strings]; the expression is the
             * offset inside that table (0 when no [Strings] section exists). */
            if (!strcmp(member, "path")) {
                return (e->doc->strings.library_path && (size_t)i < e->doc->strings.library_count)
                           ? e->doc->strings.library_path[i] : 0;
            }
            if (!strcmp(member, "name/offset")) {
                return (e->doc->strings.library_name && (size_t)i < e->doc->strings.library_count)
                           ? e->doc->strings.library_name[i] : 0;
            }
            if (!strcmp(member, "kind")) return (uint64_t)lib->kind;
            if (!strcmp(member, "index")) return (uint64_t)i;
            eerr(e, "unknown library member '%s'", member);
            *ok = 0;
            return 0;
        }
        *ok = 0;
        return 0;
    }
    if (!strncmp(name, "export\\", 7)) {
        const char *rest = name + 7;
        const char *last = strrchr(rest, '\\');
        char libname[128];
        char expname[256];
        const char *member;
        const char *slash;
        size_t n;
        int i;
        if (!last) { eerr(e, "malformed export expression"); *ok = 0; return 0; }
        slash = strchr(rest, '/');
        if (!slash || slash > last) { eerr(e, "malformed export expression"); *ok = 0; return 0; }
        n = (size_t)(slash - rest);
        if (n >= sizeof(libname)) n = sizeof(libname) - 1;
        memcpy(libname, rest, n);
        libname[n] = '\0';
        n = (size_t)(last - slash - 1);
        if (n >= sizeof(expname)) n = sizeof(expname) - 1;
        memcpy(expname, slash + 1, n);
        expname[n] = '\0';
        member = last + 1;
        for (i = 0; i < e->doc->export_count; i++) {
            ExportDecl *ex = &e->doc->exports[i];
            if (strcasecmp(ex->library, libname) || strcasecmp(ex->name, expname)) continue;
            if (!strcmp(member, "symbol")) {
                return (e->doc->strings.export_symbol && (size_t)i < e->doc->strings.export_count)
                           ? e->doc->strings.export_symbol[i] : 0;
            }
            if (!strcmp(member, "offset")) {
                if (!ex->has_offset) { eerr(e, "export '%s' has no static offset", ex->name); *ok = 0; }
                return ex->offset;
            }
            if (!strcmp(member, "index")) return (uint64_t)i;
            eerr(e, "unknown export member '%s'", member);
            *ok = 0;
            return 0;
        }
        *ok = 0;
        return 0;
    }
    if (!strncmp(name, "symbol\\", 7)) {
        const char *m = name + 7;
        const CodegenSymbol *sym;
        if (e->cur_symbol >= e->symbol_count) { eerr(e, "symbol index out of range"); *ok = 0; return 0; }
        sym = &e->symbols[e->cur_symbol];
        if (!strcmp(m, "name/offset")) return e->symbol_name_off ? e->symbol_name_off[e->cur_symbol] : 0;
        if (!strcmp(m, "address")) {
            uint64_t base = 0;
            if (sym->section == 1) base = e->act_va;
            else if (sym->section == 2) base = e->mirror_va;
            else if (sym->section == 3) base = e->truth_va;
            else if (sym->section == 4) base = e->pulse_va;
            return base + sym->offset;
        }
        if (!strcmp(m, "size")) return sym->size;
        if (!strcmp(m, "kind")) return sym->kind;
        if (!strcmp(m, "section")) return sym->section;
        if (!strcmp(m, "index")) return (uint64_t)e->cur_symbol;
        eerr(e, "unknown symbol member '%s'", m);
        *ok = 0;
        return 0;
    }
    if (!strncmp(name, "import\\", 7)) {
        const char *m = name + 7;
        if (e->cur_import >= e->import_count) { eerr(e, "import index out of range"); *ok = 0; return 0; }
        if (!strcmp(m, "symbol/offset")) return e->import_symbol_off ? e->import_symbol_off[e->cur_import] : 0;
        if (!strcmp(m, "dylib/offset")) return e->import_dylib_off ? e->import_dylib_off[e->cur_import] : 0;
        if (!strcmp(m, "index")) return (uint64_t)e->cur_import;
        eerr(e, "unknown import member '%s'", m);
        *ok = 0;
        return 0;
    }
    if (!strcmp(name, "row\\index")) return e->row_index;
    if (!strcmp(name, "row\\offset")) return e->row_offset;
    if (!strcmp(name, "row\\size")) return e->row_size;
    if (!strcmp(name, "build\\version")) return 1;
    if (!strcmp(name, "build\\epoch")) {
        const char *s = getenv("SOURCE_DATE_EPOCH");
        return s ? strtoull(s, NULL, 0) : 0;
    }
    if (!strncmp(name, "table/", 6)) {
        const char *member = strchr(name + 6, '\\');
        if (member) {
            char tname[128];
            size_t tn = (size_t)(member - (name + 6));
            int ti;
            if (tn >= sizeof(tname)) tn = sizeof(tname) - 1;
            memcpy(tname, name + 6, tn);
            tname[tn] = 0;
            for (ti = 0; ti < e->doc->table_count; ti++) {
                Table *tb = &e->doc->tables[ti];
                if (strcmp(tb->name, tname)) continue;
                if (!strcmp(member + 1, "count")) return (uint64_t)tb->count;
                if (!strcmp(member + 1, "at")) return tb->at;
                if (!strcmp(member + 1, "stride")) return tb->stride;
                if (!strcmp(member + 1, "align")) return tb->align;
                eerr(e, "unknown table member '%s'", name);
                *ok = 0;
                return 0;
            }
        }
        eerr(e, "unknown table '%s'", name);
        *ok = 0;
        return 0;
    }
    bs = strchr(name, '\\');
    if (!bs) {
        eerr(e, "unknown value '%s'", name);
        *ok = 0;
        return 0;
    }
    n = (size_t)(bs - name);
    if (n >= sizeof(base)) n = sizeof(base) - 1;
    memcpy(base, name, n);
    base[n] = 0;
    if (!strncmp(base, "segment/", 8)) v = seg_value(e, base + 8, bs + 1, &found);
    else if (!strncmp(base, "zone/", 5)) v = zone_value(e, base + 5, bs + 1, &found);
    else found = 0;
    if (found < 0) { *ok = 0; return 0; }
    if (!found) { eerr(e, "unknown value '%s'", name); *ok = 0; return 0; }
    return v;
}

static uint64_t primary(Eval *e, int *ok) {
    char id[256];
    uint64_t a, b;
    ws(e);
    if (!e->p || !*e->p) { eerr(e, "unexpected end of expression"); *ok = 0; return 0; }
    if (take(e, "(")) {
        a = parse_or(e, ok);
        if (!take(e, ")")) { eerr(e, "missing ')'"); *ok = 0; }
        return a;
    }
    if (*e->p == '"') {
        size_t len = 0;
        e->p++;
        while (*e->p && *e->p != '"') {
            if (*e->p == '\\' && e->p[1]) e->p++;
            e->p++; len++;
        }
        if (*e->p == '"') e->p++;
        return (uint64_t)len;
    }
    if (isdigit((unsigned char)*e->p)) {
        char *end = NULL;
        unsigned long long v;
        errno = 0;
        v = strtoull(e->p, &end, 0);
        if (errno || end == e->p) { eerr(e, "invalid number"); *ok = 0; return 0; }
        e->p = end;
        return (uint64_t)v;
    }
    if (parse_ident(e, id, sizeof(id))) {
        eerr(e, "expected a value near '%s'", e->p ? e->p : "");
        *ok = 0;
        return 0;
    }
    if (take(e, "(")) {
        if (!strcmp(id, "align")) {
            a = parse_or(e, ok);
            if (!take(e, ",") || !(b = parse_or(e, ok), take(e, ")"))) {
                eerr(e, "align(x, n)"); *ok = 0; return 0;
            }
            if (!b || (b & (b - 1))) { eerr(e, "align boundary must be a power of two"); *ok = 0; return 0; }
            return align_up(a, b);
        }
        if (!strcmp(id, "divup")) {
            a = parse_or(e, ok);
            if (!take(e, ",") || !(b = parse_or(e, ok), take(e, ")"))) {
                eerr(e, "divup(x, n)"); *ok = 0; return 0;
            }
            if (!b) { eerr(e, "divup by zero"); *ok = 0; return 0; }
            return (a + b - 1) / b;
        }
        if (!strcmp(id, "min") || !strcmp(id, "max")) {
            int is_min = !strcmp(id, "min");
            a = parse_or(e, ok);
            if (!take(e, ",") || !(b = parse_or(e, ok), take(e, ")"))) {
                eerr(e, "%s(x, y)", id); *ok = 0; return 0;
            }
            return is_min ? (a < b ? a : b) : (a > b ? a : b);
        }
        if (!strcmp(id, "len")) {
            a = parse_or(e, ok);
            if (!take(e, ")")) { eerr(e, "len(x)"); *ok = 0; }
            return a;
        }
        if (!strcmp(id, "abs")) {
            a = parse_or(e, ok);
            if (!take(e, ")")) { eerr(e, "abs(x)"); *ok = 0; }
            return (uint64_t)((int64_t)a < 0 ? -(int64_t)a : (int64_t)a);
        }
        eerr(e, "unknown function '%s'", id);
        *ok = 0;
        return 0;
    }
    return resolve(e, id, ok);
}

static uint64_t unary(Eval *e, int *ok) {
    ws(e);
    if (take(e, "-")) return (uint64_t)(-(int64_t)unary(e, ok));
    if (take(e, "~")) return ~unary(e, ok);
    if (take(e, "!")) return unary(e, ok) ? 0 : 1;
    return primary(e, ok);
}

static uint64_t mul(Eval *e, int *ok) {
    uint64_t v = unary(e, ok);
    for (;;) {
        ws(e);
        if (take(e, "\xC3\xB7")) {
            uint64_t r = unary(e, ok);
            if (!r) { eerr(e, "division by zero"); *ok = 0; return 0; }
            v /= r;
        } else if (take(e, "*")) v *= unary(e, ok);
        else if (take(e, "%")) {
            uint64_t r = unary(e, ok);
            if (!r) { eerr(e, "modulo by zero"); *ok = 0; return 0; }
            v %= r;
        } else break;
    }
    return v;
}

static uint64_t add(Eval *e, int *ok) {
    uint64_t v = mul(e, ok);
    for (;;) {
        if (take(e, "+")) v += mul(e, ok);
        else if (take(e, "-")) v -= mul(e, ok);
        else break;
    }
    return v;
}

static uint64_t shift(Eval *e, int *ok) {
    uint64_t v = add(e, ok);
    for (;;) {
        if (take(e, "<<")) v <<= (add(e, ok) & 63);
        else if (take(e, ">>")) v >>= (add(e, ok) & 63);
        else break;
    }
    return v;
}

static uint64_t rel(Eval *e, int *ok) {
    uint64_t v = shift(e, ok);
    for (;;) {
        if (take(e, "<=")) v = v <= shift(e, ok);
        else if (take(e, ">=")) v = v >= shift(e, ok);
        else if (take(e, "<")) v = v < shift(e, ok);
        else if (take(e, ">")) v = v > shift(e, ok);
        else break;
    }
    return v;
}

static uint64_t eq(Eval *e, int *ok) {
    uint64_t v = rel(e, ok);
    for (;;) {
        if (take(e, "==")) v = v == rel(e, ok);
        else if (take(e, "!=")) v = v != rel(e, ok);
        else break;
    }
    return v;
}

static uint64_t bitand_(Eval *e, int *ok) {
    uint64_t v = eq(e, ok);
    while (take(e, "&")) v &= eq(e, ok);
    return v;
}

static uint64_t bitxor_(Eval *e, int *ok) {
    uint64_t v = bitand_(e, ok);
    while (take(e, "^")) v ^= bitand_(e, ok);
    return v;
}

static uint64_t bitor_(Eval *e, int *ok) {
    uint64_t v = bitxor_(e, ok);
    while (take(e, "|")) v |= bitxor_(e, ok);
    return v;
}

static uint64_t land(Eval *e, int *ok) {
    uint64_t v = bitor_(e, ok);
    while (take(e, "&&")) { uint64_t r = bitor_(e, ok); v = (v && r); }
    return v;
}

static uint64_t parse_or(Eval *e, int *ok) {
    uint64_t v = land(e, ok);
    while (take(e, "||")) { uint64_t r = land(e, ok); v = (v || r); }
    return v;
}

static int eval_string(Eval *e, const char *expr, uint64_t *out) {
    int ok = 1;
    e->p = expr;
    e->err = NULL;
    e->errbuf[0] = 0;
    *out = parse_or(e, &ok);
    ws(e);
    if (ok && e->p && *e->p) { eerr(e, "trailing junk near '%s'", e->p); ok = 0; }
    return ok ? 0 : -1;
}

/* ------------------------------------------------------------------------- */
/* parser                                                                    */
/* ------------------------------------------------------------------------- */

typedef struct {
    AecbDocument *doc;
    char *err;
    size_t err_size;
    int line;
    int ctx; /* 0 none, 1 image, 2 segment, 3 seal, 4 assert, 5 table, 6 row, 7..10 auto/repeat */
    int seg, seal, assertion, table, row;
    const char *current_file;
    int ctx_stack[8], seg_stack[8], seal_stack[8], assert_stack[8];
    int table_stack[8], row_stack[8];
    int sp;
} AecbParserCtx;

static void perr(AecbParserCtx *p, const char *fmt, ...) {
    va_list ap;
    char msg[512];
    if (!p || (p->err && p->err[0])) return;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (p->err && p->err_size)
        snprintf(p->err, p->err_size, "%s:%d: %s",
                 p->current_file ? p->current_file :
                 (p->doc->name ? p->doc->name : "<aecb>"), p->line, msg);
}

static int add_field(AecbDocument *doc, const char *value, AecbParserCtx *p) {
    char *tmp = dupstr(value), *parts[4];
    int n;
    uint64_t off;
    uint8_t width;
    int be;
    if (!tmp) return -1;
    n = split_commas(tmp, parts, 4);
    if (n < 3 || parse_u64(parts[0], &off) || parse_type(parts[1], &width, &be)) {
        perr(p, "Field needs [offset, type, expression]");
        free(tmp);
        return -1;
    }
    if (doc->field_count >= MAX_FIELD) { perr(p, "too many fields"); free(tmp); return -1; }
    doc->fields[doc->field_count].offset = off;
    doc->fields[doc->field_count].width = width;
    doc->fields[doc->field_count].be = be;
    doc->fields[doc->field_count].expr = dupstr(parts[2]);
    doc->field_count++;
    free(tmp);
    return 0;
}

static int add_auto_field(Field *fields, int *count, const char *value, AecbParserCtx *p) {
    char *tmp = dupstr(value), *parts[4];
    int n;
    uint64_t off;
    uint8_t width;
    int be;
    if (!tmp) return -1;
    n = split_commas(tmp, parts, 4);
    if (n < 3 || parse_u64(parts[0], &off) || parse_type(parts[1], &width, &be)) {
        perr(p, "Field needs [offset, type, expression]");
        free(tmp);
        return -1;
    }
    if (*count >= MAX_AUTO_FIELD) { perr(p, "too many table fields"); free(tmp); return -1; }
    fields[*count].offset = off;
    fields[*count].width = width;
    fields[*count].be = be;
    fields[*count].expr = dupstr(parts[2]);
    (*count)++;
    free(tmp);
    return 0;
}

static int add_row_field(Row *row, const char *value, AecbParserCtx *p) {
    char *tmp = dupstr(value), *parts[4];
    int n;
    uint64_t off;
    uint8_t width;
    int be;
    if (!tmp) return -1;
    n = split_commas(tmp, parts, 4);
    if (n < 3 || parse_u64(parts[0], &off) || parse_type(parts[1], &width, &be)) {
        perr(p, "row Field needs [offset, type, expression]");
        free(tmp);
        return -1;
    }
    if (row->field_count >= MAX_ROW_FIELD) { perr(p, "too many row fields"); free(tmp); return -1; }
    row->fields[row->field_count].offset = off;
    row->fields[row->field_count].width = width;
    row->fields[row->field_count].be = be;
    row->fields[row->field_count].expr = dupstr(parts[2]);
    row->field_count++;
    free(tmp);
    return 0;
}

static int parse_bytes(AecbDocument *doc, const char *value, AecbParserCtx *p) {
    char *tmp = dupstr(value), *parts[512];
    int n, i;
    uint64_t off;
    uint8_t *data = NULL;
    size_t size = 0;
    if (!tmp) return -1;
    n = split_commas(tmp, parts, 512);
    if (n < 2 || parse_u64(parts[0], &off)) {
        perr(p, "Bytes needs [offset, byte...]");
        free(tmp);
        return -1;
    }
    for (i = 1; i < n; i++) {
        char *s = trim(parts[i]);
        if (s[0] == '"') {
            char *q = s + 1;
            while (*q && *q != '"') {
                uint8_t b;
                if (*q == '\\' && q[1]) {
                    q++;
                    b = *q == 'n' ? '\n' : *q == 'r' ? '\r' : *q == 't' ? '\t' : *q == '0' ? 0 : (uint8_t)*q;
                } else b = (uint8_t)*q;
                data = (uint8_t *)realloc(data, size + 1);
                if (!data) { free(tmp); return -1; }
                data[size++] = b;
                q++;
            }
        } else {
            uint64_t v;
            if (parse_u64(s, &v) || v > 0xFF) {
                perr(p, "invalid byte '%s'", s);
                free(data); free(tmp);
                return -1;
            }
            data = (uint8_t *)realloc(data, size + 1);
            if (!data) { free(tmp); return -1; }
            data[size++] = (uint8_t)v;
        }
    }
    if (doc->bytes_count >= MAX_BYTES) { perr(p, "too many Bytes"); free(data); free(tmp); return -1; }
    doc->bytes[doc->bytes_count].offset = off;
    doc->bytes[doc->bytes_count].data = data;
    doc->bytes[doc->bytes_count].size = size;
    doc->bytes_count++;
    free(tmp);
    return 0;
}

static int parse_bitfield(AecbDocument *doc, const char *value, AecbParserCtx *p) {
    char *tmp = dupstr(value), *parts[5];
    int n;
    uint64_t off, bit, width;
    if (!tmp) return -1;
    n = split_commas(tmp, parts, 5);
    if (n < 4 || parse_u64(parts[0], &off) || parse_u64(parts[1], &bit) ||
        parse_u64(parts[2], &width) || width == 0 || width > 64 || bit > 7) {
        perr(p, "BitField needs [offset, bit(0..7), width(1..64), expression]");
        free(tmp);
        return -1;
    }
    if (doc->bit_count >= MAX_BITFIELD) { perr(p, "too many BitField directives"); free(tmp); return -1; }
    doc->bitfields[doc->bit_count].offset = off;
    doc->bitfields[doc->bit_count].bit = (uint8_t)bit;
    doc->bitfields[doc->bit_count].width = (uint8_t)width;
    doc->bitfields[doc->bit_count].expr = dupstr(parts[3]);
    doc->bit_count++;
    free(tmp);
    return 0;
}

static int parse_blob(AecbDocument *doc, const char *value, AecbParserCtx *p) {
    char *tmp = dupstr(value), *parts[4];
    int n;
    uint64_t off;
    char *path = NULL, *resolved = NULL;
    FILE *f;
    long sz;
    uint8_t *data;
    if (!tmp) return -1;
    n = split_commas(tmp, parts, 4);
    if (n < 2 || parse_u64(parts[0], &off)) {
        perr(p, "Blob needs [offset, path]");
        free(tmp);
        return -1;
    }
    path = translate_path(parts[1]);
    if (!path) { free(tmp); return -1; }
    resolved = join_dir(doc->source_dir, path);
    free(path);
    if (!resolved) { free(tmp); return -1; }
    f = fopen(resolved, "rb");
    if (!f) {
        perr(p, "cannot open Blob '%s': %s", resolved, strerror(errno));
        free(resolved); free(tmp);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { perr(p, "cannot size Blob '%s'", resolved); fclose(f); free(resolved); free(tmp); return -1; }
    data = (uint8_t *)malloc(sz ? (size_t)sz : 1);
    if (!data) { fclose(f); free(resolved); free(tmp); return -1; }
    if (sz && fread(data, 1, (size_t)sz, f) != (size_t)sz) {
        perr(p, "short read Blob '%s'", resolved);
        fclose(f); free(data); free(resolved); free(tmp);
        return -1;
    }
    fclose(f);
    if (doc->blob_count >= MAX_BLOB) {
        perr(p, "too many Blob directives");
        free(data); free(resolved); free(tmp);
        return -1;
    }
    doc->blobs[doc->blob_count].offset = off;
    doc->blobs[doc->blob_count].data = data;
    doc->blobs[doc->blob_count].size = (size_t)sz;
    doc->blob_count++;
    free(resolved);
    free(tmp);
    return 0;
}

static int parse_zone(AecbDocument *doc, Segment *s, const char *name,
                      const char *value, AecbParserCtx *p) {
    Zone *z;
    char *tmp, *parts[16];
    int n, i;
    if (s->zone_count >= MAX_ZONE) { perr(p, "too many zones in '%s'", s->name); return -1; }
    {
        int zi;
        for (zi = 0; zi < s->zone_count; zi++) {
            if (!strcmp(s->zones[zi].name, name)) {
                perr(p, "duplicate zone '%s' in segment '%s'", name, s->name);
                return -1;
            }
        }
    }
    z = &s->zones[s->zone_count++];
    memset(z, 0, sizeof(*z));
    z->name = dupstr(name);
    z->align = 16;
    tmp = dupstr(value);
    if (!tmp) return -1;
    n = split_commas(tmp, parts, 16);
    for (i = 0; i < n; i++) {
        char *eq;
        if (!parts[i] || !*parts[i]) continue;
        eq = strchr(parts[i], '=');
        if (!eq) {
            if (!strcasecmp(parts[i], "bss")) { z->bss = 1; continue; }
            perr(p, "unknown zone attribute '%s'", parts[i]);
            free(tmp);
            return -1;
        }
        *eq = 0;
        {
            uint64_t v;
            if (parse_u64(trim(eq + 1), &v)) {
                perr(p, "invalid zone value '%s'", eq + 1);
                free(tmp);
                return -1;
            }
            if (!strcasecmp(trim(parts[i]), "align")) z->align = v;
            else if (!strcasecmp(trim(parts[i]), "file")) { z->file = v; z->file_set = 1; }
            else if (!strcasecmp(trim(parts[i]), "vaddr")) { z->vaddr = v; z->vaddr_set = 1; }
            else if (!strcasecmp(trim(parts[i]), "fill")) z->fill = v;
            else { perr(p, "unknown zone attribute '%s'", parts[i]); free(tmp); return -1; }
        }
    }
    free(tmp);
    return 0;
}


static char *aecb_resolve_source_path(AecbDocument *doc, const char *value) {
    char *translated = translate_path(value);
    char *joined;
    char resolved[4096];
    if (!translated) return NULL;
    if (translated[0] == '/' || (isalpha((unsigned char)translated[0]) && translated[1] == ':')) {
        return translated;
    }
    joined = join_dir(doc->source_dir, translated);
    free(translated);
    if (!joined) return NULL;
#ifdef _WIN32
    if (_fullpath(resolved, joined, sizeof(resolved))) {
        free(joined);
        return dupstr(resolved);
    }
#else
    if (realpath(joined, resolved)) {
        free(joined);
        return dupstr(resolved);
    }
#endif
    return joined;
}

static int aecb_add_library(AecbDocument *doc, const char *name, const char *value,
                            AecbLibraryKind kind, AecbParserCtx *p) {
    int i;
    LibraryDecl *lib;
    if (!name || !name[0]) { perr(p, "library name is empty"); return -1; }
    for (i = 0; i < doc->library_count; i++) {
        if (!strcasecmp(doc->libraries[i].name, name)) {
            perr(p, "duplicate library '%s'", name);
            return -1;
        }
    }
    if (doc->library_count >= MAX_LIBRARIES) {
        perr(p, "too many library declarations");
        return -1;
    }
    lib = &doc->libraries[doc->library_count++];
    memset(lib, 0, sizeof(*lib));
    lib->name = dupstr(name);
    lib->kind = kind;
    if (kind == AECB_LIBRARY_DLL) {
        /* A PE import names the DLL as the loader sees it, not a host path. */
        char *trans = translate_path(value);
        char *base = trans ? strrchr(trans, '/') : NULL;
        char *back = trans ? strrchr(trans, '\\') : NULL;
        if (back && (!base || back > base)) base = back;
        lib->path = dupstr(base ? base + 1 : (trans ? trans : value));
        free(trans);
    } else {
        lib->path = aecb_resolve_source_path(doc, value);
    }
    if (!lib->name || !lib->path) return -1;
    return 0;
}

static int aecb_export_parts(const char *key, const char *prefix,
                             char *library, size_t library_size,
                             char *name, size_t name_size) {
    const char *rest;
    const char *slash;
    size_t n;
    if (!key || !prefix || strncmp(key, prefix, strlen(prefix)) != 0) return -1;
    rest = key + strlen(prefix);
    slash = strchr(rest, '/');
    if (!slash || slash == rest) return -1;
    n = (size_t)(slash - rest);
    if (n >= library_size) n = library_size - 1;
    memcpy(library, rest, n);
    library[n] = '\0';
    snprintf(name, name_size, "%s", slash + 1);
    return name[0] ? 0 : -1;
}

static int aecb_add_export(AecbDocument *doc, const char *library, const char *name,
                           const char *value, int offset_only, AecbParserCtx *p) {
    int i;
    ExportDecl *ex = NULL;
    for (i = 0; i < doc->export_count; i++) {
        if (!strcasecmp(doc->exports[i].library, library) &&
            !strcasecmp(doc->exports[i].name, name)) {
            ex = &doc->exports[i];
            break;
        }
    }
    if (!ex) {
        if (doc->export_count >= MAX_EXPORTS) {
            perr(p, "too many export declarations");
            return -1;
        }
        ex = &doc->exports[doc->export_count++];
        memset(ex, 0, sizeof(*ex));
        ex->library = dupstr(library);
        ex->name = dupstr(name);
        if (!ex->library || !ex->name) return -1;
    }
    if (offset_only) {
        uint64_t off;
        if (parse_u64(value, &off)) {
            perr(p, "invalid static offset '%s' for '%s'", value, name);
            return -1;
        }
        ex->offset = off;
        ex->has_offset = 1;
    } else {
        free(ex->symbol);
        ex->symbol = dupstr(value);
        if (!ex->symbol) return -1;
    }
    return 0;
}

static int process_key(AecbParserCtx *p, const char *key, const char *value) {
    AecbDocument *doc = p->doc;
    uint64_t v;
    if (!strncasecmp(key, "Dylib/", 6)) {
        if (p->ctx != 0) { perr(p, "Dylib declarations belong at the document root"); return -1; }
        return aecb_add_library(doc, key + 6, value, AECB_LIBRARY_DYLIB, p);
    }
    if (!strncasecmp(key, "Dll/", 4)) {
        if (p->ctx != 0) { perr(p, "Dll declarations belong at the document root"); return -1; }
        return aecb_add_library(doc, key + 4, value, AECB_LIBRARY_DLL, p);
    }
    if (!strncasecmp(key, "Static/", 7)) {
        if (p->ctx != 0) { perr(p, "Static declarations belong at the document root"); return -1; }
        return aecb_add_library(doc, key + 7, value, AECB_LIBRARY_STATIC, p);
    }
    if (!strncasecmp(key, "Export/", 7)) {
        char lib[128], name[256];
        if (p->ctx != 0) { perr(p, "Export declarations belong at the document root"); return -1; }
        if (aecb_export_parts(key, "Export/", lib, sizeof(lib), name, sizeof(name)) != 0) {
            perr(p, "malformed Export key '%s' (expected Export/<library>/<name>)", key);
            return -1;
        }
        return aecb_add_export(doc, lib, name, value, 0, p);
    }
    if (!strncasecmp(key, "StaticOffset/", 13)) {
        char lib[128], name[256];
        if (p->ctx != 0) { perr(p, "StaticOffset declarations belong at the document root"); return -1; }
        if (aecb_export_parts(key, "StaticOffset/", lib, sizeof(lib), name, sizeof(name)) != 0) {
            perr(p, "malformed StaticOffset key '%s'", key);
            return -1;
        }
        return aecb_add_export(doc, lib, name, value, 1, p);
    }
    if (!strncasecmp(key, "Zone/", 5)) {
        if (p->ctx != 2 || p->seg < 0) { perr(p, "Zone outside Segment"); return -1; }
        return parse_zone(doc, &doc->segs[p->seg], key + 5, value, p);
    }
    if (!strcasecmp(key, "Field")) {
        if (p->ctx == 0 || p->ctx == 1) return add_field(doc, value, p);
        if (p->ctx == 6 && p->table >= 0 && p->row >= 0)
            return add_row_field(&doc->tables[p->table].rows[p->row], value, p);
        if (p->ctx == 7) return add_auto_field(doc->symbols.fields, &doc->symbols.field_count, value, p);
        if (p->ctx == 8) return add_auto_field(doc->imports.fields, &doc->imports.field_count, value, p);
        if (p->ctx == 10) return add_auto_field(doc->repeat.fields, &doc->repeat.field_count, value, p);
        perr(p, "Field inside this block is not supported");
        return -1;
    }
    if (!strcasecmp(key, "Bytes")) {
        if (p->ctx == 0 || p->ctx == 1) return parse_bytes(doc, value, p);
        perr(p, "Bytes inside this block is not supported");
        return -1;
    }
    if (!strcasecmp(key, "BitField")) {
        if (p->ctx == 0 || p->ctx == 1) return parse_bitfield(doc, value, p);
        perr(p, "BitField inside this block is not supported");
        return -1;
    }
    if (!strcasecmp(key, "Blob")) {
        if (p->ctx == 0 || p->ctx == 1) return parse_blob(doc, value, p);
        perr(p, "Blob inside this block is not supported");
        return -1;
    }
    if (p->ctx == 10) {
        RepeatBlock *r = &doc->repeat;
        if (!strcasecmp(key, "At")) { free(r->at_expr); r->at_expr = dupstr(value); }
        else if (!strcasecmp(key, "Count")) { free(r->count_expr); r->count_expr = dupstr(value); }
        else if (!strcasecmp(key, "Stride")) { free(r->stride_expr); r->stride_expr = dupstr(value); }
        else if (!strcasecmp(key, "Align")) { free(r->align_expr); r->align_expr = dupstr(value); }
        else if (!strcasecmp(key, "When")) { free(r->when_expr); r->when_expr = dupstr(value); }
        else if (!strcasecmp(key, "Field")) return add_auto_field(r->fields, &r->field_count, value, p);
        else { perr(p, "unknown Repeat key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 7 || p->ctx == 8) {
        AutoTable *t = (p->ctx == 7) ? &doc->symbols : &doc->imports;
        if (!strcasecmp(key, "At")) { free(t->at_expr); t->at_expr = dupstr(value); }
        else if (!strcasecmp(key, "Stride")) { free(t->stride_expr); t->stride_expr = dupstr(value); }
        else if (!strcasecmp(key, "Align")) { free(t->align_expr); t->align_expr = dupstr(value); }
        else if (!strcasecmp(key, "Field")) return add_auto_field(t->fields, &t->field_count, value, p);
        else { perr(p, "unknown Symbol/Import key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 9) {
        if (!strcasecmp(key, "At")) { free(doc->strings.at_expr); doc->strings.at_expr = dupstr(value); }
        else if (!strcasecmp(key, "Align")) { free(doc->strings.align_expr); doc->strings.align_expr = dupstr(value); }
        else { perr(p, "unknown Strings key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 5) {
        Table *t = &doc->tables[p->table];
        if (!strcasecmp(key, "At")) { free(t->at_expr); t->at_expr = dupstr(value); }
        else if (!strcasecmp(key, "Stride")) { free(t->stride_expr); t->stride_expr = dupstr(value); }
        else if (!strcasecmp(key, "Align")) { free(t->align_expr); t->align_expr = dupstr(value); }
        else if (!strcasecmp(key, "Count")) { free(t->count_expr); t->count_expr = dupstr(value); }
        else { perr(p, "unknown Table key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 6) {
        Row *r = &doc->tables[p->table].rows[p->row];
        if (!strcasecmp(key, "When")) { free(r->when_expr); r->when_expr = dupstr(value); }
        else if (!strcasecmp(key, "Size")) { free(r->size_expr); r->size_expr = dupstr(value); }
        else if (!strcasecmp(key, "Field")) return add_row_field(r, value, p);
        else { perr(p, "unknown Row key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 0 || p->ctx == 1) {
        if (!strcasecmp(key, "Base")) { if (parse_u64(value, &v)) goto bad; doc->base = v; }
        else if (!strcasecmp(key, "File/Align") || !strcasecmp(key, "file-align")) { if (parse_u64(value, &v)) goto bad; doc->file_align = v; }
        else if (!strcasecmp(key, "Memory/Align") || !strcasecmp(key, "memory-align")) { if (parse_u64(value, &v)) goto bad; doc->mem_align = v; }
        else if (!strcasecmp(key, "Fill")) { if (parse_u64(value, &v) || v > 0xFF) goto bad; doc->fill = v; }
        else if (!strcasecmp(key, "Output")) { free(doc->output); doc->output = translate_path(value); }
        else if (!strcasecmp(key, "Runtime")) { free(doc->runtime); doc->runtime = dupstr(value); }
        else if (!strcasecmp(key, "ABI")) { free(doc->abi); doc->abi = translate_path(value); }
        else if (!strcasecmp(key, "Isa")) { free(doc->isa); doc->isa = dupstr(value); }
        else if (!strcasecmp(key, "Bits")) { if (parse_u64(value, &v)) goto bad; doc->bits = (int)v; }
        else if (!strcasecmp(key, "Endian")) {
            if (!strcasecmp(value, "little")) doc->be = 0;
            else if (!strcasecmp(value, "big")) doc->be = 1;
            else { perr(p, "Endian must be little or big"); return -1; }
        } else if (!strcasecmp(key, "Size")) {
            if (parse_u64(value, &v)) goto bad;
            doc->image_size = v; doc->image_size_fixed = 1;
        } else { perr(p, "unknown Blueprint/Image key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 2) {
        Segment *s = &doc->segs[p->seg];
        if (!strcasecmp(key, "File")) { if (parse_u64(value, &v)) goto bad; s->file = v; s->file_set = 1; }
        else if (!strcasecmp(key, "Vaddr")) { if (parse_u64(value, &v)) goto bad; s->vaddr = v; s->vaddr_set = 1; }
        else if (!strcasecmp(key, "Align")) { if (parse_u64(value, &v) || !v) goto bad; s->align = v; }
        else if (!strcasecmp(key, "Perm")) { free(s->perm); s->perm = dupstr(value); }
        else { perr(p, "unknown Segment key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 3) {
        Seal *s = &doc->seals[p->seal];
        if (!strcasecmp(key, "Kind")) { free(s->kind); s->kind = dupstr(value); }
        else if (!strcasecmp(key, "At")) { free(s->at); s->at = dupstr(value); }
        else if (!strcasecmp(key, "From")) { free(s->from); s->from = dupstr(value); }
        else if (!strcasecmp(key, "To")) { free(s->to); s->to = dupstr(value); }
        else { perr(p, "unknown Seal key '%s'", key); return -1; }
        return 0;
    }
    if (p->ctx == 4) {
        Assertion *a = &doc->asserts[p->assertion];
        if (!strcasecmp(key, "Expr")) { free(a->expr); a->expr = dupstr(value); }
        else if (!strcasecmp(key, "Message")) { free(a->message); a->message = dupstr(value); }
        else { perr(p, "unknown Assert key '%s'", key); return -1; }
        return 0;
    }
    perr(p, "key '%s' outside a section", key);
    return -1;
bad:
    perr(p, "invalid numeric value '%s' for '%s'", value, key);
    return -1;
}

static void push_ctx(AecbParserCtx *p) {
    if (!p || p->sp >= 8) return;
    p->ctx_stack[p->sp] = p->ctx;
    p->seg_stack[p->sp] = p->seg;
    p->seal_stack[p->sp] = p->seal;
    p->assert_stack[p->sp] = p->assertion;
    p->table_stack[p->sp] = p->table;
    p->row_stack[p->sp] = p->row;
    p->sp++;
}

static void pop_ctx(AecbParserCtx *p) {
    if (!p) return;
    if (p->sp > 0) {
        p->sp--;
        p->ctx = p->ctx_stack[p->sp];
        p->seg = p->seg_stack[p->sp];
        p->seal = p->seal_stack[p->sp];
        p->assertion = p->assert_stack[p->sp];
        p->table = p->table_stack[p->sp];
        p->row = p->row_stack[p->sp];
    } else {
        p->ctx = 0;
        p->seg = p->seal = p->assertion = p->table = p->row = -1;
    }
}

static int section(AecbParserCtx *p, char *line) {
    AecbDocument *doc = p->doc;
    char name[256];
    const char *after = NULL;
    char *s;
    int pc, pt, pr;
    if (leading_bracket(trim(line + 1), name, sizeof(name), &after)) {
        perr(p, "malformed section header");
        return -1;
    }
    s = trim((char *)after);
    if (*s == ':') {
        s = trim(s + 1);
        if (*s == '\\') s++;
        if (!strcasecmp(name, "Blueprint")) { free(doc->name); doc->name = dupstr(trim(s)); }
        return 0;
    }
    if (*s != '{') { perr(p, "expected ':' or '{' after '[%s]'", name); return -1; }
    pc = p->ctx; pt = p->table; pr = p->row;
    push_ctx(p);
    if (!strcasecmp(name, "Image")) { p->ctx = 1; return 1; }
    if (!strncasecmp(name, "Segment/", 8)) {
        Segment *seg;
        int si;
        if (doc->seg_count >= MAX_SEG) { perr(p, "too many segments"); return -1; }
        for (si = 0; si < doc->seg_count; si++) {
            if (!strcmp(doc->segs[si].name, name + 8)) {
                perr(p, "duplicate segment '%s'", name + 8);
                return -1;
            }
        }
        seg = &doc->segs[doc->seg_count++];
        memset(seg, 0, sizeof(*seg));
        seg->name = dupstr(name + 8);
        seg->align = 0x1000;
        p->seg = doc->seg_count - 1;
        p->ctx = 2;
        return 1;
    }
    if (!strncasecmp(name, "Table/", 6)) {
        Table *t;
        if (doc->table_count >= MAX_TABLE) { perr(p, "too many tables"); return -1; }
        t = &doc->tables[doc->table_count++];
        memset(t, 0, sizeof(*t));
        t->name = dupstr(name + 6);
        t->nested = (pc == 6);
        t->parent_table = t->nested ? pt : -1;
        t->parent_row = t->nested ? pr : -1;
        p->table = doc->table_count - 1;
        p->ctx = 5;
        return 1;
    }
    if (!strcasecmp(name, "Repeat")) { doc->has_repeat = 1; p->ctx = 10; return 1; }
    if (!strcasecmp(name, "Symbols")) { doc->has_symbols = 1; p->ctx = 7; return 1; }
    if (!strcasecmp(name, "Imports")) { doc->has_imports = 1; p->ctx = 8; return 1; }
    if (!strcasecmp(name, "Strings")) { doc->has_strings = 1; p->ctx = 9; return 1; }
    if (!strcasecmp(name, "Seal")) {
        if (doc->seal_count >= MAX_SEAL) { perr(p, "too many seals"); return -1; }
        p->seal = doc->seal_count++;
        p->ctx = 3;
        return 1;
    }
    if (!strcasecmp(name, "Assert")) {
        if (doc->assert_count >= MAX_ASSERT) { perr(p, "too many asserts"); return -1; }
        p->assertion = doc->assert_count++;
        p->ctx = 4;
        return 1;
    }
    perr(p, "unknown block '[%s]'", name);
    return -1;
}

static char *path_dir(const char *path) {
    const char *slash = path ? strrchr(path, '/') : NULL;
    char *dir;
    size_t n;
    if (!slash) return dupstr(".");
    n = (size_t)(slash - path);
    dir = (char *)malloc(n + 1);
    if (!dir) return NULL;
    memcpy(dir, path, n);
    dir[n] = 0;
    return dir;
}

static int parse_into(const char *path, AecbParserCtx *p, int depth);

static int parse_include(AecbParserCtx *p, const char *value, const char *parent,
                         int depth) {
    char *translated;
    char *dir;
    char *full;
    char *saved_dir;
    const char *saved_file = p->current_file;
    int rc;
    if (depth >= 8) {
        perr(p, "Include nesting too deep");
        return -1;
    }
    if (p->ctx != 0) {
        perr(p, "Include is only allowed at the document root");
        return -1;
    }
    translated = translate_path(value);
    if (!translated) return -1;
    dir = path_dir(parent);
    full = (translated[0] == '/') ? dupstr(translated) : join_dir(dir, translated);
    free(dir);
    free(translated);
    if (!full) return -1;
    saved_dir = p->doc->source_dir;
    p->doc->source_dir = path_dir(full);
    p->current_file = full;
    rc = parse_into(full, p, depth + 1);
    free(p->doc->source_dir);
    p->doc->source_dir = saved_dir;
    p->current_file = saved_file;
    free(full);
    return rc;
}

static int parse_into(const char *path, AecbParserCtx *p, int depth) {
    FILE *f = fopen(path, "r");
    char line[4096];
    if (!f) {
        perr(p, "cannot open '%s': %s", path, strerror(errno));
        return -1;
    }
    while (fgets(line, sizeof(line), f)) {
        char *t;
        p->line++;
        strip_comment(line);
        t = trim(line);
        if (!*t) continue;
        if (*t == '}') {
            pop_ctx(p);
            continue;
        }
        if (!strncasecmp(t, "[Include]", 9) && p->ctx == 0) {
            char key[256], value[4096];
            if (parse_kv(t, key, sizeof(key), value, sizeof(value)) ||
                strcasecmp(key, "Include")) {
                perr(p, "malformed Include");
                fclose(f);
                return -1;
            }
            if (parse_include(p, value, path, depth) != 0) {
                fclose(f);
                return -1;
            }
            continue;
        }
        if (*t == '>') {
            int r = section(p, t);
            if (r < 0) { fclose(f); return -1; }
            continue;
        }
        if (p->ctx == 5 && !strncasecmp(t, "[Row]", 5) && strchr(t, '{')) {
            char key[256], value[4096];
            Table *tb = &p->doc->tables[p->table];
            if (parse_kv(t, key, sizeof(key), value, sizeof(value)) || tb->row_count >= MAX_ROW) {
                perr(p, "malformed Row block");
                fclose(f);
                return -1;
            }
            if (!strcasecmp(key, "Row")) {
                Row *r;
                push_ctx(p);
                r = &tb->rows[tb->row_count++];
                memset(r, 0, sizeof(*r));
                r->name = dupstr(value);
                p->row = tb->row_count - 1;
                p->ctx = 6;
                continue;
            }
        }
        {
            char key[256], value[4096];
            if (parse_kv(t, key, sizeof(key), value, sizeof(value))) {
                perr(p, "expected '[Key]: [Value]'");
                fclose(f);
                return -1;
            }
            if (process_key(p, key, value)) {
                fclose(f);
                return -1;
            }
        }
    }
    fclose(f);
    return 0;
}

AecbDocument *aecb_parse_file(const char *path, char *err, size_t err_size) {
    AecbDocument *doc;
    AecbParserCtx p;
    if (err && err_size) err[0] = 0;
    doc = (AecbDocument *)calloc(1, sizeof(*doc));
    if (!doc) return NULL;
    doc->bits = 64;
    doc->file_align = 0x1000;
    doc->mem_align = 0x1000;
    doc->source_dir = path_dir(path);
    memset(&p, 0, sizeof(p));
    p.doc = doc;
    p.err = err;
    p.err_size = err_size;
    p.seg = p.seal = p.assertion = p.table = p.row = -1;
    p.current_file = path;
    if (parse_into(path, &p, 0) != 0) {
        aecb_destroy(doc);
        return NULL;
    }
    {
        int i;
        for (i = 0; i < doc->export_count; i++) {
            ExportDecl *ex = &doc->exports[i];
            LibraryDecl *lib = NULL;
            int j;
            for (j = 0; j < doc->library_count; j++) {
                if (!strcasecmp(doc->libraries[j].name, ex->library)) {
                    lib = &doc->libraries[j];
                    break;
                }
            }
            if (!lib) {
                if (err && err_size) {
                    snprintf(err, err_size, "export '%s' names unknown library '%s'",
                             ex->name, ex->library);
                }
                aecb_destroy(doc);
                return NULL;
            }
            if (lib->kind != AECB_LIBRARY_STATIC && ex->has_offset) {
                if (err && err_size) {
                    snprintf(err, err_size,
                             "StaticOffset is only valid for a [Static] library ('%s')",
                             ex->library);
                }
                aecb_destroy(doc);
                return NULL;
            }
        }
    }
    if (!doc->name) doc->name = dupstr("custom");
    if (!doc->runtime) doc->runtime = dupstr("none");
    if (!doc->isa) doc->isa = dupstr("arm64");
    return doc;
}

/* ------------------------------------------------------------------------- */
/* layout / emission                                                         */
/* ------------------------------------------------------------------------- */

static uint64_t zone_size(AecbDocument *doc, const char *name, size_t code,
                          size_t mirror, size_t truth, uint64_t pulse, int *found) {
    if (!strncmp(name, "use/", 4)) {
        size_t i;
        for (i = 0; i < doc->artifact_count; i++) {
            if (strcmp(doc->artifacts[i].name, name + 4) == 0) {
                *found = 1;
                return doc->artifacts[i].size;
            }
        }
        *found = 0;
        return 0;
    }
    *found = 1;
    if (!strcmp(name, "act/flow")) return code;
    if (!strcmp(name, "constant/truth")) return truth;
    if (!strcmp(name, "mirror/state")) return mirror;
    if (!strcmp(name, "pulse/memory")) return pulse;
    *found = 0;
    return 0;
}

static int mkdir_parents(const char *path) {
    char tmp[4096];
    char *p;
    if (!path) return -1;
    snprintf(tmp, sizeof(tmp), "%s", path);
    p = strrchr(tmp, '/');
    if (!p || p == tmp) return 0;
    *p = 0;
    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (AECB_Mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (AECB_Mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int write_atomic(const char *path, const uint8_t *data, size_t size,
                        char *err, size_t err_size) {
    char tmp[4096];
    FILE *f;
    int fd;
    if (mkdir_parents(path) != 0) {
        snprintf(err, err_size, "cannot create parent directory for '%s': %s", path, strerror(errno));
        return -1;
    }
    snprintf(tmp, sizeof(tmp), "%s.aecb-tmp.%ld", path, (long)getpid());
    fd = open(tmp, O_CREAT | O_TRUNC | O_WRONLY, 0755);
    if (fd < 0) { snprintf(err, err_size, "cannot create '%s': %s", tmp, strerror(errno)); return -1; }
    f = fdopen(fd, "wb");
    if (!f) { snprintf(err, err_size, "fdopen '%s': %s", tmp, strerror(errno)); close(fd); unlink(tmp); return -1; }
    if (fwrite(data, 1, size, f) != size) {
        snprintf(err, err_size, "short write '%s': %s", tmp, strerror(errno));
        fclose(f); unlink(tmp); return -1;
    }
    if (fflush(f) || AECB_FSYNC(fd) || fclose(f)) {
        snprintf(err, err_size, "flush/close '%s': %s", tmp, strerror(errno));
        unlink(tmp); return -1;
    }
    if (chmod(tmp, 0755) || rename(tmp, path)) {
        snprintf(err, err_size, "rename '%s' -> '%s': %s", tmp, path, strerror(errno));
        unlink(tmp); return -1;
    }
    return 0;
}

static int string_append(uint8_t **buf, size_t *len, size_t *cap,
                         const char *s, uint32_t *offset) {
    size_t n;
    if (!s) s = "";
    n = strlen(s) + 1;
    if (*len + n > *cap) {
        size_t nc = *cap ? *cap * 2 : 256;
        uint8_t *nb;
        while (nc < *len + n) nc *= 2;
        nb = (uint8_t *)realloc(*buf, nc);
        if (!nb) return -1;
        *buf = nb;
        *cap = nc;
    }
    if (offset) *offset = (uint32_t)*len;
    memcpy(*buf + *len, s, n);
    *len += n;
    return 0;
}

static int build_symbol_strings(AecbDocument *doc, const CodegenSymbol *syms,
                                size_t nsym, const CodegenImport *imps,
                                size_t nimp) {
    size_t cap = 0, len = 0;
    uint8_t *buf = NULL;
    size_t i;
    doc->strings.symbol_count = nsym;
    doc->strings.import_count = nimp;
    doc->strings.library_count = (size_t)doc->library_count;
    doc->strings.export_count = (size_t)doc->export_count;
    doc->strings.symbol_name = nsym ? (uint32_t *)calloc(nsym, sizeof(uint32_t)) : NULL;
    doc->strings.import_symbol = nimp ? (uint32_t *)calloc(nimp, sizeof(uint32_t)) : NULL;
    doc->strings.import_dylib = nimp ? (uint32_t *)calloc(nimp, sizeof(uint32_t)) : NULL;
    doc->strings.library_name = doc->library_count ? (uint32_t *)calloc((size_t)doc->library_count, sizeof(uint32_t)) : NULL;
    doc->strings.library_path = doc->library_count ? (uint32_t *)calloc((size_t)doc->library_count, sizeof(uint32_t)) : NULL;
    doc->strings.export_symbol = doc->export_count ? (uint32_t *)calloc((size_t)doc->export_count, sizeof(uint32_t)) : NULL;
    if ((nsym && !doc->strings.symbol_name) || (nimp && (!doc->strings.import_symbol || !doc->strings.import_dylib)) ||
        (doc->library_count && (!doc->strings.library_name || !doc->strings.library_path)) ||
        (doc->export_count && !doc->strings.export_symbol))
        return -1;
    for (i = 0; i < nsym; i++) {
        if (string_append(&buf, &len, &cap, syms[i].name, &doc->strings.symbol_name[i]) != 0) {
            free(buf); return -1;
        }
    }
    for (i = 0; i < nimp; i++) {
        if (string_append(&buf, &len, &cap, imps[i].symbol, &doc->strings.import_symbol[i]) != 0 ||
            string_append(&buf, &len, &cap, imps[i].dylib, &doc->strings.import_dylib[i]) != 0) {
            free(buf); return -1;
        }
    }
    for (i = 0; i < (size_t)doc->library_count; i++) {
        if (string_append(&buf, &len, &cap, doc->libraries[i].name,
                          &doc->strings.library_name[i]) != 0 ||
            string_append(&buf, &len, &cap, doc->libraries[i].path,
                          &doc->strings.library_path[i]) != 0) {
            free(buf); return -1;
        }
    }
    for (i = 0; i < (size_t)doc->export_count; i++) {
        if (string_append(&buf, &len, &cap, doc->exports[i].symbol,
                          &doc->strings.export_symbol[i]) != 0) {
            free(buf); return -1;
        }
    }
    doc->strings.data = buf;
    doc->strings.size = len;
    return 0;
}

static void put_bits(uint8_t *image, size_t image_size, uint64_t off,
                     uint8_t bit, uint8_t width, uint64_t value) {
    uint8_t i;
    for (i = 0; i < width; i++) {
        uint64_t pos = off * 8u + bit + i;
        uint64_t byte = pos / 8u;
        uint8_t mask = (uint8_t)(1u << (pos % 8u));
        if (byte >= image_size) return;
        if ((value >> i) & 1u) image[byte] |= mask;
        else image[byte] &= (uint8_t)~mask;
    }
}

static uint64_t auto_row_max(const AutoTable *t) {
    uint64_t m = 0;
    int i;
    for (i = 0; i < t->field_count; i++) {
        uint64_t e = t->fields[i].offset + t->fields[i].width;
        if (e > m) m = e;
    }
    return m;
}

static uint64_t field_max(const Field *fields, int count) {
    uint64_t m = 0;
    int i;
    for (i = 0; i < count; i++) {
        uint64_t e = fields[i].offset + fields[i].width;
        if (e > m) m = e;
    }
    return m;
}

static uint64_t table_row_max(const Table *t) {
    uint64_t m = 0;
    int r;
    for (r = 0; r < t->row_count; r++) {
        uint64_t e = field_max(t->rows[r].fields, t->rows[r].field_count);
        if (e > m) m = e;
    }
    return m;
}

static int emit_table_rows(AecbDocument *doc, int ti, Eval *ev,
                           uint8_t *image, uint64_t image_size,
                           uint64_t parent_base, char *err, size_t err_size,
                           int depth) {
    Table *t;
    uint64_t cursor2, at, stride, align;
    int emitted = 0, r;
    if (!doc || !ev || ti < 0 || ti >= doc->table_count) return -1;
    if (depth > 8) {
        snprintf(err, err_size, "aecb: nested table depth exceeds 8");
        return -1;
    }
    t = &doc->tables[ti];
    at = t->nested ? parent_base : 0;
    if (t->at_expr) {
        uint64_t v = 0;
        ev->row_offset = parent_base;
        if (eval_string(ev, t->at_expr, &v)) {
            snprintf(err, err_size, "aecb: table '%s' At: %s", t->name,
                     ev->err ? ev->err : "?");
            return -1;
        }
        at += v;
    }
    stride = t->stride;
    if (t->stride_expr && eval_string(ev, t->stride_expr, &stride)) {
        snprintf(err, err_size, "aecb: table '%s' Stride: %s", t->name,
                 ev->err ? ev->err : "?");
        return -1;
    }
    align = t->align ? t->align : 1;
    if (t->align_expr && eval_string(ev, t->align_expr, &align)) {
        snprintf(err, err_size, "aecb: table '%s' Align: %s", t->name,
                 ev->err ? ev->err : "?");
        return -1;
    }
    if (!align) align = 1;
    t->at = at; t->stride = stride; t->align = align;
    cursor2 = at;
    for (r = 0; r < t->row_count; r++) {
        Row *row = &t->rows[r];
        uint64_t base = stride ? at + (uint64_t)emitted * stride : cursor2;
        uint64_t rowsize = 0, when = 1;
        int fi, ni;
        ev->table = t;
        ev->row = row;
        ev->row_index = (uint64_t)emitted;
        ev->row_offset = base;
        if (row->when_expr && eval_string(ev, row->when_expr, &when)) {
            snprintf(err, err_size, "aecb: row When: %s", ev->err ? ev->err : "?");
            return -1;
        }
        if (!when) continue;
        for (fi = 0; fi < row->field_count; fi++) {
            uint64_t end = row->fields[fi].offset + row->fields[fi].width;
            if (end > rowsize) rowsize = end;
        }
        if (row->size_expr && eval_string(ev, row->size_expr, &rowsize)) {
            snprintf(err, err_size, "aecb: row Size: %s", ev->err ? ev->err : "?");
            return -1;
        }
        ev->row_size = rowsize;
        row->base = base;
        for (fi = 0; fi < row->field_count; fi++) {
            Field *f = &row->fields[fi];
            uint64_t v, dst = base + f->offset;
            if (dst + f->width > image_size) {
                snprintf(err, err_size, "aecb: table '%s' field exceeds image", t->name);
                return -1;
            }
            if (eval_string(ev, f->expr, &v)) {
                snprintf(err, err_size, "aecb: table '%s' field: %s", t->name,
                         ev->err ? ev->err : "?");
                return -1;
            }
            put_int(image + dst, v, f->width, f->be);
        }
        for (ni = 0; ni < doc->table_count; ni++) {
            if (doc->tables[ni].nested &&
                doc->tables[ni].parent_table == ti &&
                doc->tables[ni].parent_row == r) {
                if (emit_table_rows(doc, ni, ev, image, image_size, base,
                                    err, err_size, depth + 1) != 0)
                    return -1;
            }
        }
        if (!stride) cursor2 = align_up(base + rowsize, align);
        emitted++;
    }
    t->count = emitted;
    return 0;
}

static int ranges_overlap(uint64_t a, uint64_t asz, uint64_t b, uint64_t bsz) {
    return asz && bsz && a < b + bsz && b < a + asz;
}

static int validate_layout(AecbDocument *doc, char *err, size_t err_size) {
    int i, j, zi, zj;
    for (i = 0; i < doc->seg_count; i++) {
        Segment *a = &doc->segs[i];
        for (zi = 0; zi < a->zone_count; zi++) {
            Zone *za = &a->zones[zi];
            for (zj = zi + 1; zj < a->zone_count; zj++) {
                Zone *zb = &a->zones[zj];
                if (!za->bss && !zb->bss &&
                    ranges_overlap(za->file, za->size, zb->file, zb->size)) {
                    snprintf(err, err_size,
                             "aecb: zones '%s' and '%s' overlap in file space",
                             za->name, zb->name);
                    return -1;
                }
                if (ranges_overlap(za->vaddr, za->size, zb->vaddr, zb->size)) {
                    snprintf(err, err_size,
                             "aecb: zones '%s' and '%s' overlap in memory",
                             za->name, zb->name);
                    return -1;
                }
            }
        }
        for (j = i + 1; j < doc->seg_count; j++) {
            Segment *b = &doc->segs[j];
            if (ranges_overlap(a->file, a->file_size, b->file, b->file_size)) {
                snprintf(err, err_size,
                         "aecb: segments '%s' and '%s' overlap in file space",
                         a->name, b->name);
                return -1;
            }
            if (ranges_overlap(a->vaddr, a->mem_size, b->vaddr, b->mem_size)) {
                snprintf(err, err_size,
                         "aecb: segments '%s' and '%s' overlap in memory",
                         a->name, b->name);
                return -1;
            }
        }
    }
    return 0;
}

int aecb_emit(AecbDocument *doc, CodeGenerator *gen,
              const uint8_t *code, size_t code_size,
              const uint8_t *mirror, size_t mirror_size,
              const uint8_t *truth, size_t truth_size,
              uint64_t pulse_size,
              const char *output_override,
              int verbose, char *err, size_t err_size) {
    Eval ev;
    uint64_t cursor = 0, image_size, genesis_off, genesis_addr = 0;
    uint64_t act_va = 0, truth_va = 0, pulse_va = 0;
    uint8_t *image = NULL, *code_work = NULL;
    int i, j, rc = -1;
    const char *out;
    const CodegenSymbol *syms = NULL;
    const CodegenImport *imps = NULL;
    size_t nsym = 0, nimp = 0;

    if (err && err_size) err[0] = 0;
    if (!doc || !gen || !code) {
        if (err && err_size) snprintf(err, err_size, "aecb: null document/generator/code");
        return -1;
    }
    memset(&ev, 0, sizeof(ev));
    ev.doc = doc;
    syms = codegen_symbols(gen, &nsym);
    imps = codegen_imports(gen, &nimp);
    ev.symbols = syms; ev.symbol_count = nsym;
    ev.imports = imps; ev.import_count = nimp;
    if (doc->has_strings && build_symbol_strings(doc, syms, nsym, imps, nimp) != 0) {
        snprintf(err, err_size, "aecb: out of memory building string table");
        goto cleanup;
    }
    ev.symbol_name_off = doc->strings.symbol_name;
    ev.import_symbol_off = doc->strings.import_symbol;
    ev.import_dylib_off = doc->strings.import_dylib;
    ev.strings_size = doc->strings.size;

    for (i = 0; i < doc->seg_count; i++) {
        Segment *s = &doc->segs[i];
        uint64_t fcur, mcur;
        if (!s->file_set) s->file = align_up(cursor, s->align ? s->align : doc->file_align);
        if (!s->vaddr_set) s->vaddr = doc->base + s->file;
        fcur = s->file;
        mcur = s->vaddr;
        for (j = 0; j < s->zone_count; j++) {
            Zone *z = &s->zones[j];
            int found = 0;
            uint64_t size = zone_size(doc, z->name, code_size, mirror_size, truth_size, pulse_size, &found);
            if (!found) {
                snprintf(err, err_size, "aecb: unknown zone '%s'", z->name);
                goto cleanup;
            }
            z->size = size;
            if (!z->align) z->align = 16;
            if (z->bss) {
                z->vaddr = z->vaddr_set ? z->vaddr : align_up(mcur, z->align);
                z->file = 0;
                mcur = z->vaddr + size;
                continue;
            }
            z->file = z->file_set ? z->file : align_up(fcur, z->align);
            z->vaddr = z->vaddr_set ? z->vaddr : s->vaddr + (z->file - s->file);
            fcur = z->file + size;
            if (z->vaddr + size > mcur) mcur = z->vaddr + size;
        }
        s->file_size = fcur - s->file;
        s->mem_size = mcur - s->vaddr;
        if (fcur > cursor) cursor = fcur;
    }
    genesis_off = codegen_runtime_entry_offset(gen);
    for (i = 0; i < doc->seg_count; i++) {
        for (j = 0; j < doc->segs[i].zone_count; j++) {
            Zone *z = &doc->segs[i].zones[j];
            if (!strcmp(z->name, "act/flow")) act_va = z->vaddr;
            else if (!strcmp(z->name, "constant/truth")) truth_va = z->vaddr;
            else if (!strcmp(z->name, "mirror/state")) ev.mirror_va = z->vaddr;
            else if (!strcmp(z->name, "pulse/memory")) pulse_va = z->vaddr;
        }
    }
    genesis_addr = act_va + genesis_off;
    ev.act_va = act_va; ev.truth_va = truth_va; ev.pulse_va = pulse_va;
    if (validate_layout(doc, err, err_size) != 0) goto cleanup;

    image_size = cursor;
    for (i = 0; i < doc->field_count; i++) {
        uint64_t end = doc->fields[i].offset + doc->fields[i].width;
        if (end > image_size) image_size = end;
    }
    for (i = 0; i < doc->bytes_count; i++) {
        uint64_t end = doc->bytes[i].offset + doc->bytes[i].size;
        if (end > image_size) image_size = end;
    }
    for (i = 0; i < doc->blob_count; i++) {
        uint64_t end = doc->blobs[i].offset + doc->blobs[i].size;
        if (end > image_size) image_size = end;
    }
    if (doc->has_strings) {
        uint64_t at = 0, al = 1;
        if (doc->strings.at_expr && eval_string(&ev, doc->strings.at_expr, &at)) {
            snprintf(err, err_size, "aecb: Strings At: %s", ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (doc->strings.align_expr && eval_string(&ev, doc->strings.align_expr, &al)) {
            snprintf(err, err_size, "aecb: Strings Align: %s", ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (!al) al = 1;
        doc->strings.at = align_up(at, al);
        doc->strings.align = al;
        if (doc->strings.at + doc->strings.size > image_size)
            image_size = doc->strings.at + doc->strings.size;
    }
    /* Table extent pre-pass.  Row fields and explicit row sizes are enough to
     * reserve space; values are written after the image exists. */
    ev.image_size = image_size;
    for (i = 0; i < doc->table_count; i++) {
        Table *t = &doc->tables[i];
        uint64_t at = 0, stride = 0, align = 1, cursor2;
        uint64_t maxw = 0;
        int r;
        if (t->nested) continue;
        if (t->at_expr && eval_string(&ev, t->at_expr, &at)) {
            snprintf(err, err_size, "aecb: table '%s' At: %s", t->name, ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (t->stride_expr && eval_string(&ev, t->stride_expr, &stride)) {
            snprintf(err, err_size, "aecb: table '%s' Stride: %s", t->name, ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (t->align_expr && eval_string(&ev, t->align_expr, &align)) {
            snprintf(err, err_size, "aecb: table '%s' Align: %s", t->name, ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (align == 0) align = 1;
        t->at = at; t->stride = stride; t->align = align;
        cursor2 = at;
        for (r = 0; r < t->row_count; r++) {
            Row *row = &t->rows[r];
            uint64_t rowmax = 0, size, base;
            int fi;
            for (fi = 0; fi < row->field_count; fi++) {
                uint64_t end = row->fields[fi].offset + row->fields[fi].width;
                if (end > rowmax) rowmax = end;
            }
            size = row->size_expr ? 0 : rowmax;
            if (row->size_expr) {
                if (eval_string(&ev, row->size_expr, &size)) {
                    snprintf(err, err_size, "aecb: row size: %s", ev.err ? ev.err : "?");
                    goto cleanup;
                }
            }
            base = stride ? at + (uint64_t)r * stride : cursor2;
            if (base + size > image_size) image_size = base + size;
            if (!stride) cursor2 = align_up(base + size, align);
            if (size > maxw) maxw = size;
        }
        (void)maxw;
    }
    if (doc->has_symbols || doc->has_imports) {
        int ai;
        for (ai = 0; ai < 2; ai++) {
            AutoTable *t = ai == 0 ? &doc->symbols : &doc->imports;
            uint64_t at = 0, stride = 0, al = 1, rowmax = auto_row_max(t);
            int cnt = ai == 0 ? (int)nsym : (int)nimp;
            if ((ai == 0 && !doc->has_symbols) || (ai == 1 && !doc->has_imports)) continue;
            if (t->at_expr && eval_string(&ev, t->at_expr, &at)) {
                snprintf(err, err_size, "aecb: auto table At: %s", ev.err ? ev.err : "?");
                goto cleanup;
            }
            if (t->stride_expr && eval_string(&ev, t->stride_expr, &stride)) {
                snprintf(err, err_size, "aecb: auto table Stride: %s", ev.err ? ev.err : "?");
                goto cleanup;
            }
            if (t->align_expr && eval_string(&ev, t->align_expr, &al)) {
                snprintf(err, err_size, "aecb: auto table Align: %s", ev.err ? ev.err : "?");
                goto cleanup;
            }
            if (!al) al = 1;
            t->at = at; t->stride = stride; t->align = al; t->count = cnt;
            if (stride) {
                if (at + (uint64_t)cnt * stride + rowmax > image_size)
                    image_size = at + (uint64_t)cnt * stride + rowmax;
            } else {
                uint64_t cur = at;
                int k;
                for (k = 0; k < cnt; k++) {
                    if (cur + rowmax > image_size) image_size = cur + rowmax;
                    cur = align_up(cur + rowmax, al);
                }
            }
        }
    }
    if (doc->has_repeat) {
        RepeatBlock *r = &doc->repeat;
        uint64_t at = 0, cnt = 0, stride = 0, al = 1;
        uint64_t rowmax = field_max(r->fields, r->field_count);
        if (r->at_expr && eval_string(&ev, r->at_expr, &at)) {
            snprintf(err, err_size, "aecb: Repeat At: %s", ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (!r->count_expr || eval_string(&ev, r->count_expr, &cnt)) {
            snprintf(err, err_size, "aecb: Repeat Count: %s", ev.err ? ev.err : "missing");
            goto cleanup;
        }
        if (r->stride_expr && eval_string(&ev, r->stride_expr, &stride)) {
            snprintf(err, err_size, "aecb: Repeat Stride: %s", ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (r->align_expr && eval_string(&ev, r->align_expr, &al)) {
            snprintf(err, err_size, "aecb: Repeat Align: %s", ev.err ? ev.err : "?");
            goto cleanup;
        }
        if (!al) al = 1;
        r->at = at; r->stride = stride; r->align = al; r->count = (int)cnt;
        if (stride) {
            if (at + cnt * stride + rowmax > image_size) image_size = at + cnt * stride + rowmax;
        } else {
            uint64_t cur = at;
            uint64_t k;
            for (k = 0; k < cnt; k++) {
                if (cur + rowmax > image_size) image_size = cur + rowmax;
                cur = align_up(cur + rowmax, al);
            }
        }
    }
    for (i = 0; i < doc->bit_count; i++) {
        uint64_t end = doc->bitfields[i].offset + ((doc->bitfields[i].bit + doc->bitfields[i].width + 7u) / 8u);
        if (end > image_size) image_size = end;
    }
    for (i = 0; i < doc->table_count; i++) {
        Table *nt = &doc->tables[i];
        Table *pt;
        uint64_t pbase, nextent;
        if (!nt->nested || nt->parent_table < 0 ||
            nt->parent_table >= doc->table_count) continue;
        pt = &doc->tables[nt->parent_table];
        pbase = pt->at + (uint64_t)pt->row_count *
                (pt->stride ? pt->stride : table_row_max(pt));
        nextent = (uint64_t)nt->row_count *
                  (nt->stride ? nt->stride : table_row_max(nt));
        if (pbase + nextent > image_size) image_size = pbase + nextent;
    }
    if (doc->image_size_fixed && doc->image_size > image_size) image_size = doc->image_size;
    if (doc->file_align) image_size = align_up(image_size, doc->file_align);
    doc->image_size = image_size;
    ev.image_size = image_size;
    ev.genesis_offset = genesis_off;
    ev.genesis_address = genesis_addr;

    image = (uint8_t *)malloc(image_size ? image_size : 1);
    code_work = (uint8_t *)malloc(code_size ? code_size : 1);
    if (!image || !code_work) { snprintf(err, err_size, "aecb: out of memory"); goto cleanup; }
    memset(image, (int)doc->fill, image_size);
    memcpy(code_work, code, code_size);

    if (codegen_relocate_zones(gen, code_work, code_size, act_va,
                               truth_size ? truth_va : 0,
                               pulse_size ? pulse_va : 0)) {
        snprintf(err, err_size, "aecb: %s", gen->error[0] ? gen->error : "zone relocation failed");
        goto cleanup;
    }

    for (i = 0; i < doc->seg_count; i++) {
        for (j = 0; j < doc->segs[i].zone_count; j++) {
            Zone *z = &doc->segs[i].zones[j];
            if (z->bss) continue;
            if (z->file + z->size > image_size) {
                snprintf(err, err_size, "aecb: zone '%s' exceeds image", z->name);
                goto cleanup;
            }
            if (!strcmp(z->name, "act/flow")) {
                if (z->size != code_size) { snprintf(err, err_size, "aecb: act/flow size"); goto cleanup; }
                memcpy(image + z->file, code_work, code_size);
            } else if (!strcmp(z->name, "constant/truth")) {
                if (z->size != truth_size) { snprintf(err, err_size, "aecb: truth size"); goto cleanup; }
                if (truth_size) memcpy(image + z->file, truth, truth_size);
            } else if (!strcmp(z->name, "mirror/state")) {
                if (z->size != mirror_size) { snprintf(err, err_size, "aecb: mirror size"); goto cleanup; }
                if (mirror_size) memcpy(image + z->file, mirror, mirror_size);
            } else if (!strncmp(z->name, "use/", 4)) {
                size_t ai;
                int copied = 0;
                for (ai = 0; ai < doc->artifact_count; ai++) {
                    if (strcmp(doc->artifacts[ai].name, z->name + 4) == 0) {
                        if (z->size != doc->artifacts[ai].size) {
                            snprintf(err, err_size, "aecb: use zone size mismatch");
                            goto cleanup;
                        }
                        if (z->size) memcpy(image + z->file, doc->artifacts[ai].data, z->size);
                        copied = 1;
                        break;
                    }
                }
                if (!copied) {
                    snprintf(err, err_size, "aecb: use zone '%s' has no artifact", z->name);
                    goto cleanup;
                }
            }
        }
    }

    if (doc->has_strings && doc->strings.size) {
        if (doc->strings.at + doc->strings.size > image_size) {
            snprintf(err, err_size, "aecb: string table exceeds image");
            goto cleanup;
        }
        memcpy(image + doc->strings.at, doc->strings.data, doc->strings.size);
    }

    /* [Symbols]/[Imports] auto tables: rows come from compiler facts, never
     * from AETB.  Each row's fields are described by the blueprint. */
    for (i = 0; i < 2; i++) {
        AutoTable *t = (i == 0) ? &doc->symbols : &doc->imports;
        int cnt = (i == 0) ? (int)nsym : (int)nimp;
        uint64_t cursor2 = t->at;
        int k, fi;
        if ((i == 0 && !doc->has_symbols) || (i == 1 && !doc->has_imports)) continue;
        for (k = 0; k < cnt; k++) {
            uint64_t base = t->stride ? t->at + (uint64_t)k * t->stride : cursor2;
            uint64_t rowmax = auto_row_max(t);
            if (i == 0) ev.cur_symbol = (size_t)k;
            else ev.cur_import = (size_t)k;
            for (fi = 0; fi < t->field_count; fi++) {
                Field *f = &t->fields[fi];
                uint64_t at = base + f->offset;
                uint64_t v;
                if (at + f->width > image_size) {
                    snprintf(err, err_size, "aecb: auto table field exceeds image");
                    goto cleanup;
                }
                if (eval_string(&ev, f->expr, &v)) {
                    snprintf(err, err_size, "aecb: auto table field: %s",
                             ev.err ? ev.err : "?");
                    goto cleanup;
                }
                put_int(image + at, v, f->width, f->be);
            }
            if (!t->stride) cursor2 = align_up(base + rowmax, t->align ? t->align : 1);
        }
        t->count = cnt;
    }

    if (doc->has_repeat) {
        RepeatBlock *r = &doc->repeat;
        uint64_t cursor2 = r->at;
        int k, fi;
        int emitted = 0;
        for (k = 0; k < r->count; k++) {
            uint64_t base = r->stride ? r->at + (uint64_t)k * r->stride : cursor2;
            uint64_t rowmax = field_max(r->fields, r->field_count);
            uint64_t when = 1;
            ev.loop_index = (uint64_t)k;
            ev.loop_count = (uint64_t)r->count;
            if (r->when_expr && eval_string(&ev, r->when_expr, &when)) {
                snprintf(err, err_size, "aecb: Repeat When: %s", ev.err ? ev.err : "?");
                goto cleanup;
            }
            if (!when) continue;
            for (fi = 0; fi < r->field_count; fi++) {
                Field *f = &r->fields[fi];
                uint64_t at = base + f->offset;
                uint64_t v;
                if (at + f->width > image_size) {
                    snprintf(err, err_size, "aecb: Repeat field exceeds image");
                    goto cleanup;
                }
                if (eval_string(&ev, f->expr, &v)) {
                    snprintf(err, err_size, "aecb: Repeat field: %s", ev.err ? ev.err : "?");
                    goto cleanup;
                }
                put_int(image + at, v, f->width, f->be);
            }
            if (!r->stride) cursor2 = align_up(base + rowmax, r->align ? r->align : 1);
            emitted++;
        }
        r->count = emitted;
    }

    /* Materialize top-level tables; nested tables are emitted recursively
     * beneath the parent row that owns them. */
    for (i = 0; i < doc->table_count; i++) {
        if (doc->tables[i].nested) continue;
        if (emit_table_rows(doc, i, &ev, image, image_size, 0,
                            err, err_size, 0) != 0)
            goto cleanup;
    }

    for (i = 0; i < doc->bytes_count; i++) {
        Bytes *b = &doc->bytes[i];
        if (b->offset + b->size > image_size) {
            snprintf(err, err_size, "aecb: Bytes at 0x%llx exceeds image",
                     (unsigned long long)b->offset);
            goto cleanup;
        }
        memcpy(image + b->offset, b->data, b->size);
    }

    for (i = 0; i < doc->blob_count; i++) {
        Blob *b = &doc->blobs[i];
        if (b->offset + b->size > image_size) {
            snprintf(err, err_size, "aecb: Blob at 0x%llx exceeds image",
                     (unsigned long long)b->offset);
            goto cleanup;
        }
        memcpy(image + b->offset, b->data, b->size);
    }

    for (i = 0; i < doc->field_count; i++) {
        Field *f = &doc->fields[i];
        uint64_t v;
        if (f->offset + f->width > image_size) {
            snprintf(err, err_size, "aecb: Field at 0x%llx exceeds image",
                     (unsigned long long)f->offset);
            goto cleanup;
        }
        if (eval_string(&ev, f->expr, &v)) {
            snprintf(err, err_size, "aecb: field 0x%llx: %s",
                     (unsigned long long)f->offset, ev.err ? ev.err : "expression");
            goto cleanup;
        }
        put_int(image + f->offset, v, f->width, f->be);
    }

    for (i = 0; i < doc->bit_count; i++) {
        BitField *b = &doc->bitfields[i];
        uint64_t v;
        if (eval_string(&ev, b->expr, &v)) {
            snprintf(err, err_size, "aecb: BitField: %s", ev.err ? ev.err : "?");
            goto cleanup;
        }
        put_bits(image, image_size, b->offset, b->bit, b->width, v);
    }

    for (i = 0; i < doc->seal_count; i++) {
        Seal *s = &doc->seals[i];
        uint64_t at, from, to;
        int is_sha256 = s->kind && !strcasecmp(s->kind, "sha256");
        if (!s->kind || (strcasecmp(s->kind, "crc32") && !is_sha256)) {
            snprintf(err, err_size, "aecb: unsupported seal '%s'", s->kind ? s->kind : "?");
            goto cleanup;
        }
        if (!s->at || !s->from || !s->to ||
            eval_string(&ev, s->at, &at) || eval_string(&ev, s->from, &from) ||
            eval_string(&ev, s->to, &to)) {
            snprintf(err, err_size, "aecb: seal expression: %s", ev.err ? ev.err : "missing");
            goto cleanup;
        }
        if (from > to || to > image_size || at + (is_sha256 ? 32u : 4u) > image_size) {
            snprintf(err, err_size, "aecb: seal range out of bounds");
            goto cleanup;
        }
        if (is_sha256) {
            uint8_t digest[32];
            aethel_sha256(image + from, (size_t)(to - from), digest);
            memcpy(image + at, digest, sizeof(digest));
        } else {
            put_int(image + at, crc32_ieee(image + from, (size_t)(to - from)), 4, 0);
        }
    }

    for (i = 0; i < doc->assert_count; i++) {
        Assertion *a = &doc->asserts[i];
        uint64_t v;
        if (!a->expr || eval_string(&ev, a->expr, &v)) {
            snprintf(err, err_size, "aecb: assertion expression: %s", ev.err ? ev.err : "missing");
            goto cleanup;
        }
        if (!v) {
            snprintf(err, err_size, "aecb: assertion failed: %s", a->message ? a->message : a->expr);
            goto cleanup;
        }
    }

    out = (output_override && output_override[0]) ? output_override : doc->output;
    if (!out || !out[0]) {
        snprintf(err, err_size, "aecb: no output path (use -o or [Output])");
        goto cleanup;
    }
    if (write_atomic(out, image, image_size, err, err_size)) goto cleanup;
    if (verbose)
        printf("[INFO] AECB weave: %s (%llu bytes, %d segments, %d fields, %d seals)\n",
               out, (unsigned long long)image_size, doc->seg_count,
               doc->field_count, doc->seal_count);
    rc = 0;

cleanup:
    free(image);
    free(code_work);
    return rc;
}

/* ------------------------------------------------------------------------- */
/* accessors / destroy                                                       */
/* ------------------------------------------------------------------------- */

void aecb_set_artifacts(AecbDocument *d, const AecbArtifact *items, size_t count) {
    if (!d) return;
    d->artifacts = items;
    d->artifact_count = count;
}

const char *aecb_name(const AecbDocument *d) { return d ? d->name : NULL; }
const char *aecb_output(const AecbDocument *d) { return d ? d->output : NULL; }
const char *aecb_runtime(const AecbDocument *d) { return d ? d->runtime : NULL; }
const char *aecb_abi_path(const AecbDocument *d) { return d ? d->abi : NULL; }
const char *aecb_isa(const AecbDocument *d) { return d ? d->isa : NULL; }
int aecb_bits(const AecbDocument *d) { return d ? d->bits : 0; }

size_t aecb_library_count(const AecbDocument *d) {
    return d ? (size_t)d->library_count : 0;
}

const AecbLibrary *aecb_libraries(const AecbDocument *d) {
    return d ? (const AecbLibrary *)d->libraries : NULL;
}

const AecbLibrary *aecb_find_library(const AecbDocument *d, const char *name) {
    int i;
    if (!d || !name) return NULL;
    for (i = 0; i < d->library_count; i++) {
        if (!strcasecmp(d->libraries[i].name, name)) {
            return (const AecbLibrary *)&d->libraries[i];
        }
    }
    return NULL;
}

size_t aecb_export_count(const AecbDocument *d) {
    return d ? (size_t)d->export_count : 0;
}

const AecbExport *aecb_exports(const AecbDocument *d) {
    return d ? (const AecbExport *)d->exports : NULL;
}

const AecbExport *aecb_find_export(const AecbDocument *d, const char *library,
                                   const char *name) {
    int i;
    if (!d || !library || !name) return NULL;
    for (i = 0; i < d->export_count; i++) {
        if (!strcasecmp(d->exports[i].library, library) &&
            !strcasecmp(d->exports[i].name, name)) {
            return (const AecbExport *)&d->exports[i];
        }
    }
    return NULL;
}

void aecb_destroy(AecbDocument *d) {
    int i, j;
    if (!d) return;
    free(d->name); free(d->output); free(d->runtime); free(d->abi); free(d->isa);
    for (i = 0; i < d->seg_count; i++) {
        Segment *s = &d->segs[i];
        free(s->name); free(s->perm);
        for (j = 0; j < s->zone_count; j++) free(s->zones[j].name);
    }
    for (i = 0; i < d->field_count; i++) free(d->fields[i].expr);
    for (i = 0; i < d->bytes_count; i++) free(d->bytes[i].data);
    for (i = 0; i < d->blob_count; i++) free(d->blobs[i].data);
    free(d->strings.at_expr); free(d->strings.align_expr); free(d->strings.data);
    free(d->strings.symbol_name); free(d->strings.import_symbol); free(d->strings.import_dylib);
    free(d->strings.library_name); free(d->strings.library_path); free(d->strings.export_symbol);
    {
        int li, ei;
        for (li = 0; li < d->library_count; li++) {
            free(d->libraries[li].name);
            free(d->libraries[li].path);
        }
        for (ei = 0; ei < d->export_count; ei++) {
            free(d->exports[ei].library);
            free(d->exports[ei].name);
            free(d->exports[ei].symbol);
        }
    }
    for (i = 0; i < d->bit_count; i++) free(d->bitfields[i].expr);
    for (i = 0; i < d->repeat.field_count; i++) free(d->repeat.fields[i].expr);
    free(d->repeat.at_expr); free(d->repeat.count_expr); free(d->repeat.stride_expr);
    free(d->repeat.align_expr); free(d->repeat.when_expr);
    for (i = 0; i < d->symbols.field_count; i++) free(d->symbols.fields[i].expr);
    for (i = 0; i < d->imports.field_count; i++) free(d->imports.fields[i].expr);
    free(d->symbols.at_expr); free(d->symbols.align_expr); free(d->symbols.stride_expr);
    free(d->imports.at_expr); free(d->imports.align_expr); free(d->imports.stride_expr);
    free(d->source_dir);
    for (i = 0; i < d->seal_count; i++) {
        free(d->seals[i].kind); free(d->seals[i].at);
        free(d->seals[i].from); free(d->seals[i].to);
    }
    for (i = 0; i < d->assert_count; i++) {
        free(d->asserts[i].expr); free(d->asserts[i].message);
    }
    for (i = 0; i < d->table_count; i++) {
        Table *t = &d->tables[i];
        int r, fi;
        free(t->name); free(t->at_expr); free(t->stride_expr);
        free(t->align_expr); free(t->count_expr);
        for (r = 0; r < t->row_count; r++) {
            Row *row = &t->rows[r];
            free(row->name); free(row->when_expr); free(row->size_expr);
            for (fi = 0; fi < row->field_count; fi++) free(row->fields[fi].expr);
        }
    }
    free(d);
}
