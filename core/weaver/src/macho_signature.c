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

#include "macho_signature.h"
#include "sha256.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#define MACHO_CS_SUPERBLOB_MAGIC   0xFADE0CC0u
#define MACHO_CS_CODEDIRECTORY_MAGIC 0xFADE0C02u
#define MACHO_CS_CODEDIRECTORY_VERSION 0x00020400u
#define MACHO_CS_BLOB_HEADER_SIZE  24u
#define MACHO_CS_CODEDIRECTORY_SIZE 88u
#define MACHO_CS_HASH_SIZE         32u
#define MACHO_CS_HASH_TYPE_SHA256  2u

static uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

static void put_be32(uint8_t *out, size_t *pos, uint32_t v) {
    out[(*pos)++] = (uint8_t)(v >> 24);
    out[(*pos)++] = (uint8_t)(v >> 16);
    out[(*pos)++] = (uint8_t)(v >> 8);
    out[(*pos)++] = (uint8_t)v;
}

static void put_be64(uint8_t *out, size_t *pos, uint64_t v) {
    put_be32(out, pos, (uint32_t)(v >> 32));
    put_be32(out, pos, (uint32_t)v);
}

static int valid_params(uint64_t code_limit, const MachoAdHocSignatureParams *p,
                        char *err, size_t err_size) {
    if (!p) {
        if (err && err_size) snprintf(err, err_size, "Mach-O signature: null params");
        return -1;
    }
    if (!p->identifier || p->identifier[0] == '\0') {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: identifier must not be empty");
        return -1;
    }
    if (strlen(p->identifier) == 0) {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: identifier must not be empty");
        return -1;
    }
    if (!(p->page_size == 4096u || p->page_size == 8192u ||
          p->page_size == 16384u || p->page_size == 32768u ||
          p->page_size == 65536u)) {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: unsupported page size %u",
                                      p->page_size);
        return -1;
    }
    if (code_limit > UINT32_MAX) {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: signed prefix exceeds 32-bit codeLimit");
        return -1;
    }
    if (strlen(p->identifier) + MACHO_CS_CODEDIRECTORY_SIZE + 1u > UINT32_MAX) {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: identifier too long");
        return -1;
    }
    return 0;
}

static uint32_t page_size_power(uint32_t page_size) {
    uint32_t p = 0;
    while ((1u << p) < page_size) p++;
    return p;
}

uint64_t macho_adhoc_signature_size(uint64_t code_limit,
                                    const MachoAdHocSignatureParams *p,
                                    char *err, size_t err_size) {
    uint64_t slots;
    uint64_t all_headers;
    uint64_t directory_size;
    uint64_t total;
    if (valid_params(code_limit, p, err, err_size) != 0) return 0;

    slots = (code_limit + p->page_size - 1u) / p->page_size;
    if (slots == 0) slots = 1; /* an empty image still has one page */
    all_headers = align_up(MACHO_CS_BLOB_HEADER_SIZE + MACHO_CS_CODEDIRECTORY_SIZE +
                           strlen(p->identifier) + 1u, 16u);
    directory_size = (all_headers - MACHO_CS_BLOB_HEADER_SIZE) + slots * MACHO_CS_HASH_SIZE;
    total = MACHO_CS_BLOB_HEADER_SIZE + directory_size;
    if (directory_size > UINT32_MAX || total > UINT32_MAX) {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: blob exceeds 32-bit size fields");
        return 0;
    }
    return total;
}

int macho_adhoc_signature_build(const uint8_t *prefix, size_t prefix_len,
                                const MachoAdHocSignatureParams *p,
                                uint8_t *out, size_t out_size,
                                char *err, size_t err_size) {
    uint64_t total;
    uint64_t slots;
    uint32_t all_headers;
    uint32_t hash_offset;
    uint32_t directory_size;
    size_t pos = 0;
    size_t ident_len;
    size_t i;

    if (macho_adhoc_signature_size(prefix_len, p, err, err_size) == 0) return -1;
    total = macho_adhoc_signature_size(prefix_len, p, err, err_size);
    if (!out || out_size < total) {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: output buffer too small (%zu < %llu)",
                                      out_size, (unsigned long long)total);
        return -1;
    }

    slots = (prefix_len + p->page_size - 1u) / p->page_size;
    if (slots == 0) slots = 1;
    ident_len = strlen(p->identifier);
    all_headers = (uint32_t)align_up(MACHO_CS_BLOB_HEADER_SIZE +
                                     MACHO_CS_CODEDIRECTORY_SIZE + ident_len + 1u, 16u);
    hash_offset = all_headers - MACHO_CS_BLOB_HEADER_SIZE;
    directory_size = hash_offset + (uint32_t)(slots * MACHO_CS_HASH_SIZE);

    memset(out, 0, (size_t)total);

    /* CS_SuperBlob: magic, length, count, one index (type 0 -> CodeDirectory). */
    put_be32(out, &pos, MACHO_CS_SUPERBLOB_MAGIC);
    put_be32(out, &pos, (uint32_t)total);
    put_be32(out, &pos, 1);
    put_be32(out, &pos, 0);
    put_be32(out, &pos, MACHO_CS_BLOB_HEADER_SIZE);
    pos = MACHO_CS_BLOB_HEADER_SIZE;

    /* CodeDirectory. */
    put_be32(out, &pos, MACHO_CS_CODEDIRECTORY_MAGIC);
    put_be32(out, &pos, directory_size);
    put_be32(out, &pos, MACHO_CS_CODEDIRECTORY_VERSION);
    put_be32(out, &pos, p->flags);
    put_be32(out, &pos, hash_offset);
    put_be32(out, &pos, MACHO_CS_CODEDIRECTORY_SIZE);
    put_be32(out, &pos, 0); /* nSpecialSlots */
    put_be32(out, &pos, (uint32_t)slots);
    put_be32(out, &pos, (uint32_t)prefix_len);
    out[pos++] = (uint8_t)MACHO_CS_HASH_SIZE;
    out[pos++] = (uint8_t)MACHO_CS_HASH_TYPE_SHA256;
    out[pos++] = 0; /* platform */
    out[pos++] = (uint8_t)page_size_power(p->page_size);
    put_be32(out, &pos, 0); /* spare2 */
    put_be32(out, &pos, 0); /* scatterOffset */
    put_be32(out, &pos, 0); /* teamOffset */
    put_be32(out, &pos, 0); /* spare3 */
    put_be64(out, &pos, 0); /* codeLimit64 */
    put_be64(out, &pos, p->exec_seg_base);
    put_be64(out, &pos, p->exec_seg_limit);
    put_be64(out, &pos, p->exec_seg_flags);

    memcpy(out + pos, p->identifier, ident_len + 1);
    pos = all_headers;

    for (i = 0; i < (size_t)slots; i++) {
        uint8_t digest[AETHEL_SHA256_DIGEST_SIZE];
        size_t page_off = i * p->page_size;
        size_t page_len = prefix_len - page_off;
        if (page_len > p->page_size) page_len = p->page_size;
        aethel_sha256(prefix + page_off, page_len, digest);
        memcpy(out + pos, digest, sizeof(digest));
        pos += sizeof(digest);
    }

    if (pos != (size_t)total) {
        if (err && err_size) snprintf(err, err_size,
                                      "Mach-O signature: internal size mismatch (%zu != %llu)",
                                      pos, (unsigned long long)total);
        return -1;
    }
    return 0;
}
