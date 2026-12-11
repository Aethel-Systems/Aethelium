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
 * Binary-artifact symbol/relocation reader for `use "name"` static contracts.
 *
 * This is deliberately not a linker.  It exposes the exported symbol offsets a
 * self-contained blob needs and refuses artifacts whose unresolved relocations
 * would require one.  Supported containers: ELF64 (LE), PE32+ and Mach-O 64.
 */

#ifndef AETHEL_ARTIFACT_SYMBOLS_H
#define AETHEL_ARTIFACT_SYMBOLS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *name;
    uint64_t offset;   /* offset from the blob start */
    uint64_t size;
    uint32_t kind;     /* 1 function, 2 data */
} AethelArtifactSymbol;

typedef struct {
    AethelArtifactSymbol *items;
    size_t count;
    int has_relocations;
    char format[16];
} AethelArtifactSymbols;

int artifact_collect_symbols(const char *path, int allow_relocations,
                             AethelArtifactSymbols *out,
                             char *err, size_t err_size);
const AethelArtifactSymbol *artifact_find_symbol(const AethelArtifactSymbols *syms,
                                                 const char *name);
void artifact_symbols_free(AethelArtifactSymbols *syms);

#endif /* AETHEL_ARTIFACT_SYMBOLS_H */
