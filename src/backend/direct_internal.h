#ifndef CZ_BACKEND_DIRECT_INTERNAL_H
#define CZ_BACKEND_DIRECT_INTERNAL_H

#include "direct_emit.h"
#include "regalloc.h"
#include "../common/limits.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum FixKind {
    FIX_JMP_LABEL = 1,
    FIX_CALL_FN,
    FIX_CALL_EXTERN_IAT,
    FIX_CALL_SYSCALL,
    FIX_LEA_STR,
    FIX_LEA_GLOBAL,
    FIX_LEA_FN,
    FIX_LEA_FMT_BUF,
    FIX_LEA_FMT_POS,
    FIX_LEA_RT_TRUE,
    FIX_LEA_RT_FALSE,
    FIX_LEA_RT_EMPTY,
    FIX_LEA_UI_DIRTY,
    FIX_LEA_CZI_SPEC,
    FIX_CALL_FMT_BEGIN,
    FIX_CALL_FMT_STR,
    FIX_CALL_FMT_INT,
    FIX_CALL_FMT_FINISH,
    FIX_CALL_UI_SET_TEXT,
    FIX_CALL_UI_GET_TEXT,
    FIX_CALL_UI_SET_VALUE,
    FIX_CALL_UI_GET_VALUE,
    FIX_CALL_UI_MARK_DIRTY,
    FIX_CALL_UI_RUN,
    FIX_CALL_SYS_IAT,
    FIX_LEA_UI_NODES,
    FIX_LEA_UI_TEXTS,
    FIX_LEA_UI_INIT_STRS,
    FIX_LEA_UI_HWND,
    FIX_LEA_UI_FOCUS,
    FIX_LEA_UI_CLS,
    FIX_LEA_UI_TITLE,
    FIX_LEA_UI_WNDPROC,
    FIX_LEA_LX_STATE,
    FIX_LEA_LX_SETUP,
    FIX_LEA_LX_SOCK,
    FIX_LEA_LX_XAUTH,
    FIX_LEA_LX_KEYMAP_N,
    FIX_LEA_LX_KEYMAP_S,
    FIX_CALL_LX_PAINT,
    FIX_LEA_CA_STATE,
    FIX_LEA_CA_PTRS,
    FIX_LEA_CA_RO,
    FIX_CALL_DLOPEN,
    FIX_CALL_DLSYM
} FixKind;

typedef struct Fixup {
    FixKind kind;
    size_t patch_off;
    size_t next_ip;
    uint32_t fn_idx;
    uint32_t target_id;
} Fixup;

typedef struct FixList {
    Fixup *items;
    size_t count;
    size_t cap;
    bool oom;
} FixList;

typedef struct FmtStubOffs {
    size_t begin_off;
    size_t str_off;
    size_t int_off;
    size_t fin_off;
} FmtStubOffs;

typedef struct LineEntry {
    size_t off;
    uint32_t line;
} LineEntry;

typedef struct LineList {
    LineEntry *items;
    size_t count;
    size_t cap;
} LineList;

typedef struct DirectUiLeaf {
    int32_t kind;
    int32_t widget_id;
    int32_t x, y, w, h;
    uint32_t colorref;
    uint32_t rgb;
    int32_t flags;
    int32_t event_fn_idx;
    char text[CZ_UI_TEXT_CAP];
} DirectUiLeaf;

typedef struct DirectUiLayout {
    char title[128];
    int32_t width;
    int32_t height;
    int32_t dark;
    uint32_t win_flags;
    int32_t load_fn_idx;
    int32_t timer_fn_idx;
    int32_t tick_ms;
    DirectUiLeaf *leaves;
    uint32_t count;
    uint32_t cap;
} DirectUiLayout;

typedef struct UiStubOffs {
    size_t set_text_off;
    size_t get_text_off;
    size_t set_value_off;
    size_t get_value_off;
    size_t mark_dirty_off;
    size_t wndproc_off;
    size_t run_off;
} UiStubOffs;

typedef struct ElfDynTable {
    uint32_t ext_count;
    int32_t *ext_to_dyn;
    uint32_t *dyn_ext_ids;
    char **dyn_raw_names;
    size_t *dyn_stub_offs;
    size_t *dyn_jmp_offs;
    uint32_t *sym_str_offs;
    uint32_t dyn_cnt;
    uint32_t dyn_cap;
    char **libs;
    uint32_t *lib_str_offs;
    uint32_t lib_cnt;
    uint32_t lib_cap;
    bool is_android;
} ElfDynTable;

extern const uint8_t X11_KEYMAP_NORM[54];
extern const uint8_t X11_KEYMAP_SHIFT[54];

bool db_reserve(DirectBin *b, size_t extra);
void db_u8(DirectBin *b, uint8_t v);
void db_u16(DirectBin *b, uint16_t v);
void db_u32(DirectBin *b, uint32_t v);
void db_u64(DirectBin *b, uint64_t v);
void db_bytes(DirectBin *b, const void *src, size_t n);
void db_zeros(DirectBin *b, size_t n);
void db_pad_to(DirectBin *b, size_t align);
void patch_u32(DirectBin *b, size_t off, uint32_t v);
void patch_i32(DirectBin *b, size_t off, int32_t v);
void patch_u64(DirectBin *b, size_t off, uint64_t v);
size_t db_jmp_rel32(DirectBin *c);
size_t db_jcc_rel32(DirectBin *c, uint8_t cc);
void db_patch_here(DirectBin *c, size_t fix_off);
void db_jmp_to(DirectBin *c, size_t target_off);
void db_call_to(DirectBin *c, size_t target_off);
size_t align_up(size_t v, size_t a);
void fix_push(FixList *fl, FixKind k, size_t patch_off, size_t next_ip, uint32_t fn_idx, uint32_t tid);
void db_call_iat_fix(DirectBin *c, FixList *fixes, uint32_t iat_id);
uint32_t rgb_to_cref(uint32_t rgb);
void line_push(LineList *ll, size_t off, uint32_t line);
void dra_bind(const IrFunc *fn, const RegAllocResult *ra, const size_t *offs);
int8_t dra_find(size_t neg_off);
void dra_clear(void);

