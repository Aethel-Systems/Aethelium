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
 * macOS arm64 dynamic Mach-O weaver.
 *
 * This is the native `--format macos` emitter.  It consumes the three filler
 * zones plus the codegen host-call contract and produces a complete
 * MH_EXECUTE image:
 *
 *   __PAGEZERO | __TEXT(__text,__stubs,__const) | __DATA_CONST(__got)
 *   [__DATA(__data,__bss)] | __LINKEDIT(fixups,symtab,strtab,indirects,sig)
 *
 * Host calls are bound by dyld through LC_DYLD_CHAINED_FIXUPS + GOT + 12-byte
 * AArch64 stubs; no external linker or codesign tool is invoked.  The image is
 * ad-hoc signed in-process because XNU refuses an unsigned arm64 executable.
 */

#ifndef AETHEL_WEAVER_MACHO_EXEC_H
#define AETHEL_WEAVER_MACHO_EXEC_H

#include <stddef.h>
#include <stdint.h>

#include "aec_codegen.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Emit a macOS arm64 dynamic executable.
 *
 * `code` is the ActFlow buffer including the runtime entry stub appended by
 * codegen; `entry_offset` is that stub's offset inside ActFlow (LC_MAIN).
 * `mirror`/`truth`/`pulse_size` are the other filler zones.  The ABI profile
 * and the external-call list are read from `gen`.
 *
 * Returns 0 on success.  On failure writes a reason into `err` and does not
 * leave a partial output file.
 */
int macho_exec_emit(CodeGenerator *gen,
                    const uint8_t *code, size_t code_size,
                    const uint8_t *mirror, size_t mirror_size,
                    const uint8_t *truth, size_t truth_size,
                    uint64_t pulse_size,
                    const char *output_file,
                    int verbose, char *err, size_t err_size);

#ifdef __cplusplus
}
#endif

#endif /* AETHEL_WEAVER_MACHO_EXEC_H */
