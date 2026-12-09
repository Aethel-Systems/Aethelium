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

AecbDocument *aecb_parse_file(const char *path, char *err, size_t err_size);
void aecb_destroy(AecbDocument *doc);

const char *aecb_name(const AecbDocument *doc);
const char *aecb_output(const AecbDocument *doc);
const char *aecb_runtime(const AecbDocument *doc);
const char *aecb_abi_path(const AecbDocument *doc);
const char *aecb_isa(const AecbDocument *doc);
int aecb_bits(const AecbDocument *doc);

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