void emit_fmt_stubs(DirectBin *c, FixList *fixes, FmtStubOffs *out);
bool emit_asm_block(DirectBin *code, StrView raw, DiagList *diags);
bool emit_direct_code(
    const IrModule *mod, bool is_win, uint32_t opt_level,
    DirectBin *code, FixList *fixes, size_t *fn_offs, size_t **lbl_offs,
    LineList *lines, DiagList *diags
);
bool build_direct_ui_layout(const IrModule *mod, DirectUiLayout *ul);
bool build_czi_tree_spec(const IrModule *mod, const DirectUiLayout *ul, StrBuf *out);
bool build_czi_html_app(const IrModule *mod, const DirectUiLayout *ul, const char *wasm_basename, StrBuf *html_out);

bool is_cz_linux_syscall(StrView sn);
bool *elf_compute_reachable(const IrModule *mod);
void elf_dyn_destroy(ElfDynTable *t);
bool elf_dyn_init(ElfDynTable *t, uint32_t ext_count);
bool elf_dyn_push(ElfDynTable *t, uint32_t ext_id, StrView lib_name, size_t stub_off, size_t jmp_off);
bool elf_dyn_push_raw(ElfDynTable *t, const char *sym_name, const char *lib_name, size_t stub_off, size_t jmp_off);
typedef struct CairoRoLayout {
    uint32_t off_libx11;
    uint32_t off_libcairo;
    uint32_t off_sans;
    uint32_t off_wm_del;
    uint32_t off_title;
    uint32_t off_net_wm_icon;
    uint32_t off_cardinal;
    uint32_t off_icon_data32;
    uint32_t off_icon_data64;
    uint32_t off_motif_atom;
    uint32_t off_wm_normal_hints;
    uint32_t off_wm_size_hints;
    uint32_t off_atom_type;
    uint32_t off_win_type;
    uint32_t off_win_type_val;
    uint32_t off_win_state;
    uint32_t off_win_state_above;
    uint32_t off_motif_data32;
    uint32_t off_motif_data64;
    uint32_t off_size_data32;
    uint32_t off_size_data64;
    uint32_t off_x11_syms;
    uint32_t off_cairo_syms;
    uint32_t x11_sym_count;
    uint32_t cairo_sym_count;
} CairoRoLayout;
void build_cairo_rodata(const DirectUiLayout *ul, DirectBin *ro_seg, CairoRoLayout *lay);

/* Shared library (.dll / .so / .dylib) export helpers in direct_shared.c */
void cz_pe_append_export_dir(
    DirectBin *rdata, uint32_t rdata_rva, const IrModule *mod, const char *dll_name,
    const uint32_t *exp_idx, uint32_t exp_cnt, uint32_t text_rva, const size_t *fn_offs,
    uint32_t *out_dir_rva, uint32_t *out_dir_sz
);
uint32_t cz_elf_sysv_hash(const char *name, size_t len);
void cz_elf_emit_hash_table(DirectBin *ro, size_t dynstr_off, uint32_t total_syms, const uint32_t *sym_name_offs);
void cz_elf64_write_so_shdrs(
    DirectBin *out, size_t text_file_off, uint64_t text_va, size_t text_sz,
    size_t ro_file_off, uint64_t ro_va, size_t dynsym_off, size_t dynsym_sz,
    size_t dynstr_off, size_t dynstr_sz, size_t hash_off, size_t hash_sz,
    size_t rw_file_off, uint64_t rw_va, size_t dyn_off, size_t dyn_sz
);
void cz_elf32_write_so_shdrs(
    DirectBin *out, size_t text_file_off, uint32_t text_va, size_t text_sz,
    size_t ro_file_off, uint32_t ro_va, size_t dynsym_off, size_t dynsym_sz,
    size_t dynstr_off, size_t dynstr_sz, size_t hash_off, size_t hash_sz,
    size_t rw_file_off, uint32_t rw_va, size_t dyn_off, size_t dyn_sz
);
void cz_macho_build_symtab(
    const IrModule *mod, const uint32_t *exp_idx, uint32_t exp_cnt,
    uint64_t text_base_va, const size_t *fn_offs,
    DirectBin *symtab_out, DirectBin *strtab_out
);
void emit_direct_lx_cairo_ui_stubs(
    DirectBin *c, FixList *fixes, const DirectUiLayout *ul,
    const CairoRoLayout *lay, uint32_t ui_mode,
    size_t wire_run_off, size_t wire_mark_dirty_off,
    size_t *cairo_run_off_out, size_t *cairo_mark_dirty_off_out
);
void append_elf64_symtab(
    DirectBin *out, const IrModule *mod, const size_t *fn_offs,
    const LineList *lines, uint64_t text_file_off, uint64_t text_va, size_t text_len
);

#endif /* CZ_BACKEND_DIRECT_INTERNAL_H */
