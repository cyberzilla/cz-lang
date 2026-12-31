#include "direct_a64_int.h"
#include "../common/ui_theme.h"

static bool a64_parse_reg(const char *s, size_t len, uint32_t *out) {
    if (len < 2 || (s[0] != 'x' && s[0] != 'X')) return false;
    uint32_t v = 0;
    for (size_t i = 1; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    if (v > 30u) return false;
    *out = v;
    return true;
}

static bool a64_parse_u64(const char *s, size_t len, uint64_t *out) {
    if (len == 0) return false;
    size_t i = 0;
    if (s[0] == '#') i = 1;
    if (i >= len) return false;
    uint64_t v = 0;
    if (i + 2u < len && s[i] == '0' && (s[i + 1u] == 'x' || s[i + 1u] == 'X')) {
        i += 2u;
        for (; i < len; i++) {
            char ch = s[i];
            uint64_t d = 0;
            if (ch >= '0' && ch <= '9') d = (uint64_t)(ch - '0');
            else if (ch >= 'a' && ch <= 'f') d = (uint64_t)(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'F') d = (uint64_t)(ch - 'A' + 10);
            else return false;
            v = (v << 4) | d;
        }
    } else {
        for (; i < len; i++) {
            if (s[i] < '0' || s[i] > '9') return false;
            v = v * 10u + (uint64_t)(s[i] - '0');
        }
    }
    *out = v;
    return true;
}


/* ============================= DIRECT ELF64 AARCH64 (ARM64) ============================= */



void a64_fix(A64FixList *fl, enum A64FixKind k, size_t off, uint32_t fi, uint32_t t, uint32_t r) {
    if (fl->oom) return;
    if (fl->count == fl->cap) {
        size_t nc = fl->cap ? fl->cap * 2u : 64u;
        A64Fix *g = (A64Fix *)realloc(fl->items, nc * sizeof(A64Fix));
        if (!g) { fl->oom = true; return; }
        fl->items = g; fl->cap = nc;
    }
    fl->items[fl->count++] = (A64Fix){ k, off, fi, t, r };
}

void a64_i(DirectBin *c, uint32_t insn) { db_u32(c, insn); }
void a64_movz(DirectBin *c, uint32_t rd, uint16_t imm, uint32_t hw) {
    a64_i(c, 0xD2800000u | (hw << 21) | ((uint32_t)imm << 5) | rd);
}
static void a64_movk(DirectBin *c, uint32_t rd, uint16_t imm, uint32_t hw) {
    a64_i(c, 0xF2800000u | (hw << 21) | ((uint32_t)imm << 5) | rd);
}
static void a64_mov_imm64(DirectBin *c, uint32_t rd, uint64_t val) {
    a64_movz(c, rd, (uint16_t)(val & 0xFFFFu), 0);
    if ((val >> 16) & 0xFFFFu) a64_movk(c, rd, (uint16_t)((val >> 16) & 0xFFFFu), 1);
    if ((val >> 32) & 0xFFFFu) a64_movk(c, rd, (uint16_t)((val >> 32) & 0xFFFFu), 2);
    if ((val >> 48) & 0xFFFFu) a64_movk(c, rd, (uint16_t)((val >> 48) & 0xFFFFu), 3);
}
static void a64_mov_reg(DirectBin *c, uint32_t rd, uint32_t rn) { a64_i(c, 0xAA0003E0u | (rn << 16) | rd); }
static void a64_add_imm(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t imm12) {
    a64_i(c, 0x91000000u | ((imm12 & 0xFFFu) << 10) | (rn << 5) | rd);
}
static void a64_sub_imm(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t imm12) {
    a64_i(c, 0xD1000000u | ((imm12 & 0xFFFu) << 10) | (rn << 5) | rd);
}
static void a64_add_reg(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_i(c, 0x8B000000u | (rm << 16) | (rn << 5) | rd);
}
static void a64_sub_reg(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_i(c, 0xCB000000u | (rm << 16) | (rn << 5) | rd);
}
static void a64_sub_fp(DirectBin *c, uint32_t rd, size_t neg_off) {
    if (neg_off == 0) a64_add_imm(c, rd, 29, 0);
    else if (neg_off <= 4095u) a64_sub_imm(c, rd, 29, (uint32_t)neg_off);
    else { a64_mov_imm64(c, 17, (uint64_t)neg_off); a64_sub_reg(c, rd, 29, 17); }
}
static void a64_add_fp(DirectBin *c, uint32_t rd, size_t pos_off) {
    if (pos_off == 0) a64_add_imm(c, rd, 29, 0);
    else if (pos_off <= 4095u) a64_add_imm(c, rd, 29, (uint32_t)pos_off);
    else { a64_mov_imm64(c, 17, (uint64_t)pos_off); a64_add_reg(c, rd, 29, 17); }
}
static size_t a64_b_ph(DirectBin *c) { size_t o = c->len; a64_i(c, 0x14000000u); return o; }
static size_t a64_bcond_ph(DirectBin *c, uint32_t cond) { size_t o = c->len; a64_i(c, 0x54000000u | (cond & 0xFu)); return o; }
static size_t a64_cbz_ph(DirectBin *c, uint32_t rt) { size_t o = c->len; a64_i(c, 0xB4000000u | rt); return o; }
static size_t a64_cbnz_ph(DirectBin *c, uint32_t rt) { size_t o = c->len; a64_i(c, 0xB5000000u | rt); return o; }
void a64_patch_b(DirectBin *c, size_t off, size_t tgt) {
    uint32_t old = (uint32_t)c->data[off] | ((uint32_t)c->data[off+1] << 8) | ((uint32_t)c->data[off+2] << 16) | ((uint32_t)c->data[off+3] << 24);
    int64_t d = ((int64_t)tgt - (int64_t)off) >> 2;
    patch_u32(c, off, (old & 0xFC000000u) | ((uint32_t)d & 0x03FFFFFFu));
}
void a64_patch_cb(DirectBin *c, size_t off, size_t tgt) {
    uint32_t old = (uint32_t)c->data[off] | ((uint32_t)c->data[off+1] << 8) | ((uint32_t)c->data[off+2] << 16) | ((uint32_t)c->data[off+3] << 24);
    int64_t d = ((int64_t)tgt - (int64_t)off) >> 2;
    patch_u32(c, off, (old & 0xFF00001Fu) | (((uint32_t)d & 0x7FFFFu) << 5));
}
static void a64_b_to(DirectBin *c, size_t tgt) { size_t o = a64_b_ph(c); a64_patch_b(c, o, tgt); }
static void a64_bl_to(DirectBin *c, size_t tgt) {
    int64_t d = ((int64_t)tgt - (int64_t)c->len) >> 2;
    a64_i(c, 0x94000000u | ((uint32_t)d & 0x03FFFFFFu));
}
static void a64_adr_sym(DirectBin *c, A64FixList *fl, uint32_t rd, uint32_t sym_id) {
    a64_fix(fl, A64F_ADR_SYM, c->len, 0, sym_id, rd);
    a64_i(c, 0x90000000u | rd);
    a64_i(c, 0x91000000u | (rd << 5) | rd);
}
void a64_patch_adrp_add(DirectBin *c, size_t off, uint64_t pc_va, uint64_t target_va, uint32_t rd) {
    int64_t page_d = ((int64_t)(target_va & ~0xFFFULL) - (int64_t)(pc_va & ~0xFFFULL)) >> 12;
    uint32_t immlo = (uint32_t)page_d & 3u;
    uint32_t immhi = ((uint32_t)page_d >> 2) & 0x7FFFFu;
    patch_u32(c, off, 0x90000000u | (immlo << 29) | (immhi << 5) | rd);
    patch_u32(c, off + 4u, 0x91000000u | (((uint32_t)target_va & 0xFFFu) << 10) | (rd << 5) | rd);
}
static void a64_ldr_from(DirectBin *c, uint32_t rd, uint32_t rn, const Type *t) {
    uint32_t sz = (t && t->size > 0) ? t->size : 8u;
    bool sg = t && !type_is_float(t) && t->is_signed;
    if (sz == 1u)      a64_i(c, (sg ? 0x39800000u : 0x39400000u) | (rn << 5) | rd);
    else if (sz == 2u) a64_i(c, (sg ? 0x79800000u : 0x79400000u) | (rn << 5) | rd);
    else if (sz == 4u) a64_i(c, (sg ? 0xB9800000u : 0xB9400000u) | (rn << 5) | rd);
    else               a64_i(c, 0xF9400000u | (rn << 5) | rd);
}
static void a64_str_to(DirectBin *c, uint32_t rt, uint32_t rn, const Type *t) {
    uint32_t sz = (t && t->size > 0) ? t->size : 8u;
    if (sz == 1u)      a64_i(c, 0x39000000u | (rn << 5) | rt);
    else if (sz == 2u) a64_i(c, 0x79000000u | (rn << 5) | rt);
    else if (sz == 4u) a64_i(c, 0xB9000000u | (rn << 5) | rt);
    else               a64_i(c, 0xF9000000u | (rn << 5) | rt);
}
static void a64_narrow_x9(DirectBin *c, const Type *t);
static void a64_ld_slot(DirectBin *c, uint32_t rd, const Type *t, size_t neg_off) {
    int8_t rr = dra_find(neg_off);
    if (rr >= 0 && rr < 10) {
        a64_mov_reg(c, rd, 19u + (uint32_t)rr);
        return;
    }
    a64_sub_fp(c, 16, neg_off);
    a64_ldr_from(c, rd, 16, t);
}
static void a64_st_slot(DirectBin *c, uint32_t rt, const Type *t, size_t neg_off) {
    int8_t rr = dra_find(neg_off);
    if (rr >= 0 && rr < 10) {
        if (rt != 9u) a64_mov_reg(c, 9, rt);
        a64_narrow_x9(c, t);
        a64_mov_reg(c, 19u + (uint32_t)rr, 9);
        return;
    }
    a64_sub_fp(c, 16, neg_off);
    a64_str_to(c, rt, 16, t);
}
static void a64_ld_fp(DirectBin *c, uint32_t dn, const Type *t, size_t neg_off) {
    a64_sub_fp(c, 16, neg_off);
    bool f32 = (t && t->kind == TY_F32);
    a64_i(c, (f32 ? 0xBD400200u : 0xFD400200u) | dn);
}
static void a64_st_fp(DirectBin *c, uint32_t dn, const Type *t, size_t neg_off) {
    a64_sub_fp(c, 16, neg_off);
    bool f32 = (t && t->kind == TY_F32);
    a64_i(c, (f32 ? 0xBD000200u : 0xFD000200u) | dn);
}
static void a64_narrow_x9(DirectBin *c, const Type *t) {
    if (!t || type_is_aggregate(t) || type_is_float(t)) return;
    switch (t->kind) {
        case TY_BOOL: a64_i(c, 0xF100013Fu); a64_i(c, 0x9A9F07E9u); break; /* cmp x9,#0; cset x9,ne */
        case TY_I8:   a64_i(c, 0x93401D29u); break; /* sxtb x9, w9 */
        case TY_U8:   a64_i(c, 0x53001D29u); break; /* uxtb w9, w9 */
        case TY_I16:  a64_i(c, 0x93403D29u); break; /* sxth x9, w9 */
        case TY_U16:  a64_i(c, 0x53003D29u); break; /* uxth w9, w9 */
        case TY_I32:  a64_i(c, 0x93407D29u); break; /* sxtw x9, w9 */
        case TY_U32:  a64_i(c, 0x2A0903E9u); break; /* mov w9, w9 */
        default: break;
    }
}
static void a64_copy_mem(DirectBin *c, uint32_t dst_r, uint32_t src_r, uint32_t sz) {
    if (sz > 64u) {
        uint32_t qw = sz / 8u;
        uint32_t rem = sz & 7u;
        a64_i(c, 0xAA0003EEu | (dst_r << 16)); /* mov x14, dst_r */
        a64_i(c, 0xAA0003EFu | (src_r << 16)); /* mov x15, src_r */
        if (qw > 0u) {
            a64_mov_imm64(c, 13, (uint64_t)qw);
            size_t lp = c->len;
            a64_i(c, 0xF84085ECu); /* ldr x12, [x15], #8 */
            a64_i(c, 0xF80085CCu); /* str x12, [x14], #8 */
            a64_i(c, 0xF10005ADu); /* subs x13, x13, #1 */
            size_t br = a64_bcond_ph(c, 1u);
            a64_patch_cb(c, br, lp);
        }
        for (uint32_t r = 0; r < rem; r++) {
            a64_i(c, 0x39400000u | (r << 10) | (15u << 5) | 12u);
            a64_i(c, 0x39000000u | (r << 10) | (14u << 5) | 12u);
        }
        return;
    }
    uint32_t off = 0;
    while (off + 8u <= sz) {
        a64_i(c, 0xF9400000u | ((off / 8u) << 10) | (src_r << 5) | 12u);
        a64_i(c, 0xF9000000u | ((off / 8u) << 10) | (dst_r << 5) | 12u);
        off += 8u;
    }
    while (off < sz) {
        a64_i(c, 0x39400000u | (off << 10) | (src_r << 5) | 12u);
        a64_i(c, 0x39000000u | (off << 10) | (dst_r << 5) | 12u);
        off++;
    }
}

/* A64FmtOffs declared in direct_a64_int.h */

void a64_emit_fmt_stubs(DirectBin *c, A64FixList *fl, A64FmtOffs *out) {
    /* begin() -> x0 = &buf[pos] */
    out->begin_off = c->len;
    a64_adr_sym(c, fl, 10, A64S_FMT_POS);
    a64_i(c, 0xF9400149u); /* ldr x9, [x10] */
    a64_movz(c, 11, 12288, 0);
    a64_i(c, 0xEB0B013Fu); /* cmp x9, x11 */
    size_t bo = a64_bcond_ph(c, 9u); /* b.ls ok */
    a64_i(c, 0xAA1F03E9u); /* mov x9, xzr */
    a64_i(c, 0xF900015Fu); /* str xzr, [x10] */
    a64_patch_cb(c, bo, c->len);
    a64_adr_sym(c, fl, 11, A64S_FMT_BUF);
    a64_add_reg(c, 0, 11, 9);
    a64_i(c, 0xD65F03C0u);

    /* append_str(x0=ptr, x1=len) -> x0=copied */
    out->str_off = c->len;
    a64_adr_sym(c, fl, 11, A64S_FMT_BUF);
    a64_adr_sym(c, fl, 10, A64S_FMT_POS);
    a64_i(c, 0xF9400149u); /* x9 = pos */
    a64_i(c, 0xAA1F03ECu); /* x12 = copied */
    a64_movz(c, 13, 16383, 0);
    size_t cpl = c->len;
    size_t d1 = a64_cbz_ph(c, 1);
    a64_i(c, 0xEB0D013Fu); /* cmp x9, x13 */
    size_t d2 = a64_bcond_ph(c, 2u); /* b.hs done */
    a64_i(c, 0x3840140Eu); /* ldrb w14, [x0], #1 */
    a64_i(c, 0x3829696Eu); /* strb w14, [x11, x9] */
    a64_add_imm(c, 9, 9, 1);
    a64_add_imm(c, 12, 12, 1);
    a64_sub_imm(c, 1, 1, 1);
    a64_b_to(c, cpl);
    a64_patch_cb(c, d1, c->len);
    a64_patch_cb(c, d2, c->len);
    a64_i(c, 0xF9000149u); /* str x9, [x10] */
    a64_mov_reg(c, 0, 12);
    a64_i(c, 0xD65F03C0u);

    /* append_int(x0=val, x1=mode[0=u,1=s,2=bool]) -> x0=copied */
    out->int_off = c->len;
    a64_i(c, 0xF100083Fu); /* cmp x1, #2 */
    size_t is_num = a64_bcond_ph(c, 1u); /* b.ne num */
    size_t is_bf = a64_cbz_ph(c, 0);
    a64_adr_sym(c, fl, 0, A64S_RT_TRUE);
    a64_movz(c, 1, 4, 0);
    a64_b_to(c, out->str_off);
    a64_patch_cb(c, is_bf, c->len);
    a64_adr_sym(c, fl, 0, A64S_RT_FALSE);
    a64_movz(c, 1, 5, 0);
    a64_b_to(c, out->str_off);
    a64_patch_cb(c, is_num, c->len);
    a64_i(c, 0xA9BD7BFDu); /* stp x29, x30, [sp, #-48]! */
    a64_add_imm(c, 29, 31, 0);
    a64_i(c, 0xAA1F03EFu); /* x15 = is_neg */
    a64_i(c, 0xF100043Fu); /* cmp x1, #1 */
    size_t u1 = a64_bcond_ph(c, 1u);
    a64_i(c, 0xF100001Fu); /* cmp x0, #0 */
    size_t u2 = a64_bcond_ph(c, 10u); /* b.ge */
    a64_movz(c, 15, 1, 0);
    a64_i(c, 0xCB0003E0u); /* neg x0, x0 */
    a64_patch_cb(c, u1, c->len);
    a64_patch_cb(c, u2, c->len);
    a64_add_imm(c, 14, 31, 48); /* x14 = end of scratch buf [sp+16..48] */
    a64_movz(c, 10, 10, 0);
    size_t nz = a64_cbnz_ph(c, 0);
    a64_sub_imm(c, 14, 14, 1);
    a64_movz(c, 12, 48, 0);
    a64_i(c, 0x390001CCu); /* strb w12, [x14] */
    size_t sj = a64_b_ph(c);
    size_t dl = c->len;
    a64_patch_cb(c, nz, dl);
    size_t ddone = a64_cbz_ph(c, 0);
    a64_i(c, 0x9ACA080Bu); /* udiv x11, x0, x10 */
    a64_i(c, 0x9B0A816Cu); /* msub x12, x11, x10, x0 */
    a64_add_imm(c, 12, 12, 48);
    a64_sub_imm(c, 14, 14, 1);
    a64_i(c, 0x390001CCu);
    a64_mov_reg(c, 0, 11);
    a64_b_to(c, dl);
    a64_patch_b(c, sj, c->len);
    a64_patch_cb(c, ddone, c->len);
    size_t nosign = a64_cbz_ph(c, 15);
    a64_sub_imm(c, 14, 14, 1);
    a64_movz(c, 12, 45, 0);
    a64_i(c, 0x390001CCu);
    a64_patch_cb(c, nosign, c->len);
    a64_mov_reg(c, 0, 14);
    a64_add_imm(c, 1, 31, 48);
    a64_sub_reg(c, 1, 1, 14);
    a64_bl_to(c, out->str_off);
    a64_i(c, 0xA8C37BFDu); /* ldp x29, x30, [sp], #48 */
    a64_i(c, 0xD65F03C0u);

    /* finish() */
    out->fin_off = c->len;
    a64_adr_sym(c, fl, 11, A64S_FMT_BUF);
    a64_adr_sym(c, fl, 10, A64S_FMT_POS);
    a64_i(c, 0xF9400149u);
    a64_movz(c, 13, 16383, 0);
    a64_i(c, 0xEB0D013Fu);
    size_t fd = a64_bcond_ph(c, 8u); /* b.hi done */
    a64_i(c, 0x3829697Fu); /* strb wzr, [x11, x9] */
    a64_add_imm(c, 9, 9, 1);
    a64_i(c, 0xF9000149u);
    a64_patch_cb(c, fd, c->len);
    a64_i(c, 0xD65F03C0u);
}

static void a64_emit_lx_ui_stubs(
    DirectBin *c,
    A64FixList *fl,
    const DirectUiLayout *ul,
    UiStubOffs *out,
    size_t *paint_off_out
) {
    uint32_t bg_rgb  = ul->dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;
    uint32_t btn_rgb = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc_rgb = CZ_UI_ACCENT;

    /* wr_all(x0=buf, x1=len) -> x0=1/0 */
    size_t wr_off = c->len;
    a64_i(c, 0xA9BD53F3u); /* stp x19, x20, [sp, #-48]! */
    a64_i(c, 0xF9000BF5u); /* str x21, [sp, #16] */
    a64_mov_reg(c, 19, 0); a64_mov_reg(c, 20, 1);
    a64_adr_sym(c, fl, 21, A64S_LX_STATE);
    a64_i(c, 0xF94002B5u); /* x21 = fd */
    size_t wl = c->len;
    size_t wok = a64_cbz_ph(c, 20);
    a64_mov_reg(c, 0, 21); a64_mov_reg(c, 1, 19); a64_mov_reg(c, 2, 20);
    a64_movz(c, 8, 64, 0); a64_i(c, 0xD4000001u); /* write */
    a64_i(c, 0xF100001Fu);
    size_t werr = a64_bcond_ph(c, 13u); /* b.le err */
    a64_add_reg(c, 19, 19, 0); a64_sub_reg(c, 20, 20, 0);
    a64_b_to(c, wl);
    a64_patch_cb(c, wok, c->len);
    a64_movz(c, 0, 1, 0);
    size_t we = a64_b_ph(c);
    a64_patch_cb(c, werr, c->len);
    a64_movz(c, 0, 0, 0);
    a64_patch_b(c, we, c->len);
    a64_i(c, 0xF9400BF5u);
    a64_i(c, 0xA8C353F3u);
    a64_i(c, 0xD65F03C0u);

    /* rd_all(x0=buf, x1=len) -> x0=1/0 */
    size_t rd_off = c->len;
    a64_i(c, 0xA9BD53F3u);
    a64_i(c, 0xF9000BF5u);
    a64_mov_reg(c, 19, 0); a64_mov_reg(c, 20, 1);
    a64_adr_sym(c, fl, 21, A64S_LX_STATE);
    a64_i(c, 0xF94002B5u);
    size_t rl = c->len;
    size_t rok = a64_cbz_ph(c, 20);
    a64_mov_reg(c, 0, 21); a64_mov_reg(c, 1, 19); a64_mov_reg(c, 2, 20);
    a64_movz(c, 8, 63, 0); a64_i(c, 0xD4000001u); /* read */
    a64_i(c, 0xF100001Fu);
    size_t rerr = a64_bcond_ph(c, 13u);
    a64_add_reg(c, 19, 19, 0); a64_sub_reg(c, 20, 20, 0);
    a64_b_to(c, rl);
    a64_patch_cb(c, rok, c->len);
    a64_movz(c, 0, 1, 0);
    size_t re = a64_b_ph(c);
    a64_patch_cb(c, rerr, c->len);
    a64_movz(c, 0, 0, 0);
    a64_patch_b(c, re, c->len);
    a64_i(c, 0xF9400BF5u);
    a64_i(c, 0xA8C353F3u);
    a64_i(c, 0xD65F03C0u);

    /* box_op(x0=x, x1=y, x2=w, x3=h, x4=rgb, x5=op) */
    size_t box_off = c->len;
    a64_i(c, 0xA9BC7BFDu); /* stp x29, x30, [sp, #-64]! */
    a64_adr_sym(c, fl, 10, A64S_LX_STATE);
    a64_i(c, 0xB940094Bu);
    a64_i(c, 0xB9400D4Cu);
    a64_mov_imm64(c, 9, 0x00040038ULL);
    a64_i(c, 0xB90013E9u); /* +16 */
    a64_i(c, 0xB90017ECu); /* +20 */
    a64_movz(c, 9, 4, 0);
    a64_i(c, 0xB9001BE9u); /* +24 */
    a64_i(c, 0xB9001FE4u); /* +28 */
    a64_i(c, 0x390083E5u); /* +32 */
    a64_i(c, 0x390087FFu); /* +33 */
    a64_movz(c, 9, 5, 0);
    a64_i(c, 0x790047E9u); /* +34 */
    a64_i(c, 0xB90027EBu); /* +36 */
    a64_i(c, 0xB9002BECu); /* +40 */
    a64_i(c, 0x79005BE0u); /* +44 x */
    a64_i(c, 0x79005FE1u); /* +46 y */
    a64_i(c, 0x790063E2u); /* +48 w */
    a64_i(c, 0x790067E3u); /* +50 h */
    a64_add_imm(c, 0, 31, 16);
    a64_movz(c, 1, 36, 0);
    a64_bl_to(c, wr_off);
    a64_i(c, 0xA8C47BFDu);
    a64_i(c, 0xD65F03C0u);

    /* draw_text(x0=x, x1=y, x2=cstr, x3=fg, x4=bg) */
    size_t txt_off = c->len;
    a64_i(c, 0xA9BD7BFDu);
    a64_sub_imm(c, 31, 31, 320); /* buffer at sp+0..319 */
    a64_movz(c, 9, 0, 0);
    size_t tll = c->len;
    a64_i(c, 0x3869684Au); /* ldrb w10, [x2, x9] */
    size_t tle = a64_cbz_ph(c, 10);
    a64_add_imm(c, 9, 9, 1);
    a64_i(c, 0xF103FD3Fu); /* cmp x9, #255 */
    size_t tlc = a64_bcond_ph(c, 2u); /* b.hs */
    a64_b_to(c, tll);
    a64_patch_cb(c, tle, c->len);
    a64_patch_cb(c, tlc, c->len);
    size_t tx_emp = a64_cbz_ph(c, 9);
    a64_adr_sym(c, fl, 10, A64S_LX_STATE);
    a64_i(c, 0xB940094Bu); /* win_id */
    a64_i(c, 0xB9400D4Cu); /* gc_id */
    a64_mov_imm64(c, 13, 0x00050038ULL);
    a64_i(c, 0xB90003EDu); /* +0 */
    a64_i(c, 0xB90007ECu); /* +4 gc_id */
    a64_movz(c, 13, 12, 0);
    a64_i(c, 0xB9000BEDu); /* +8 mask=12 */
    a64_i(c, 0xB9000FE3u); /* +12 fg */
    a64_i(c, 0xB90013E4u); /* +16 bg */
    a64_add_imm(c, 14, 9, 19);
    a64_movz(c, 13, 0xFFFCu, 0);
    a64_i(c, 0x8A0D01CEu); /* x14 = (len + 19) & ~3 */
    a64_movz(c, 13, 76, 0);
    a64_i(c, 0x390053EDu); /* +20 ImageText8 */
    a64_i(c, 0x390057E9u); /* +21 len */
    a64_i(c, 0xD342FDCDu); /* lsr x13, x14, #2 */
    a64_i(c, 0x79002FEDu); /* +22 dwords */
    a64_i(c, 0xB9001BEBu); /* +24 win_id */
    a64_i(c, 0xB9001FECu); /* +28 gc_id */
    a64_i(c, 0x790043E0u); /* +32 x */
    a64_i(c, 0x790047E1u); /* +34 y */
    a64_movz(c, 13, 0, 0);
    a64_add_imm(c, 15, 31, 36);
    size_t cpl = c->len;
    a64_i(c, 0xEB0901BFu);
    size_t cpe = a64_bcond_ph(c, 2u);
    a64_i(c, 0x386D684Au);
    a64_i(c, 0x382D69EAu);
    a64_add_imm(c, 13, 13, 1);
    a64_b_to(c, cpl);
    a64_patch_cb(c, cpe, c->len);
    a64_add_imm(c, 0, 31, 0);
    a64_add_imm(c, 1, 14, 20);
    a64_bl_to(c, wr_off);
    a64_patch_cb(c, tx_emp, c->len);
    a64_add_imm(c, 31, 31, 320);
    a64_i(c, 0xA8C37BFDu);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_set_text(x0=wid, x1=ptr, x2=len) */
    out->set_text_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_adr_sym(c, fl, 10, A64S_UI_TEXTS);
    a64_movz(c, 11, 0, 0);
    size_t stl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t stdone = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du); /* ldr w13, [x9, #4] */
    a64_i(c, 0x6B0001BFu);
    size_t stf = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32);
    a64_add_imm(c, 10, 10, 512);
    a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, stl);
    a64_patch_cb(c, stf, c->len);
    a64_movz(c, 12, 511, 0);
    a64_i(c, 0xEB0C005Fu);
    size_t stlok = a64_bcond_ph(c, 9u);
    a64_movz(c, 2, 511, 0);
    a64_patch_cb(c, stlok, c->len);
    a64_movz(c, 11, 0, 0);
    size_t stcl = c->len;
    a64_i(c, 0xEB02017Fu);
    size_t stce = a64_bcond_ph(c, 2u);
    a64_i(c, 0x386B682Du);
    a64_i(c, 0x382B694Du);
    a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, stcl);
    a64_patch_cb(c, stce, c->len);
    a64_i(c, 0x382B695Fu);
    a64_patch_cb(c, stdone, c->len);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_get_text(x0=wid) -> x0=ptr, x1=len */
    out->get_text_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_adr_sym(c, fl, 10, A64S_UI_TEXTS);
    a64_movz(c, 11, 0, 0);
    size_t agtl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t agtm = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du);
    a64_i(c, 0x6B0001BFu);
    size_t agth = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32); a64_add_imm(c, 10, 10, 512); a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, agtl);
    a64_patch_cb(c, agth, c->len);
    a64_mov_reg(c, 0, 10); a64_movz(c, 1, 0, 0);
    size_t agtll = c->len;
    a64_i(c, 0x3861680Du);
    size_t agtle = a64_cbz_ph(c, 13);
    a64_add_imm(c, 1, 1, 1); a64_i(c, 0xF107FC3Fu);
    size_t agtlc = a64_bcond_ph(c, 2u);
    a64_b_to(c, agtll);
    a64_patch_cb(c, agtle, c->len); a64_patch_cb(c, agtlc, c->len);
    a64_i(c, 0xD65F03C0u);
    a64_patch_cb(c, agtm, c->len);
    a64_adr_sym(c, fl, 0, A64S_RT_FALSE); a64_movz(c, 1, 0, 0);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_set_value(x0=wid, x1=val) */
    out->set_value_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_movz(c, 11, 0, 0);
    size_t asvl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t asvd = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du);
    a64_i(c, 0x6B0001BFu);
    size_t asvf = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32);
    a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, asvl);
    a64_patch_cb(c, asvf, c->len);
    a64_i(c, 0xB9001D21u); /* str w1, [x9, #28] */
    a64_patch_cb(c, asvd, c->len);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_get_value(x0=wid) -> x0 */
    out->get_value_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_movz(c, 11, 0, 0);
    size_t agvl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t agvd = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du);
    a64_i(c, 0x6B0001BFu);
    size_t agvf = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32);
    a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, agvl);
    a64_patch_cb(c, agvf, c->len);
    a64_i(c, 0xB9801D20u); /* ldrsw x0, [x9, #28] */
    a64_i(c, 0xD65F03C0u);
    a64_patch_cb(c, agvd, c->len);
    a64_movz(c, 0, 0, 0);
    a64_i(c, 0xD65F03C0u);

    /* lx_paint() */
    *paint_off_out = c->len;
    a64_i(c, 0xA9BD7BFDu);
    a64_i(c, 0xA90153F3u); /* x19=nodes, x20=texts */
    a64_i(c, 0xF90013F5u); /* x21=i */
    a64_movz(c, 0, 0, 0); a64_movz(c, 1, 0, 0);
    a64_movz(c, 2, (uint16_t)(ul->width + 200), 0);
    a64_movz(c, 3, (uint16_t)(ul->height + 200), 0);
    a64_mov_imm64(c, 4, bg_rgb);
    a64_movz(c, 5, 70, 0);
    a64_bl_to(c, box_off);
    a64_adr_sym(c, fl, 19, A64S_UI_NODES);
    a64_adr_sym(c, fl, 20, A64S_UI_TEXTS);
    a64_movz(c, 21, 0, 0);
    size_t pl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C02BFu);
    size_t pd = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB9400269u); /* w9 = kind */
    a64_i(c, 0x71000D3Fu); size_t plbl = a64_bcond_ph(c, 0u);
    a64_i(c, 0x7100113Fu); size_t pbtn = a64_bcond_ph(c, 0u);
    a64_i(c, 0x7100293Fu); size_t ptab = a64_bcond_ph(c, 0u);
    a64_i(c, 0x7100153Fu); size_t pinp = a64_bcond_ph(c, 0u);
    a64_i(c, 0x7100253Fu); size_t pta  = a64_bcond_ph(c, 0u);
    a64_i(c, 0x71002D3Fu); size_t plst = a64_bcond_ph(c, 0u);
    a64_i(c, 0x7100193Fu); size_t pchk = a64_bcond_ph(c, 0u);
    a64_i(c, 0x71001D3Fu); size_t pprg = a64_bcond_ph(c, 0u);
    a64_i(c, 0x7100213Fu); size_t psld = a64_bcond_ph(c, 0u);
    size_t pn1 = a64_b_ph(c);

    /* LABEL */
    a64_patch_cb(c, plbl, c->len);
    a64_i(c, 0xB9400A60u); a64_i(c, 0xB9400E61u); a64_add_imm(c, 1, 1, 16);
    a64_mov_reg(c, 2, 20); a64_i(c, 0xB9401A63u); a64_mov_imm64(c, 4, bg_rgb);
    a64_bl_to(c, txt_off);
    size_t pn2 = a64_b_ph(c);

    /* BUTTON / TAB / INPUT / TEXTAREA / LIST */
    a64_patch_cb(c, pbtn, c->len); a64_patch_cb(c, ptab, c->len);
    a64_mov_imm64(c, 4, btn_rgb);
    size_t dobi = a64_b_ph(c);
    a64_patch_cb(c, pinp, c->len); a64_patch_cb(c, pta, c->len); a64_patch_cb(c, plst, c->len);
    a64_mov_imm64(c, 4, inp_rgb);
    a64_patch_b(c, dobi, c->len);
    a64_i(c, 0xB9400A60u); a64_i(c, 0xB9400E61u); a64_i(c, 0xB9401262u); a64_i(c, 0xB9401663u);
    a64_movz(c, 5, 70, 0);
    a64_bl_to(c, box_off);
    a64_i(c, 0xB9400A60u); a64_i(c, 0xB9400E61u); a64_i(c, 0xB9401262u); a64_i(c, 0xB9401663u);
    a64_sub_imm(c, 2, 2, 1); a64_sub_imm(c, 3, 3, 1);
    a64_mov_imm64(c, 4, brd_rgb); a64_movz(c, 5, 67, 0);
    a64_bl_to(c, box_off);
    /* Active indicator for TAB (10) & LIST (11) in Linux ARM64 direct X11 (dynamic seg count from x20) */
    a64_i(c, 0xB9400269u); a64_i(c, 0x7100293Fu);
    size_t a_ntab = a64_bcond_ph(c, 1u);
    a64_movz(c, 9, 0, 0); a64_movz(c, 10, 1, 0);
    size_t at_cl = c->len;
    a64_i(c, 0x38696A8Bu); size_t at_ce = a64_cbz_ph(c, 11);
    a64_i(c, 0x7101F17Fu); size_t at_p1 = a64_bcond_ph(c, 0u);
    a64_i(c, 0x7100297Fu); size_t at_p2 = a64_bcond_ph(c, 1u);
    a64_patch_cb(c, at_p1, c->len); a64_add_imm(c, 10, 10, 1);
    a64_patch_cb(c, at_p2, c->len); a64_add_imm(c, 9, 9, 1);
    a64_i(c, 0xF103FD3Fu); size_t at_cc = a64_bcond_ph(c, 3u); /* b.lo */
    a64_patch_cb(c, at_cc, at_cl);
    a64_patch_cb(c, at_ce, c->len);
    a64_i(c, 0xB9401269u); a64_i(c, 0x9ACA0922u); /* x2 = w / segs */
    a64_i(c, 0xB9801E6Bu); a64_i(c, 0xF100017Fu); size_t at_g0 = a64_bcond_ph(c, 10u);
    a64_movz(c, 11, 0, 0);
    a64_patch_cb(c, at_g0, c->len); a64_i(c, 0xEB0A017Fu); size_t at_lt = a64_bcond_ph(c, 11u);
    a64_sub_imm(c, 11, 10, 1);
    a64_patch_cb(c, at_lt, c->len);
    a64_i(c, 0x9B027D6Cu); a64_i(c, 0xB9400A6Du); a64_add_reg(c, 0, 12, 13);
    a64_i(c, 0xB9400E6Eu); a64_i(c, 0xB940166Fu); a64_add_reg(c, 1, 14, 15); a64_sub_imm(c, 1, 1, 3);
    a64_movz(c, 3, 3, 0); a64_mov_imm64(c, 4, acc_rgb); a64_movz(c, 5, 70, 0);
    a64_bl_to(c, box_off);
    a64_patch_cb(c, a_ntab, c->len);
    a64_i(c, 0xB9400269u); a64_i(c, 0x71002D3Fu);
    size_t a_nlst = a64_bcond_ph(c, 1u);
    a64_i(c, 0xB9400A60u);
    a64_i(c, 0xB9801E6Bu); a64_i(c, 0xF100017Fu); size_t al_g0 = a64_bcond_ph(c, 10u);
    a64_movz(c, 11, 0, 0);
    a64_patch_cb(c, al_g0, c->len);
    a64_movz(c, 12, 20, 0); a64_i(c, 0x9B0C7D6Cu);
    a64_i(c, 0xB940166Eu); a64_sub_imm(c, 14, 14, 20);
    a64_i(c, 0xEB0E019Fu); size_t al_ok = a64_bcond_ph(c, 13u);
    a64_mov_reg(c, 12, 14);
    a64_patch_cb(c, al_ok, c->len);
    a64_i(c, 0xB9400E6Du); a64_add_reg(c, 1, 12, 13); a64_add_imm(c, 1, 1, 2);
    a64_movz(c, 2, 4, 0); a64_movz(c, 3, 18, 0); a64_mov_imm64(c, 4, acc_rgb); a64_movz(c, 5, 70, 0);
    a64_bl_to(c, box_off);
    a64_patch_cb(c, a_nlst, c->len);
    a64_i(c, 0xB9400A60u); a64_add_imm(c, 0, 0, 10);
    a64_i(c, 0xB9400E61u); a64_add_imm(c, 1, 1, 20);
    a64_mov_reg(c, 2, 20); a64_i(c, 0xB9401A63u);
    a64_i(c, 0xB9400269u); a64_i(c, 0x7100153Fu);
    size_t tbg_inp = a64_bcond_ph(c, 0u);
    a64_mov_imm64(c, 4, btn_rgb);
    size_t tbg_ok = a64_b_ph(c);
    a64_patch_cb(c, tbg_inp, c->len);
    a64_mov_imm64(c, 4, inp_rgb);
    a64_patch_b(c, tbg_ok, c->len);
    a64_bl_to(c, txt_off);
    size_t pn3 = a64_b_ph(c);

    /* CHECKBOX */
    a64_patch_cb(c, pchk, c->len);
    a64_i(c, 0xB9400A60u); a64_i(c, 0xB9400E61u); a64_add_imm(c, 1, 1, 4);
    a64_movz(c, 2, 16, 0); a64_movz(c, 3, 16, 0);
    a64_mov_imm64(c, 4, btn_rgb);
    a64_i(c, 0xB9401E69u);
    size_t ck0 = a64_cbz_ph(c, 9);
    a64_mov_imm64(c, 4, acc_rgb);
    a64_patch_cb(c, ck0, c->len);
    a64_movz(c, 5, 70, 0);
    a64_bl_to(c, box_off);
    a64_i(c, 0xB9400A60u); a64_add_imm(c, 0, 0, 24);
    a64_i(c, 0xB9400E61u); a64_add_imm(c, 1, 1, 16);
    a64_mov_reg(c, 2, 20); a64_i(c, 0xB9401A63u); a64_mov_imm64(c, 4, bg_rgb);
    a64_bl_to(c, txt_off);
    size_t pn4 = a64_b_ph(c);

    /* PROGRESS (7) / SLIDER (8) */
    a64_patch_cb(c, pprg, c->len); a64_patch_cb(c, psld, c->len);
    a64_i(c, 0xB9400A60u); a64_i(c, 0xB9400E61u); a64_add_imm(c, 1, 1, 4);
    a64_i(c, 0xB9401262u); a64_movz(c, 3, 12, 0);
    a64_mov_imm64(c, 4, btn_rgb); a64_movz(c, 5, 70, 0);
    a64_bl_to(c, box_off);
    a64_i(c, 0xB9401269u); a64_i(c, 0xB9401E6Au); a64_i(c, 0x9B0A7D29u);
    a64_movz(c, 11, 100, 0); a64_i(c, 0x9ACB0922u); /* udiv x2, x9, x11 */
    a64_i(c, 0xB9400A60u); a64_i(c, 0xB9400E61u); a64_add_imm(c, 1, 1, 4);
    a64_movz(c, 3, 12, 0); a64_mov_imm64(c, 4, acc_rgb); a64_movz(c, 5, 70, 0);
    a64_bl_to(c, box_off);

    a64_patch_b(c, pn1, c->len); a64_patch_b(c, pn2, c->len); a64_patch_b(c, pn3, c->len); a64_patch_b(c, pn4, c->len);
    a64_add_imm(c, 19, 19, 32); a64_add_imm(c, 20, 20, 512); a64_add_imm(c, 21, 21, 1);
    a64_b_to(c, pl);
    a64_patch_cb(c, pd, c->len);
    a64_i(c, 0xF94013F5u);
    a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C37BFDu);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_mark_dirty(x0=wid) -> lx_paint() */
    out->mark_dirty_off = c->len;
    a64_b_to(c, *paint_off_out);

    /* cz_ui_run() -> x0 */
    out->run_off = c->len;
    a64_i(c, 0xA9BD7BFDu);
    a64_i(c, 0xA90153F3u); /* save x19, x20 */
    a64_i(c, 0xF90013F5u); /* save x21 */
    a64_sub_imm(c, 31, 31, 320);
    a64_movz(c, 0, 1, 0); a64_movz(c, 1, 1, 0); a64_movz(c, 2, 0, 0);
    a64_movz(c, 8, 198, 0); a64_i(c, 0xD4000001u); /* socket */
    a64_i(c, 0xF100001Fu);
    size_t skok = a64_bcond_ph(c, 10u); /* b.ge */
    a64_movz(c, 0, 2, 0);
    size_t rret = a64_b_ph(c);
    a64_patch_cb(c, skok, c->len);
    a64_mov_reg(c, 19, 0); /* x19 = fd */
    a64_adr_sym(c, fl, 10, A64S_LX_STATE);
    a64_i(c, 0xF9000153u);
    a64_mov_reg(c, 0, 19);
    a64_adr_sym(c, fl, 1, A64S_LX_SOCK);
    a64_movz(c, 2, 21, 0);
    a64_movz(c, 8, 203, 0); a64_i(c, 0xD4000001u); /* connect */
    size_t cnok = a64_cbz_ph(c, 0);
    a64_movz(c, 0, 3, 0);
    size_t rcls = a64_b_ph(c);
    a64_patch_cb(c, cnok, c->len);
    /* Send X11 setup request (try /tmp/.Xauthority MIT-MAGIC-COOKIE-1 first) */
    a64_mov_imm64(c, 0, 0xFFFFFFFFFFFFFF9CULL);
    a64_adr_sym(c, fl, 1, A64S_LX_XAUTH);
    a64_movz(c, 2, 0, 0); a64_movz(c, 3, 0, 0);
    a64_movz(c, 8, 56, 0); a64_i(c, 0xD4000001u); /* openat */
    a64_i(c, 0xF100001Fu);
    size_t noa1 = a64_bcond_ph(c, 4u); /* b.mi */
    a64_mov_reg(c, 20, 0);
    a64_add_imm(c, 1, 31, 64); a64_movz(c, 2, 256, 0);
    a64_movz(c, 8, 63, 0); a64_i(c, 0xD4000001u); /* read */
    a64_mov_reg(c, 21, 0);
    a64_mov_reg(c, 0, 20); a64_movz(c, 8, 57, 0); a64_i(c, 0xD4000001u); /* close */
    a64_i(c, 0xF10092BFu); /* cmp x21, #36 */
    size_t noa2 = a64_bcond_ph(c, 11u);
    a64_sub_imm(c, 21, 21, 36);
    a64_movz(c, 20, 0, 0);
    size_t scl = c->len;
    a64_i(c, 0xEB15029Fu);
    size_t noa3 = a64_bcond_ph(c, 12u);
    a64_add_imm(c, 9, 31, 64);
    a64_add_reg(c, 9, 9, 20);
    a64_i(c, 0xB940012Au);
    a64_mov_imm64(c, 11, 0x2D54494DULL); /* "MIT-" */
    a64_i(c, 0x6B0B015Fu);
    size_t scn1 = a64_bcond_ph(c, 1u);
    a64_i(c, 0x7940252Au); /* ldrh w10, [x9, #18] */
    a64_movz(c, 11, 0x1000u, 0);
    a64_i(c, 0x6B0B015Fu);
    size_t scn2 = a64_bcond_ph(c, 1u);
    /* Build 48B auth packet at sp+0..47 */
    for (int z = 0; z < 6; z++) a64_i(c, 0xF90003FFu | ((uint32_t)z << 10));
    a64_mov_imm64(c, 10, 0x000B006CULL); a64_i(c, 0xB90003EAu);
    a64_movz(c, 10, 18, 0); a64_i(c, 0x79000FEAu);
    a64_movz(c, 10, 16, 0); a64_i(c, 0x790013EAu);
    /* Copy proto[0..17] -> sp+12..29, cookie[0..15] from x9+20 -> sp+32..47 */
    a64_movz(c, 11, 0, 0);
    a64_add_imm(c, 12, 31, 12);
    size_t prl = c->len;
    a64_i(c, 0x386B692Au); /* ldrb w10, [x9, x11] */
    a64_i(c, 0x382B698Au); /* strb w10, [x12, x11] */
    a64_add_imm(c, 11, 11, 1);
    a64_i(c, 0xF100497Fu); /* cmp x11, #18 */
    size_t prc = a64_bcond_ph(c, 1u); /* b.ne */
    a64_patch_cb(c, prc, prl);
    a64_add_imm(c, 13, 9, 20);
    a64_add_imm(c, 12, 31, 32);
    a64_i(c, 0xF94001AAu); a64_i(c, 0xF900018Au);
    a64_i(c, 0xF94005AAu); a64_i(c, 0xF900058Au);
    a64_add_imm(c, 0, 31, 0); a64_movz(c, 1, 48, 0);
    a64_bl_to(c, wr_off);
    size_t ssent = a64_b_ph(c);
    a64_patch_cb(c, scn1, c->len); a64_patch_cb(c, scn2, c->len);
    a64_add_imm(c, 20, 20, 1);
    a64_b_to(c, scl);
    a64_patch_cb(c, noa1, c->len); a64_patch_cb(c, noa2, c->len); a64_patch_cb(c, noa3, c->len);
    a64_mov_imm64(c, 10, 0x000B006CULL); a64_i(c, 0xF90003EAu); a64_i(c, 0xB9000BFFu);
    a64_add_imm(c, 0, 31, 0); a64_movz(c, 1, 12, 0);
    a64_bl_to(c, wr_off);
    a64_patch_b(c, ssent, c->len);

    /* Read 8B setup header */
    a64_add_imm(c, 0, 31, 0); a64_movz(c, 1, 8, 0);
    a64_bl_to(c, rd_off);
    size_t shf1 = a64_cbz_ph(c, 0);
    a64_i(c, 0x394003E9u); a64_i(c, 0x7100053Fu);
    size_t shf2 = a64_bcond_ph(c, 1u);
    a64_i(c, 0x79400FE1u); a64_i(c, 0xD37EF421u); /* lsl x1, x1, #2 */
    a64_mov_reg(c, 20, 1);
    a64_movz(c, 9, 16384, 0);
    a64_i(c, 0xEB09003Fu);
    size_t slok = a64_bcond_ph(c, 9u);
    a64_mov_reg(c, 1, 9);
    a64_patch_cb(c, slok, c->len);
    a64_sub_reg(c, 20, 20, 1);
    a64_adr_sym(c, fl, 0, A64S_LX_SETUP);
    a64_bl_to(c, rd_off);
    size_t drl = c->len;
    size_t dre = a64_cbz_ph(c, 20);
    a64_mov_reg(c, 1, 20); a64_movz(c, 9, 256, 0);
    a64_i(c, 0xEB09003Fu);
    size_t dco = a64_bcond_ph(c, 9u);
    a64_mov_reg(c, 1, 9);
    a64_patch_cb(c, dco, c->len);
    a64_sub_reg(c, 20, 20, 1);
    a64_add_imm(c, 0, 31, 64);
    a64_bl_to(c, rd_off);
    a64_b_to(c, drl);
    a64_patch_cb(c, dre, c->len);

    /* Parse screen + CreateWindow + CreateGC + MapWindow */
    a64_adr_sym(c, fl, 9, A64S_LX_SETUP);
    a64_i(c, 0xB940052Au); /* w10 = rid_base */
    a64_i(c, 0x7940212Bu); /* w11 = vlen */
    a64_add_imm(c, 11, 11, 3); a64_movz(c, 12, 0xFFFCu, 0); a64_i(c, 0x8A0C016Bu);
    a64_i(c, 0x3940552Cu); /* w12 = nfmt */
    a64_i(c, 0xD37DF18Cu); /* lsl x12, x12, #3 */
    a64_add_reg(c, 11, 11, 12); a64_add_imm(c, 11, 11, 32);
    a64_add_reg(c, 11, 9, 11); /* x11 = screen ptr */
    a64_i(c, 0xB240014Cu); /* w12 = rid_base | 1 (win_id) */
    a64_i(c, 0xB27F014Du); /* w13 = rid_base | 2 (gc_id) */
    a64_adr_sym(c, fl, 14, A64S_LX_STATE);
    a64_i(c, 0xB90009CCu); a64_i(c, 0xB9000DCDu);
    for (int z = 0; z < 8; z++) a64_i(c, 0xF90003FFu | ((uint32_t)z << 10));
    a64_movz(c, 15, 1, 0); a64_i(c, 0x390003EFu); /* CreateWindow */
    a64_i(c, 0x3940996Fu); a64_i(c, 0x390007EFu); /* depth */
    a64_movz(c, 15, 10, 0); a64_i(c, 0x790007EFu);
    a64_i(c, 0xB90007ECu); /* win_id */
    a64_i(c, 0xB940016Fu); a64_i(c, 0xB9000BEFu); /* root_win */
    a64_movz(c, 15, (uint16_t)ul->width, 0); a64_i(c, 0x790023EFu);
    a64_movz(c, 15, (uint16_t)ul->height, 0); a64_i(c, 0x790027EFu);
    a64_movz(c, 15, 1, 0); a64_i(c, 0x79002FEFu); /* InputOutput */
    a64_i(c, 0xB940216Fu); a64_i(c, 0xB9001BEFu); /* root_vis */
    a64_movz(c, 15, 0x0802u, 0); a64_i(c, 0xB9001FEFu);
    a64_mov_imm64(c, 15, bg_rgb); a64_i(c, 0xB90023EFu);
    a64_mov_imm64(c, 15, 0x0002800DULL); a64_i(c, 0xB90027EFu); /* KeyPress|ButtonPress|Release|Expose|Struct */
    a64_mov_imm64(c, 15, 0x00040037ULL); a64_i(c, 0xB9002BEFu); /* CreateGC at +40 */
    a64_i(c, 0xB9002FEDu); a64_i(c, 0xB90033ECu);
    a64_add_imm(c, 0, 31, 0); a64_movz(c, 1, 56, 0);
    a64_bl_to(c, wr_off);
    /* Unpack compact NUL-terminated initial widget texts from ro -> rw .bss ui_texts[i * 512] */
    a64_adr_sym(c, fl, 9, A64S_UI_INIT_STRS);
    a64_adr_sym(c, fl, 10, A64S_UI_TEXTS);
    a64_movz(c, 12, 0, 0);
    a64_movz(c, 13, (uint16_t)ul->count, 0);
    size_t uo = c->len;
    a64_i(c, 0x6B0D019Fu);
    size_t ud = c->len; a64_i(c, 0x54000002u);
    a64_movz(c, 15, 0, 0);
    size_t ui = c->len;
    a64_i(c, 0x3840152Eu);
    size_t un = c->len; a64_i(c, 0x3400000Eu);
    a64_i(c, 0x7107FDFFu);
    size_t us = c->len; a64_i(c, 0x54000002u);
    a64_i(c, 0x382F694Eu);
    a64_i(c, 0x110005EFu);
    a64_patch_cb(c, us, c->len);
    a64_i(c, 0x14000000u | (((int32_t)(ui - c->len) >> 2) & 0x3FFFFFFu));
    a64_patch_cb(c, un, c->len);
    a64_i(c, 0x382F695Fu);
    a64_i(c, 0x9108014Au);
    a64_i(c, 0x1100058Cu);
    a64_i(c, 0x14000000u | (((int32_t)(uo - c->len) >> 2) & 0x3FFFFFFu));
    a64_patch_cb(c, ud, c->len);
    if (ul->load_fn_idx >= 0) {
        a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)ul->load_fn_idx, 0);
        a64_i(c, 0x94000000u);
    }
    a64_adr_sym(c, fl, 14, A64S_LX_STATE);
    a64_i(c, 0xB94009CCu);
    a64_mov_imm64(c, 15, 0x00020008ULL); a64_i(c, 0xB90003EFu);
    a64_i(c, 0xB90007ECu);
    a64_add_imm(c, 0, 31, 0); a64_movz(c, 1, 8, 0);
    a64_bl_to(c, wr_off);

    /* Init focus_idx = -1 at [lx_state+16] */
    a64_adr_sym(c, fl, 14, A64S_LX_STATE);
    a64_i(c, 0x9280000Fu); /* mov x15, #-1 */
    a64_i(c, 0xB90011CFu);

    /* Event loop (optional ppoll timer via SYS_ppoll=73) */
    size_t evl = c->len;
    if (ul->timer_fn_idx >= 0) {
        a64_adr_sym(c, fl, 14, A64S_LX_STATE);
        a64_i(c, 0xB94001C9u); /* w9 = fd */
        a64_i(c, 0xB90043E9u); /* pfd.fd at sp+64 */
        a64_movz(c, 10, 1, 0); a64_i(c, 0xB90047EAu); /* events=POLLIN, revents=0 */
        a64_movz(c, 11, (uint16_t)(ul->tick_ms / 1000), 0);
        a64_mov_imm64(c, 12, (uint64_t)(ul->tick_ms % 1000) * 1000000ULL);
        a64_i(c, 0xF9002BEBu); a64_i(c, 0xF9002FECu); /* timespec at sp+80 */
        a64_add_imm(c, 0, 31, 64); a64_movz(c, 1, 1, 0);
        a64_add_imm(c, 2, 31, 80); a64_movz(c, 3, 0, 0); a64_movz(c, 4, 8, 0);
        a64_movz(c, 8, 73, 0); a64_i(c, 0xD4000001u); /* ppoll */
        size_t pnt = a64_cbnz_ph(c, 0);
        a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)ul->timer_fn_idx, 0);
        a64_i(c, 0x94000000u);
        a64_b_to(c, evl);
        a64_patch_cb(c, pnt, c->len);
    }
    a64_add_imm(c, 0, 31, 0); a64_movz(c, 1, 32, 0);
    a64_bl_to(c, rd_off);
    size_t eve = a64_cbz_ph(c, 0);
    a64_i(c, 0x394003E9u); a64_i(c, 0x12001929u); /* w9 = ev[0] & 0x7F */
    a64_i(c, 0x7100313Fu); size_t ne = a64_bcond_ph(c, 1u); /* Expose=12 */
    a64_bl_to(c, *paint_off_out);
    a64_b_to(c, evl);
    a64_patch_cb(c, ne, c->len);
    a64_i(c, 0x7100453Fu); size_t nd = a64_bcond_ph(c, 1u); /* DestroyNotify=17 */
    size_t bye = a64_b_ph(c);
    a64_patch_cb(c, nd, c->len);
    a64_i(c, 0x7100153Fu); size_t nbr = a64_bcond_ph(c, 1u); /* ButtonRelease=5 */
    a64_i(c, 0x798033F4u); /* ldrsh x20, [sp, #24] */
    a64_i(c, 0x798037F5u); /* ldrsh x21, [sp, #26] */
    a64_adr_sym(c, fl, 14, A64S_LX_STATE);
    a64_i(c, 0x9280000Fu);
    a64_i(c, 0xB90011CFu); /* focus_idx = -1 */
    a64_adr_sym(c, fl, 19, A64S_UI_NODES);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 &&
            lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11) continue;
        a64_movz(c, 9, (uint16_t)lf->x, 0); a64_i(c, 0x6B09029Fu); size_t m1 = a64_bcond_ph(c, 11u);
        a64_movz(c, 9, (uint16_t)(lf->x + lf->w), 0); a64_i(c, 0x6B09029Fu); size_t m2 = a64_bcond_ph(c, 10u);
        a64_movz(c, 9, (uint16_t)lf->y, 0); a64_i(c, 0x6B0902BFu); size_t m3 = a64_bcond_ph(c, 11u);
        a64_movz(c, 9, (uint16_t)(lf->y + lf->h), 0); a64_i(c, 0x6B0902BFu); size_t m4 = a64_bcond_ph(c, 10u);
        if (lf->kind == 5 || lf->kind == 9) {
            a64_adr_sym(c, fl, 14, A64S_LX_STATE);
            a64_movz(c, 15, (uint16_t)i, 0);
            a64_i(c, 0xB90011CFu); /* focus_idx = i */
        } else if (lf->kind == 6) {
            uint32_t foff = i * 32u + 28u;
            a64_add_imm(c, 9, 19, foff);
            a64_i(c, 0xB940012Au);
            a64_i(c, 0x5200014Au); /* eor w10, w10, #1 */
            a64_i(c, 0xB900012Au);
        } else if (lf->kind == 8 && lf->w > 0) {
            a64_movz(c, 9, (uint16_t)lf->x, 0); a64_sub_reg(c, 10, 20, 9);
            a64_movz(c, 11, 100, 0); a64_i(c, 0x9B0B7D4Au);
            a64_movz(c, 11, (uint16_t)lf->w, 0); a64_i(c, 0x9ACB094Au);
            a64_add_imm(c, 9, 19, i * 32u + 28u); a64_i(c, 0xB900012Au);
        } else if (lf->kind == 10 && lf->w > 0) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            a64_movz(c, 9, (uint16_t)lf->x, 0); a64_sub_reg(c, 10, 20, 9);
            a64_movz(c, 11, (uint16_t)segs, 0); a64_i(c, 0x9B0B7D4Au);
            a64_movz(c, 11, (uint16_t)lf->w, 0); a64_i(c, 0x9ACB094Au);
            a64_add_imm(c, 9, 19, i * 32u + 28u); a64_i(c, 0xB900012Au);
        } else if (lf->kind == 11) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            a64_movz(c, 9, (uint16_t)lf->y, 0); a64_sub_reg(c, 10, 21, 9);
            a64_movz(c, 11, 20, 0); a64_i(c, 0x9ACB094Au);
            a64_movz(c, 11, (uint16_t)segs, 0); a64_i(c, 0x6B0B015Fu);
            size_t look = a64_bcond_ph(c, 11u);
            a64_movz(c, 10, (uint16_t)(segs - 1u), 0);
            a64_patch_cb(c, look, c->len);
            a64_add_imm(c, 9, 19, i * 32u + 28u); a64_i(c, 0xB900012Au);
        }
        if (lf->event_fn_idx >= 0) {
            a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)lf->event_fn_idx, 0);
            a64_i(c, 0x94000000u);
        }
        a64_bl_to(c, *paint_off_out);
        a64_b_to(c, evl);
        a64_patch_cb(c, m1, c->len); a64_patch_cb(c, m2, c->len);
        a64_patch_cb(c, m3, c->len); a64_patch_cb(c, m4, c->len);
    }
    a64_b_to(c, evl);

    /* KeyPress (ev[0] == 2): edit focused input widget text in-place */
    a64_patch_cb(c, nbr, c->len);
    a64_i(c, 0x7100093Fu); size_t nkp = a64_bcond_ph(c, 1u);
    a64_adr_sym(c, fl, 14, A64S_LX_STATE);
    a64_i(c, 0xB98011CAu); /* ldrsw x10, [x14, #16] */
    a64_i(c, 0xF100015Fu); size_t kps1 = a64_bcond_ph(c, 11u); /* b.lt skip */
    a64_adr_sym(c, fl, 11, A64S_UI_TEXTS);
    a64_i(c, 0xD377D94Au); /* lsl x10, x10, #9 (512B stride) */
    a64_add_reg(c, 11, 11, 10);
    a64_movz(c, 12, 0, 0); /* len */
    size_t kpll = c->len;
    a64_i(c, 0x386C696Du); /* ldrb w13, [x11, x12] */
    size_t kple = a64_cbz_ph(c, 13);
    a64_add_imm(c, 12, 12, 1);
    a64_i(c, 0xF107FD9Fu); /* cmp x12, #511 */
    size_t kplc = a64_bcond_ph(c, 2u);
    a64_b_to(c, kpll);
    a64_patch_cb(c, kple, c->len); a64_patch_cb(c, kplc, c->len);
    a64_i(c, 0x394007EDu); /* ldrb w13, [sp, #1] keycode */
    a64_i(c, 0x710059BFu); size_t knbs = a64_bcond_ph(c, 1u); /* Backspace (22) */
    size_t kbsz = a64_cbz_ph(c, 12);
    a64_sub_imm(c, 12, 12, 1);
    a64_i(c, 0x382C697Fu);
    size_t kpp = a64_b_ph(c);
    a64_patch_cb(c, knbs, c->len);
    a64_i(c, 0x710091BFu); size_t kncr = a64_bcond_ph(c, 1u); /* Enter (36) -> '\n' */
    a64_movz(c, 13, 10, 0);
    size_t khcr = a64_b_ph(c);
    a64_patch_cb(c, kncr, c->len);
    a64_i(c, 0x710105BFu); size_t knsp = a64_bcond_ph(c, 1u); /* Space (65) */
    a64_movz(c, 13, 32, 0);
    size_t khc = a64_b_ph(c);
    a64_patch_cb(c, knsp, c->len);
    a64_sub_imm(c, 13, 13, 8);
    a64_i(c, 0xF100D9BFu); size_t kps2 = a64_bcond_ph(c, 2u); /* b.hs skip */
    a64_adr_sym(c, fl, 14, A64S_LX_KEYMAP_N);
    a64_i(c, 0x394073EFu); /* ldrb w15, [sp, #28] */
    a64_i(c, 0x720001FFu); /* tst w15, #1 */
    size_t knsh = a64_bcond_ph(c, 0u);
    a64_adr_sym(c, fl, 14, A64S_LX_KEYMAP_S);
    a64_patch_cb(c, knsh, c->len);
    a64_i(c, 0x386D69CDu); /* ldrb w13, [x14, x13] */
    size_t kps3 = a64_cbz_ph(c, 13);
    a64_patch_b(c, khc, c->len); a64_patch_b(c, khcr, c->len);
    a64_i(c, 0xF107FD9Fu); size_t kps4 = a64_bcond_ph(c, 2u);
    a64_i(c, 0x382C696Du);
    a64_add_imm(c, 12, 12, 1);
    a64_i(c, 0x382C697Fu);
    a64_patch_b(c, kpp, c->len);
    a64_bl_to(c, *paint_off_out);
    a64_patch_cb(c, kps1, c->len); a64_patch_cb(c, kbsz, c->len);
    a64_patch_cb(c, kps2, c->len); a64_patch_cb(c, kps3, c->len);
    a64_patch_cb(c, kps4, c->len); a64_patch_cb(c, nkp, c->len);
    a64_b_to(c, evl);

    a64_patch_cb(c, shf1, c->len); a64_patch_cb(c, shf2, c->len);
    a64_movz(c, 0, 5, 0);
    size_t rcls2 = a64_b_ph(c);
    a64_patch_cb(c, eve, c->len); a64_patch_b(c, bye, c->len);
    a64_movz(c, 0, 0, 0);
    a64_patch_b(c, rcls, c->len); a64_patch_b(c, rcls2, c->len);
    a64_mov_reg(c, 20, 0);
    a64_adr_sym(c, fl, 0, A64S_LX_STATE); a64_i(c, 0xF9400000u);
    a64_movz(c, 8, 57, 0); a64_i(c, 0xD4000001u); /* close */
    a64_mov_reg(c, 0, 20);
    a64_patch_b(c, rret, c->len);
    a64_add_imm(c, 31, 31, 320);
    a64_i(c, 0xF94013F5u);
    a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C37BFDu);
    a64_i(c, 0xD65F03C0u);
}

