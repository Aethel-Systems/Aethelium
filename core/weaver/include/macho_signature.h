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
 * Mach-O embedded ad-hoc code signature.
 *
 * The macOS kernel refuses an unsigned arm64 MH_EXECUTE.  This module builds
 * the same `CS_SuperBlob -> CodeDirectory(0x20400)` shape a linker emits:
 * the CodeDirectory hashes every page of the signed prefix with SHA-256,
 * stores the executable-segment range/flags, and the superblob is written at
 * `LC_CODE_SIGNATURE`.  Page size is 16 KiB on arm64 (`0x4000`), matching the
 * kernel's page size; a 4 KiB directory is accepted on x86_64.
 */

#ifndef AETHEL_WEAVER_MACHO_SIGNATURE_H
#define AETHEL_WEAVER_MACHO_SIGNATURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *identifier;       /* CodeDirectory identifier, non-empty */
    uint32_t page_size;           /* 4096 or 16384 (power of two) */
    uint32_t flags;               /* CS_ADHOC (0x2) or linker-signed (0x20002) */
    uint64_t exec_seg_base;
    uint64_t exec_seg_limit;
    uint64_t exec_seg_flags;      /* CS_EXECSEG_MAIN_BINARY == 1 */
} MachoAdHocSignatureParams;

/* Deterministic size of the signature for a prefix of `code_limit` bytes. */
uint64_t macho_adhoc_signature_size(uint64_t code_limit,
                                    const MachoAdHocSignatureParams *params,
                                    char *err, size_t err_size);

/*
 * Build the signature into `out`.  `prefix` is the file content up to (not
 * including) the signature; the caller must place `out` at `code_limit`.
 * Returns 0 on success, -1 on error.
 */
int macho_adhoc_signature_build(const uint8_t *prefix, size_t prefix_len,
                                const MachoAdHocSignatureParams *params,
                                uint8_t *out, size_t out_size,
                                char *err, size_t err_size);

#ifdef __cplusplus
}
#endif

#endif /* AETHEL_WEAVER_MACHO_SIGNATURE_H */
