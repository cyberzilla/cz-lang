#ifndef CZ_BACKEND_DIRECT_PDB_H
#define CZ_BACKEND_DIRECT_PDB_H

#include "direct_emit.h"
#include "../ir/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct CzPdbLine {
    uint32_t text_off;
    uint32_t line;
} CzPdbLine;

typedef struct CzPdbSectionHdr {
    char name[8];
    uint32_t virtual_size;
    uint32_t virtual_address;
    uint32_t raw_size;
    uint32_t raw_ptr;
    uint32_t characteristics;
} CzPdbSectionHdr;

/* Compute a deterministic 16-byte GUID for matching PE64 RSDS and PDB Info Stream. */
void cz_pdb_compute_guid(
    const char *source_file,
    const uint8_t *text_bytes,
    size_t text_len,
    uint8_t out_guid[16]
);

/* Build a spec-compliant MSF 7.00 PDB v7.0 file with S_PUB32 function symbols and C13 line info. */
bool cz_pdb_build_msf70(
    const IrModule *mod,
    const uint8_t guid[16],
    uint32_t age,
    const uint32_t *fn_offs,
    const CzPdbLine *lines,
    size_t line_count,
    const CzPdbSectionHdr *sections,
    uint32_t section_count,
    uint32_t text_vsize,
    DirectBin *out_pdb
);

#endif /* CZ_BACKEND_DIRECT_PDB_H */
