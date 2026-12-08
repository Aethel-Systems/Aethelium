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
 * SHA-256 (FIPS 180-4), one-shot.
 *
 * The Mach-O ad-hoc CodeDirectory hashes each 4 KiB / 16 KiB page with
 * SHA-256.  This is a self-contained implementation so the compiler does not
 * depend on CommonCrypto or OpenSSL on the build host.
 */

#ifndef AETHEL_WEAVER_SHA256_H
#define AETHEL_WEAVER_SHA256_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AETHEL_SHA256_DIGEST_SIZE 32

void aethel_sha256(const uint8_t *data, size_t len,
                   uint8_t out[AETHEL_SHA256_DIGEST_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* AETHEL_WEAVER_SHA256_H */
