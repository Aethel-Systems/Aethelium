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


#include "artifact_symbols.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void set_err(char *err, size_t err_size, const char *fmt, const char *a) {
    if (err && err_size) {
        if (a) snprintf(err, err_size, fmt, a);
        else snprintf(err, err_size, "%s", fmt);
    }
}

static int symbols_push(AethelArtifactSymbols *out, const char *name,
                        uint64_t offset, uint64_t size, uint32_t kind) {
    AethelArtifactSymbol *grown;
    size_t i;
    if (!out || !name || !name[0]) return 0;
    for (i = 0; i < out->count; i++) {
        if (strcmp(out->items[i].name, name) == 0) return 0;
    }
    grown = (AethelArtifactSymbol *)realloc(out->items,
                                            (out->count + 1) * sizeof(*grown));
    if (!grown) return -1;
    out->items = grown;
    out->items[out->count].name = strdup(name);
    if (!out->items[out->count].name) return -1;
    out->items[out->count].offset = offset;
    out->items[out->count].size = size;
    out->items[out->count].kind = kind;
    out->count++;
    return 0;
}

static int parse_elf64(const uint8_t *data, size_t size, AethelArtifactSymbols *out,
                       char *err, size_t err_size) {
    uint64_t shoff = rd64(data + 0x28);
    uint16_t shentsize = rd16(data + 0x3A);
    uint16_t shnum = rd16(data + 0x3C);
    uint16_t shstrndx = rd16(data + 0x3E);
    uint16_t i;
    (void)shstrndx;
    if (shentsize < 64 || shoff + (uint64_t)shentsize * shnum > size) {
        set_err(err, err_size, "ELF section headers are out of bounds", NULL);
        return -1;
    }
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = data + shoff + (uint64_t)i * shentsize;
        uint32_t sh_type = rd32(sh + 4);
        uint64_t sh_size = rd64(sh + 0x20);
        if ((sh_type == 4u || sh_type == 9u) && sh_size > 0) out->has_relocations = 1;
    }
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = data + shoff + (uint64_t)i * shentsize;
        uint32_t sh_type = rd32(sh + 4);
        uint64_t sh_off = rd64(sh + 0x18);
        uint64_t sh_size = rd64(sh + 0x20);
        uint32_t sh_link = rd32(sh + 0x28);
        uint64_t sh_entsize = rd64(sh + 0x38);
        uint64_t j, n;
        const uint8_t *strtab;
        uint64_t strtab_size;
        if (sh_type != 2u && sh_type != 11u) continue;
        if (sh_entsize < 24 || sh_link >= shnum) continue;
        if (sh_off + sh_size > size) continue;
        {
            const uint8_t *strsh = data + shoff + (uint64_t)sh_link * shentsize;
            uint64_t str_off = rd64(strsh + 0x18);
            strtab_size = rd64(strsh + 0x20);
            if (str_off + strtab_size > size) continue;
            strtab = data + str_off;
        }
        n = sh_size / sh_entsize;
        for (j = 0; j < n; j++) {
            const uint8_t *sym = data + sh_off + j * sh_entsize;
            uint32_t st_name = rd32(sym + 0);
            uint8_t st_info = sym[4];
            uint16_t st_shndx = rd16(sym + 6);
            uint64_t st_value = rd64(sym + 8);
            uint64_t st_size = rd64(sym + 16);
            uint8_t bind = (uint8_t)(st_info >> 4);
            uint8_t type = (uint8_t)(st_info & 0x0F);
            uint64_t off;
            const uint8_t *sectsh;
            uint64_t sec_off, sec_addr;
            if (st_shndx == 0 || st_shndx >= shnum) continue;
            if (bind != 1 && bind != 2) continue; /* GLOBAL or WEAK */
            if (type == 3 || type == 4) continue;  /* SECTION/FILE */
            if (st_name >= strtab_size) continue;
            sectsh = data + shoff + (uint64_t)st_shndx * shentsize;
            sec_off = rd64(sectsh + 0x18);
            sec_addr = rd64(sectsh + 0x10);
            off = sec_off + (st_value - sec_addr);
            if (off >= size) continue;
            if (symbols_push(out, (const char *)strtab + st_name, off, st_size,
                             type == 2 ? 1u : 2u) != 0) {
                set_err(err, err_size, "out of memory reading ELF symbols", NULL);
                return -1;
            }
        }
    }
    snprintf(out->format, sizeof(out->format), "ELF64");
    return 0;
}

