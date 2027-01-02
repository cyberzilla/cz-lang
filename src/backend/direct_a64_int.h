#ifndef CZ_BACKEND_DIRECT_A64_INT_H
#define CZ_BACKEND_DIRECT_A64_INT_H

#include "direct_internal.h"

enum A64FixKind {
    A64F_B = 1,
    A64F_BL_FN,
    A64F_BL_SYS,
    A64F_BL_OFF,
    A64F_B_OFF,
    A64F_CBZ,
    A64F_CBNZ,
    A64F_ADR_STR,
    A64F_ADR_GLOB,
    A64F_ADR_FN,
    A64F_ADR_SYM,
    A64F_ADR_CA_RO,
    A64F_BL_DLOPEN,
    A64F_BL_DLSYM
};

enum A64SymId {
    A64S_FMT_POS = 0,
    A64S_FMT_BUF,
    A64S_RT_TRUE,
    A64S_RT_FALSE,
    A64S_LX_STATE,
    A64S_LX_SETUP,
    A64S_LX_SOCK,
    A64S_LX_XAUTH,
    A64S_LX_KEYMAP_N,
    A64S_LX_KEYMAP_S,
    A64S_UI_NODES,
    A64S_UI_TEXTS,
    A64S_UI_INIT_STRS,
    A64S_UI_DIRTY,
    A64S_CZI_SPEC,
    A64S_RT_EMPTY,
    A64S_CA_STATE,
    A64S_CA_PTRS,
    A64S_CA_RO,
    A64S_COUNT
};

typedef struct A64Fix {
    enum A64FixKind kind;
    size_t off;
    uint32_t fn_idx;
    uint32_t target;
    uint32_t reg;
} A64Fix;

typedef struct A64FixList {
    A64Fix *items;
    size_t count;
    size_t cap;
    bool oom;
} A64FixList;

typedef struct A64FmtOffs {
    size_t begin_off;
    size_t str_off;
    size_t int_off;
    size_t fin_off;
} A64FmtOffs;

void a64_fix(A64FixList *fl, enum A64FixKind k, size_t off, uint32_t fi, uint32_t t, uint32_t r);
void a64_i(DirectBin *c, uint32_t insn);
void a64_movz(DirectBin *c, uint32_t rd, uint16_t imm, uint32_t hw);
void a64_movk(DirectBin *c, uint32_t rd, uint16_t imm, uint32_t hw);
void a64_mov_imm64(DirectBin *c, uint32_t rd, uint64_t val);
void a64_mov_reg(DirectBin *c, uint32_t rd, uint32_t rn);
void a64_add_imm(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t imm12);
void a64_sub_imm(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t imm12);
void a64_add_reg(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t rm);
void a64_sub_reg(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t rm);
size_t a64_b_ph(DirectBin *c);
size_t a64_bcond_ph(DirectBin *c, uint32_t cond);
size_t a64_cbz_ph(DirectBin *c, uint32_t rt);
size_t a64_cbnz_ph(DirectBin *c, uint32_t rt);
void a64_b_to(DirectBin *c, size_t tgt);
void a64_bl_to(DirectBin *c, size_t tgt);
void a64_adr_sym(DirectBin *c, A64FixList *fl, uint32_t rd, uint32_t sym_id);
void a64_patch_b(DirectBin *c, size_t off, size_t tgt);
void a64_patch_cb(DirectBin *c, size_t off, size_t tgt);
void a64_patch_adrp_add(DirectBin *c, size_t off, uint64_t pc_va, uint64_t target_va, uint32_t rd);
void a64_emit_fmt_stubs(DirectBin *c, A64FixList *fl, A64FmtOffs *out);
void a64_emit_lx_ui_stubs(
    DirectBin *c, A64FixList *fl, const DirectUiLayout *ul,
    UiStubOffs *out, size_t *paint_off_out
);
typedef struct CziJniOffs {
    size_t offs[8];
    size_t sizes[8];
} CziJniOffs;
void a64_emit_czi_so_stubs(
    DirectBin *c, A64FixList *fl, const DirectUiLayout *ul,
    UiStubOffs *ui_out, CziJniOffs *jni_out
);
void a64_emit_lx_cairo_ui_stubs(
    DirectBin *c, A64FixList *fl, const DirectUiLayout *ul,
    const CairoRoLayout *lay, uint32_t ui_mode,
    size_t wire_run_off, size_t wire_mark_dirty_off,
    size_t *cairo_run_off_out, size_t *cairo_mark_dirty_off_out
);
bool a64_emit_ir_funcs(
    const IrModule *mod, uint32_t opt_level,
    DirectBin *code, A64FixList *fl,
    size_t *fn_offs, size_t **lbl_offs,
    const A64FmtOffs *fmt_offs, const UiStubOffs *ui_offs,
    LineList *lines, DiagList *diags
);

#endif /* CZ_BACKEND_DIRECT_A64_INT_H */
