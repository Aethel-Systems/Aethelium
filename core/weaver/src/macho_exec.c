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

#include "macho_exec.h"
#include "macho_signature.h"
#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(_WIN32)
#  include <io.h>
#  define AETHEL_FSYNC(fd) _commit(fd)
#else
#  define AETHEL_FSYNC(fd) fsync(fd)
#endif

#define MACHO_PAGE              0x4000u          /* arm64 VM/page size */
#define MACHO_BASE              0x100000000ULL   /* __PAGEZERO size / image base */
#define MACHO_CODE_OFF          0x1000u          /* header + load commands fit here */
/* Imports are 8-byte chained-fixup GOT entries.  A single GOT page holds
 * MACHO_GOT_ENTRIES_PER_PAGE entries: dyld's kernel page-in linking walks at
 * most 512 chained fixups per page (measured: 514 imports crash with
 * "chain out of range", 512+2 work), and chains may not cross a page boundary.
 * The GOT therefore starts a new page and a new chain every 512 imports, and
 * the segment is sized to whole pages. */
#define MACHO_MAX_IMPORTS       4096u
#define MACHO_GOT_ENTRIES_PER_PAGE 512u
#define MACHO_MAX_DYLIBS        16u

#define MH_MAGIC_64             0xFEEDFACFu
#define MH_EXECUTE              2u
#define MH_NOUNDEFS             0x00000001u
#define MH_DYLDLINK             0x00000004u
#define MH_TWOLEVEL             0x00000080u
#define MH_PIE                  0x00200000u

#define CPU_TYPE_ARM64          0x0100000Cu
#define CPU_SUBTYPE_ARM64_ALL   0u

#define LC_SEGMENT_64           0x19u
#define LC_SYMTAB               0x02u
#define LC_DYSYMTAB             0x0Bu
#define LC_LOAD_DYLINKER        0x0Eu
#define LC_LOAD_DYLIB           0x0Cu
#define LC_UUID                 0x1Bu
#define LC_BUILD_VERSION        0x32u
#define LC_MAIN                 0x80000028u
#define LC_CODE_SIGNATURE       0x1Du
#define LC_DYLD_CHAINED_FIXUPS  0x80000034u

#define MH_FLAGS                (MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL | MH_PIE)

#define S_ATTR_PURE_INSTRUCTIONS 0x80000000u
#define S_ATTR_SOME_INSTRUCTIONS 0x00000400u
#define S_NON_LAZY_SYMBOL_POINTERS 0x6u
#define S_SYMBOL_STUBS          0x8u
#define S_ZEROFILL              0x1u
#define SG_READ_ONLY            0x10u

#define DYLD_CHAINED_PTR_64_OFFSET 6u
#define DYLD_CHAINED_IMPORT     1u

typedef struct {
    uint8_t *data;
    size_t size;
    size_t cap;
} Mb;

typedef struct {
    char *name;       /* C symbol name, e.g. "_write" */
    char *dylib;
    uint32_t dylib_ord;
    uint32_t name_off; /* into the symbol string table */
} MachoImport;

typedef struct {
    char *name;
    char *path;
} MachoDylib;

static uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

static uint32_t align_up32(uint32_t v, uint32_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

static void set_err(char *err, size_t err_size, const char *fmt, ...) {
    va_list ap;
    if (!err || err_size == 0) return;
    va_start(ap, fmt);
    vsnprintf(err, err_size, fmt, ap);
    va_end(ap);
}

static int mb_reserve(Mb *b, size_t add) {
    size_t need;
    uint8_t *grown;
    if (!b) return -1;
    if (add > (size_t)-1 - b->size) return -1;
    need = b->size + add;
    if (need <= b->cap) return 0;
    if (b->cap == 0) b->cap = 256;
    while (b->cap < need) {
        if (b->cap > ((size_t)-1) / 2) return -1;
        b->cap *= 2;
    }
    grown = (uint8_t *)realloc(b->data, b->cap);
    if (!grown) return -1;
    b->data = grown;
    return 0;
}

static int mb_put(Mb *b, const void *data, size_t len) {
    if (!b || (len && !data)) return -1;
    if (mb_reserve(b, len) != 0) return -1;
    if (len) memcpy(b->data + b->size, data, len);
    b->size += len;
    return 0;
}

static int mb_zero(Mb *b, size_t len) {
    if (!b) return -1;
    if (mb_reserve(b, len) != 0) return -1;
    memset(b->data + b->size, 0, len);
    b->size += len;
    return 0;
}

static int mb_pad_to(Mb *b, size_t target) {
    if (!b || target < b->size) return -1;
    return mb_zero(b, target - b->size);
}

static int mb_align(Mb *b, size_t alignment) {
    size_t target;
    if (!b || alignment == 0) return -1;
    target = (size_t)align_up(b->size, alignment);
    return mb_pad_to(b, target);
}

static int mb_u16le(Mb *b, uint16_t v) {
    uint8_t p[2];
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
    return mb_put(b, p, sizeof(p));
}

static int mb_u32le(Mb *b, uint32_t v) {
    uint8_t p[4];
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
    return mb_put(b, p, sizeof(p));
}

static int mb_u64le(Mb *b, uint64_t v) {
    uint8_t p[8];
    int i;
    for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));
    return mb_put(b, p, sizeof(p));
}