static bool a64_emit_asm_block(DirectBin *c, StrView raw, DiagList *diags) {
    size_t pos = 0;
    while (pos < raw.len) {
        size_t nl = pos;
        while (nl < raw.len && raw.data[nl] != '\n' && raw.data[nl] != ';') nl++;
        size_t s = pos, e = nl;
        while (s < e && (raw.data[s] == ' ' || raw.data[s] == '\t' || raw.data[s] == '\r')) s++;
        while (e > s && (raw.data[e - 1] == ' ' || raw.data[e - 1] == '\t' || raw.data[e - 1] == '\r')) e--;
        pos = nl + 1;
        if (s == e) continue;
        StrView ln = str_view(raw.data + s, e - s);
        if (str_eq_cstr(ln, "nop"))         a64_i(c, 0xD503201Fu);
        else if (str_eq_cstr(ln, "ret"))    a64_i(c, 0xD65F03C0u);
        else if (str_eq_cstr(ln, "svc #0") || str_eq_cstr(ln, "svc 0")) a64_i(c, 0xD4000001u);
        else if (str_eq_cstr(ln, "brk #0") || str_eq_cstr(ln, "brk 0")) a64_i(c, 0xD4200000u);
        else if (str_eq_cstr(ln, "isb"))    a64_i(c, 0xD5033FDFu);
        else if (str_eq_cstr(ln, "dsb sy")) a64_i(c, 0xD5033F9Fu);
        else if (str_eq_cstr(ln, "dmb sy")) a64_i(c, 0xD5033FBFu);
        else if (str_eq_cstr(ln, "wfi"))    a64_i(c, 0xD503207Fu);
        else if (str_eq_cstr(ln, "wfe"))    a64_i(c, 0xD503205Fu);
        else if (str_eq_cstr(ln, "yield"))  a64_i(c, 0xD503203Fu);
        else if (ln.len > 3 && (memcmp(ln.data, "db ", 3) == 0 || (ln.len > 6 && memcmp(ln.data, ".byte ", 6) == 0))) {
            size_t p = (ln.data[0] == '.') ? 6u : 3u;
            while (p < ln.len) {
                while (p < ln.len && (ln.data[p] == ' ' || ln.data[p] == '\t' || ln.data[p] == ',')) p++;
                size_t ts = p;
                while (p < ln.len && ln.data[p] != ',' && ln.data[p] != ' ' && ln.data[p] != '\t') p++;
                if (p == ts) break;
                uint64_t bv = 0;
                if (!a64_parse_u64(ln.data + ts, p - ts, &bv) || bv > 255u) return false;
                db_u8(c, (uint8_t)bv);
            }
        } else if (ln.len > 6 && (memcmp(ln.data, ".inst ", 6) == 0 || memcmp(ln.data, ".word ", 6) == 0)) {
            uint64_t wv = 0;
            if (!a64_parse_u64(ln.data + 6u, ln.len - 6u, &wv) || wv > 0xFFFFFFFFULL) return false;
            a64_i(c, (uint32_t)wv);
        } else if ((ln.len > 4 && (memcmp(ln.data, "mov ", 4) == 0 || memcmp(ln.data, "add ", 4) == 0 || memcmp(ln.data, "sub ", 4) == 0))) {
            bool is_mov = (ln.data[0] == 'm'), is_add = (ln.data[0] == 'a');
            const char *p = ln.data + 4, *end = ln.data + ln.len;
            const char *t[3]; size_t tl[3]; int nt = 0;
            while (p < end && nt < 3) {
                while (p < end && (*p == ' ' || *p == '\t' || *p == ',')) p++;
                t[nt] = p;
                while (p < end && *p != ',' && *p != ' ' && *p != '\t') p++;
                tl[nt] = (size_t)(p - t[nt]);
                if (tl[nt] > 0) nt++;
            }
            uint32_t rd = 0, rn = 0, rm = 0; uint64_t imm = 0;
            if (is_mov && nt == 2 && a64_parse_reg(t[0], tl[0], &rd)) {
                if (a64_parse_reg(t[1], tl[1], &rn)) a64_mov_reg(c, rd, rn);
                else if (a64_parse_u64(t[1], tl[1], &imm) && imm <= 0xFFFFu) a64_movz(c, rd, (uint16_t)imm, 0);
                else return false;
            } else if (!is_mov && nt == 3 && a64_parse_reg(t[0], tl[0], &rd) && a64_parse_reg(t[1], tl[1], &rn)) {
                if (a64_parse_reg(t[2], tl[2], &rm)) { if (is_add) a64_add_reg(c, rd, rn, rm); else a64_sub_reg(c, rd, rn, rm); }
                else if (a64_parse_u64(t[2], tl[2], &imm) && imm <= 4095u) { if (is_add) a64_add_imm(c, rd, rn, (uint32_t)imm); else a64_sub_imm(c, rd, rn, (uint32_t)imm); }
                else return false;
            } else {
                SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                      "--direct linux-arm64 belum mengenal instruksi asm '%.*s'", (int)ln.len, ln.data);
                return false;
            }
        } else {
            SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
            if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                  "--direct linux-arm64 belum mengenal instruksi asm '%.*s'", (int)ln.len, ln.data);
            return false;
        }
    }
    return true;
}

