/*
 * Copyright (C) 2024-2026 Aethel-Systems. All rights reserved.
 * GPL-3.0-or-later.
 */

/*
 * AECB -- Aethelium Binary Blueprint.
 *
 * The generic weaver's source document: segments, zones, absolute fields,
 * byte strings, seals and assertions.  It is not a linker script: it never
 * resolves external symbols; it only places the filler's already-produced
 * zones and writes the numeric frame around them.
 */

#ifndef AETHEL_WEAVER_AECB_H
#define AETHEL_WEAVER_AECB_H

#include <stddef.h>
#include <stdint.h>

#include "aec_codegen.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AecbDocument AecbDocument;

typedef struct {
    const char *name;       /* zone name: use/<name> */
    const uint8_t *data;
    size_t size;
} AecbArtifact;

/* Declared host/binary library contract inside a blueprint.
 *
 *   [Dylib/foo]: [/usr/local/lib/libfoo.dylib]   // Mach-O runtime
 *   [Dll/foo]:   [foo.dll]                       // PE runtime
 *   [Static/foo]: [>:vendor-libfoo.o]            // embedded blob
 *
 * `use "foo"` (resolved through the project config.aecf [AECB] table) binds
 * one of these declarations to the compilation unit. */
typedef enum {
    AECB_LIBRARY_DYLIB = 1,
    AECB_LIBRARY_DLL = 2,
    AECB_LIBRARY_STATIC = 3
} AecbLibraryKind;

typedef struct {
    const char *name;
    const char *path;
    AecbLibraryKind kind;
} AecbLibrary;

typedef struct {
    const char *library;
    const char *name;       /* Aethelium-visible symbol name */
    const char *symbol;     /* binary symbol name */
    uint64_t offset;        /* static blob offset (0 if not given) */
    int has_offset;
} AecbExport;

AecbDocument *aecb_parse_file(const char *path, char *err, size_t err_size);
void aecb_destroy(AecbDocument *doc);

const char *aecb_name(const AecbDocument *doc);
const char *aecb_output(const AecbDocument *doc);
const char *aecb_runtime(const AecbDocument *doc);
const char *aecb_abi_path(const AecbDocument *doc);
const char *aecb_isa(const AecbDocument *doc);
int aecb_bits(const AecbDocument *doc);

/* Library declarations ([Dylib]/[Dll]/[Static]) and export mappings. */
size_t aecb_library_count(const AecbDocument *doc);
const AecbLibrary *aecb_libraries(const AecbDocument *doc);
const AecbLibrary *aecb_find_library(const AecbDocument *doc, const char *name);
size_t aecb_export_count(const AecbDocument *doc);
const AecbExport *aecb_exports(const AecbDocument *doc);
const AecbExport *aecb_find_export(const AecbDocument *doc, const char *library,
                                   const char *name);

/* `use "artifact"` inputs.  The caller owns name/data until aecb_emit returns. */
void aecb_set_artifacts(AecbDocument *doc, const AecbArtifact *items, size_t count);

int aecb_emit(AecbDocument *doc, CodeGenerator *gen,
              const uint8_t *code, size_t code_size,
              const uint8_t *mirror, size_t mirror_size,
              const uint8_t *truth, size_t truth_size,
              uint64_t pulse_size,
              const char *output_override,
              int verbose, char *err, size_t err_size);

#ifdef __cplusplus
}
#endif

#endif /* AETHEL_WEAVER_AECB_H */
