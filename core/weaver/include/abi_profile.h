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
 * Aethelium ABI / Runtime Profile
 * ===============================
 *
 * An ABI profile is a `.aecb` document with a single `[ABI]` section.  It is
 * the data half of the Weaver-Filler contract for *hosted* targets:
 *
 *   - how a scalar reaches a system service (C call through a dylib, or a raw
 *     syscall instruction),
 *   - which register holds the syscall number and its arguments,
 *   - how the runtime entry stub exits the process,
 *   - which dylibs exist and where the dynamic loader finds them.
 *
 * No target-specific C is allowed to spell a syscall number or a libSystem
 * symbol inline.  A new hosted ABI is a new profile document, not a new C
 * emitter.  This is the `[ABI]` half of the "aecb is the weaver's source"
 * rule; the `[Blueprint]` half (image layout) lives in the generic weaver.
 */

#ifndef AETHEL_WEAVER_ABI_PROFILE_H
#define AETHEL_WEAVER_ABI_PROFILE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AETHEL_ABI_NAME_MAX      64
#define AETHEL_ABI_ISA_MAX       32
#define AETHEL_ABI_SYMBOL_MAX    160
#define AETHEL_ABI_PATH_MAX      512
#define AETHEL_ABI_REG_MAX       16
#define AETHEL_ABI_MAX_DYLIBS    16

typedef enum {
    AETHEL_ABI_RUNTIME_NONE = 0,
    AETHEL_ABI_RUNTIME_CALL = 1,     /* call a symbol through a dylib */
    AETHEL_ABI_RUNTIME_SYSCALL = 2   /* issue a raw syscall instruction */
} AetheliumAbiRuntimeKind;

typedef enum {
    AETHEL_ABI_SYSCALL_INSN_NONE = 0,
    AETHEL_ABI_SYSCALL_INSN_SVC = 1,     /* AArch64 `svc #0x80` */
    AETHEL_ABI_SYSCALL_INSN_SYSCALL = 2  /* x86-64 `syscall` */
} AetheliumAbiSyscallInsn;

typedef struct {
    AetheliumAbiRuntimeKind kind;
    char symbol[AETHEL_ABI_SYMBOL_MAX];  /* function name without C prefix */
    char dylib[AETHEL_ABI_NAME_MAX];     /* logical dylib name, e.g. "System" */
    uint64_t number;                     /* syscall number when kind == SYSCALL */
    uint64_t fd;                         /* write descriptor, 0 when unused */
} AetheliumAbiService;

typedef struct {
    char name[AETHEL_ABI_NAME_MAX];
    char path[AETHEL_ABI_PATH_MAX];
} AetheliumAbiDylib;

typedef struct {
    char name[AETHEL_ABI_NAME_MAX];      /* "darwin/arm64" */
    char isa[AETHEL_ABI_ISA_MAX];        /* "arm64", "x86_64", ... */
    uint32_t pointer_size;
    uint32_t stack_align;
    char symbol_prefix[AETHEL_ABI_REG_MAX]; /* C symbol prefix: "_" on Darwin */

    AetheliumAbiService write;
    AetheliumAbiService exit;
    AetheliumAbiRuntimeKind entry_kind;

    AetheliumAbiSyscallInsn syscall_insn;
    char syscall_number_reg[AETHEL_ABI_REG_MAX];
    char syscall_arg_regs[6][AETHEL_ABI_REG_MAX];
    uint32_t syscall_arg_count;
    char syscall_return_reg[AETHEL_ABI_REG_MAX];

    AetheliumAbiDylib dylibs[AETHEL_ABI_MAX_DYLIBS];
    uint32_t dylib_count;
} AetheliumAbiProfile;

/*
 * Load and validate an ABI profile.
 *
 * Returns 0 on success.  On failure returns -1 and writes a human-readable
 * reason (including the offending line) into `err`.  The parser is
 * fail-closed: an unknown key, a missing required service, or an unsupported
 * runtime kind is an error, never a silent default.
 */
int aethel_abi_profile_load(const char *path, AetheliumAbiProfile *out,
                            char *err, size_t err_size);

/* Look up a logical dylib name; returns its install path or NULL. */
const char *aethel_abi_profile_dylib_path(const AetheliumAbiProfile *profile,
                                          const char *name);

/* Resolve a profile-relative file name against the compiler installation. */
int aethel_abi_profile_resolve_path(const char *profile_name,
                                    const char *argv0,
                                    char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* AETHEL_WEAVER_ABI_PROFILE_H */