static int pe_rva_to_off(const uint8_t *data, size_t size, uint32_t pe_off,
                         uint16_t nsections, uint32_t rva, uint32_t *out) {
    uint16_t i;
    uint32_t opt_size = rd16(data + pe_off + 20);
    uint32_t sect_off = pe_off + 24 + opt_size;
    for (i = 0; i < nsections; i++) {
        const uint8_t *sh = data + sect_off + (uint64_t)i * 40;
        uint32_t va = rd32(sh + 12);
        uint32_t vsize = rd32(sh + 8);
        uint32_t raw = rd32(sh + 20);
        uint32_t rawsize = rd32(sh + 16);
        if (rva >= va && rva < va + (vsize > rawsize ? vsize : rawsize)) {
            uint32_t off = raw + (rva - va);
            if (off < size) { *out = off; return 0; }
        }
    }
    return -1;
}

static int parse_pe(const uint8_t *data, size_t size, AethelArtifactSymbols *out,
                    char *err, size_t err_size) {
    uint32_t pe_off = rd32(data + 0x3C);
    uint16_t nsections;
    uint32_t opt_size;
    uint32_t export_rva, export_size, reloc_rva, reloc_size;
    uint32_t export_off;
    if (pe_off + 24 > size || rd32(data + pe_off) != 0x00004550u) {
        set_err(err, err_size, "invalid PE signature", NULL);
        return -1;
    }
    nsections = rd16(data + pe_off + 6);
    opt_size = rd16(data + pe_off + 20);
    if (rd16(data + pe_off + 24) != 0x20Bu) {
        set_err(err, err_size, "PE artifact is not PE32+", NULL);
        return -1;
    }
    export_rva = rd32(data + pe_off + 24 + 112);
    export_size = rd32(data + pe_off + 24 + 116);
    reloc_rva = rd32(data + pe_off + 24 + 120);
    reloc_size = rd32(data + pe_off + 24 + 124);
    if (reloc_rva && reloc_size) out->has_relocations = 1;
    if (!export_rva || !export_size) {
        snprintf(out->format, sizeof(out->format), "PE32+");
        return 0;
    }
    if (pe_rva_to_off(data, size, pe_off, nsections, export_rva, &export_off) != 0) {
        set_err(err, err_size, "PE export directory is out of bounds", NULL);
        return -1;
    }
    {
        uint32_t nnames = rd32(data + export_off + 24);
        uint32_t names_rva = rd32(data + export_off + 32);
        uint32_t ords_rva = rd32(data + export_off + 36);
        uint32_t funcs_rva = rd32(data + export_off + 28);
        uint32_t names_off, ords_off, funcs_off, i;
        if (pe_rva_to_off(data, size, pe_off, nsections, names_rva, &names_off) != 0 ||
            pe_rva_to_off(data, size, pe_off, nsections, ords_rva, &ords_off) != 0 ||
            pe_rva_to_off(data, size, pe_off, nsections, funcs_rva, &funcs_off) != 0) {
            set_err(err, err_size, "PE export tables are out of bounds", NULL);
            return -1;
        }
        for (i = 0; i < nnames; i++) {
            uint32_t name_rva = rd32(data + names_off + i * 4);
            uint16_t ord = rd16(data + ords_off + i * 2);
            uint32_t func_rva = rd32(data + funcs_off + (uint64_t)ord * 4);
            uint32_t name_off, func_off;
            if (pe_rva_to_off(data, size, pe_off, nsections, name_rva, &name_off) != 0) continue;
            if (pe_rva_to_off(data, size, pe_off, nsections, func_rva, &func_off) != 0) continue;
            if (symbols_push(out, (const char *)(data + name_off), func_off, 0, 1) != 0) {
                set_err(err, err_size, "out of memory reading PE exports", NULL);
                return -1;
            }
        }
    }
    snprintf(out->format, sizeof(out->format), "PE32+");
    return 0;
}

