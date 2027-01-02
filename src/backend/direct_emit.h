#ifndef CZ_BACKEND_DIRECT_EMIT_H
#define CZ_BACKEND_DIRECT_EMIT_H

#include "../common/diag.h"
#include "../ir/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct DirectBin {
    uint8_t *data;
    size_t len;
    size_t cap;
    bool oom;
} DirectBin;

void direct_bin_destroy(DirectBin *bin);

/* Emit a standalone zero-CRT executable straight from IR (no assembler/linker needed). */
bool direct_emit_pe64(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, DiagList *diags);
bool direct_emit_pe64_map(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, StrBuf *map_out, DiagList *diags);
bool direct_emit_pe64_pdb(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, StrBuf *map_out, DirectBin *pdb_out, DiagList *diags);
bool direct_emit_pe32(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, bool aslr, DirectBin *out, StrBuf *map_out, DiagList *diags);
bool direct_emit_elf64_x64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags);
bool direct_emit_elf64_x64_ui(const IrModule *mod, uint32_t opt_level, uint32_t ui_mode, DirectBin *out, DiagList *diags);
bool direct_emit_elf32_x86(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags);
bool direct_emit_elf32_x86_ui(const IrModule *mod, uint32_t opt_level, uint32_t ui_mode, DirectBin *out, DiagList *diags);
bool direct_emit_elf64_arm64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags);
bool direct_emit_elf64_arm64_ui(const IrModule *mod, uint32_t opt_level, uint32_t ui_mode, DirectBin *out, DiagList *diags);
bool direct_emit_pe_arm64(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, DiagList *diags);
bool direct_emit_macho_x64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags);
bool direct_emit_macho_arm64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags);
bool direct_emit_wasm32(const IrModule *mod, DirectBin *out, DiagList *diags);
bool direct_emit_wasm32_bindgen(const IrModule *mod, const char *base_name, StrBuf *js_out, StrBuf *dts_out);
bool direct_emit_wasm32_czi_html(const IrModule *mod, const char *wasm_basename, StrBuf *html_out);

/* Shared library (.dll / .so / .dylib) metadata & export helpers (direct_shared.c) */
const char *cz_path_basename(const char *path);
bool cz_apply_exports_filter(IrModule *mod, const char *filter, SourceSpan sp, StrView src, DiagList *diags);
bool cz_collect_exports(const IrModule *mod, uint32_t **out_indices, uint32_t *out_count);
bool cz_write_def_file(const char *out_path, const IrModule *mod, const char *dll_name);

#endif /* CZ_BACKEND_DIRECT_EMIT_H */