static void put_u32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint32_t get_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int make_c_symbol(const char *raw, const char *prefix,
                         char *out, size_t out_size) {
    size_t plen = prefix ? strlen(prefix) : 0;
    size_t rlen;
    if (!raw || !out || out_size == 0) return -1;
    rlen = strlen(raw);
    if (plen && rlen >= plen && strncmp(raw, prefix, plen) == 0) {
        plen = 0;
    }
    if (plen + rlen + 1 > out_size) return -1;
    if (plen) memcpy(out, prefix, plen);
    memcpy(out + plen, raw, rlen + 1);
    return 0;
}

static int find_dylib(const MachoDylib *d, uint32_t count, const char *name) {
    uint32_t i;
    if (!d || !name) return -1;
    for (i = 0; i < count; i++) {
        if (d[i].name && strcmp(d[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int add_dylib(MachoDylib *d, uint32_t *count, const char *name,
                     const char *path) {
    if (*count >= MACHO_MAX_DYLIBS) return -1;
    d[*count].name = strdup(name);
    d[*count].path = strdup(path);
    if (!d[*count].name || !d[*count].path) {
        free(d[*count].name);
        free(d[*count].path);
        return -1;
    }
    (*count)++;
    return 0;
}

static int find_import(const MachoImport *imp, uint32_t count, const char *sym,
                       const char *dylib) {
    uint32_t i;
    for (i = 0; i < count; i++) {
        if (strcmp(imp[i].name, sym) == 0 && strcmp(imp[i].dylib, dylib) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static const CodegenHostLibrary *find_host_library(CodeGenerator *gen, const char *name) {
    size_t n = 0, i;
    const CodegenHostLibrary *libs;
    if (!gen || !name) return NULL;
    libs = codegen_host_libraries(gen, &n);
    for (i = 0; i < n; i++) {
        if (libs[i].logical && strcmp(libs[i].logical, name) == 0 &&
            libs[i].kind == 1 && libs[i].platform != 2) {
            return &libs[i];
        }
    }
    return NULL;
}

static void put_section(Mb *cmds, const char *sect, const char *seg,
                        uint64_t addr, uint64_t size, uint32_t offset,
                        uint32_t align_pow, uint32_t flags,
                        uint32_t r1, uint32_t r2) {
    char name[16];
    char segname[16];
    memset(name, 0, sizeof(name));
    memset(segname, 0, sizeof(segname));
    snprintf(name, sizeof(name), "%s", sect);
    snprintf(segname, sizeof(segname), "%s", seg);
    mb_put(cmds, name, 16);
    mb_put(cmds, segname, 16);
    mb_u64le(cmds, addr);
    mb_u64le(cmds, size);
    mb_u32le(cmds, offset);
    mb_u32le(cmds, align_pow);
    mb_u32le(cmds, 0); /* reloff */
    mb_u32le(cmds, 0); /* nreloc */
    mb_u32le(cmds, flags);
    mb_u32le(cmds, r1);
    mb_u32le(cmds, r2);
    mb_u32le(cmds, 0); /* reserved3 */
}

static void put_segment(Mb *cmds, const char *name, uint64_t vmaddr,
                        uint64_t vmsize, uint64_t fileoff, uint64_t filesize,
                        uint32_t maxprot, uint32_t initprot, uint32_t nsects,
                        uint32_t flags) {
    char segname[16];
    size_t start;
    memset(segname, 0, sizeof(segname));
    snprintf(segname, sizeof(segname), "%s", name);
    start = cmds->size;
    mb_u32le(cmds, LC_SEGMENT_64);
    mb_u32le(cmds, (uint32_t)(72 + nsects * 80));
    mb_put(cmds, segname, 16);
    mb_u64le(cmds, vmaddr);
    mb_u64le(cmds, vmsize);
    mb_u64le(cmds, fileoff);
    mb_u64le(cmds, filesize);
    mb_u32le(cmds, maxprot);
    mb_u32le(cmds, initprot);
    mb_u32le(cmds, nsects);
    mb_u32le(cmds, flags);
    (void)start;
}

static uint32_t encode_adrp(uint32_t rd, uint64_t pc, uint64_t target) {
    int64_t disp = (int64_t)(target & ~0xFFFULL) - (int64_t)(pc & ~0xFFFULL);
    uint32_t immlo = (uint32_t)(disp >> 12) & 0x3u;
    uint32_t immhi = (uint32_t)(disp >> 14) & 0x7FFFFu;
    return 0x90000000u | (immlo << 29) | (immhi << 5) | (rd & 31u);
}

static uint32_t encode_ldr_x_imm(uint32_t rt, uint32_t rn, uint32_t off) {
    return 0xF9400000u | (((off / 8u) & 0xFFFu) << 10) | ((rn & 31u) << 5) | (rt & 31u);
}

static uint32_t encode_br(uint32_t rn) {
    return 0xD61F0000u | ((rn & 31u) << 5);
}

static int write_atomic(const char *path, const uint8_t *data, size_t size,
                        char *err, size_t err_size) {
    char tmp[4096];
    FILE *f;
    int fd;
    if (!path || !data) return -1;
    snprintf(tmp, sizeof(tmp), "%s.aethelc-tmp.%ld", path, (long)getpid());
    fd = open(tmp, O_CREAT | O_TRUNC | O_WRONLY, 0755);
    if (fd < 0) {
        set_err(err, err_size, "cannot create '%s': %s", tmp, strerror(errno));
        return -1;
    }
    f = fdopen(fd, "wb");
    if (!f) {
        set_err(err, err_size, "cannot open temporary output '%s': %s", tmp, strerror(errno));
        close(fd);
        unlink(tmp);
        return -1;
    }
    if (fwrite(data, 1, size, f) != size) {
        set_err(err, err_size, "short write to '%s': %s", tmp, strerror(errno));
        fclose(f);
        unlink(tmp);
        return -1;
    }
    if (fflush(f) != 0 || AETHEL_FSYNC(fd) != 0) {
        set_err(err, err_size, "cannot flush '%s': %s", tmp, strerror(errno));
        fclose(f);
        unlink(tmp);
        return -1;
    }
    if (fclose(f) != 0) {
        set_err(err, err_size, "cannot close '%s': %s", tmp, strerror(errno));
        unlink(tmp);
        return -1;
    }
    if (chmod(tmp, 0755) != 0) {
        set_err(err, err_size, "cannot chmod '%s': %s", tmp, strerror(errno));
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        set_err(err, err_size, "cannot rename '%s' to '%s': %s", tmp, path, strerror(errno));
        unlink(tmp);
        return -1;
    }
    return 0;
}

int macho_exec_emit(CodeGenerator *gen,
                    const uint8_t *code, size_t code_size,
                    const uint8_t *mirror, size_t mirror_size,
                    const uint8_t *truth, size_t truth_size,
                    uint64_t pulse_size,
                    const char *output_file,
                    int verbose, char *err, size_t err_size) {
    const AetheliumAbiProfile *abi;
    const CodegenExternalCall *calls;
    size_t call_count = 0;
    MachoImport imports[MACHO_MAX_IMPORTS];
    uint32_t import_count = 0;
    MachoDylib dylibs[MACHO_MAX_DYLIBS];
    uint32_t dylib_count = 0;
    Mb strtab = {0};
    Mb fixups = {0};
    Mb symtab = {0};
    Mb indirect = {0};
    Mb stubs = {0};
    Mb got = {0};
    Mb cmds = {0};
    Mb file = {0};
    uint8_t *code_work = NULL;
    uint64_t entry_off;
    uint64_t stub_off, truth_off, text_end, text_filesize;
    uint64_t data_const_off = 0, data_const_filesize = 0;
    uint64_t data_off = 0, data_file_size = 0, data_vmsize = 0, pulse_off = 0;
    uint64_t after_data, linkedit_off;
    uint32_t seg_count, data_const_index = 0, data_index = 0, linkedit_index;
    uint32_t fixups_size = 0, symtab_off = 0, indirect_off = 0, strtab_off = 0;
    uint32_t got_page_count = 0;
    uint64_t got_section_size = 0;
    uint32_t sig_off_rel = 0, linkedit_filesize;
    uint64_t sig_size = 0;
    uint64_t prefix_len;
    uint32_t i, j;
    int has_got, has_data;
    int rc = -1;
    MachoAdHocSignatureParams sig_params;
    uint8_t uuid[16];
    uint8_t digest[AETHEL_SHA256_DIGEST_SIZE];
    Mb hash_input = {0};

    if (err && err_size) err[0] = '\0';
    if (!gen || !code || code_size == 0 || !output_file) {
        set_err(err, err_size, "macho: null generator/code/output");
        return -1;
    }
    abi = gen->abi_profile;
    if (!abi) {
        set_err(err, err_size, "macho: no [ABI] profile attached to codegen");
        return -1;
    }
    if (!(gen->machine_bits == 64 && gen->target_isa &&
          strcmp(gen->target_isa, "aarch64") == 0)) {
        set_err(err, err_size, "macho: macOS arm64 requires aarch64/64 codegen");
        return -1;
    }
    entry_off = codegen_runtime_entry_offset(gen);
    if (!gen->has_explicit_entry || entry_off == 0 || entry_off >= code_size) {
        set_err(err, err_size, "macho: missing runtime entry stub (declare @entry)");
        return -1;
    }

    calls = codegen_external_calls(gen, &call_count);

    /* libSystem must be the first LC_LOAD_DYLIB and ordinal 1. */
    {
        const char *sys_path = aethel_abi_profile_dylib_path(abi, "System");
        if (!sys_path) {
            set_err(err, err_size, "macho: ABI profile has no [Dylib/System] path");
            goto cleanup;
        }
        if (add_dylib(dylibs, &dylib_count, "System", sys_path) != 0) {
            set_err(err, err_size, "macho: cannot record libSystem");
            goto cleanup;
        }
    }
    {
        size_t hn = 0, hi;
        const CodegenHostLibrary *libs = codegen_host_libraries(gen, &hn);
        for (hi = 0; hi < hn; hi++) {
            if (libs[hi].kind != 1) continue;
            if (libs[hi].platform != 0 && libs[hi].platform != 1) continue;
            if (!libs[hi].logical || !libs[hi].path) continue;
            if (find_dylib(dylibs, dylib_count, libs[hi].logical) >= 0) continue;
            if (add_dylib(dylibs, &dylib_count, libs[hi].logical, libs[hi].path) != 0) {
                set_err(err, err_size, "macho: cannot record used dylib '%s'", libs[hi].logical);
                goto cleanup;
            }
        }
    }

    /* Build the unique import list, preserving first-call order.  The 4096
     * limit applies to UNIQUE imports (one stub + one GOT slot each), not to
     * call sites: a program may call the same import thousands of times. */
    for (i = 0; i < call_count; i++) {
        char csym[256];
        const char *dylib_name = calls[i].dylib ? calls[i].dylib : "System";
        int existing;
        int di;
        if (!calls[i].symbol || calls[i].symbol[0] == '\0') {
            set_err(err, err_size, "macho: external call %u has no symbol", i);
            goto cleanup;
        }
        if (make_c_symbol(calls[i].symbol, abi->symbol_prefix,
                          csym, sizeof(csym)) != 0) {
            set_err(err, err_size, "macho: symbol '%s' is too long", calls[i].symbol);
            goto cleanup;
        }
        di = find_dylib(dylibs, dylib_count, dylib_name);
        if (di < 0) {
            const CodegenHostLibrary *host = find_host_library(gen, dylib_name);
            const char *path = host ? host->path : aethel_abi_profile_dylib_path(abi, dylib_name);
            if (!path) {
                if (dylib_name[0] == '/' || dylib_name[0] == '@') {
                    path = dylib_name;
                } else {
                    set_err(err, err_size,
                            "macho: dylib '%s' has no install path in the ABI profile",
                            dylib_name);
                    goto cleanup;
                }
            }
            if (add_dylib(dylibs, &dylib_count, dylib_name, path) != 0) {
                set_err(err, err_size, "macho: cannot record dylib '%s'", dylib_name);
                goto cleanup;
            }
            di = (int)(dylib_count - 1);
        }
        existing = find_import(imports, import_count, csym, dylib_name);
        if (existing >= 0) continue;
        if (import_count >= MACHO_MAX_IMPORTS) {
            set_err(err, err_size, "macho: unique imports exceed the %u-import limit",
                    MACHO_MAX_IMPORTS);
            goto cleanup;
        }
        imports[import_count].name = strdup(csym);
        imports[import_count].dylib = strdup(dylib_name);
        imports[import_count].dylib_ord = (uint32_t)di + 1u;
        if (!imports[import_count].name || !imports[import_count].dylib) {
            set_err(err, err_size, "macho: out of memory recording import '%s'", csym);
            goto cleanup;
        }
        import_count++;
    }
    has_got = import_count > 0;
    has_data = (truth_size > 0 || mirror_size > 0 || pulse_size > 0);

    /* One GOT entry per import (8 bytes), at most MACHO_GOT_ENTRIES_PER_PAGE
     * per __DATA_CONST page, each page starting its own chained-fixup chain. */
    got_page_count = has_got
        ? (uint32_t)((import_count + MACHO_GOT_ENTRIES_PER_PAGE - 1u) /
                     MACHO_GOT_ENTRIES_PER_PAGE)
        : 0u;
    if (has_got && got_page_count == 0) got_page_count = 1;
    if (has_got) {
        uint32_t last_page_entries =
            import_count - (got_page_count - 1u) * MACHO_GOT_ENTRIES_PER_PAGE;
        got_section_size = (uint64_t)(got_page_count - 1u) * MACHO_PAGE +
                           (uint64_t)last_page_entries * 8u;
    }

    /* Symbol string table: leading zero byte, then each C name. */
    if (mb_put(&strtab, "\0", 1) != 0) goto oom;
    for (i = 0; i < import_count; i++) {
        imports[i].name_off = (uint32_t)strtab.size;
        if (mb_put(&strtab, imports[i].name, strlen(imports[i].name) + 1) != 0) goto oom;
    }
    if (mb_align(&strtab, 4) != 0) goto oom;

    /* Layout constants.  This order is part of the aecb/Mach-O contract. */
    stub_off = align_up((uint64_t)MACHO_CODE_OFF + code_size, 4);
    text_end = stub_off + (uint64_t)import_count * 12u;
    text_filesize = align_up(text_end, MACHO_PAGE);
    if (text_filesize == 0) text_filesize = MACHO_PAGE;
    data_const_off = text_filesize;
    data_const_filesize = (uint64_t)got_page_count * MACHO_PAGE;
    data_off = align_up(data_const_off + data_const_filesize, MACHO_PAGE);

    /* ConstantTruth is writable on a hosted target: Aethelium `var` globals
     * with initialisers live there and are assignable.  Putting them in
     * __TEXT (r-x) made every such assignment fault.  __TEXT therefore holds
     * only code/stubs; truth + mirror + pulse live in __DATA. */
    truth_off = data_off;
    {
        uint64_t mirror_off = data_off + align_up(truth_size, 16);
        pulse_off = mirror_off + align_up(mirror_size, 16);
        data_file_size = mirror_size ? (mirror_off + mirror_size - data_off) : truth_size;
        data_vmsize = has_data
            ? align_up(align_up(truth_size, 16) + align_up(mirror_size, 16) + pulse_size,
                       MACHO_PAGE)
            : 0;
        (void)mirror_off;
    }
    if (has_data && data_vmsize == 0) data_vmsize = MACHO_PAGE;
    after_data = data_off + (data_vmsize ? data_vmsize : data_file_size);
    linkedit_off = align_up(after_data, MACHO_PAGE);

    seg_count = 3u + (has_got ? 1u : 0u) + (has_data ? 1u : 0u);
    if (has_got) data_const_index = 2;
    if (has_data) data_index = 2u + (has_got ? 1u : 0u);
    linkedit_index = seg_count - 1u;

    /* Chained-fixups blob size (offsets relative to the blob start). */
    if (has_got) {
        uint32_t starts_off = 32;
        uint32_t starts_img = 4u + 4u * seg_count;
        uint32_t starts_img_aligned = align_up32(starts_img, 8);
        uint32_t starts_seg_off = starts_off + starts_img_aligned;
        /* dyld_chained_starts_in_segment: 22 bytes of header followed by
         * page_count uint16 page_start[] entries.  The next blob (the import
         * table) stays 4-byte aligned. */
        uint32_t starts_seg_size = align_up32(22u + 2u * got_page_count, 4);
        uint32_t imports_off = starts_seg_off + starts_seg_size;
        uint32_t symbols_off = imports_off + 4u * import_count;
        uint32_t page_index;
        fixups_size = symbols_off + (uint32_t)strtab.size;

        if (mb_zero(&fixups, 28) != 0) goto oom;
        put_u32le(fixups.data + 0, 0);                 /* fixups_version */
        put_u32le(fixups.data + 4, starts_off);        /* starts_offset */
        put_u32le(fixups.data + 8, imports_off);       /* imports_offset */
        put_u32le(fixups.data + 12, symbols_off);      /* symbols_offset */
        put_u32le(fixups.data + 16, import_count);     /* imports_count */
        put_u32le(fixups.data + 20, DYLD_CHAINED_IMPORT);
        put_u32le(fixups.data + 24, 0);                /* symbols_format */
        if (mb_pad_to(&fixups, starts_off) != 0) goto oom;
        mb_u32le(&fixups, seg_count);
        for (i = 0; i < seg_count; i++) {
            mb_u32le(&fixups, i == data_const_index ? (starts_seg_off - starts_off) : 0);
        }
        if (mb_pad_to(&fixups, starts_seg_off) != 0) goto oom;
        mb_u32le(&fixups, 22u + 2u * got_page_count); /* starts_in_segment.size */
        mb_u16le(&fixups, MACHO_PAGE);      /* page_size */
        mb_u16le(&fixups, DYLD_CHAINED_PTR_64_OFFSET);
        mb_u64le(&fixups, data_const_off);  /* segment_offset */
        mb_u32le(&fixups, 0);               /* max_valid_pointer */
        mb_u16le(&fixups, (uint16_t)got_page_count); /* page_count */
        for (page_index = 0; page_index < got_page_count; page_index++) {
            /* page_start[] is the offset of the first fixup WITHIN its page
             * (the kernel computes
             *   page_content = image + segment_offset + page_index*page_size
             * and then adds page_start[page_index]).  Every GOT page starts
             * its chain at the first entry, so the within-page offset is 0.
             * Segment-relative values here made the kernel read a second page
             * past the segment ("chain out of range"). */
            mb_u16le(&fixups, 0);
        }
        if (mb_pad_to(&fixups, imports_off) != 0) goto oom;
        for (i = 0; i < import_count; i++) {
            uint32_t v = (imports[i].dylib_ord & 0xFFu) |
                         ((imports[i].name_off & 0x7FFFFFu) << 9);
            mb_u32le(&fixups, v);
        }
        if (mb_pad_to(&fixups, symbols_off) != 0) goto oom;
        if (mb_put(&fixups, strtab.data, strtab.size) != 0) goto oom;
        if (fixups.size != fixups_size) {
            set_err(err, err_size, "macho: internal chained-fixups size mismatch");
            goto cleanup;
        }
    }

    /* __LINKEDIT relative layout. */
    if (has_got) {
        symtab_off = (uint32_t)align_up(fixups_size, 8);
        indirect_off = (uint32_t)align_up((uint64_t)symtab_off + (uint64_t)import_count * 16u, 4);
        strtab_off = (uint32_t)align_up((uint64_t)indirect_off + (uint64_t)import_count * 8u, 8);
        sig_off_rel = (uint32_t)align_up((uint64_t)strtab_off + strtab.size, 16);
    } else {
        sig_off_rel = 0;
    }
    prefix_len = linkedit_off + sig_off_rel;

    memset(&sig_params, 0, sizeof(sig_params));
    sig_params.identifier = "aethelium";
    sig_params.page_size = MACHO_PAGE;
    sig_params.flags = 0x00020002u; /* CS_ADHOC | CS_LINKER_SIGNED */
    sig_params.exec_seg_base = 0;
    sig_params.exec_seg_limit = text_filesize;
    sig_params.exec_seg_flags = 1;  /* CS_EXECSEG_MAIN_BINARY */
    sig_size = macho_adhoc_signature_size(prefix_len, &sig_params, err, err_size);
    if (sig_size == 0) goto cleanup;
    linkedit_filesize = sig_off_rel + (uint32_t)sig_size;

    /* Build the symbol table / indirect table / GOT / stubs. */
    if (has_got) {
        for (i = 0; i < import_count; i++) {
            mb_u32le(&symtab, imports[i].name_off);
            mb_put(&symtab, (uint8_t[]){0x01}, 1); /* N_UNDF | N_EXT */
            mb_put(&symtab, (uint8_t[]){0x00}, 1); /* n_sect */
            mb_u16le(&symtab, (uint16_t)(imports[i].dylib_ord << 8));
            mb_u64le(&symtab, 0);
        }
        for (i = 0; i < import_count; i++) {
            mb_u32le(&indirect, i);
        }
        for (i = 0; i < import_count; i++) {
            mb_u32le(&indirect, i);
        }
        {
            /* 512 bind entries per GOT page, each page starting its own chain
             * at page_start[p]; the last entry of every page terminates it. */
            uint32_t page;
            for (page = 0; page < got_page_count; page++) {
                uint32_t first = page * MACHO_GOT_ENTRIES_PER_PAGE;
                uint32_t count = import_count - first;
                uint32_t slot;
                if (count > MACHO_GOT_ENTRIES_PER_PAGE) count = MACHO_GOT_ENTRIES_PER_PAGE;
                for (slot = 0; slot < count; slot++) {
                    uint32_t index = first + slot;
                    uint64_t next = (slot + 1u < count) ? 2u : 0u;
                    uint64_t v = (1ULL << 63) | (next << 51) | (uint64_t)index;
                    mb_u64le(&got, v);
                }
                if (page + 1u < got_page_count &&
                    mb_zero(&got, (size_t)(MACHO_PAGE - (uint64_t)count * 8u)) != 0) {
                    goto oom;
                }
            }
        }
        for (i = 0; i < import_count; i++) {
            uint32_t page = i / MACHO_GOT_ENTRIES_PER_PAGE;
            uint32_t slot = i % MACHO_GOT_ENTRIES_PER_PAGE;
            uint64_t pc = MACHO_BASE + stub_off + (uint64_t)i * 12u;
            uint64_t gva = MACHO_BASE + data_const_off +
                           (uint64_t)page * MACHO_PAGE + (uint64_t)slot * 8u;
            mb_u32le(&stubs, encode_adrp(16, pc, gva));
            mb_u32le(&stubs, encode_ldr_x_imm(16, 16, (uint32_t)(slot * 8u)));
            mb_u32le(&stubs, encode_br(16));
        }
        (void)j;
    }

    /* Load commands. */
    {
        uint32_t text_sects = 1u + (has_got ? 1u : 0u);
        put_segment(&cmds, "__PAGEZERO", 0, MACHO_BASE, 0, 0, 0, 0, 0, 0);
        put_segment(&cmds, "__TEXT", MACHO_BASE, text_filesize, 0, text_filesize,
                    5, 5, text_sects, 0);
        put_section(&cmds, "__text", "__TEXT", MACHO_BASE + MACHO_CODE_OFF,
                    code_size, MACHO_CODE_OFF, 2,
                    S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS, 0, 0);
        if (has_got) {
            put_section(&cmds, "__stubs", "__TEXT", MACHO_BASE + stub_off,
                        (uint64_t)import_count * 12u, (uint32_t)stub_off, 2,
                        S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS | S_SYMBOL_STUBS,
                        0, 12);
        }
        if (has_got) {
            put_segment(&cmds, "__DATA_CONST", MACHO_BASE + data_const_off,
                        data_const_filesize, data_const_off, data_const_filesize,
                        3, 3, 1, SG_READ_ONLY);
            put_section(&cmds, "__got", "__DATA_CONST", MACHO_BASE + data_const_off,
                        got_section_size, (uint32_t)data_const_off, 3,
                        S_NON_LAZY_SYMBOL_POINTERS, import_count, 0);
        }
        if (has_data) {
            uint64_t mirror_off = data_off + align_up(truth_size, 16);
            uint32_t data_sects = (truth_size > 0 ? 1u : 0u) +
                                  (mirror_size > 0 ? 1u : 0u) +
                                  (pulse_size > 0 ? 1u : 0u);
            put_segment(&cmds, "__DATA", MACHO_BASE + data_off, data_vmsize,
                        data_off, data_file_size, 3, 3, data_sects, 0);
            if (truth_size > 0) {
                put_section(&cmds, "__const", "__DATA", MACHO_BASE + truth_off,
                            truth_size, (uint32_t)truth_off, 4, 0, 0, 0);
            }
            if (mirror_size > 0) {
                put_section(&cmds, "__data", "__DATA", MACHO_BASE + mirror_off,
                            mirror_size, (uint32_t)mirror_off, 4, 0, 0, 0);
            }
            if (pulse_size > 0) {
                put_section(&cmds, "__bss", "__DATA", MACHO_BASE + pulse_off,
                            pulse_size, 0, 4, S_ZEROFILL, 0, 0);
            }
        }
        put_segment(&cmds, "__LINKEDIT", MACHO_BASE + linkedit_off,
                    align_up(linkedit_filesize, MACHO_PAGE), linkedit_off,
                    linkedit_filesize, 1, 1, 0, 0);

        if (has_got) {
            mb_u32le(&cmds, LC_DYLD_CHAINED_FIXUPS);
            mb_u32le(&cmds, 16);
            mb_u32le(&cmds, (uint32_t)linkedit_off);
            mb_u32le(&cmds, fixups_size);

            mb_u32le(&cmds, LC_SYMTAB);
            mb_u32le(&cmds, 24);
            mb_u32le(&cmds, (uint32_t)(linkedit_off + symtab_off));
            mb_u32le(&cmds, import_count);
            mb_u32le(&cmds, (uint32_t)(linkedit_off + strtab_off));
            mb_u32le(&cmds, (uint32_t)strtab.size);

            mb_u32le(&cmds, LC_DYSYMTAB);
            mb_u32le(&cmds, 80);
            mb_u32le(&cmds, 0); /* ilocalsym */
            mb_u32le(&cmds, 0); /* nlocalsym */
            mb_u32le(&cmds, 0); /* iextdefsym */
            mb_u32le(&cmds, 0); /* nextdefsym */
            mb_u32le(&cmds, 0); /* iundefsym */
            mb_u32le(&cmds, import_count); /* nundefsym */
            mb_u32le(&cmds, 0); /* tocoff */
            mb_u32le(&cmds, 0); /* ntoc */
            mb_u32le(&cmds, 0); /* modtaboff */
            mb_u32le(&cmds, 0); /* nmodtab */
            mb_u32le(&cmds, 0); /* extrefsymoff */
            mb_u32le(&cmds, 0); /* nextrefsyms */
            mb_u32le(&cmds, (uint32_t)(linkedit_off + indirect_off)); /* indirectsymoff */
            mb_u32le(&cmds, import_count * 2u); /* nindirectsyms */
            mb_u32le(&cmds, 0); /* extreloff */
            mb_u32le(&cmds, 0); /* nextrel */
            mb_u32le(&cmds, 0); /* locreloff */
            mb_u32le(&cmds, 0); /* nlocrel */
        }

        /* LC_LOAD_DYLINKER: string padded so the command stays 8-byte aligned. */
        {
            char path[64];
            size_t len, padded;
            snprintf(path, sizeof(path), "/usr/lib/dyld");
            len = strlen(path) + 1;
            padded = len;
            while ((12 + padded) % 8 != 0) padded++;
            mb_u32le(&cmds, LC_LOAD_DYLINKER);
            mb_u32le(&cmds, (uint32_t)(12 + padded));
            mb_u32le(&cmds, 12);
            mb_put(&cmds, path, len);
            mb_zero(&cmds, padded - len);
        }

        /* UUID: deterministic content hash, RFC 4122 version/variant bits. */
        if (mb_put(&hash_input, code, code_size) != 0 ||
            (truth_size && mb_put(&hash_input, truth, truth_size) != 0) ||
            (mirror_size && mb_put(&hash_input, mirror, mirror_size) != 0)) {
            goto oom;
        }
        aethel_sha256(hash_input.data, hash_input.size, digest);
        memcpy(uuid, digest, 16);
        uuid[6] = (uint8_t)((uuid[6] & 0x0F) | 0x40);
        uuid[8] = (uint8_t)((uuid[8] & 0x3F) | 0x80);
        mb_u32le(&cmds, LC_UUID);
        mb_u32le(&cmds, 24);
        mb_put(&cmds, uuid, 16);

        mb_u32le(&cmds, LC_BUILD_VERSION);
        mb_u32le(&cmds, 32);
        mb_u32le(&cmds, 1);            /* platform: macOS */
        mb_u32le(&cmds, 0x000B0000u);  /* minos 11.0 */
        mb_u32le(&cmds, 0x000B0000u);  /* sdk 11.0 */
        mb_u32le(&cmds, 1);            /* ntools */
        mb_u32le(&cmds, 3);            /* TOOL_LD */
        mb_u32le(&cmds, 0);            /* tool version */

        mb_u32le(&cmds, LC_MAIN);
        mb_u32le(&cmds, 24);
        mb_u64le(&cmds, (uint64_t)MACHO_CODE_OFF + entry_off);
        mb_u64le(&cmds, 0); /* stacksize */

        for (i = 0; i < dylib_count; i++) {
            size_t len = strlen(dylibs[i].path) + 1;
            size_t padded = len;
            while ((24 + padded) % 8 != 0) padded++;
            mb_u32le(&cmds, LC_LOAD_DYLIB);
            mb_u32le(&cmds, (uint32_t)(24 + padded));
            mb_u32le(&cmds, 24);
            mb_u32le(&cmds, 2);        /* timestamp */
            mb_u32le(&cmds, 0x00010000u); /* current_version */
            mb_u32le(&cmds, 0x00010000u); /* compatibility_version */
            mb_put(&cmds, dylibs[i].path, len);
            mb_zero(&cmds, padded - len);
        }

        mb_u32le(&cmds, LC_CODE_SIGNATURE);
        mb_u32le(&cmds, 16);
        mb_u32le(&cmds, (uint32_t)(linkedit_off + sig_off_rel));
        mb_u32le(&cmds, (uint32_t)sig_size);
    }

    if (32u + cmds.size > MACHO_CODE_OFF) {
        set_err(err, err_size,
                "macho: load commands (%zu bytes) overflow the first page", cmds.size);
        goto cleanup;
    }

    /* Relocate zone references and host-call displacements on a private copy. */
    code_work = (uint8_t *)malloc(code_size);
    if (!code_work) goto oom;
    memcpy(code_work, code, code_size);
    if (codegen_relocate_zones(gen, code_work, code_size,
                               MACHO_BASE + MACHO_CODE_OFF,
                               truth_size ? MACHO_BASE + truth_off : 0,
                               pulse_size ? MACHO_BASE + pulse_off : 0) != 0) {
        set_err(err, err_size, "macho: %s", gen->error[0] ? gen->error : "zone relocation failed");
        goto cleanup;
    }
    for (i = 0; i < call_count; i++) {
        int idx = find_import(imports, import_count,
                              calls[i].symbol ? calls[i].symbol : "",
                              calls[i].dylib ? calls[i].dylib : "System");
        uint32_t call_off = calls[i].code_offset;
        uint32_t stub_code_off;
        /* find_import compares the C name; retry with prefix transformation. */
        if (idx < 0) {
            char csym[256];
            if (make_c_symbol(calls[i].symbol, abi->symbol_prefix,
                              csym, sizeof(csym)) == 0) {
                idx = find_import(imports, import_count, csym,
                                  calls[i].dylib ? calls[i].dylib : "System");
            }
        }
        if (idx < 0) {
            set_err(err, err_size, "macho: internal import lookup failed for '%s'",
                    calls[i].symbol ? calls[i].symbol : "?");
            goto cleanup;
        }
        if ((uint64_t)call_off + 4u > code_size) {
            set_err(err, err_size, "macho: host call offset 0x%x outside ActFlow", call_off);
            goto cleanup;
        }
        stub_code_off = (uint32_t)(stub_off - MACHO_CODE_OFF) + (uint32_t)idx * 12u;
        if (calls[i].rel_width == 26) {
            uint32_t insn = get_u32le(code_work + call_off);
            int64_t disp = (int64_t)stub_code_off - (int64_t)call_off;
            if ((insn & 0xFC000000u) != 0x94000000u || (disp & 3) != 0 ||
                disp < -(1LL << 25) || disp >= (1LL << 25)) {
                set_err(err, err_size, "macho: BL patch range/encoding error at 0x%x", call_off);
                goto cleanup;
            }
            put_u32le(code_work + call_off,
                      0x94000000u | ((uint32_t)(disp >> 2) & 0x03FFFFFFu));
        } else if (calls[i].rel_width == 4) {
            int64_t disp = (int64_t)stub_off - (int64_t)(MACHO_CODE_OFF + call_off + 4u);
            if (disp < INT32_MIN || disp > INT32_MAX) {
                set_err(err, err_size, "macho: rel32 patch range error at 0x%x", call_off);
                goto cleanup;
            }
            put_u32le(code_work + call_off, (uint32_t)(int32_t)disp);
        } else {
            set_err(err, err_size, "macho: unsupported call relocation width %u",
                    calls[i].rel_width);
            goto cleanup;
        }
    }

    /* Header and file image. */
    {
        uint32_t ncmds = 0;
        if (has_got) ncmds += 3u; /* chained fixups + symtab + dysymtab */
        ncmds += 1u; /* LC_LOAD_DYLINKER */
        ncmds += 1u; /* LC_UUID */
        ncmds += 1u; /* LC_BUILD_VERSION */
        ncmds += 1u; /* LC_MAIN */
        ncmds += dylib_count;
        ncmds += 1u; /* LC_CODE_SIGNATURE */
        ncmds += seg_count;
        mb_u32le(&file, MH_MAGIC_64);
        mb_u32le(&file, CPU_TYPE_ARM64);
        mb_u32le(&file, CPU_SUBTYPE_ARM64_ALL);
        mb_u32le(&file, MH_EXECUTE);
        mb_u32le(&file, ncmds);
        mb_u32le(&file, (uint32_t)cmds.size);
        mb_u32le(&file, MH_FLAGS);
        mb_u32le(&file, 0);
        mb_put(&file, cmds.data, cmds.size);
    }
    if (mb_pad_to(&file, MACHO_CODE_OFF) != 0 ||
        mb_put(&file, code_work, code_size) != 0 ||
        mb_pad_to(&file, (size_t)stub_off) != 0 ||
        mb_put(&file, stubs.data, stubs.size) != 0 ||
        mb_pad_to(&file, (size_t)data_const_off) != 0 ||
        (has_got && mb_put(&file, got.data, got.size) != 0) ||
        (has_got && mb_pad_to(&file, (size_t)(data_const_off + data_const_filesize)) != 0) ||
        mb_pad_to(&file, (size_t)data_off) != 0 ||
        (truth_size && mb_put(&file, truth, truth_size) != 0) ||
        mb_pad_to(&file, (size_t)(data_off + align_up(truth_size, 16))) != 0 ||
        (mirror_size && mb_put(&file, mirror, mirror_size) != 0) ||
        mb_pad_to(&file, (size_t)linkedit_off) != 0) {
        goto oom;
    }
    /* __LINKEDIT content, in the order the load commands describe. */
    if (has_got) {
        if (mb_put(&file, fixups.data, fixups.size) != 0 ||
            mb_pad_to(&file, (size_t)(linkedit_off + symtab_off)) != 0 ||
            mb_put(&file, symtab.data, symtab.size) != 0 ||
            mb_pad_to(&file, (size_t)(linkedit_off + indirect_off)) != 0 ||
            mb_put(&file, indirect.data, indirect.size) != 0 ||
            mb_pad_to(&file, (size_t)(linkedit_off + strtab_off)) != 0 ||
            mb_put(&file, strtab.data, strtab.size) != 0 ||
            mb_pad_to(&file, (size_t)(linkedit_off + sig_off_rel)) != 0) {
            goto oom;
        }
    } else {
        if (mb_pad_to(&file, (size_t)(linkedit_off + sig_off_rel)) != 0) goto oom;
    }

    /* In-process ad-hoc signature over everything before LC_CODE_SIGNATURE. */
    {
        uint8_t *sig;
        if (file.size != prefix_len) {
            set_err(err, err_size, "macho: signature prefix size mismatch (%zu != %llu)",
                    file.size, (unsigned long long)prefix_len);
            goto cleanup;
        }
        sig = (uint8_t *)malloc((size_t)sig_size);
        if (!sig) goto oom;
        if (macho_adhoc_signature_build(file.data, file.size, &sig_params,
                                        sig, (size_t)sig_size, err, err_size) != 0) {
            free(sig);
            goto cleanup;
        }
        if (mb_put(&file, sig, (size_t)sig_size) != 0) {
            free(sig);
            goto oom;
        }
        free(sig);
    }

    if (write_atomic(output_file, file.data, file.size, err, err_size) != 0) {
        goto cleanup;
    }
    if (verbose) {
        printf("[INFO] macOS Mach-O: %zu bytes, %u imports, %u dylibs, "
               "code=0x%x truth=0x%llx data=0x%llx sig=0x%llx\n",
               file.size, import_count, dylib_count, MACHO_CODE_OFF,
               (unsigned long long)truth_off, (unsigned long long)linkedit_off,
               (unsigned long long)sig_off_rel);
    }
    rc = 0;
    goto cleanup;

oom:
    set_err(err, err_size, "macho: out of memory");

cleanup:
    for (i = 0; i < import_count; i++) {
        free(imports[i].name);
        free(imports[i].dylib);
    }
    for (i = 0; i < dylib_count; i++) {
        free(dylibs[i].name);
        free(dylibs[i].path);
    }
    free(strtab.data);
    free(fixups.data);
    free(symtab.data);
    free(indirect.data);
    free(stubs.data);
    free(got.data);
    free(cmds.data);
    free(file.data);
    free(code_work);
    free(hash_input.data);
    return rc;
}