static int parse_macho(const uint8_t *data, size_t size, AethelArtifactSymbols *out,
                       char *err, size_t err_size) {
    uint32_t ncmds = rd32(data + 16);
    uint32_t sizeofcmds = rd32(data + 20);
    uint32_t filetype = rd32(data + 12);
    uint32_t off = 32;
    uint32_t i;
    uint32_t symoff = 0, nsyms = 0, stroff = 0, strsize = 0;
    uint32_t extrel = 0, nextrel = 0, locrel = 0, nlocrel = 0;
    struct { uint64_t addr, off, size; uint32_t nreloc, reloff; } secs[64];
    uint32_t nsecs = 0;
    uint64_t min_addr = UINT64_MAX;
    if (32u + sizeofcmds > size) {
        set_err(err, err_size, "Mach-O load commands are out of bounds", NULL);
        return -1;
    }
    for (i = 0; i < ncmds; i++) {
        const uint8_t *lc = data + off;
        uint32_t cmd, cmdsize;
        if (off + 8 > size) break;
        cmd = rd32(lc);
        cmdsize = rd32(lc + 4);
        if (cmdsize < 8 || off + cmdsize > size) break;
        if (cmd == 0x2u) {
            symoff = rd32(lc + 8);
            nsyms = rd32(lc + 12);
            stroff = rd32(lc + 16);
            strsize = rd32(lc + 20);
        } else if (cmd == 0xBu) {
            extrel = rd32(lc + 24);
            nextrel = rd32(lc + 28);
            locrel = rd32(lc + 32);
            nlocrel = rd32(lc + 36);
        } else if (cmd == 0x19u) {
            uint32_t nsects = rd32(lc + 64);
            uint64_t seg_addr = rd64(lc + 24);
            uint32_t si;
            if (seg_addr < min_addr) min_addr = seg_addr;
            for (si = 0; si < nsects && nsecs < 64; si++) {
                const uint8_t *sec = lc + 72 + (uint64_t)si * 80;
                secs[nsecs].addr = rd64(sec + 32);
                secs[nsecs].size = rd64(sec + 40);
                secs[nsecs].off = rd32(sec + 48);
                secs[nsecs].reloff = rd32(sec + 56);
                secs[nsecs].nreloc = rd32(sec + 60);
                nsecs++;
            }
        }
        off += cmdsize;
    }
    if ((extrel && nextrel) || (locrel && nlocrel)) out->has_relocations = 1;
    for (i = 0; i < nsecs; i++) if (secs[i].nreloc) out->has_relocations = 1;
    if (symoff && nsyms && stroff + strsize <= size) {
        uint32_t j;
        for (j = 0; j < nsyms; j++) {
            const uint8_t *sym = data + symoff + (uint64_t)j * 16;
            uint32_t n_strx = rd32(sym);
            uint8_t n_type = sym[4];
            uint8_t n_sect = sym[5];
            uint64_t n_value = rd64(sym + 8);
            const char *name;
            uint64_t so;
            if (n_strx == 0 || n_strx >= strsize) continue;
            if ((n_type & 0x01) == 0) continue;  /* N_EXT */
            if ((n_type & 0x0E) == 0x00) continue; /* N_UNDF */
            if ((n_type & 0xE0) != 0) continue;  /* N_STAB */
            name = (const char *)(data + stroff + n_strx);
            if (filetype == 1u && n_sect >= 1 && n_sect <= nsecs) {
                so = secs[n_sect - 1].off + (n_value - secs[n_sect - 1].addr);
            } else {
                if (min_addr == UINT64_MAX) min_addr = 0;
                so = n_value - min_addr;
            }
            if (so >= size) continue;
            if (symbols_push(out, name, so, 0,
                             (n_type & 0x0E) == 0x02 ? 1u : 2u) != 0) {
                set_err(err, err_size, "out of memory reading Mach-O symbols", NULL);
                return -1;
            }
        }
    }
    snprintf(out->format, sizeof(out->format), "Mach-O64");
    return 0;
}