static bool a64_elf64_emit_finish(
    const IrModule *mod, DirectBin *out, DiagList *diags,
    DirectBin code, A64FixList fl, size_t *fn_offs, size_t **lbl_offs,
    DirectUiLayout ui_layout, bool has_ui, bool use_cairo, DirectBin ca_ro,
    UiStubOffs ui_offs, size_t dlopen_stub_off, size_t dlsym_stub_off,
    ElfDynTable dt, bool *reach, LineList lines,
    size_t s_read, size_t s_write, size_t s_open, size_t s_close, size_t s_mmap, size_t s_munm,
    size_t s_sock, size_t s_bind, size_t s_lstn, size_t s_acpt, size_t s_conn,
    size_t s_ssopt, size_t s_snto, size_t s_rcvf, size_t s_clk, size_t s_slp,
    size_t s_poll, size_t s_unlink, size_t s_mkdir, size_t s_lseek, size_t s_ioctl, size_t s_exit
);

bool direct_emit_elf64_arm64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags) {
    return direct_emit_elf64_arm64_ui(mod, opt_level, 0u, out, diags);
}

bool direct_emit_elf64_arm64_ui(const IrModule *mod, uint32_t opt_level, uint32_t ui_mode, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    bool is_so = (mod && mod->is_shared_lib);
    if (!mod || (!is_so && mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    A64FixList fl; memset(&fl, 0, sizeof(fl));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ui_layout;
    memset(&ui_layout, 0, sizeof(ui_layout));
    bool has_ui = !is_so && build_direct_ui_layout(mod, &ui_layout);
    bool use_cairo = has_ui && (ui_mode == 1u || ui_mode == 2u);
    A64FmtOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));
    size_t lx_paint_off = 0, dlopen_stub_off = 0, dlsym_stub_off = 0;
    DirectBin ca_ro; memset(&ca_ro, 0, sizeof(ca_ro));
    CairoRoLayout ca_lay; memset(&ca_lay, 0, sizeof(ca_lay));

    if (!is_so) {
        /* _start at VA 0x401000 */
        a64_i(&code, 0xD28003BDu); /* mov x29, #0 */
        a64_i(&code, 0xD28003BEu); /* mov x30, #0 */
        if (mod->main_func_index >= 0) a64_fix(&fl, A64F_BL_FN, code.len, 0, (uint32_t)mod->main_func_index, 0);
        else a64_fix(&fl, A64F_BL_OFF, code.len, 0, 0, 0);
        a64_i(&code, 0x94000000u);
        a64_movz(&code, 8, 93, 0); /* exit */
        a64_i(&code, 0xD4000001u);
        a64_i(&code, 0xD4200000u); /* brk #0 */
    }

    /* Linux AArch64 raw syscall stubs */
    size_t s_read = code.len;  a64_movz(&code, 8, 63, 0);  a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_write = code.len; a64_movz(&code, 8, 64, 0);  a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_open = code.len;
    a64_mov_reg(&code, 3, 2); a64_mov_reg(&code, 2, 1); a64_mov_reg(&code, 1, 0);
    a64_mov_imm64(&code, 0, 0xFFFFFFFFFFFFFF9CULL);
    a64_movz(&code, 8, 56, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_close = code.len; a64_movz(&code, 8, 57, 0);  a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_mmap = code.len;  a64_movz(&code, 8, 222, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_munm = code.len;  a64_movz(&code, 8, 215, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_sock = code.len;  a64_movz(&code, 8, 198, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_bind = code.len;  a64_movz(&code, 8, 200, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_lstn = code.len;  a64_movz(&code, 8, 201, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_acpt = code.len;  a64_movz(&code, 8, 202, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_conn = code.len;  a64_movz(&code, 8, 203, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_ssopt = code.len; a64_movz(&code, 8, 208, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_snto  = code.len; a64_movz(&code, 8, 206, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_rcvf  = code.len; a64_movz(&code, 8, 207, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_clk  = code.len;  a64_movz(&code, 8, 113, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_slp  = code.len;  a64_movz(&code, 8, 101, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_poll = code.len;
    a64_sub_imm(&code, 31, 31, 16);
    a64_i(&code, 0x93407C49u); /* sxtw x9, w2 */
    a64_movz(&code, 10, 1000, 0);
    a64_i(&code, 0x9ACA0D2Bu); /* sdiv x11, x9, x10 */
    a64_i(&code, 0x9B0AA56Cu); /* msub x12, x11, x10, x9 */
    a64_mov_imm64(&code, 13, 1000000ULL);
    a64_i(&code, 0x9B0D7D8Cu); /* mul x12, x12, x13 */
    a64_i(&code, 0xA90033EBu); /* stp x11, x12, [sp] */
    a64_add_imm(&code, 2, 31, 0);
    a64_movz(&code, 3, 0, 0); a64_movz(&code, 4, 8, 0);
    a64_movz(&code, 8, 73, 0); a64_i(&code, 0xD4000001u);
    a64_add_imm(&code, 31, 31, 16);
    a64_i(&code, 0xD65F03C0u);
    /* unlinkat(AT_FDCWD, path, 0) */
    size_t s_unlink = code.len;
    a64_mov_reg(&code, 1, 0); a64_movz(&code, 2, 0, 0); a64_i(&code, 0x92800C60u);
    a64_movz(&code, 8, 35, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    /* mkdirat(AT_FDCWD, path, mode) */
    size_t s_mkdir = code.len;
    a64_mov_reg(&code, 2, 1); a64_mov_reg(&code, 1, 0); a64_i(&code, 0x92800C60u);
    a64_movz(&code, 8, 34, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    /* lseek(fd, off, whence) */
    size_t s_lseek = code.len;
    a64_movz(&code, 8, 62, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    /* ioctl(fd, req, arg) */
    size_t s_ioctl = code.len;
    a64_movz(&code, 8, 29, 0); a64_i(&code, 0xD4000001u); a64_i(&code, 0xD65F03C0u);
    size_t s_exit = code.len;  a64_movz(&code, 8, 93, 0);  a64_i(&code, 0xD4000001u); a64_i(&code, 0xD4200000u);

    if (mod->needs_fmt_rt) a64_emit_fmt_stubs(&code, &fl, &fmt_offs);
    if (has_ui) {
        a64_emit_lx_ui_stubs(&code, &fl, &ui_layout, &ui_offs, &lx_paint_off);
        if (use_cairo) {
            size_t ca_run_off = 0, ca_mark_off = 0;
            build_cairo_rodata(&ui_layout, &ca_ro, &ca_lay);
            a64_emit_lx_cairo_ui_stubs(
                &code, &fl, &ui_layout, &ca_lay, ui_mode,
                ui_offs.run_off, ui_offs.mark_dirty_off,
                &ca_run_off, &ca_mark_off
            );
            ui_offs.run_off = ca_run_off;
            ui_offs.mark_dirty_off = ca_mark_off;
        }
    }

    LineList lines; memset(&lines, 0, sizeof(lines));
    bool ok = a64_emit_ir_funcs(mod, opt_level, &code, &fl, fn_offs, lbl_offs, &fmt_offs, &ui_offs, &lines, diags);
    if (!ok) {
        free(lines.items); free(ui_layout.leaves);
        for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
        free(lbl_offs); free(fn_offs); free(fl.items);
        direct_bin_destroy(&code);
        return false;
    }
    ElfDynTable dt;
    memset(&dt, 0, sizeof(dt));
    bool *reach = elf_compute_reachable(mod);
    bool *ext_used = (bool *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(bool));
    if (!reach || !ext_used || !elf_dyn_init(&dt, mod->extern_count)) {
        free(reach); free(ext_used); elf_dyn_destroy(&dt);
        free(lines.items); free(ui_layout.leaves);
        for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
        free(lbl_offs); free(fn_offs); free(fl.items);
        direct_bin_destroy(&code);
        return false;
    }
    for (size_t i = 0; i < fl.count; i++) {
        if (fl.items[i].kind == A64F_BL_SYS && fl.items[i].target < mod->extern_count &&
            fl.items[i].fn_idx < mod->func_count && reach[fl.items[i].fn_idx]) {
            ext_used[fl.items[i].target] = true;
        }
    }
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        if (!ext_used[i]) continue;
        StrView sn = mod->externs[i].sym_name;
        if (is_cz_linux_syscall(sn)) continue;
        size_t stub_off = code.len;
        a64_i(&code, 0x90000010u); a64_i(&code, 0xF9400210u); a64_i(&code, 0xD61F0200u);
        if (!elf_dyn_push(&dt, i, mod->externs[i].lib_name, stub_off, 0u)) {
            free(reach); free(ext_used); elf_dyn_destroy(&dt);
            direct_bin_destroy(&ca_ro);
            free(lines.items); free(ui_layout.leaves);
            for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
            free(lbl_offs); free(fn_offs); free(fl.items);
            direct_bin_destroy(&code);
            return false;
        }
    }
    if (use_cairo) {
        dlopen_stub_off = code.len;
        a64_i(&code, 0x90000010u); a64_i(&code, 0xF9400210u); a64_i(&code, 0xD61F0200u);
        dlsym_stub_off = code.len;
        a64_i(&code, 0x90000010u); a64_i(&code, 0xF9400210u); a64_i(&code, 0xD61F0200u);
        if (!elf_dyn_push_raw(&dt, "dlopen", "libc.so.6", dlopen_stub_off, 0u) ||
            !elf_dyn_push_raw(&dt, "dlsym", "libc.so.6", dlsym_stub_off, 0u)) {
            free(reach); free(ext_used); elf_dyn_destroy(&dt);
            direct_bin_destroy(&ca_ro);
            free(lines.items); free(ui_layout.leaves);
            for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
            free(lbl_offs); free(fn_offs); free(fl.items);
            direct_bin_destroy(&code);
            return false;
        }
    }
    free(ext_used);
    return a64_elf64_emit_finish(
        mod, out, diags, code, fl, fn_offs, lbl_offs, ui_layout, has_ui, use_cairo, ca_ro,
        ui_offs, dlopen_stub_off, dlsym_stub_off,
        dt, reach, lines,
        s_read, s_write, s_open, s_close, s_mmap, s_munm, s_sock, s_bind, s_lstn,
        s_acpt, s_conn, s_ssopt, s_snto, s_rcvf, s_clk, s_slp, s_poll, s_unlink,
        s_mkdir, s_lseek, s_ioctl, s_exit
    );
}

bool a64_emit_ir_funcs(
    const IrModule *mod, uint32_t opt_level,
    DirectBin *code_p, A64FixList *fl_p,
    size_t *fn_offs, size_t **lbl_offs,
    const A64FmtOffs *fmt_offs_p, const UiStubOffs *ui_offs_p,
    LineList *lines_p, DiagList *diags
) {
    DirectBin code = *code_p;
    A64FixList fl = *fl_p;
    A64FmtOffs fmt_offs = *fmt_offs_p;
    UiStubOffs ui_offs = *ui_offs_p;
    LineList lines = *lines_p;
    bool ok = true;
    for (uint32_t fi = 0; fi < mod->func_count && ok; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        lbl_offs[fi] = (size_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(size_t));
        size_t *offs = (size_t *)calloc(fn->slot_count ? fn->slot_count : 1u, sizeof(size_t));
        bool has_asm = false;
        for (uint32_t i = 0; i < fn->instr_count; i++) if (fn->instrs[i].op == IR_ASM) { has_asm = true; break; }
        RegAllocResult ra; memset(&ra, 0, sizeof(ra));
        if (opt_level >= 1u && !has_asm) regalloc_linear_scan_n(fn, CZ_REGALLOC_ARM64_REGS, &ra);
        bool has_sret = type_needs_indirect_abi(fn->ret_type);
        size_t local_b = has_sret ? 8u : 0u, sret_off = has_sret ? 8u : 0u;
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            uint32_t sz = (fn->slots[s].type && fn->slots[s].type->size > 0) ? fn->slots[s].type->size : 8u;
            uint32_t al = (fn->slots[s].type && fn->slots[s].type->align > 0) ? (fn->slots[s].type->align > 8u ? 8u : fn->slots[s].type->align) : 8u;
            local_b = align_up(local_b, al) + sz;
            offs[s] = local_b;
        }
        size_t ra_save_off[10]; memset(ra_save_off, 0, sizeof(ra_save_off));
        for (uint32_t r = 0; r < CZ_REGALLOC_ARM64_REGS; r++) {
            if (ra.used_reg[r]) { local_b = align_up(local_b, 8u) + 8u; ra_save_off[r] = local_b; }
        }
        dra_bind(fn, &ra, offs);
        uint32_t max_args = 0;
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            if ((fn->instrs[i].op == IR_CALL || fn->instrs[i].op == IR_EXTERN_CALL) && fn->instrs[i].arg_count > max_args) {
                max_args = fn->instrs[i].arg_count;
            }
        }
        size_t out_b = align_up((size_t)(max_args > 8u ? (max_args - 8u) : 0u) * 8u, 16u);
        size_t frame_sz = align_up(local_b + out_b, 16u);

        fn_offs[fi] = code.len;
        a64_i(&code, 0xA9BF7BFDu); /* stp x29, x30, [sp, #-16]! */
        a64_add_imm(&code, 29, 31, 0);
        if (frame_sz > 0) {
            if (frame_sz <= 4095u) a64_sub_imm(&code, 31, 31, (uint32_t)frame_sz);
            else { a64_mov_imm64(&code, 17, (uint64_t)frame_sz); a64_sub_reg(&code, 16, 29, 17); a64_add_imm(&code, 31, 16, 0); }
        }
        for (uint32_t r = 0; r < CZ_REGALLOC_ARM64_REGS; r++) {
            if (!ra.used_reg[r]) continue;
            a64_sub_fp(&code, 16, ra_save_off[r]);
            a64_i(&code, 0xF9000200u | (19u + r));
        }
        if (has_sret) a64_st_slot(&code, 8, NULL, sret_off);

        uint32_t pg = 0, pf = 0, ps = 0;
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (!fn->slots[s].is_param) continue;
            bool ind = type_needs_indirect_abi(fn->slots[s].type);
            bool fp = !ind && type_is_float(fn->slots[s].type);
            if (fp) {
                uint32_t fi_p = pf++;
                if (fi_p < 8u) a64_st_fp(&code, fi_p, fn->slots[s].type, offs[s]);
                else {
                    a64_add_fp(&code, 16, 16u + (ps++) * 8u);
                    a64_i(&code, 0xF9400209u);
                    a64_st_slot(&code, 9, fn->slots[s].type, offs[s]);
                }
                continue;
            }
            uint32_t gi = pg++;
            if (gi < 8u) a64_mov_reg(&code, 9, gi);
            else { a64_add_fp(&code, 16, 16u + (ps++) * 8u); a64_i(&code, 0xF9400209u); }
            if (ind) { a64_sub_fp(&code, 10, offs[s]); a64_copy_mem(&code, 10, 9, fn->slots[s].type->size); }
            else     a64_st_slot(&code, 9, fn->slots[s].type, offs[s]);
        }

        size_t *ret_jmps = NULL; size_t rj_cnt = 0, rj_cap = 0;
        if (fn->instr_count > 0 && fn->instrs[0].line > 0) {
            line_push(&lines, fn_offs[fi], fn->instrs[0].line);
        }
        for (uint32_t i = 0; i < fn->instr_count && ok; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if (ins->op != IR_NOP && ins->op != IR_LABEL && ins->line > 0) line_push(&lines, code.len, ins->line);
            switch (ins->op) {
                case IR_NOP: break;
                case IR_LABEL: if (ins->label_id < fn->label_count) lbl_offs[fi][ins->label_id] = code.len; break;
                case IR_JMP: a64_fix(&fl, A64F_B, code.len, fi, ins->label_id, 0); a64_i(&code, 0x14000000u); break;
                case IR_JMP_IF:
                    a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                    a64_fix(&fl, A64F_CBNZ, code.len, fi, ins->label_id, 9); a64_i(&code, 0xB5000009u); break;
                case IR_JMP_UNLESS:
                    a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                    a64_fix(&fl, A64F_CBZ, code.len, fi, ins->label_id, 9); a64_i(&code, 0xB4000009u); break;
                case IR_CONST_INT: case IR_CONST_BOOL: case IR_CONST_FLOAT:
                    a64_mov_imm64(&code, 9, ins->imm_u64); a64_st_slot(&code, 9, ins->type, offs[ins->dst]); break;
                case IR_CONST_NULL:
                    a64_movz(&code, 9, 0, 0); a64_st_slot(&code, 9, ins->type, offs[ins->dst]); break;
                case IR_CONST_STR: {
                    const IrString *st = &mod->strings[ins->str_id];
                    a64_fix(&fl, A64F_ADR_STR, code.len, fi, st->id, 9);
                    a64_i(&code, 0x90000009u); a64_i(&code, 0x91000129u);
                    a64_st_slot(&code, 9, NULL, offs[ins->dst]);
                    a64_mov_imm64(&code, 9, (uint64_t)st->data.len);
                    a64_st_slot(&code, 9, NULL, offs[ins->dst] - 8u);
                    break;
                }
                case IR_ZERO_MEM: {
                    uint32_t sz = (uint32_t)ins->imm_u64;
                    a64_sub_fp(&code, 10, offs[ins->dst]);
                    if (sz > 64u) {
                        uint32_t qw = sz / 8u;
                        uint32_t rem = sz & 7u;
                        if (qw > 0u) {
                            a64_mov_imm64(&code, 11, (uint64_t)qw);
                            size_t lp = code.len;
                            a64_i(&code, 0xF800855Fu); /* str xzr, [x10], #8 */
                            a64_i(&code, 0xF100056Bu); /* subs x11, x11, #1 */
                            size_t br = a64_bcond_ph(&code, 1u); /* b.ne lp */
                            a64_patch_cb(&code, br, lp);
                        }
                        for (uint32_t r = 0; r < rem; r++) {
                            a64_i(&code, 0x39000000u | (r << 10) | (10u << 5) | 31u);
                        }
                        break;
                    }
                    uint32_t o = 0;
                    while (o + 8u <= sz) { a64_i(&code, 0xF9000000u | ((o / 8u) << 10) | (10u << 5) | 31u); o += 8u; }
                    while (o < sz)       { a64_i(&code, 0x39000000u | (o << 10) | (10u << 5) | 31u); o++; }
                    break;
                }
                case IR_COPY:
                    if (type_is_aggregate(ins->type)) {
                        a64_sub_fp(&code, 10, offs[ins->dst]);
                        a64_sub_fp(&code, 11, offs[ins->a]);
                        a64_copy_mem(&code, 10, 11, ins->type->size);
                    } else {
                        a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                        a64_st_slot(&code, 9, ins->type, offs[ins->dst]);
                    }
                    break;
                case IR_ADDR_OF: a64_sub_fp(&code, 9, offs[ins->a]); a64_st_slot(&code, 9, NULL, offs[ins->dst]); break;
                case IR_FIELD_PTR:
                    a64_ld_slot(&code, 9, NULL, offs[ins->a]);
                    if (ins->imm_u64 > 0) { a64_mov_imm64(&code, 10, ins->imm_u64); a64_add_reg(&code, 9, 9, 10); }
                    a64_st_slot(&code, 9, NULL, offs[ins->dst]);
                    break;
                case IR_INDEX_PTR:
                    a64_ld_slot(&code, 9, fn->slots[ins->b].type, offs[ins->b]);
                    a64_mov_imm64(&code, 10, ins->imm_u64);
                    a64_i(&code, 0x9B0A7D29u); /* mul x9, x9, x10 */
                    a64_ld_slot(&code, 10, NULL, offs[ins->a]);
                    a64_add_reg(&code, 9, 10, 9);
                    a64_st_slot(&code, 9, NULL, offs[ins->dst]);
                    break;
                case IR_FENCE:
                    a64_i(&code, 0xD5033BBFu); /* dmb ish */
                    break;
                case IR_TRAP:
                    a64_i(&code, 0xD4200020u); /* brk #1 */
                    break;
                case IR_ATOMIC_LOAD: {
                    bool is64 = (ins->type && ins->type->size == 8u);
                    a64_ld_slot(&code, 10, NULL, offs[ins->a]);
                    a64_i(&code, is64 ? 0xC8DFFD49u : 0x88DFFD49u); /* ldar x9/w9, [x10] */
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_ATOMIC_STORE: {
                    bool is64 = (ins->src_type && ins->src_type->size == 8u);
                    a64_ld_slot(&code, 10, NULL, offs[ins->a]);
                    a64_ld_slot(&code, 9, ins->src_type, offs[ins->b]);
                    a64_i(&code, is64 ? 0xC89FFD49u : 0x889FFD49u); /* stlr x9/w9, [x10] */
                    break;
                }
                case IR_ATOMIC_FAA: {
                    bool is64 = (ins->type && ins->type->size == 8u);
                    a64_ld_slot(&code, 10, NULL, offs[ins->a]);
                    a64_ld_slot(&code, 11, ins->type, offs[ins->b]);
                    a64_i(&code, is64 ? 0xC85FFD49u : 0x885FFD49u); /* ldaxr x9/w9, [x10] */
                    a64_i(&code, 0x8B0B012Cu); /* add x12, x9, x11 */
                    a64_i(&code, is64 ? 0xC80DFD4Cu : 0x880DFD4Cu); /* stlxr w13, x12/w12, [x10] */
                    a64_i(&code, 0x35FFFFADu); /* cbnz w13, -12 */
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_ATOMIC_CAS: {
                    bool is64 = (ins->type && ins->type->size == 8u);
                    a64_ld_slot(&code, 10, NULL, offs[ins->a]);
                    a64_ld_slot(&code, 11, ins->type, offs[ins->b]); /* expected */
                    a64_ld_slot(&code, 12, ins->type, offs[ins->args[0]]); /* desired */
                    a64_i(&code, is64 ? 0xC85FFD49u : 0x885FFD49u); /* ldaxr x9/w9, [x10] */
                    a64_i(&code, is64 ? 0xEB0B013Fu : 0x6B0B013Fu); /* cmp x9/w9, x11/w11 */
                    a64_i(&code, 0x54000061u); /* b.ne +12 */
                    a64_i(&code, is64 ? 0xC80DFD4Cu : 0x880DFD4Cu); /* stlxr w13, x12/w12, [x10] */
                    a64_i(&code, 0x35FFFF8Du); /* cbnz w13, -16 */
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_LOAD:
                    a64_ld_slot(&code, 11, NULL, offs[ins->a]);
                    if (type_is_aggregate(ins->type)) { a64_sub_fp(&code, 10, offs[ins->dst]); a64_copy_mem(&code, 10, 11, ins->type->size); }
                    else { a64_ldr_from(&code, 9, 11, ins->type); a64_st_slot(&code, 9, ins->type, offs[ins->dst]); }
                    break;
                case IR_STORE:
                    a64_ld_slot(&code, 10, NULL, offs[ins->a]);
                    if (type_is_aggregate(ins->src_type)) { a64_sub_fp(&code, 11, offs[ins->b]); a64_copy_mem(&code, 10, 11, ins->src_type->size); }
                    else { a64_ld_slot(&code, 9, fn->slots[ins->b].type, offs[ins->b]); a64_str_to(&code, 9, 10, ins->src_type); }
                    break;
                case IR_STR_PTR: a64_ld_slot(&code, 9, NULL, offs[ins->a]); a64_st_slot(&code, 9, NULL, offs[ins->dst]); break;
                case IR_STR_LEN: a64_ld_slot(&code, 9, NULL, offs[ins->a] - 8u); a64_st_slot(&code, 9, NULL, offs[ins->dst]); break;
                case IR_CAST:
                    a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                    a64_narrow_x9(&code, ins->type);
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]);
                    break;
                case IR_NEG:
                    a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                    a64_i(&code, 0xCB0903E9u); a64_narrow_x9(&code, ins->type);
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]); break;
                case IR_NOT:
                    a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                    if (ins->type && ins->type->kind == TY_BOOL) a64_i(&code, 0xD2400129u); /* eor x9,x9,#1 */
                    else { a64_i(&code, 0xAA2903E9u); a64_narrow_x9(&code, ins->type); }
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]); break;
                case IR_ADD: case IR_SUB: case IR_MUL: case IR_AND: case IR_OR: case IR_XOR:
                case IR_DIV: case IR_MOD: case IR_SHL: case IR_SHR: {
                    a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                    a64_ld_slot(&code, 10, fn->slots[ins->b].type, offs[ins->b]);
                    bool sg = ins->type && ins->type->is_signed;
                    if (ins->op == IR_ADD)      a64_i(&code, 0x8B0A0129u);
                    else if (ins->op == IR_SUB) a64_i(&code, 0xCB0A0129u);
                    else if (ins->op == IR_MUL) a64_i(&code, 0x9B0A7D29u);
                    else if (ins->op == IR_AND) a64_i(&code, 0x8A0A0129u);
                    else if (ins->op == IR_OR)  a64_i(&code, 0xAA0A0129u);
                    else if (ins->op == IR_XOR) a64_i(&code, 0xCA0A0129u);
                    else if (ins->op == IR_SHL) a64_i(&code, 0x9ACA2129u);
                    else if (ins->op == IR_SHR) a64_i(&code, sg ? 0x9ACA2929u : 0x9ACA2529u);
                    else if (ins->op == IR_DIV) a64_i(&code, sg ? 0x9ACA0D29u : 0x9ACA0929u);
                    else { a64_i(&code, sg ? 0x9ACA0D2Bu : 0x9ACA092Bu); a64_i(&code, 0x9B0AA569u); }
                    a64_narrow_x9(&code, ins->type);
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
                case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE: {
                    a64_ld_slot(&code, 9, ins->src_type, offs[ins->a]);
                    a64_ld_slot(&code, 10, ins->src_type, offs[ins->b]);
                    a64_i(&code, 0xEB0A013Fu);
                    bool sg = ins->src_type && ins->src_type->is_signed;
                    uint32_t cc = (ins->op == IR_CMP_EQ) ? 0u : (ins->op == IR_CMP_NE) ? 1u :
                                  (ins->op == IR_CMP_LT) ? (sg ? 11u : 3u) :
                                  (ins->op == IR_CMP_LE) ? (sg ? 13u : 9u) :
                                  (ins->op == IR_CMP_GT) ? (sg ? 12u : 8u) : (sg ? 10u : 2u);
                    a64_i(&code, 0x9A9F07E9u | ((cc ^ 1u) << 12));
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]);
                    break;
                }
                case IR_ITOF:
                    a64_ld_slot(&code, 9, ins->src_type, offs[ins->a]);
                    a64_i(&code, (ins->type && ins->type->kind == TY_F32)
                        ? (ins->src_type && ins->src_type->is_signed ? 0x9E220120u : 0x9E230120u)
                        : (ins->src_type && ins->src_type->is_signed ? 0x9E620120u : 0x9E630120u));
                    a64_st_fp(&code, 0, ins->type, offs[ins->dst]); break;
                case IR_FTOI:
                    a64_ld_fp(&code, 0, ins->src_type, offs[ins->a]);
                    a64_i(&code, (ins->src_type && ins->src_type->kind == TY_F32) ? 0x9E380009u : 0x9E780009u);
                    a64_narrow_x9(&code, ins->type);
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]); break;
                case IR_FCAST:
                    a64_ld_fp(&code, 0, ins->src_type, offs[ins->a]);
                    if (ins->src_type->kind == TY_F32 && ins->type->kind == TY_F64) a64_i(&code, 0x1E22C000u);
                    else if (ins->src_type->kind == TY_F64 && ins->type->kind == TY_F32) a64_i(&code, 0x1E624000u);
                    a64_st_fp(&code, 0, ins->type, offs[ins->dst]); break;
                case IR_FNEG:
                    a64_ld_fp(&code, 0, ins->type, offs[ins->a]);
                    a64_i(&code, (ins->type && ins->type->kind == TY_F32) ? 0x1E214000u : 0x1E614000u);
                    a64_st_fp(&code, 0, ins->type, offs[ins->dst]); break;
                case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: {
                    bool f32 = (ins->type && ins->type->kind == TY_F32);
                    a64_ld_fp(&code, 0, ins->type, offs[ins->a]);
                    a64_ld_fp(&code, 1, ins->type, offs[ins->b]);
                    uint32_t op = (ins->op == IR_FADD) ? 0x1E612800u : (ins->op == IR_FSUB) ? 0x1E613800u :
                                  (ins->op == IR_FMUL) ? 0x1E610800u : 0x1E611800u;
                    if (f32) op &= ~0x00400000u;
                    a64_i(&code, op);
                    a64_st_fp(&code, 0, ins->type, offs[ins->dst]); break;
                }
                case IR_FCMP_EQ: case IR_FCMP_NE: case IR_FCMP_LT:
                case IR_FCMP_LE: case IR_FCMP_GT: case IR_FCMP_GE: {
                    bool f32 = (ins->src_type && ins->src_type->kind == TY_F32);
                    a64_ld_fp(&code, 0, ins->src_type, offs[ins->a]);
                    a64_ld_fp(&code, 1, ins->src_type, offs[ins->b]);
                    a64_i(&code, f32 ? 0x1E212000u : 0x1E612000u);
                    uint32_t cc = (ins->op == IR_FCMP_EQ) ? 0u : (ins->op == IR_FCMP_NE) ? 1u :
                                  (ins->op == IR_FCMP_LT) ? 4u : (ins->op == IR_FCMP_LE) ? 9u :
                                  (ins->op == IR_FCMP_GT) ? 12u : 10u;
                    a64_i(&code, 0x9A9F07E9u | ((cc ^ 1u) << 12));
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]); break;
                }
                case IR_LOAD_GLOBAL:
                    a64_fix(&fl, A64F_ADR_GLOB, code.len, fi, ins->sym_index, 10);
                    a64_i(&code, 0x9000000Au); a64_i(&code, 0x9100014Au);
                    a64_ldr_from(&code, 9, 10, ins->type);
                    a64_st_slot(&code, 9, ins->type, offs[ins->dst]); break;
                case IR_STORE_GLOBAL:
                    a64_fix(&fl, A64F_ADR_GLOB, code.len, fi, ins->sym_index, 10);
                    a64_i(&code, 0x9000000Au); a64_i(&code, 0x9100014Au);
                    a64_ld_slot(&code, 9, fn->slots[ins->a].type, offs[ins->a]);
                    a64_str_to(&code, 9, 10, ins->src_type); break;
                case IR_ADDR_GLOBAL:
                    a64_fix(&fl, A64F_ADR_GLOB, code.len, fi, ins->sym_index, 9);
                    a64_i(&code, 0x90000009u); a64_i(&code, 0x91000129u);
                    a64_st_slot(&code, 9, NULL, offs[ins->dst]); break;
                case IR_ADDR_FN:
                    a64_fix(&fl, A64F_ADR_FN, code.len, fi, ins->sym_index, 9);
                    a64_i(&code, 0x90000009u); a64_i(&code, 0x91000129u);
                    a64_st_slot(&code, 9, NULL, offs[ins->dst]); break;
                case IR_FMT_BEGIN:
                    a64_bl_to(&code, fmt_offs.begin_off);
                    a64_st_slot(&code, 0, NULL, offs[ins->dst]);
                    a64_movz(&code, 9, 0, 0); a64_st_slot(&code, 9, NULL, offs[ins->dst] - 8u); break;
                case IR_FMT_APPEND_STR:
                    a64_ld_slot(&code, 0, NULL, offs[ins->a]);
                    a64_ld_slot(&code, 1, NULL, offs[ins->a] - 8u);
                    a64_bl_to(&code, fmt_offs.str_off);
                    a64_ld_slot(&code, 9, NULL, offs[ins->dst] - 8u);
                    a64_add_reg(&code, 9, 9, 0);
                    a64_st_slot(&code, 9, NULL, offs[ins->dst] - 8u); break;
                case IR_FMT_APPEND_INT: {
                    a64_ld_slot(&code, 0, fn->slots[ins->a].type, offs[ins->a]);
                    uint32_t md = (ins->src_type && ins->src_type->kind == TY_BOOL) ? 2u :
                                  (ins->src_type && ins->src_type->is_signed) ? 1u : 0u;
                    a64_movz(&code, 1, (uint16_t)md, 0);
                    a64_bl_to(&code, fmt_offs.int_off);
                    a64_ld_slot(&code, 9, NULL, offs[ins->dst] - 8u);
                    a64_add_reg(&code, 9, 9, 0);
                    a64_st_slot(&code, 9, NULL, offs[ins->dst] - 8u); break;
                }
                case IR_FMT_FINISH: a64_bl_to(&code, fmt_offs.fin_off); break;
                case IR_UI_SET_TEXT:
                    a64_mov_imm64(&code, 0, ins->imm_u64);
                    a64_ld_slot(&code, 1, NULL, offs[ins->a]);
                    a64_ld_slot(&code, 2, NULL, offs[ins->a] - 8u);
                    a64_bl_to(&code, ui_offs.set_text_off); break;
                case IR_UI_GET_TEXT:
                    a64_mov_imm64(&code, 0, ins->imm_u64);
                    a64_bl_to(&code, ui_offs.get_text_off);
                    a64_st_slot(&code, 0, NULL, offs[ins->dst]);
                    a64_st_slot(&code, 1, NULL, offs[ins->dst] - 8u); break;
                case IR_UI_SET_VALUE:
                    a64_mov_imm64(&code, 0, ins->imm_u64);
                    a64_ld_slot(&code, 1, NULL, offs[ins->a]);
                    a64_bl_to(&code, ui_offs.set_value_off); break;
                case IR_UI_GET_VALUE:
                    a64_mov_imm64(&code, 0, ins->imm_u64);
                    a64_bl_to(&code, ui_offs.get_value_off);
                    a64_st_slot(&code, 0, NULL, offs[ins->dst]); break;
                case IR_UI_MARK_DIRTY:
                    a64_mov_imm64(&code, 0, ins->imm_u64);
                    a64_bl_to(&code, ui_offs.mark_dirty_off); break;
                case IR_CALL: case IR_EXTERN_CALL: {
                    bool call_sret = type_needs_indirect_abi(ins->type);
                    uint32_t pg_c = 0, pf_c = 0, ps_c = 0;
                    for (uint32_t a = 0; a < ins->arg_count; a++) {
                        const IrSlot *arg = &fn->slots[ins->args[a]];
                        bool ind = type_needs_indirect_abi(arg->type);
                        bool fp = !ind && type_is_float(arg->type);
                        if (fp) {
                            if (pf_c < 8u) { a64_ld_fp(&code, pf_c++, arg->type, offs[arg->id]); }
                            else {
                                a64_ld_slot(&code, 9, arg->type, offs[arg->id]);
                                a64_i(&code, 0xF9000000u | (((ps_c++) & 0xFFFu) << 10) | (31u << 5) | 9u);
                            }
                        } else {
                            if (ind) a64_sub_fp(&code, 9, offs[arg->id]);
                            else a64_ld_slot(&code, 9, arg->type, offs[arg->id]);
                            if (pg_c < 8u) a64_mov_reg(&code, pg_c++, 9);
                            else a64_i(&code, 0xF9000000u | (((ps_c++) & 0xFFFu) << 10) | (31u << 5) | 9u);
                        }
                    }
                    if (call_sret && ins->dst >= 0) a64_sub_fp(&code, 8, offs[ins->dst]);
                    if (ins->op == IR_CALL) a64_fix(&fl, A64F_BL_FN, code.len, fi, ins->sym_index, 0);
                    else                    a64_fix(&fl, A64F_BL_SYS, code.len, fi, ins->sym_index, 0);
                    a64_i(&code, 0x94000000u);
                    if (ins->dst >= 0 && !call_sret) {
                        if (type_is_float(ins->type)) a64_st_fp(&code, 0, ins->type, offs[ins->dst]);
                        else { a64_mov_reg(&code, 9, 0); a64_narrow_x9(&code, ins->type); a64_st_slot(&code, 9, ins->type, offs[ins->dst]); }
                    }
                    break;
                }
                case IR_RET:
                    if (ins->a >= 0) {
                        if (has_sret) {
                            a64_ld_slot(&code, 10, NULL, sret_off);
                            a64_sub_fp(&code, 11, offs[ins->a]);
                            a64_copy_mem(&code, 10, 11, fn->ret_type->size);
                        } else if (type_is_float(fn->ret_type)) {
                            a64_ld_fp(&code, 0, fn->ret_type, offs[ins->a]);
                        } else {
                            a64_ld_slot(&code, 0, fn->slots[ins->a].type, offs[ins->a]);
                        }
                    }
                    if (rj_cnt == rj_cap) {
                        size_t nc = rj_cap ? rj_cap * 2u : 8u;
                        size_t *g = (size_t *)realloc(ret_jmps, nc * sizeof(size_t));
                        if (g) { ret_jmps = g; rj_cap = nc; }
                    }
                    if (rj_cnt < rj_cap) ret_jmps[rj_cnt++] = a64_b_ph(&code);
                    break;
                case IR_ASM:
                    if (!a64_emit_asm_block(&code, ins->raw_asm, diags)) ok = false;
                    break;
                default: break;
            }
        }
        size_t epi = code.len;
        for (size_t k = 0; k < rj_cnt; k++) a64_patch_b(&code, ret_jmps[k], epi);
        free(ret_jmps);
        for (uint32_t r = CZ_REGALLOC_ARM64_REGS; r > 0; r--) {
            uint32_t idx = r - 1u;
            if (!ra.used_reg[idx]) continue;
            a64_sub_fp(&code, 16, ra_save_off[idx]);
            a64_i(&code, 0xF9400200u | (19u + idx));
        }
        a64_add_imm(&code, 31, 29, 0);
        a64_i(&code, 0xA8C17BFDu);
        a64_i(&code, 0xD65F03C0u);
        free(offs);
        regalloc_destroy(&ra);
        dra_clear();
    }
    *code_p = code;
    *fl_p = fl;
    *lines_p = lines;
    return ok;
}

static bool a64_elf64_emit_finish(
    const IrModule *mod, DirectBin *out, DiagList *diags,
    DirectBin code, A64FixList fl, size_t *fn_offs, size_t **lbl_offs,
    DirectUiLayout ui_layout, bool has_ui, bool use_cairo, DirectBin ca_ro,
    UiStubOffs ui_offs, size_t dlopen_stub_off, size_t dlsym_stub_off,
    ElfDynTable dt, bool *reach, LineList lines,
    size_t s_read, size_t s_write, size_t s_open, size_t s_close, size_t s_mmap, size_t s_munm,
    size_t s_sock, size_t s_bind, size_t s_lstn, size_t s_acpt, size_t s_conn,
    size_t s_ssopt, size_t s_snto, size_t s_rcvf, size_t s_clk, size_t s_slp,
    size_t s_poll, size_t s_unlink, size_t s_mkdir, size_t s_lseek, size_t s_ioctl, size_t s_exit
) {
    bool ok = true;
    bool is_so = mod->is_shared_lib;
    uint64_t base_va = is_so ? 0ULL : 0x400000ULL;
    uint64_t text_va = base_va + 0x1000ULL;
    size_t text_file_off = 0x1000u;
    size_t ro_file_off = text_file_off + align_up(code.len, 0x1000u);
    uint64_t ro_va = text_va + align_up(code.len, 0x1000u);

    DirectBin ro; memset(&ro, 0, sizeof(ro));
    uint64_t *str_vas = (uint64_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&ro, 8u);
        str_vas[i] = ro_va + ro.len;
        if (mod->strings[i].data.len > 0) db_bytes(&ro, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&ro, 0);
    }
    uint64_t sym_vas[A64S_COUNT]; memset(sym_vas, 0, sizeof(sym_vas));
    sym_vas[A64S_RT_TRUE] = ro_va + ro.len; db_bytes(&ro, "true", 4);
    sym_vas[A64S_RT_FALSE] = ro_va + ro.len; db_bytes(&ro, "false", 5);
    if (has_ui) {
        sym_vas[A64S_LX_SOCK] = ro_va + ro.len;
        db_u16(&ro, 1u); db_bytes(&ro, "/tmp/.X11-unix/X0\0", 18);
        sym_vas[A64S_LX_XAUTH] = ro_va + ro.len;
        db_bytes(&ro, "/tmp/.Xauthority\0", 17);
        sym_vas[A64S_LX_KEYMAP_N] = ro_va + ro.len;
        db_bytes(&ro, X11_KEYMAP_NORM, sizeof(X11_KEYMAP_NORM));
        sym_vas[A64S_LX_KEYMAP_S] = ro_va + ro.len;
        db_bytes(&ro, X11_KEYMAP_SHIFT, sizeof(X11_KEYMAP_SHIFT));
        sym_vas[A64S_UI_INIT_STRS] = ro_va + ro.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const char *tx = ui_layout.leaves[i].text;
            size_t tlen = 0;
            while (tlen < CZ_UI_TEXT_CAP - 1u && tx[tlen] != '\0') tlen++;
            if (tlen > 0) db_bytes(&ro, tx, tlen);
            db_u8(&ro, 0);
        }
        if (use_cairo) {
            db_pad_to(&ro, 8u);
            sym_vas[A64S_CA_RO] = ro_va + ro.len;
            db_bytes(&ro, ca_ro.data, ca_ro.len);
        }
    }

    uint32_t *exp_idx = NULL, exp_cnt = 0u;
    if (is_so) (void)cz_collect_exports(mod, &exp_idx, &exp_cnt);
    bool emit_dyn = is_so || (dt.dyn_cnt > 0);
    size_t interp_off = 0, dynstr_off = 0, dynstr_sz = 0, dynsym_off = 0, dynsym_sz = 0;
    size_t hash_off = 0, hash_sz = 0, rela_off = 0, soname_off = 0;
    if (emit_dyn) {
        if (!is_so && dt.dyn_cnt > 0) { interp_off = ro.len; db_bytes(&ro, "/lib/ld-linux-aarch64.so.1\0", 27); }
        dynstr_off = ro.len; db_u8(&ro, 0);
        if (is_so && mod->shared_lib_name && mod->shared_lib_name[0]) {
            soname_off = ro.len - dynstr_off; db_bytes(&ro, mod->shared_lib_name, strlen(mod->shared_lib_name) + 1u);
        }
        for (uint32_t li = 0; li < dt.lib_cnt; li++) {
            dt.lib_str_offs[li] = (uint32_t)(ro.len - dynstr_off); db_bytes(&ro, dt.libs[li], strlen(dt.libs[li]) + 1u);
        }
        uint32_t total_syms = dt.dyn_cnt + exp_cnt;
        uint32_t *all_offs = (uint32_t *)calloc(total_syms ? total_syms : 1u, sizeof(uint32_t));
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            if (dt.dyn_raw_names[k]) {
                dt.sym_str_offs[k] = (uint32_t)(ro.len - dynstr_off); db_bytes(&ro, dt.dyn_raw_names[k], strlen(dt.dyn_raw_names[k]) + 1u);
            } else {
                StrView sn = mod->externs[dt.dyn_ext_ids[k]].sym_name;
                dt.sym_str_offs[k] = (uint32_t)(ro.len - dynstr_off); db_bytes(&ro, sn.data, sn.len); db_u8(&ro, 0);
            }
            if (all_offs) all_offs[k] = dt.sym_str_offs[k];
        }
        for (uint32_t e = 0; e < exp_cnt; e++) {
            StrView fn_name = mod->funcs[exp_idx[e]].name;
            uint32_t noff = (uint32_t)(ro.len - dynstr_off);
            db_bytes(&ro, fn_name.data, fn_name.len); db_u8(&ro, 0);
            if (all_offs) all_offs[dt.dyn_cnt + e] = noff;
        }
        dynstr_sz = ro.len - dynstr_off;
        db_pad_to(&ro, 8u); dynsym_off = ro.len; db_zeros(&ro, 24u);
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            db_u32(&ro, dt.sym_str_offs[k]); db_u8(&ro, 0x12u); db_u8(&ro, 0u);
            db_u16(&ro, 0u); db_u64(&ro, 0u); db_u64(&ro, 0u);
        }
        for (uint32_t e = 0; e < exp_cnt; e++) {
            uint32_t fi = exp_idx[e];
            uint64_t fsz = (fi + 1u < mod->func_count && fn_offs[fi + 1u] >= fn_offs[fi])
                ? (uint64_t)(fn_offs[fi + 1u] - fn_offs[fi]) : (uint64_t)(code.len - fn_offs[fi]);
            db_u32(&ro, all_offs ? all_offs[dt.dyn_cnt + e] : 0u); db_u8(&ro, 0x12u); db_u8(&ro, 0u);
            db_u16(&ro, 1u); db_u64(&ro, text_va + fn_offs[fi]); db_u64(&ro, fsz);
        }
        dynsym_sz = ro.len - dynsym_off;
        db_pad_to(&ro, 4u); hash_off = ro.len;
        cz_elf_emit_hash_table(&ro, dynstr_off, total_syms, all_offs);
        hash_sz = ro.len - hash_off;
        free(all_offs);
        if (dt.dyn_cnt > 0) { db_pad_to(&ro, 8u); rela_off = ro.len; db_zeros(&ro, (size_t)dt.dyn_cnt * 24u); }
    }

    size_t rw_file_off = ro_file_off + align_up(ro.len, 0x1000u);
    uint64_t rw_va = ro_va + align_up(ro.len, 0x1000u);
    DirectBin rw; memset(&rw, 0, sizeof(rw));
    uint64_t *glob_vas = (uint64_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = rw_va + rw.len;
        db_u64(&rw, mod->globals[i].init_u64);
    }
    if (has_ui) {
        db_pad_to(&rw, 8u);
        sym_vas[A64S_UI_NODES] = rw_va + rw.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const DirectUiLeaf *lf = &ui_layout.leaves[i];
            db_u32(&rw, (uint32_t)lf->kind); db_u32(&rw, (uint32_t)lf->widget_id);
            db_u32(&rw, (uint32_t)lf->x); db_u32(&rw, (uint32_t)lf->y);
            db_u32(&rw, (uint32_t)lf->w); db_u32(&rw, (uint32_t)lf->h);
            db_u32(&rw, lf->rgb); db_u32(&rw, (uint32_t)lf->flags);
        }
    }
    size_t got_off = 0, dyn_off = 0, dyn_sz = 0;
    if (emit_dyn) {
        if (dt.dyn_cnt > 0) { db_pad_to(&rw, 8u); got_off = rw.len; db_zeros(&rw, (size_t)dt.dyn_cnt * 8u); }
        db_pad_to(&rw, 8u); dyn_off = rw.len;
        for (uint32_t li = 0; li < dt.lib_cnt; li++) { db_u64(&rw, 1ULL); db_u64(&rw, (uint64_t)dt.lib_str_offs[li]); }
        if (soname_off > 0) { db_u64(&rw, 14ULL); db_u64(&rw, (uint64_t)soname_off); }
        db_u64(&rw, 4ULL); db_u64(&rw, ro_va + hash_off);
        db_u64(&rw, 5ULL); db_u64(&rw, ro_va + dynstr_off);
        db_u64(&rw, 6ULL); db_u64(&rw, ro_va + dynsym_off);
        if (dt.dyn_cnt > 0) {
            db_u64(&rw, 7ULL); db_u64(&rw, ro_va + rela_off);
            db_u64(&rw, 8ULL); db_u64(&rw, (uint64_t)dt.dyn_cnt * 24ULL);
            db_u64(&rw, 9ULL); db_u64(&rw, 24ULL);
        }
        db_u64(&rw, 10ULL); db_u64(&rw, (uint64_t)dynstr_sz);
        db_u64(&rw, 11ULL); db_u64(&rw, 24ULL);
        if (!is_so) { db_u64(&rw, 0x6ffffffbULL); db_u64(&rw, 1ULL); } /* DF_1_NOW */
        db_u64(&rw, 0ULL); db_u64(&rw, 0ULL);
        dyn_sz = rw.len - dyn_off;
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            uint64_t gslot_va = rw_va + got_off + (uint64_t)k * 8ULL;
            size_t re = rela_off + (size_t)k * 24u;
            patch_u64(&ro, re + 0u, gslot_va);
            patch_u64(&ro, re + 8u, ((uint64_t)(k + 1u) << 32) | 1025ULL); /* R_AARCH64_GLOB_DAT */
            patch_u64(&ro, re + 16u, 0ULL);
            uint64_t pc_va = text_va + dt.dyn_stub_offs[k];
            int64_t pd = ((int64_t)(gslot_va & ~0xFFFULL) - (int64_t)(pc_va & ~0xFFFULL)) >> 12;
            uint32_t immlo = (uint32_t)pd & 3u, immhi = ((uint32_t)pd >> 2) & 0x7FFFFu;
            patch_u32(&code, dt.dyn_stub_offs[k], 0x90000010u | (immlo << 29) | (immhi << 5));
            patch_u32(&code, dt.dyn_stub_offs[k] + 4u, 0xF9400210u | ((((uint32_t)gslot_va & 0xFFFu) >> 3) << 10));
        }
    }
    size_t rw_filesz = rw.len;
    sym_vas[A64S_FMT_POS] = rw_va + align_up(rw.len, 8u);
    sym_vas[A64S_FMT_BUF] = sym_vas[A64S_FMT_POS] + 8u;
    sym_vas[A64S_LX_STATE] = sym_vas[A64S_FMT_BUF] + 16384u;
    sym_vas[A64S_CA_STATE] = sym_vas[A64S_LX_STATE] + 32u;
    sym_vas[A64S_CA_PTRS]  = sym_vas[A64S_CA_STATE] + (use_cairo ? 64u : 0u);
    sym_vas[A64S_LX_SETUP] = sym_vas[A64S_CA_PTRS] + (use_cairo ? 512u : 0u);
    sym_vas[A64S_UI_TEXTS] = sym_vas[A64S_LX_SETUP] + (has_ui ? 16384u : 0u);
    size_t ui_texts_sz = has_ui ? ((size_t)ui_layout.count * CZ_UI_TEXT_CAP) : 0u;
    size_t rw_memsz = align_up(rw.len, 8u) + 8u + 16384u + 32u + (use_cairo ? 576u : 0u) + (has_ui ? 16384u : 0u) + ui_texts_sz;

    for (size_t i = 0; i < fl.count; i++) {
        const A64Fix *fx = &fl.items[i];
        if (fx->kind == A64F_B) a64_patch_b(&code, fx->off, lbl_offs[fx->fn_idx][fx->target]);
        else if (fx->kind == A64F_CBZ || fx->kind == A64F_CBNZ) a64_patch_cb(&code, fx->off, lbl_offs[fx->fn_idx][fx->target]);
        else if (fx->kind == A64F_BL_FN) a64_patch_b(&code, fx->off, fn_offs[fx->target]);
        else if (fx->kind == A64F_BL_OFF) a64_patch_b(&code, fx->off, ui_offs.run_off);
        else if (fx->kind == A64F_ADR_STR) a64_patch_adrp_add(&code, fx->off, text_va + fx->off, str_vas[fx->target], fx->reg);
        else if (fx->kind == A64F_ADR_GLOB) a64_patch_adrp_add(&code, fx->off, text_va + fx->off, glob_vas[fx->target], fx->reg);
        else if (fx->kind == A64F_ADR_FN) a64_patch_adrp_add(&code, fx->off, text_va + fx->off, text_va + fn_offs[fx->target], fx->reg);
        else if (fx->kind == A64F_ADR_SYM) a64_patch_adrp_add(&code, fx->off, text_va + fx->off, sym_vas[fx->target], fx->reg);
        else if (fx->kind == A64F_ADR_CA_RO) a64_patch_adrp_add(&code, fx->off, text_va + fx->off, sym_vas[A64S_CA_RO] + fx->target, fx->reg);
        else if (fx->kind == A64F_BL_DLOPEN) a64_patch_b(&code, fx->off, dlopen_stub_off);
        else if (fx->kind == A64F_BL_DLSYM) a64_patch_b(&code, fx->off, dlsym_stub_off);
        else if (fx->kind == A64F_BL_SYS) {
            StrView sn = mod->externs[fx->target].sym_name;
            size_t t_off = 0;
            if (str_eq_cstr(sn, "cz_linux_read")) t_off = s_read;
            else if (str_eq_cstr(sn, "cz_linux_write")) t_off = s_write;
            else if (str_eq_cstr(sn, "cz_linux_open")) t_off = s_open;
            else if (str_eq_cstr(sn, "cz_linux_close")) t_off = s_close;
            else if (str_eq_cstr(sn, "cz_linux_mmap")) t_off = s_mmap;
            else if (str_eq_cstr(sn, "cz_linux_munmap")) t_off = s_munm;
            else if (str_eq_cstr(sn, "cz_linux_socket")) t_off = s_sock;
            else if (str_eq_cstr(sn, "cz_linux_bind"))   t_off = s_bind;
            else if (str_eq_cstr(sn, "cz_linux_listen")) t_off = s_lstn;
            else if (str_eq_cstr(sn, "cz_linux_accept")) t_off = s_acpt;
            else if (str_eq_cstr(sn, "cz_linux_connect")) t_off = s_conn;
            else if (str_eq_cstr(sn, "cz_linux_setsockopt")) t_off = s_ssopt;
            else if (str_eq_cstr(sn, "cz_linux_sendto"))     t_off = s_snto;
            else if (str_eq_cstr(sn, "cz_linux_recvfrom"))   t_off = s_rcvf;
            else if (str_eq_cstr(sn, "cz_linux_clock_gettime")) t_off = s_clk;
            else if (str_eq_cstr(sn, "cz_linux_nanosleep")) t_off = s_slp;
            else if (str_eq_cstr(sn, "cz_linux_poll"))      t_off = s_poll;
            else if (str_eq_cstr(sn, "cz_linux_unlink"))    t_off = s_unlink;
            else if (str_eq_cstr(sn, "cz_linux_mkdir"))     t_off = s_mkdir;
            else if (str_eq_cstr(sn, "cz_linux_lseek"))     t_off = s_lseek;
            else if (str_eq_cstr(sn, "cz_linux_ioctl"))     t_off = s_ioctl;
            else if (str_eq_cstr(sn, "cz_linux_exit")) t_off = s_exit;
            else if (fx->target < dt.ext_count && dt.ext_to_dyn[fx->target] >= 0) t_off = dt.dyn_stub_offs[dt.ext_to_dyn[fx->target]];
            else if (fx->fn_idx < mod->func_count && !reach[fx->fn_idx]) t_off = s_exit;
            else {
                SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                      "--direct linux-arm64 tidak mengenal extern '%.*s'", (int)sn.len, sn.data);
                ok = false; break;
            }
            a64_patch_b(&code, fx->off, t_off);
        }
    }

    if (ok) {
        db_bytes(out, "\x7F" "ELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16);
        db_u16(out, is_so ? 3u : 2u);   /* ET_DYN / ET_EXEC */
        db_u16(out, 183u); /* EM_AARCH64 */
        db_u32(out, 1u);
        db_u64(out, is_so ? 0ULL : text_va);
        db_u64(out, 64u);
        db_u64(out, 0u);
        db_u32(out, 0u);
        uint16_t phnum = is_so ? 6u : ((dt.dyn_cnt > 0) ? 8u : 4u);
        db_u16(out, 64u); db_u16(out, 56u); db_u16(out, phnum);
        db_u16(out, 0u); db_u16(out, 0u); db_u16(out, 0u);
        if (!is_so && dt.dyn_cnt > 0) {
            db_u32(out, 6u); db_u32(out, 4u);
            db_u64(out, 64u); db_u64(out, base_va + 64ULL); db_u64(out, base_va + 64ULL);
            db_u64(out, (uint64_t)phnum * 56ULL); db_u64(out, (uint64_t)phnum * 56ULL); db_u64(out, 8u);
            db_u32(out, 3u); db_u32(out, 4u);
            db_u64(out, ro_file_off + interp_off); db_u64(out, ro_va + interp_off); db_u64(out, ro_va + interp_off);
            db_u64(out, 27u); db_u64(out, 27u); db_u64(out, 1u);
        }
        if (emit_dyn) {
            db_u32(out, 1u); db_u32(out, 4u);
            db_u64(out, 0u); db_u64(out, base_va); db_u64(out, base_va);
            db_u64(out, 0x1000u); db_u64(out, 0x1000u); db_u64(out, 0x1000u);
        }
        /* PT_LOAD: RX .text */
        db_u32(out, 1u); db_u32(out, 5u);
        db_u64(out, text_file_off); db_u64(out, text_va); db_u64(out, text_va);
        db_u64(out, code.len); db_u64(out, code.len); db_u64(out, 0x1000u);
        /* PT_LOAD: R .rodata */
        db_u32(out, 1u); db_u32(out, 4u);
        db_u64(out, ro_file_off); db_u64(out, ro_va); db_u64(out, ro_va);
        db_u64(out, ro.len ? ro.len : 1u); db_u64(out, ro.len ? ro.len : 1u); db_u64(out, 0x1000u);
        /* PT_LOAD: RW .data/.bss */
        db_u32(out, 1u); db_u32(out, 6u);
        db_u64(out, rw_file_off); db_u64(out, rw_va); db_u64(out, rw_va);
        db_u64(out, rw_filesz); db_u64(out, rw_memsz); db_u64(out, 0x1000u);
        if (emit_dyn) {
            db_u32(out, 2u); db_u32(out, 6u);
            db_u64(out, rw_file_off + dyn_off); db_u64(out, rw_va + dyn_off); db_u64(out, rw_va + dyn_off);
            db_u64(out, dyn_sz); db_u64(out, dyn_sz); db_u64(out, 8u);
        }
        /* PT_GNU_STACK (0x6474e551): PF_R | PF_W (non-executable stack) */
        db_u32(out, 0x6474e551u); db_u32(out, 6u);
        db_u64(out, 0u); db_u64(out, 0u); db_u64(out, 0u);
        db_u64(out, 0u); db_u64(out, 0u); db_u64(out, 16u);

        db_pad_to(out, text_file_off);
        db_bytes(out, code.data, code.len);
        db_pad_to(out, ro_file_off);
        db_bytes(out, ro.data, ro.len);
        db_pad_to(out, rw_file_off);
        if (rw_filesz > 0) db_bytes(out, rw.data, rw_filesz);
        if (is_so) {
            cz_elf64_write_so_shdrs(out, text_file_off, text_va, code.len,
                                    ro_file_off, ro_va, dynsym_off, dynsym_sz,
                                    dynstr_off, dynstr_sz, hash_off, hash_sz,
                                    rw_file_off, rw_va, dyn_off, dyn_sz);
        } else if (mod->app_meta.debug_info && !mod->app_meta.strip_symbols) {
            append_elf64_symtab(out, mod, fn_offs, &lines, text_file_off, text_va, code.len);
        }
        if (code.oom || ro.oom || rw.oom || fl.oom || out->oom) ok = false;
    }

    free(exp_idx);
    elf_dyn_destroy(&dt);
    free(reach);
    free(str_vas); free(glob_vas);
    direct_bin_destroy(&ca_ro);
    direct_bin_destroy(&rw); direct_bin_destroy(&ro);
    free(lines.items);
    free(ui_layout.leaves);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fl.items);
    direct_bin_destroy(&code);
    return ok;
}