int artifact_collect_symbols(const char *path, int allow_relocations,
                             AethelArtifactSymbols *out,
                             char *err, size_t err_size) {
    FILE *f;
    long file_size;
    uint8_t *data;
    size_t got;
    int rc = 0;
    if (err && err_size) err[0] = '\0';
    if (!path || !out) return -1;
    memset(out, 0, sizeof(*out));
    f = fopen(path, "rb");
    if (!f) {
        set_err(err, err_size, "cannot open artifact", NULL);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    file_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (file_size < 0 || file_size > (long)(64u * 1024u * 1024u)) {
        fclose(f);
        set_err(err, err_size, "artifact size is out of range", NULL);
        return -1;
    }
    data = (uint8_t *)malloc(file_size ? (size_t)file_size : 1);
    if (!data) { fclose(f); return -1; }
    got = file_size ? fread(data, 1, (size_t)file_size, f) : 0;
    fclose(f);
    if (got != (size_t)file_size) {
        free(data);
        set_err(err, err_size, "short read of artifact", NULL);
        return -1;
    }
    if (file_size >= 4 && data[0] == 0x7F && data[1] == 'E' && data[2] == 'L' && data[3] == 'F') {
        if (data[4] != 2 || data[5] != 1) {
            set_err(err, err_size, "only little-endian ELF64 artifacts are supported", NULL);
            rc = -1;
        } else {
            rc = parse_elf64(data, (size_t)file_size, out, err, err_size);
        }
    } else if (file_size >= 64 && data[0] == 'M' && data[1] == 'Z') {
        rc = parse_pe(data, (size_t)file_size, out, err, err_size);
    } else if (file_size >= 32 && rd32(data) == 0xFEEDFACFu) {
        rc = parse_macho(data, (size_t)file_size, out, err, err_size);
    } else if (file_size >= 8 && memcmp(data, "!<arch>\n", 8) == 0) {
        set_err(err, err_size,
                "static archives are not blobs; extract a flat object/image first",
                NULL);
        rc = -1;
    } else {
        snprintf(out->format, sizeof(out->format), "raw");
    }
    free(data);
    if (rc == 0 && out->has_relocations && !allow_relocations) {
        set_err(err, err_size,
                "artifact contains relocations; a full linker is not part of a static blob",
                NULL);
        artifact_symbols_free(out);
        return -1;
    }
    return rc;
}

const AethelArtifactSymbol *artifact_find_symbol(const AethelArtifactSymbols *syms,
                                                 const char *name) {
    size_t i;
    if (!syms || !name) return NULL;
    for (i = 0; i < syms->count; i++) {
        if (strcmp(syms->items[i].name, name) == 0) return &syms->items[i];
    }
    if (name[0] == '_') {
        for (i = 0; i < syms->count; i++) {
            if (strcmp(syms->items[i].name, name + 1) == 0) return &syms->items[i];
        }
    } else {
        char prefixed[512];
        if (strlen(name) + 1 < sizeof(prefixed)) {
            prefixed[0] = '_';
            strcpy(prefixed + 1, name);
            for (i = 0; i < syms->count; i++) {
                if (strcmp(syms->items[i].name, prefixed) == 0) return &syms->items[i];
            }
        }
    }
    return NULL;
}

void artifact_symbols_free(AethelArtifactSymbols *syms) {
    size_t i;
    if (!syms) return;
    for (i = 0; i < syms->count; i++) free(syms->items[i].name);
    free(syms->items);
    memset(syms, 0, sizeof(*syms));
}
