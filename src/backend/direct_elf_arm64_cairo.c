#include "direct_a64_int.h"
#include "direct_cairo_int.h"
#include "../common/ui_theme.h"

/*
 * Direct ELF64 AArch64 (linux-arm64) Cairo + X11 anti-aliased UI emitter (--ui=cairo / --ui=auto).
 * Loads libX11.so.6 and libcairo.so.2 at runtime via dlopen/dlsym (libc.so.6),
 * reusing CA_DBLS/symbols from build_cairo_rodata() and palette tokens from ui_theme.h.
 */

static void a64c_mov_reg(DirectBin *c, uint32_t rd, uint32_t rn) { a64_i(c, 0xAA0003E0u | (rn << 16) | rd); }
static void a64c_movk(DirectBin *c, uint32_t rd, uint16_t imm, uint32_t hw) {
    a64_i(c, 0xF2800000u | (hw << 21) | ((uint32_t)imm << 5) | rd);
}
static void a64c_mov_u32(DirectBin *c, uint32_t rd, uint32_t v) {
    a64_movz(c, rd, (uint16_t)(v & 0xFFFFu), 0);
    if (v >> 16) a64c_movk(c, rd, (uint16_t)(v >> 16), 1);
}
static void a64c_add_imm(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t imm) {
    a64_i(c, 0x91000000u | ((imm & 0xFFFu) << 10) | (rn << 5) | rd);
}
static void a64c_sub_imm(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t imm) {
    a64_i(c, 0xD1000000u | ((imm & 0xFFFu) << 10) | (rn << 5) | rd);
}
static void a64c_add_reg(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_i(c, 0x8B000000u | (rm << 16) | (rn << 5) | rd);
}
static void a64c_sub_reg(DirectBin *c, uint32_t rd, uint32_t rn, uint32_t rm) {
    a64_i(c, 0xCB000000u | (rm << 16) | (rn << 5) | rd);
}
static void a64c_bl_to(DirectBin *c, size_t tgt) {
    int64_t d = ((int64_t)tgt - (int64_t)c->len) >> 2;
    a64_i(c, 0x94000000u | ((uint32_t)d & 0x03FFFFFFu));
}
static void a64c_b_to(DirectBin *c, size_t tgt) {
    int64_t d = ((int64_t)tgt - (int64_t)c->len) >> 2;
    a64_i(c, 0x14000000u | ((uint32_t)d & 0x03FFFFFFu));
}
static size_t a64c_b_ph(DirectBin *c) { size_t o = c->len; a64_i(c, 0x14000000u); return o; }
static size_t a64c_bcond_ph(DirectBin *c, uint32_t cc) { size_t o = c->len; a64_i(c, 0x54000000u | (cc & 0xFu)); return o; }
static size_t a64c_cbz_ph(DirectBin *c, uint32_t rt) { size_t o = c->len; a64_i(c, 0xB4000000u | rt); return o; }
static size_t a64c_cbnz_ph(DirectBin *c, uint32_t rt) { size_t o = c->len; a64_i(c, 0xB5000000u | rt); return o; }

static void a64c_adr_sym(DirectBin *c, A64FixList *fl, uint32_t rd, uint32_t sym_id) {
    a64_fix(fl, A64F_ADR_SYM, c->len, 0, sym_id, rd);
    a64_i(c, 0x90000000u | rd);
    a64_i(c, 0x91000000u | (rd << 5) | rd);
}
static void a64c_adr_ro(DirectBin *c, A64FixList *fl, uint32_t rd, uint32_t ro_off) {
    a64_fix(fl, A64F_ADR_CA_RO, c->len, 0, ro_off, rd);
    a64_i(c, 0x90000000u | rd);
    a64_i(c, 0x91000000u | (rd << 5) | rd);
}
static void a64c_ld_d_ro(DirectBin *c, A64FixList *fl, uint32_t dn, enum CaDbl id) {
    a64c_adr_ro(c, fl, 16u, (uint32_t)id * 8u);
    a64_i(c, 0xFD400200u | dn); /* ldr dn, [x16] */
}
static void a64c_call(DirectBin *c, A64FixList *fl, enum CaSym sym) {
    a64c_adr_sym(c, fl, 16u, A64S_CA_PTRS);
    a64_i(c, 0xF9400210u | ((uint32_t)sym << 10)); /* ldr x16, [x16, #sym*8] */
    a64_i(c, 0xD63F0200u); /* blr x16 */
}
static void a64c_fmov(DirectBin *c, uint32_t dd, uint32_t dn) { a64_i(c, 0x1E604000u | (dn << 5) | dd); }
static void a64c_fadd(DirectBin *c, uint32_t dd, uint32_t dn, uint32_t dm) { a64_i(c, 0x1E602800u | (dm << 16) | (dn << 5) | dd); }
static void a64c_fsub(DirectBin *c, uint32_t dd, uint32_t dn, uint32_t dm) { a64_i(c, 0x1E603800u | (dm << 16) | (dn << 5) | dd); }
static void a64c_fmul(DirectBin *c, uint32_t dd, uint32_t dn, uint32_t dm) { a64_i(c, 0x1E600800u | (dm << 16) | (dn << 5) | dd); }
static void a64c_fdiv(DirectBin *c, uint32_t dd, uint32_t dn, uint32_t dm) { a64_i(c, 0x1E601800u | (dm << 16) | (dn << 5) | dd); }
static void a64c_fcmp(DirectBin *c, uint32_t dn, uint32_t dm) { a64_i(c, 0x1E602000u | (dm << 16) | (dn << 5)); }
static void a64c_scvtf_w(DirectBin *c, uint32_t dd, uint32_t wn) { a64_i(c, 0x1E620000u | (wn << 5) | dd); }
static void a64c_str_d_sp(DirectBin *c, uint32_t dn, uint32_t off) { a64_i(c, 0xFD0003E0u | ((off / 8u) << 10) | dn); }
static void a64c_ldr_d_sp(DirectBin *c, uint32_t dn, uint32_t off) { a64_i(c, 0xFD4003E0u | ((off / 8u) << 10) | dn); }
static void a64c_load_xywh(DirectBin *c, uint32_t node_r) {
    a64_i(c, 0xB9400809u | (node_r << 5)); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400C09u | (node_r << 5)); a64c_scvtf_w(c, 1, 9);
    a64_i(c, 0xB9401009u | (node_r << 5)); a64c_scvtf_w(c, 2, 9);
    a64_i(c, 0xB9401409u | (node_r << 5)); a64c_scvtf_w(c, 3, 9);
}

/* ca64_set_rgb(x0=cr, w1=rgb) */
static size_t emit_ca64_set_rgb(DirectBin *c, A64FixList *fl) {
    size_t off = c->len;
    a64_i(c, 0xA9BF7BFDu);
    a64_i(c, 0x53105C29u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0x53083C29u); a64c_scvtf_w(c, 1, 9);
    a64_i(c, 0x53001C29u); a64c_scvtf_w(c, 2, 9);
    a64c_ld_d_ro(c, fl, 3, CD_255);
    a64c_fdiv(c, 0, 0, 3); a64c_fdiv(c, 1, 1, 3); a64c_fdiv(c, 2, 2, 3);
    a64c_call(c, fl, CA_SET_SOURCE_RGB);
    a64_i(c, 0xA8C17BFDu);
    a64_i(c, 0xD65F03C0u);
    return off;
}

/* ca64_fill_rect(x0=cr, d0=x, d1=y, d2=w, d3=h, w1=rgb) */
static size_t emit_ca64_fill_rect(DirectBin *c, A64FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    a64_i(c, 0xA9BC7BFDu); /* stp x29, x30, [sp, #-64]! */
    a64_i(c, 0xF9000BF3u); /* str x19, [sp, #16] */
    a64c_mov_reg(c, 19, 0);
    a64c_str_d_sp(c, 0, 24); a64c_str_d_sp(c, 1, 32);
    a64c_str_d_sp(c, 2, 40); a64c_str_d_sp(c, 3, 48);
    a64c_ld_d_ro(c, fl, 4, CD_0);
    a64c_fcmp(c, 2, 4); size_t z1 = a64c_bcond_ph(c, 13u); /* b.le */
    a64c_fcmp(c, 3, 4); size_t z2 = a64c_bcond_ph(c, 13u);
    a64c_bl_to(c, fn_rgb);
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 24); a64c_ldr_d_sp(c, 1, 32);
    a64c_ldr_d_sp(c, 2, 40); a64c_ldr_d_sp(c, 3, 48);
    a64c_call(c, fl, CA_RECTANGLE);
    a64c_mov_reg(c, 0, 19);
    a64c_call(c, fl, CA_FILL);
    a64_patch_cb(c, z1, c->len); a64_patch_cb(c, z2, c->len);
    a64_i(c, 0xF9400BF3u);
    a64_i(c, 0xA8C47BFDu);
    a64_i(c, 0xD65F03C0u);
    return off;
}

/* ca64_round_rect(x0=cr, d0=x, d1=y, d2=w, d3=h, d4=r, w1=fill_rgb, w2=brd_rgb, d5=brd_w) */
static size_t emit_ca64_round_rect(DirectBin *c, A64FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    a64_i(c, 0xA9BA7BFDu); /* stp x29, x30, [sp, #-96]! */
    a64_i(c, 0xA90153F3u); /* stp x19, x20, [sp, #16] */
    a64_i(c, 0xF90013F5u); /* str x21, [sp, #32] */
    a64c_mov_reg(c, 19, 0); a64c_mov_reg(c, 20, 1); a64c_mov_reg(c, 21, 2);
    a64c_ld_d_ro(c, fl, 6, CD_HALF);
    a64c_fmul(c, 7, 2, 6); a64c_fcmp(c, 4, 7); size_t c1 = a64c_bcond_ph(c, 13u); a64c_fmov(c, 4, 7); a64_patch_cb(c, c1, c->len);
    a64c_fmul(c, 7, 3, 6); a64c_fcmp(c, 4, 7); size_t c2 = a64c_bcond_ph(c, 13u); a64c_fmov(c, 4, 7); a64_patch_cb(c, c2, c->len);
    a64c_fadd(c, 0, 0, 6); a64c_fadd(c, 1, 1, 6);
    a64c_ld_d_ro(c, fl, 6, CD_1);
    a64c_fsub(c, 2, 2, 6); a64c_fsub(c, 3, 3, 6);
    a64c_str_d_sp(c, 0, 40); /* bx */
    a64c_str_d_sp(c, 1, 48); /* by */
    a64c_str_d_sp(c, 2, 56); /* bw */
    a64c_str_d_sp(c, 3, 64); /* bh */
    a64c_str_d_sp(c, 4, 72); /* r  */
    a64c_str_d_sp(c, 5, 80); /* brd_w */

    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_NEW_SUB_PATH);
    /* arc 1 */
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 40); a64c_ldr_d_sp(c, 5, 56); a64c_fadd(c, 0, 0, 5); a64c_ldr_d_sp(c, 2, 72); a64c_fsub(c, 0, 0, 2);
    a64c_ldr_d_sp(c, 1, 48); a64c_fadd(c, 1, 1, 2);
    a64c_ld_d_ro(c, fl, 3, CD_NEG_HALF_PI); a64c_ld_d_ro(c, fl, 4, CD_0);
    a64c_call(c, fl, CA_ARC);
    /* arc 2 */
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 40); a64c_ldr_d_sp(c, 5, 56); a64c_fadd(c, 0, 0, 5); a64c_ldr_d_sp(c, 2, 72); a64c_fsub(c, 0, 0, 2);
    a64c_ldr_d_sp(c, 1, 48); a64c_ldr_d_sp(c, 5, 64); a64c_fadd(c, 1, 1, 5); a64c_fsub(c, 1, 1, 2);
    a64c_ld_d_ro(c, fl, 3, CD_0); a64c_ld_d_ro(c, fl, 4, CD_HALF_PI);
    a64c_call(c, fl, CA_ARC);
    /* arc 3 */
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 40); a64c_ldr_d_sp(c, 2, 72); a64c_fadd(c, 0, 0, 2);
    a64c_ldr_d_sp(c, 1, 48); a64c_ldr_d_sp(c, 5, 64); a64c_fadd(c, 1, 1, 5); a64c_fsub(c, 1, 1, 2);
    a64c_ld_d_ro(c, fl, 3, CD_HALF_PI); a64c_ld_d_ro(c, fl, 4, CD_PI);
    a64c_call(c, fl, CA_ARC);
    /* arc 4 */
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 40); a64c_ldr_d_sp(c, 2, 72); a64c_fadd(c, 0, 0, 2);
    a64c_ldr_d_sp(c, 1, 48); a64c_fadd(c, 1, 1, 2);
    a64c_ld_d_ro(c, fl, 3, CD_PI); a64c_ld_d_ro(c, fl, 4, CD_1_5_PI);
    a64c_call(c, fl, CA_ARC);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_CLOSE_PATH);

    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 20); a64c_bl_to(c, fn_rgb);
    a64c_ldr_d_sp(c, 0, 80); a64c_ld_d_ro(c, fl, 1, CD_0);
    a64c_fcmp(c, 0, 1); size_t nb = a64c_bcond_ph(c, 13u);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_FILL_PRESERVE);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64c_bl_to(c, fn_rgb);
    a64c_mov_reg(c, 0, 19); a64c_ldr_d_sp(c, 0, 80); a64c_call(c, fl, CA_SET_LINE_WIDTH);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_STROKE);
    size_t re = a64c_b_ph(c);
    a64_patch_cb(c, nb, c->len);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_FILL);
    a64_patch_b(c, re, c->len);
    a64_i(c, 0xF94013F5u);
    a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C67BFDu);
    a64_i(c, 0xD65F03C0u);
    return off;
}

/* ca64_checkmark(x0=cr, d0=x, d1=y, w1=rgb) */
static size_t emit_ca64_checkmark(DirectBin *c, A64FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    a64_i(c, 0xA9BD7BFDu); /* stp x29, x30, [sp, #-48]! */
    a64_i(c, 0xF9000BF3u);
    a64c_mov_reg(c, 19, 0);
    a64c_str_d_sp(c, 0, 24); a64c_str_d_sp(c, 1, 32);
    a64c_bl_to(c, fn_rgb);
    a64c_mov_reg(c, 0, 19); a64c_ld_d_ro(c, fl, 0, CD_2); a64c_call(c, fl, CA_SET_LINE_WIDTH);
    a64c_mov_reg(c, 0, 19); a64_movz(c, 1, 1, 0); a64c_call(c, fl, CA_SET_LINE_CAP);
    a64c_mov_reg(c, 0, 19); a64_movz(c, 1, 1, 0); a64c_call(c, fl, CA_SET_LINE_JOIN);
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 24); a64c_ld_d_ro(c, fl, 2, CD_4); a64c_fadd(c, 0, 0, 2);
    a64c_ldr_d_sp(c, 1, 32); a64c_ld_d_ro(c, fl, 2, CD_9); a64c_fadd(c, 1, 1, 2);
    a64c_call(c, fl, CA_MOVE_TO);
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 24); a64c_ld_d_ro(c, fl, 2, CD_7_5); a64c_fadd(c, 0, 0, 2);
    a64c_ldr_d_sp(c, 1, 32); a64c_ld_d_ro(c, fl, 2, CD_12_8); a64c_fadd(c, 1, 1, 2);
    a64c_call(c, fl, CA_LINE_TO);
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 24); a64c_ld_d_ro(c, fl, 2, CD_14); a64c_fadd(c, 0, 0, 2);
    a64c_ldr_d_sp(c, 1, 32); a64c_ld_d_ro(c, fl, 2, CD_5); a64c_fadd(c, 1, 1, 2);
    a64c_call(c, fl, CA_LINE_TO);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_STROKE);
    a64_i(c, 0xF9400BF3u);
    a64_i(c, 0xA8C37BFDu);
    a64_i(c, 0xD65F03C0u);
    return off;
}

/* ca64_draw_text(x0=cr, x1=utf8, d0=x, d1=y, d2=w, d3=h, d4=px, w2=rgb, w3=align) */
static size_t emit_ca64_draw_text(DirectBin *c, A64FixList *fl, const CairoRoLayout *lay, size_t fn_rgb) {
    size_t off = c->len;
    a64_i(c, 0xA9BC7BFDu); /* stp x29, x30, [sp, #-64]! */
    a64_i(c, 0xA90153F3u); /* x19=cr, x20=utf8 */
    a64_i(c, 0xA9025BF5u); /* x21=rgb, x22=align */
    a64_i(c, 0xF9001BF7u); /* x23=p */
    a64c_sub_imm(c, 31, 31, 624); /* [sp+0..511]=line, [sp+512..559]=extents, [sp+560..607]=x,y,w,h,px,ly */
    size_t tnil = a64c_cbz_ph(c, 1);
    a64_i(c, 0x39400029u); size_t temp = a64c_cbz_ph(c, 9);
    a64c_mov_reg(c, 19, 0); a64c_mov_reg(c, 20, 1);
    a64c_mov_reg(c, 21, 2); a64c_mov_reg(c, 22, 3);
    a64c_str_d_sp(c, 0, 560); a64c_str_d_sp(c, 1, 568);
    a64c_str_d_sp(c, 2, 576); a64c_str_d_sp(c, 3, 584);
    a64c_str_d_sp(c, 4, 592);
    a64c_ld_d_ro(c, fl, 5, CD_0);
    a64c_fcmp(c, 2, 5); size_t tzw = a64c_bcond_ph(c, 13u);
    a64c_fcmp(c, 3, 5); size_t tzh = a64c_bcond_ph(c, 13u);

    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_SAVE);
    a64c_mov_reg(c, 0, 19);
    a64c_ldr_d_sp(c, 0, 560); a64c_ldr_d_sp(c, 1, 568);
    a64c_ldr_d_sp(c, 2, 576); a64c_ldr_d_sp(c, 3, 584);
    a64c_call(c, fl, CA_RECTANGLE);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_CLIP);
    a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_sans);
    a64_movz(c, 2, 0, 0); a64_movz(c, 3, 0, 0); a64c_call(c, fl, CA_SELECT_FONT_FACE);
    a64c_mov_reg(c, 0, 19); a64c_ldr_d_sp(c, 0, 592); a64c_call(c, fl, CA_SET_FONT_SIZE);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64c_bl_to(c, fn_rgb);

    a64_i(c, 0x71000ADFu); size_t nml = a64c_bcond_ph(c, 1u); /* cmp w22, #2 */
    a64c_ldr_d_sp(c, 0, 568); a64c_ldr_d_sp(c, 1, 592); a64c_fadd(c, 0, 0, 1);
    a64c_ld_d_ro(c, fl, 1, CD_1); a64c_fadd(c, 0, 0, 1); a64c_str_d_sp(c, 0, 600);
    a64c_mov_reg(c, 23, 20);
    size_t ml_lp = c->len;
    a64_i(c, 0x394002E9u); size_t mld1 = a64c_cbz_ph(c, 9);
    a64c_ldr_d_sp(c, 0, 600); a64c_ldr_d_sp(c, 1, 568); a64c_ldr_d_sp(c, 2, 584);
    a64c_fadd(c, 1, 1, 2); a64c_ldr_d_sp(c, 2, 592); a64c_fadd(c, 1, 1, 2);
    a64c_fcmp(c, 0, 1); size_t mld2 = a64c_bcond_ph(c, 2u);
    a64_movz(c, 10, 0, 0);
    size_t mc_lp = c->len;
    a64_i(c, 0x386A6AE9u); /* ldrb w9, [x23, x10] */
    size_t me1 = a64c_cbz_ph(c, 9);
    a64_i(c, 0x7100293Fu); size_t me2 = a64c_bcond_ph(c, 0u);
    a64_i(c, 0xF107FD5Fu); size_t me3 = a64c_bcond_ph(c, 2u);
    a64_i(c, 0x382A6BE9u); /* strb w9, [sp, x10] */
    a64c_add_imm(c, 10, 10, 1); a64c_b_to(c, mc_lp);
    a64_patch_cb(c, me1, c->len); a64_patch_cb(c, me2, c->len); a64_patch_cb(c, me3, c->len);
    a64_i(c, 0x382A6BFFu); /* strb wzr, [sp, x10] */
    a64c_add_reg(c, 23, 23, 10);
    a64_i(c, 0x394002E9u); a64_i(c, 0x7100293Fu); size_t mnn = a64c_bcond_ph(c, 1u);
    a64c_add_imm(c, 23, 23, 1);
    a64_patch_cb(c, mnn, c->len);
    a64c_mov_reg(c, 0, 19); a64c_ldr_d_sp(c, 0, 560); a64c_ldr_d_sp(c, 1, 600); a64c_call(c, fl, CA_MOVE_TO);
    a64c_mov_reg(c, 0, 19); a64c_add_imm(c, 1, 31, 0); a64c_call(c, fl, CA_SHOW_TEXT);
    a64c_ldr_d_sp(c, 0, 600); a64c_ldr_d_sp(c, 1, 592); a64c_fadd(c, 0, 0, 1);
    a64c_ld_d_ro(c, fl, 1, CD_4); a64c_fadd(c, 0, 0, 1); a64c_str_d_sp(c, 0, 600);
    a64c_b_to(c, ml_lp);
    a64_patch_cb(c, mld1, c->len); a64_patch_cb(c, mld2, c->len);
    size_t mle = a64c_b_ph(c);

    /* Single line (align=0 left, align=1 center) */
    a64_patch_cb(c, nml, c->len);
    for (int z = 0; z < 6; z++) a64_i(c, 0xF90003FFu | (((512u + (uint32_t)z * 8u) / 8u) << 10));
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 20); a64c_add_imm(c, 2, 31, 512);
    a64c_call(c, fl, CA_TEXT_EXTENTS);
    a64c_ldr_d_sp(c, 0, 560);
    a64_i(c, 0x710006DFu); size_t all = a64c_bcond_ph(c, 1u); /* cmp w22, #1 */
    a64c_ldr_d_sp(c, 2, 576); a64c_ldr_d_sp(c, 3, 528); /* width@16 */
    a64c_fsub(c, 2, 2, 3); a64c_ld_d_ro(c, fl, 3, CD_HALF); a64c_fmul(c, 2, 2, 3);
    a64c_fadd(c, 0, 0, 2); a64c_ldr_d_sp(c, 3, 512); a64c_fsub(c, 0, 0, 3);
    a64_patch_cb(c, all, c->len);
    a64c_ldr_d_sp(c, 1, 568);
    a64c_ldr_d_sp(c, 2, 584); a64c_ldr_d_sp(c, 3, 536); /* height@24 */
    a64c_fadd(c, 2, 2, 3); a64c_ld_d_ro(c, fl, 4, CD_HALF); a64c_fmul(c, 2, 2, 4);
    a64c_fadd(c, 1, 1, 2);
    a64c_ldr_d_sp(c, 4, 520); /* y_bearing@8 */
    a64c_fadd(c, 3, 3, 4); a64c_fsub(c, 1, 1, 3);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_MOVE_TO);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 20); a64c_call(c, fl, CA_SHOW_TEXT);

    a64_patch_b(c, mle, c->len);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_RESTORE);
    a64_patch_cb(c, tnil, c->len); a64_patch_cb(c, temp, c->len);
    a64_patch_cb(c, tzw, c->len); a64_patch_cb(c, tzh, c->len);
    a64c_add_imm(c, 31, 31, 624);
    a64_i(c, 0xF9401BF7u);
    a64_i(c, 0xA9425BF5u);
    a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C47BFDu);
    a64_i(c, 0xD65F03C0u);
    return off;
}

static size_t emit_ca64_paint(
    DirectBin *c, A64FixList *fl, const DirectUiLayout *ul,
    size_t fn_rgb, size_t fn_frect, size_t fn_rrect, size_t fn_chk, size_t fn_txt
) {
    uint32_t bg_rgb  = ul->dark ? CZ_UI_BG_DARK     : CZ_UI_BG_LIGHT;
    uint32_t btn_rgb = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc_rgb = CZ_UI_ACCENT;

    size_t off = c->len;
    a64_i(c, 0xA9BB7BFDu); /* stp x29, x30, [sp, #-80]! */
    a64_i(c, 0xA90153F3u); /* x19=cr, x20=nodes */
    a64_i(c, 0xA9025BF5u); /* x21=texts, x22=idx */
    a64_i(c, 0xA90363F7u); /* x23=state, x24=knob_dx */
    a64c_adr_sym(c, fl, 23, A64S_CA_STATE);
    a64_i(c, 0xF9400EF3u); /* x19 = state.cr @ +24 */
    size_t no_cr = a64c_cbz_ph(c, 19);

    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_PUSH_GROUP);
    a64c_mov_reg(c, 0, 19); a64_movz(c, 1, 0, 0); a64c_call(c, fl, CA_SET_ANTIALIAS);
    a64c_mov_reg(c, 0, 19);
    a64c_ld_d_ro(c, fl, 0, CD_0); a64c_ld_d_ro(c, fl, 1, CD_0);
    a64_i(c, 0xB94022E9u); a64c_scvtf_w(c, 2, 9);
    a64_i(c, 0xB94026E9u); a64c_scvtf_w(c, 3, 9);
    a64c_mov_u32(c, 1, bg_rgb); a64c_bl_to(c, fn_frect);

    a64c_adr_sym(c, fl, 20, A64S_UI_NODES);
    a64c_adr_sym(c, fl, 21, A64S_UI_TEXTS);
    a64_movz(c, 22, 0, 0);
    size_t plp = c->len;
    a64c_mov_u32(c, 9, ul->count); a64_i(c, 0x6B0902DFu); size_t pdone = a64c_bcond_ph(c, 2u);
    a64_i(c, 0xB9400289u); /* w9 = kind */
    a64_i(c, 0x71000D3Fu); size_t plbl = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x7100113Fu); size_t pbtn = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x7100293Fu); size_t ptab = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x7100153Fu); size_t pinp = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x7100253Fu); size_t pta  = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x71002D3Fu); size_t plst = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x7100193Fu); size_t pchk = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x71001D3Fu); size_t pprg = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x7100213Fu); size_t psld = a64c_bcond_ph(c, 0u);
    size_t pn1 = a64c_b_ph(c);

    /* LABEL (3) */
    a64_patch_cb(c, plbl, c->len);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_13); a64_i(c, 0xB9401A82u); a64_movz(c, 3, 0, 0);
    a64c_bl_to(c, fn_txt); size_t pn2 = a64c_b_ph(c);

    /* BUTTON (4) */
    a64_patch_cb(c, pbtn, c->len);
    a64c_mov_reg(c, 0, 19); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_6); a64c_ld_d_ro(c, fl, 5, CD_1);
    a64c_mov_u32(c, 1, btn_rgb); a64c_mov_u32(c, 2, brd_rgb); a64c_bl_to(c, fn_rrect);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_13); a64_i(c, 0xB9401A82u); a64_movz(c, 3, 1, 0);
    a64c_bl_to(c, fn_txt); size_t pn3 = a64c_b_ph(c);

    /* TAB (10) */
    a64_patch_cb(c, ptab, c->len);
    a64c_mov_reg(c, 0, 19); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_5); a64c_ld_d_ro(c, fl, 5, CD_1);
    a64c_mov_u32(c, 1, btn_rgb); a64c_mov_u32(c, 2, brd_rgb); a64c_bl_to(c, fn_rrect);
    a64_movz(c, 10, 0, 0); a64_movz(c, 11, 1, 0);
    size_t tcl = c->len;
    a64_i(c, 0x386A6AA9u); size_t tce = a64c_cbz_ph(c, 9);
    a64_i(c, 0x7101F13Fu); size_t tcp = a64c_bcond_ph(c, 0u);
    a64_i(c, 0x7100293Fu); size_t tcn = a64c_bcond_ph(c, 1u);
    a64_patch_cb(c, tcp, c->len); a64c_add_imm(c, 11, 11, 1);
    a64_patch_cb(c, tcn, c->len); a64c_add_imm(c, 10, 10, 1);
    a64_i(c, 0xF103FD5Fu); a64_patch_cb(c, a64c_bcond_ph(c, 2u), c->len + 4u); a64c_b_to(c, tcl);
    a64_patch_cb(c, tce, c->len);
    a64_i(c, 0xB9401289u); a64_i(c, 0x1ACB092Cu); /* w12 = seg = w / segs */
    a64_i(c, 0xB9801E8Au); a64_i(c, 0x7100015Fu); size_t tbg = a64c_bcond_ph(c, 10u); a64_movz(c, 10, 0, 0);
    a64_patch_cb(c, tbg, c->len); a64_i(c, 0x6B0B015Fu); size_t tbl = a64c_bcond_ph(c, 11u); a64_i(c, 0x5100056Au);
    a64_patch_cb(c, tbl, c->len);
    a64_i(c, 0x1B0C7D49u); a64_i(c, 0xB9400A8Du); a64_i(c, 0x0B0D0129u);
    a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64_i(c, 0xB940168Du); a64_i(c, 0x0B0D0129u); a64c_sub_imm(c, 9, 9, 3);
    a64c_scvtf_w(c, 1, 9); a64c_scvtf_w(c, 2, 12); a64c_ld_d_ro(c, fl, 3, CD_3);
    a64c_mov_reg(c, 0, 19); a64c_mov_u32(c, 1, acc_rgb); a64c_bl_to(c, fn_frect);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_13); a64_i(c, 0xB9401A82u); a64_movz(c, 3, 1, 0);
    a64c_bl_to(c, fn_txt); size_t pn4 = a64c_b_ph(c);

    /* INPUT (5) / TEXTAREA (9) / LIST (11) */
    a64_patch_cb(c, pinp, c->len); a64_patch_cb(c, pta, c->len); a64_patch_cb(c, plst, c->len);
    a64c_mov_reg(c, 0, 19); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_5); a64c_ld_d_ro(c, fl, 5, CD_1);
    a64c_mov_u32(c, 1, inp_rgb); a64c_mov_u32(c, 2, brd_rgb);
    a64_i(c, 0xB9402AE9u); a64_i(c, 0x6B16013Fu); size_t nf = a64c_bcond_ph(c, 1u);
    a64c_mov_u32(c, 2, acc_rgb); a64c_ld_d_ro(c, fl, 5, CD_1_5);
    a64_patch_cb(c, nf, c->len); a64c_bl_to(c, fn_rrect);
    a64_i(c, 0xB9400289u); a64_i(c, 0x71002D3Fu); size_t nl = a64c_bcond_ph(c, 1u);
    a64_i(c, 0xB9801E89u); a64_i(c, 0x7100013Fu); size_t lg = a64c_bcond_ph(c, 10u); a64_movz(c, 9, 0, 0);
    a64_patch_cb(c, lg, c->len);
    a64_movz(c, 10, 20, 0); a64_i(c, 0x1B0A7D29u);
    a64_i(c, 0xB940168Bu); a64c_sub_imm(c, 11, 11, 20); a64_i(c, 0x6B0B013Fu); size_t lo = a64c_bcond_ph(c, 13u);
    a64c_mov_reg(c, 9, 11); a64_patch_cb(c, lo, c->len);
    a64_i(c, 0xB9400E8Cu); a64_i(c, 0x0B0C0129u); a64c_add_imm(c, 9, 9, 2); a64c_scvtf_w(c, 1, 9);
    a64_i(c, 0xB9400A89u); a64c_add_imm(c, 9, 9, 2); a64c_scvtf_w(c, 0, 9);
    a64c_ld_d_ro(c, fl, 2, CD_4); a64c_ld_d_ro(c, fl, 3, CD_18);
    a64c_mov_reg(c, 0, 19); a64c_mov_u32(c, 1, acc_rgb); a64c_bl_to(c, fn_frect);
    a64_patch_cb(c, nl, c->len);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_10); a64c_fadd(c, 0, 0, 4); a64c_fsub(c, 2, 2, 4);
    a64c_ld_d_ro(c, fl, 4, CD_13); a64_i(c, 0xB9401A82u);
    a64_movz(c, 3, 0, 0); a64_i(c, 0xB9400289u); a64_i(c, 0x7100153Fu); size_t is_si = a64c_bcond_ph(c, 0u);
    a64_movz(c, 3, 2, 0); a64c_ld_d_ro(c, fl, 5, CD_5); a64c_fadd(c, 1, 1, 5);
    a64_patch_cb(c, is_si, c->len); a64c_bl_to(c, fn_txt); size_t pn5 = a64c_b_ph(c);

    /* CHECKBOX (6) */
    a64_patch_cb(c, pchk, c->len);
    a64c_mov_reg(c, 0, 19);
    a64_i(c, 0xB9400A89u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64c_add_imm(c, 9, 9, 3); a64c_scvtf_w(c, 1, 9);
    a64c_ld_d_ro(c, fl, 2, CD_18); a64c_ld_d_ro(c, fl, 3, CD_18);
    a64c_ld_d_ro(c, fl, 4, CD_4); a64c_ld_d_ro(c, fl, 5, CD_1);
    a64c_mov_u32(c, 1, btn_rgb); a64c_mov_u32(c, 2, brd_rgb);
    a64_i(c, 0xB9401E89u); a64_i(c, 0x7200013Fu); size_t cku1 = a64c_bcond_ph(c, 0u);
    a64c_mov_u32(c, 1, acc_rgb); a64c_mov_u32(c, 2, acc_rgb);
    a64_patch_cb(c, cku1, c->len); a64c_bl_to(c, fn_rrect);
    a64_i(c, 0xB9401E89u); a64_i(c, 0x7200013Fu); size_t cku2 = a64c_bcond_ph(c, 0u);
    a64c_mov_reg(c, 0, 19);
    a64_i(c, 0xB9400A89u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64c_add_imm(c, 9, 9, 3); a64c_scvtf_w(c, 1, 9);
    a64c_mov_u32(c, 1, CZ_UI_ACCENT_TEXT); a64c_bl_to(c, fn_chk);
    a64_patch_cb(c, cku2, c->len);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64c_load_xywh(c, 20);
    a64c_ld_d_ro(c, fl, 4, CD_26); a64c_fadd(c, 0, 0, 4); a64c_fsub(c, 2, 2, 4);
    a64c_ld_d_ro(c, fl, 4, CD_13); a64_i(c, 0xB9401A82u); a64_movz(c, 3, 0, 0);
    a64c_bl_to(c, fn_txt); size_t pn6 = a64c_b_ph(c);

    /* PROGRESS (7) */
    a64_patch_cb(c, pprg, c->len);
    a64c_mov_reg(c, 0, 19);
    a64_i(c, 0xB9400A89u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64c_add_imm(c, 9, 9, 5); a64c_scvtf_w(c, 1, 9);
    a64_i(c, 0xB9401289u); a64c_scvtf_w(c, 2, 9);
    a64c_ld_d_ro(c, fl, 3, CD_12); a64c_ld_d_ro(c, fl, 4, CD_5); a64c_ld_d_ro(c, fl, 5, CD_0);
    a64c_mov_u32(c, 1, btn_rgb); a64c_mov_u32(c, 2, brd_rgb); a64c_bl_to(c, fn_rrect);
    a64_i(c, 0xB9401289u); a64_i(c, 0xB9401E8Au); a64_i(c, 0x1B0A7D29u);
    a64_movz(c, 10, 100, 0); a64_i(c, 0x1ACA0929u);
    a64_i(c, 0x7100013Fu); size_t pz = a64c_bcond_ph(c, 13u);
    a64c_mov_reg(c, 0, 19); a64c_scvtf_w(c, 2, 9);
    a64_i(c, 0xB9400A89u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64c_add_imm(c, 9, 9, 5); a64c_scvtf_w(c, 1, 9);
    a64c_ld_d_ro(c, fl, 3, CD_12); a64c_ld_d_ro(c, fl, 4, CD_5); a64c_ld_d_ro(c, fl, 5, CD_0);
    a64c_mov_u32(c, 1, acc_rgb); a64c_mov_u32(c, 2, acc_rgb); a64c_bl_to(c, fn_rrect);
    a64_patch_cb(c, pz, c->len); size_t pn7 = a64c_b_ph(c);

    /* SLIDER (8) */
    a64_patch_cb(c, psld, c->len);
    a64c_mov_reg(c, 0, 19);
    a64_i(c, 0xB9400A89u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64c_add_imm(c, 9, 9, 11); a64c_scvtf_w(c, 1, 9);
    a64_i(c, 0xB9401289u); a64c_scvtf_w(c, 2, 9);
    a64c_ld_d_ro(c, fl, 3, CD_6); a64c_ld_d_ro(c, fl, 4, CD_3); a64c_ld_d_ro(c, fl, 5, CD_0);
    a64c_mov_u32(c, 1, btn_rgb); a64c_mov_u32(c, 2, brd_rgb); a64c_bl_to(c, fn_rrect);
    a64_i(c, 0xB9401289u); a64_i(c, 0xB9401E8Au); a64_i(c, 0x1B0A7D29u);
    a64_movz(c, 10, 100, 0); a64_i(c, 0x1ACA0938u); /* w24 = knob_dx */
    a64c_mov_reg(c, 0, 19); a64c_scvtf_w(c, 2, 24);
    a64_i(c, 0xB9400A89u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64c_add_imm(c, 9, 9, 11); a64c_scvtf_w(c, 1, 9);
    a64c_ld_d_ro(c, fl, 3, CD_6); a64c_ld_d_ro(c, fl, 4, CD_3); a64c_ld_d_ro(c, fl, 5, CD_0);
    a64c_mov_u32(c, 1, acc_rgb); a64c_mov_u32(c, 2, acc_rgb); a64c_bl_to(c, fn_rrect);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_NEW_SUB_PATH);
    a64c_mov_reg(c, 0, 19);
    a64_i(c, 0xB9400A89u); a64_i(c, 0x0B180129u); a64c_scvtf_w(c, 0, 9);
    a64_i(c, 0xB9400E89u); a64c_add_imm(c, 9, 9, 14); a64c_scvtf_w(c, 1, 9);
    a64c_ld_d_ro(c, fl, 2, CD_8); a64c_ld_d_ro(c, fl, 3, CD_0); a64c_ld_d_ro(c, fl, 4, CD_2_PI);
    a64c_call(c, fl, CA_ARC);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_CLOSE_PATH);
    a64c_mov_reg(c, 0, 19); a64c_mov_u32(c, 1, CZ_UI_ACCENT_TEXT); a64c_bl_to(c, fn_rgb);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_FILL_PRESERVE);
    a64c_mov_reg(c, 0, 19); a64c_mov_u32(c, 1, acc_rgb); a64c_bl_to(c, fn_rgb);
    a64c_mov_reg(c, 0, 19); a64c_ld_d_ro(c, fl, 0, CD_2); a64c_call(c, fl, CA_SET_LINE_WIDTH);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_STROKE);

    a64_patch_b(c, pn1, c->len); a64_patch_b(c, pn2, c->len); a64_patch_b(c, pn3, c->len);
    a64_patch_b(c, pn4, c->len); a64_patch_b(c, pn5, c->len); a64_patch_b(c, pn6, c->len); a64_patch_b(c, pn7, c->len);
    a64c_add_imm(c, 20, 20, 32);
    a64c_add_imm(c, 21, 21, 512);
    a64c_add_imm(c, 22, 22, 1);
    a64c_b_to(c, plp);

    a64_patch_cb(c, pdone, c->len);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_POP_GROUP_TO_SRC);
    a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CA_PAINT);
    a64_i(c, 0xF9400AE0u); a64c_call(c, fl, CA_SURF_FLUSH); /* state.surf @ +16 */
    a64_i(c, 0xF94002E0u); a64c_call(c, fl, CX_FLUSH);      /* state.dpy @ +0 */
    a64_patch_cb(c, no_cr, c->len);
    a64_i(c, 0xA94363F7u);
    a64_i(c, 0xA9425BF5u);
    a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C57BFDu);
    a64_i(c, 0xD65F03C0u);
    return off;
}

/* ca64_load_syms(x0=handle, x1=sym_table, w2=count, x3=dst_ptrs) -> w0=1/0 */
static size_t emit_ca64_load_syms(DirectBin *c, A64FixList *fl) {
    size_t off = c->len;
    a64_i(c, 0xA9BC7BFDu);
    a64_i(c, 0xA90153F3u); /* x19=h, x20=symp */
    a64_i(c, 0xA9025BF5u); /* x21=cnt, x22=dst */
    a64_i(c, 0xF9001BF7u); /* x23=i */
    a64c_mov_reg(c, 19, 0); a64c_mov_reg(c, 20, 1);
    a64c_mov_reg(c, 21, 2); a64c_mov_reg(c, 22, 3);
    a64_movz(c, 23, 0, 0);
    size_t lp = c->len;
    a64_i(c, 0x6B1502FFu); size_t done = a64c_bcond_ph(c, 2u);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 20);
    a64_fix(fl, A64F_BL_DLSYM, c->len, 0, 0, 0); a64_i(c, 0x94000000u);
    size_t fail = a64c_cbz_ph(c, 0);
    a64_i(c, 0xF8377AC0u); /* str x0, [x22, x23, lsl #3] */
    size_t adv = c->len;
    a64_i(c, 0x38401689u); /* ldrb w9, [x20], #1 */
    size_t adv_lp = a64c_cbnz_ph(c, 9);
    a64c_add_imm(c, 23, 23, 1); a64c_b_to(c, lp);
    a64_patch_cb(c, adv_lp, adv);
    a64_patch_cb(c, done, c->len);
    a64_movz(c, 0, 1, 0); size_t re = a64c_b_ph(c);
    a64_patch_cb(c, fail, c->len); a64_movz(c, 0, 0, 0);
    a64_patch_b(c, re, c->len);
    a64_i(c, 0xF9401BF7u); a64_i(c, 0xA9425BF5u); a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C47BFDu); a64_i(c, 0xD65F03C0u);
    return off;
}

void a64_emit_lx_cairo_ui_stubs(
    DirectBin *c, A64FixList *fl, const DirectUiLayout *ul,
    const CairoRoLayout *lay, uint32_t ui_mode,
    size_t wire_run_off, size_t wire_mark_dirty_off,
    size_t *cairo_run_off_out, size_t *cairo_mark_dirty_off_out
) {
    uint32_t bg_rgb = ul->dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;
    size_t fn_rgb   = emit_ca64_set_rgb(c, fl);
    size_t fn_frect = emit_ca64_fill_rect(c, fl, fn_rgb);
    size_t fn_rrect = emit_ca64_round_rect(c, fl, fn_rgb);
    size_t fn_chk   = emit_ca64_checkmark(c, fl, fn_rgb);
    size_t fn_txt   = emit_ca64_draw_text(c, fl, lay, fn_rgb);
    size_t fn_paint = emit_ca64_paint(c, fl, ul, fn_rgb, fn_frect, fn_rrect, fn_chk, fn_txt);
    size_t fn_ldsym = emit_ca64_load_syms(c, fl);

    *cairo_mark_dirty_off_out = c->len;
    if (ui_mode == 2u) {
        a64c_adr_sym(c, fl, 16, A64S_CA_STATE);
        a64_i(c, 0xB9402E09u); /* ldr w9, [x16, #44] */
        size_t uw = a64c_cbz_ph(c, 9);
        a64c_b_to(c, fn_paint);
        a64_patch_cb(c, uw, c->len);
        a64c_b_to(c, wire_mark_dirty_off);
    } else {
        a64c_b_to(c, fn_paint);
    }

    *cairo_run_off_out = c->len;
    a64_i(c, 0xA9BB7BFDu);
    a64_i(c, 0xA90153F3u); /* x19=dpy, x20=scr/hx11 */
    a64_i(c, 0xA9025BF5u); /* x21=root/hcairo, x22=vis */
    a64_i(c, 0xA90363F7u); /* x23=state, x24=mx/n */
    a64_i(c, 0xF90023F9u); /* x25=my/focus */
    a64c_sub_imm(c, 31, 31, 256); /* [sp+0..191]=XEvent, [sp+192..207]=keybuf, [sp+208]=keysym, [sp+224]=pfd, [sp+240]=ts */

    a64c_adr_ro(c, fl, 0, lay->off_libx11); a64_movz(c, 1, 1, 0);
    a64_fix(fl, A64F_BL_DLOPEN, c->len, 0, 0, 0); a64_i(c, 0x94000000u);
    size_t df1 = a64c_cbz_ph(c, 0); a64c_mov_reg(c, 20, 0);

    a64c_adr_ro(c, fl, 0, lay->off_libcairo); a64_movz(c, 1, 1, 0);
    a64_fix(fl, A64F_BL_DLOPEN, c->len, 0, 0, 0); a64_i(c, 0x94000000u);
    size_t df2 = a64c_cbz_ph(c, 0); a64c_mov_reg(c, 21, 0);

    a64c_mov_reg(c, 0, 20); a64c_adr_ro(c, fl, 1, lay->off_x11_syms);
    a64_movz(c, 2, (uint16_t)lay->x11_sym_count, 0); a64c_adr_sym(c, fl, 3, A64S_CA_PTRS);
    a64c_bl_to(c, fn_ldsym); size_t df3 = a64c_cbz_ph(c, 0);

    a64c_mov_reg(c, 0, 21); a64c_adr_ro(c, fl, 1, lay->off_cairo_syms);
    a64_movz(c, 2, (uint16_t)lay->cairo_sym_count, 0);
    a64c_adr_sym(c, fl, 3, A64S_CA_PTRS); a64c_add_imm(c, 3, 3, lay->x11_sym_count * 8u);
    a64c_bl_to(c, fn_ldsym); size_t df4 = a64c_cbz_ph(c, 0);

    a64_movz(c, 0, 0, 0); a64c_call(c, fl, CX_OPEN_DISPLAY);
    size_t df5 = a64c_cbz_ph(c, 0);
    a64c_adr_sym(c, fl, 23, A64S_CA_STATE);
    a64_i(c, 0xF90002E0u); a64c_mov_reg(c, 19, 0);
    a64c_call(c, fl, CX_DEFAULT_SCREEN); a64c_mov_reg(c, 20, 0);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 20); a64c_call(c, fl, CX_ROOT_WINDOW); a64c_mov_reg(c, 21, 0);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 20); a64c_call(c, fl, CX_DEFAULT_VISUAL); a64c_mov_reg(c, 22, 0);

    /* XCreateSimpleWindow(dpy, root, 0, 0, w, h, 0, 0, bg_rgb) -> 9th arg at [sp,#0] */
    a64c_mov_u32(c, 9, bg_rgb); a64_i(c, 0xF90003E9u);
    a64c_mov_reg(c, 0, 19); a64c_mov_reg(c, 1, 21); a64_movz(c, 2, 0, 0); a64_movz(c, 3, 0, 0);
    a64_movz(c, 4, (uint16_t)ul->width, 0); a64_movz(c, 5, (uint16_t)ul->height, 0);
    a64_movz(c, 6, 0, 0); a64_movz(c, 7, 0, 0);
    a64c_call(c, fl, CX_CREATE_SIMPLE_WIN); a64_i(c, 0xF90006E0u); /* state.win @ +8 */

    a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u); a64c_mov_u32(c, 2, 0x2804Du);
    a64c_call(c, fl, CX_SELECT_INPUT);

    a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_wm_del); a64_movz(c, 2, 0, 0);
    a64c_call(c, fl, CX_INTERN_ATOM); a64_i(c, 0xF9001AE0u); /* wm_del @ +48 */
    a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u); a64c_add_imm(c, 2, 23, 48); a64_movz(c, 3, 1, 0);
    a64c_call(c, fl, CX_SET_WM_PROTOCOLS);

    a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u); a64c_adr_ro(c, fl, 2, lay->off_title);
    a64c_call(c, fl, CX_STORE_NAME);

    /* _NET_WM_ICON (32x32 ARGB CARDINAL[], 64-bit longs on LP64): XChangeProperty(dpy,win,prop,type,fmt,mode,data,nelem) */
    a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_net_wm_icon); a64_movz(c, 2, 0, 0);
    a64c_call(c, fl, CX_INTERN_ATOM); a64c_mov_reg(c, 24, 0);
    a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_cardinal); a64_movz(c, 2, 0, 0);
    a64c_call(c, fl, CX_INTERN_ATOM); a64c_mov_reg(c, 25, 0);
    a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u);
    a64c_mov_reg(c, 2, 24); a64c_mov_reg(c, 3, 25);
    a64_movz(c, 4, 32, 0); a64_movz(c, 5, 0, 0);
    a64c_adr_ro(c, fl, 6, lay->off_icon_data64);
    a64_movz(c, 7, 2u + 32u * 32u, 0);
    a64c_call(c, fl, CX_CHANGE_PROPERTY);

    /* Apply window chrome hints (_MOTIF_WM_HINTS, WM_NORMAL_HINTS, _NET_WM_WINDOW_TYPE, _NET_WM_STATE_ABOVE) */
    {
        unsigned int wf = cz_win_effective_flags(ul->win_flags);
        unsigned int st = cz_win_get_style(wf);
        if (wf != CZ_WF_DEFAULT) {
            a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_motif_atom); a64_movz(c, 2, 0, 0);
            a64c_call(c, fl, CX_INTERN_ATOM); a64c_mov_reg(c, 24, 0);
            a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u);
            a64c_mov_reg(c, 2, 24); a64c_mov_reg(c, 3, 24);
            a64_movz(c, 4, 32, 0); a64_movz(c, 5, 0, 0);
            a64c_adr_ro(c, fl, 6, lay->off_motif_data64);
            a64_movz(c, 7, 5, 0);
            a64c_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (!(wf & CZ_WF_RESIZE)) {
            a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_wm_normal_hints); a64_movz(c, 2, 0, 0);
            a64c_call(c, fl, CX_INTERN_ATOM); a64c_mov_reg(c, 24, 0);
            a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_wm_size_hints); a64_movz(c, 2, 0, 0);
            a64c_call(c, fl, CX_INTERN_ATOM); a64c_mov_reg(c, 25, 0);
            a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u);
            a64c_mov_reg(c, 2, 24); a64c_mov_reg(c, 3, 25);
            a64_movz(c, 4, 32, 0); a64_movz(c, 5, 0, 0);
            a64c_adr_ro(c, fl, 6, lay->off_size_data64);
            a64_movz(c, 7, 18, 0);
            a64c_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (st == CZ_WIN_STYLE_FIXED_DIALOG || st == CZ_WIN_STYLE_DIALOG || st == CZ_WIN_STYLE_RESIZE_DIALOG || st == CZ_WIN_STYLE_TOOL) {
            a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_win_type); a64_movz(c, 2, 0, 0);
            a64c_call(c, fl, CX_INTERN_ATOM); a64c_mov_reg(c, 24, 0);
            a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_win_type_val); a64_movz(c, 2, 0, 0);
            a64c_call(c, fl, CX_INTERN_ATOM); a64_i(c, 0xF9000BE0u);
            a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u);
            a64c_mov_reg(c, 2, 24); a64_movz(c, 3, 4, 0);
            a64_movz(c, 4, 32, 0); a64_movz(c, 5, 0, 0);
            a64c_add_imm(c, 6, 31, 16); a64_movz(c, 7, 1, 0);
            a64c_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (wf & CZ_WF_TOPMOST) {
            a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_win_state); a64_movz(c, 2, 0, 0);
            a64c_call(c, fl, CX_INTERN_ATOM); a64c_mov_reg(c, 24, 0);
            a64c_mov_reg(c, 0, 19); a64c_adr_ro(c, fl, 1, lay->off_win_state_above); a64_movz(c, 2, 0, 0);
            a64c_call(c, fl, CX_INTERN_ATOM); a64_i(c, 0xF9000BE0u);
            a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u);
            a64c_mov_reg(c, 2, 24); a64_movz(c, 3, 4, 0);
            a64_movz(c, 4, 32, 0); a64_movz(c, 5, 0, 0);
            a64c_add_imm(c, 6, 31, 16); a64_movz(c, 7, 1, 0);
            a64c_call(c, fl, CX_CHANGE_PROPERTY);
        }
    }

    /* Unpack ui_init_strs -> ui_texts[i * 512] */
    a64c_adr_sym(c, fl, 9, A64S_UI_INIT_STRS);
    a64c_adr_sym(c, fl, 10, A64S_UI_TEXTS);
    a64_movz(c, 11, 0, 0);
    size_t uo = c->len;
    a64c_mov_u32(c, 12, ul->count); a64_i(c, 0x6B0C017Fu); size_t ud = a64c_bcond_ph(c, 2u);
    a64_movz(c, 12, 0, 0);
    size_t ui = c->len;
    a64_i(c, 0x3840152Du); size_t uz = a64c_cbz_ph(c, 13);
    a64_i(c, 0xF107FD9Fu); size_t us = a64c_bcond_ph(c, 2u);
    a64_i(c, 0x382C694Du); a64c_add_imm(c, 12, 12, 1);
    a64_patch_cb(c, us, c->len); a64c_b_to(c, ui);
    a64_patch_cb(c, uz, c->len); a64_i(c, 0x382C695Fu);
    a64c_add_imm(c, 10, 10, 512); a64c_add_imm(c, 11, 11, 1); a64c_b_to(c, uo);
    a64_patch_cb(c, ud, c->len);

    a64c_mov_u32(c, 9, (uint32_t)ul->width); a64_i(c, 0xB90022E9u);
    a64c_mov_u32(c, 9, (uint32_t)ul->height); a64_i(c, 0xB90026E9u);
    a64_i(c, 0x92800009u); a64_i(c, 0xB9002AE9u); /* focus=-1 */
    a64_movz(c, 9, 1, 0); a64_i(c, 0xB9002EE9u);  /* active=1 */

    if (ul->load_fn_idx >= 0) {
        a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)ul->load_fn_idx, 0); a64_i(c, 0x94000000u);
    }

    a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u); a64c_call(c, fl, CX_MAP_WINDOW);
    a64c_mov_reg(c, 0, 19); a64_i(c, 0xF94006E1u); a64c_mov_reg(c, 2, 22);
    a64_movz(c, 3, (uint16_t)ul->width, 0); a64_movz(c, 4, (uint16_t)ul->height, 0);
    a64c_call(c, fl, CA_XLIB_SURF_CREATE); a64_i(c, 0xF9000AE0u);
    a64c_call(c, fl, CA_CREATE); a64_i(c, 0xF9000EE0u);
    a64c_bl_to(c, fn_paint);

    size_t evl = c->len;
    size_t pt_err = 0;
    if (ul->timer_fn_idx >= 0) {
        a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CX_PENDING);
        size_t hev = a64c_cbnz_ph(c, 0);
        a64c_mov_reg(c, 0, 19); a64c_call(c, fl, CX_CONN_NUMBER);
        a64_i(c, 0xB900E3E0u); /* pfd.fd @ sp+224 */
        a64_movz(c, 9, 1, 0); a64_i(c, 0xB900E7E9u);
        a64_movz(c, 9, (uint16_t)(ul->tick_ms / 1000), 0);
        a64c_mov_u32(c, 10, (uint32_t)(ul->tick_ms % 1000) * 1000000u);
        a64_i(c, 0xF9007BE9u); a64_i(c, 0xF9007FEAu); /* timespec @ sp+240 */
        a64c_add_imm(c, 0, 31, 224); a64_movz(c, 1, 1, 0);
        a64c_add_imm(c, 2, 31, 240); a64_movz(c, 3, 0, 0); a64_movz(c, 4, 8, 0);
        a64_movz(c, 8, 73, 0); a64_i(c, 0xD4000001u); /* ppoll */
        size_t pnz = a64c_cbnz_ph(c, 0);
        a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)ul->timer_fn_idx, 0); a64_i(c, 0x94000000u);
        a64c_b_to(c, evl);
        a64_patch_cb(c, pnz, c->len);
        a64_i(c, 0xF100001Fu); pt_err = a64c_bcond_ph(c, 4u); /* b.mi */
        a64_patch_cb(c, hev, c->len);
    }
    a64c_mov_reg(c, 0, 19); a64c_add_imm(c, 1, 31, 0); a64c_call(c, fl, CX_NEXT_EVENT);
    a64_i(c, 0xB94003E9u); /* ev.type */

    a64_i(c, 0x7100313Fu); size_t ne = a64c_bcond_ph(c, 1u);
    a64c_bl_to(c, fn_paint); a64c_b_to(c, evl);

    a64_patch_cb(c, ne, c->len);
    a64_i(c, 0x7100593Fu); size_t nc = a64c_bcond_ph(c, 1u); /* ConfigureNotify=22 */
    a64_i(c, 0xB9403BE1u); a64_i(c, 0xB9403FE2u);
    a64_i(c, 0xB90022E1u); a64_i(c, 0xB90026E2u);
    a64_i(c, 0xF9400AE0u); a64c_call(c, fl, CA_XLIB_SURF_SET_SIZE);
    a64c_bl_to(c, fn_paint); a64c_b_to(c, evl);

    a64_patch_cb(c, nc, c->len);
    a64_i(c, 0x7100853Fu); size_t nm = a64c_bcond_ph(c, 1u); /* ClientMessage=33 */
    a64_i(c, 0xF9401FE9u); a64_i(c, 0xF9401AEAu); a64_i(c, 0xEB0A013Fu);
    size_t bye = (cz_win_effective_flags(ul->win_flags) & CZ_WF_CLOSE) ? a64c_bcond_ph(c, 0u) : 0u; a64c_b_to(c, evl);

    a64_patch_cb(c, nm, c->len);
    a64_i(c, 0x7100153Fu); size_t nbr = a64c_bcond_ph(c, 1u); /* ButtonRelease=5 */
    a64_i(c, 0xB98043F8u); /* w24 = mx @ +64 */
    a64_i(c, 0xB98047F9u); /* w25 = my @ +68 */
    a64_i(c, 0x92800009u); a64_i(c, 0xB9002AE9u);
    a64c_adr_sym(c, fl, 14, A64S_UI_NODES);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 &&
            lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11) continue;
        a64c_mov_u32(c, 9, (uint32_t)lf->x); a64_i(c, 0x6B09031Fu); size_t m1 = a64c_bcond_ph(c, 11u);
        a64c_mov_u32(c, 9, (uint32_t)(lf->x + lf->w)); a64_i(c, 0x6B09031Fu); size_t m2 = a64c_bcond_ph(c, 10u);
        a64c_mov_u32(c, 9, (uint32_t)lf->y); a64_i(c, 0x6B09033Fu); size_t m3 = a64c_bcond_ph(c, 11u);
        a64c_mov_u32(c, 9, (uint32_t)(lf->y + lf->h)); a64_i(c, 0x6B09033Fu); size_t m4 = a64c_bcond_ph(c, 10u);
        if (lf->kind == 5 || lf->kind == 9) {
            a64c_mov_u32(c, 9, i); a64_i(c, 0xB9002AE9u);
        } else if (lf->kind == 6) {
            a64c_add_imm(c, 9, 14, i * 32u + 28u);
            a64_i(c, 0xB940012Au); a64_i(c, 0x5200014Au); a64_i(c, 0xB900012Au);
        } else if (lf->kind == 8 && lf->w > 0) {
            a64c_mov_u32(c, 9, (uint32_t)lf->x); a64c_sub_reg(c, 10, 24, 9);
            a64_movz(c, 11, 100, 0); a64_i(c, 0x9B0B7D4Au);
            a64c_mov_u32(c, 11, (uint32_t)lf->w); a64_i(c, 0x9ACB094Au);
            a64c_add_imm(c, 9, 14, i * 32u + 28u); a64_i(c, 0xB900012Au);
        } else if (lf->kind == 10 && lf->w > 0) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            a64c_mov_u32(c, 9, (uint32_t)lf->x); a64c_sub_reg(c, 10, 24, 9);
            a64_movz(c, 11, (uint16_t)segs, 0); a64_i(c, 0x9B0B7D4Au);
            a64c_mov_u32(c, 11, (uint32_t)lf->w); a64_i(c, 0x9ACB094Au);
            a64c_add_imm(c, 9, 14, i * 32u + 28u); a64_i(c, 0xB900012Au);
        } else if (lf->kind == 11 || lf->kind == 12) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            if (lf->kind == 12) {
                segs = 1u;
                for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '\n') segs++;
                if (segs > 1u) segs--;
            }
            a64c_mov_u32(c, 9, (uint32_t)(lf->y + (lf->kind == 12 ? 22 : 0))); a64c_sub_reg(c, 10, 25, 9);
            a64_movz(c, 11, 20, 0); a64_i(c, 0x9ACB094Au);
            a64_movz(c, 11, (uint16_t)segs, 0); a64_i(c, 0x6B0B015Fu); size_t lok = a64c_bcond_ph(c, 11u);
            a64_movz(c, 10, (uint16_t)(segs - 1u), 0); a64_patch_cb(c, lok, c->len);
            a64c_add_imm(c, 9, 14, i * 32u + 28u); a64_i(c, 0xB900012Au);
        }
        if (lf->event_fn_idx >= 0) {
            a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)lf->event_fn_idx, 0); a64_i(c, 0x94000000u);
        }
        a64c_bl_to(c, fn_paint); a64c_b_to(c, evl);
        a64_patch_cb(c, m1, c->len); a64_patch_cb(c, m2, c->len);
        a64_patch_cb(c, m3, c->len); a64_patch_cb(c, m4, c->len);
    }
    a64c_b_to(c, evl);

    /* KeyPress (2): XLookupString -> Tab focus cycling + edit focused widget text */
    a64_patch_cb(c, nbr, c->len);
    a64_i(c, 0x7100093Fu); size_t nkp = a64c_bcond_ph(c, 1u);
    a64c_add_imm(c, 0, 31, 0); a64c_add_imm(c, 1, 31, 192);
    a64_movz(c, 2, 16, 0); a64c_add_imm(c, 3, 31, 208); a64_movz(c, 4, 0, 0);
    a64c_call(c, fl, CX_LOOKUP_STRING); a64c_mov_reg(c, 24, 0);
    a64_i(c, 0xF9406BEDu); /* keysym @ sp+208 */
    a64c_mov_u32(c, 14, 0xFF09u); a64_i(c, 0xEB0E01BFu); size_t kp_ntab = a64c_bcond_ph(c, 1u);
    {
        uint32_t f_ids[64], nf = 0;
        for (uint32_t i = 0; i < ul->count && nf < 64u; i++) {
            int k = ul->leaves[i].kind;
            if (k == 5 || k == 9 || k == 11) f_ids[nf++] = i;
        }
        if (nf > 0) {
            a64_i(c, 0xB9402AF9u); /* w25 = focus */
            size_t tdone[64];
            for (uint32_t fi = 0; fi < nf; fi++) {
                a64c_mov_u32(c, 14, f_ids[fi]); a64_i(c, 0x6B0E033Fu); /* cmp w25, w14 */
                size_t neq = a64c_bcond_ph(c, 1u);
                a64c_mov_u32(c, 14, f_ids[(fi + 1u) % nf]); a64_i(c, 0xB9002AEEu); /* str w14, [x23,#40] */
                tdone[fi] = a64c_b_ph(c);
                a64_patch_cb(c, neq, c->len);
            }
            a64c_mov_u32(c, 14, f_ids[0]); a64_i(c, 0xB9002AEEu);
            for (uint32_t fi = 0; fi < nf; fi++) a64_patch_b(c, tdone[fi], c->len);
            a64c_bl_to(c, fn_paint);
        }
    }
    a64c_b_to(c, evl);
    a64_patch_cb(c, kp_ntab, c->len);
    a64_i(c, 0xB9802AF9u); a64_i(c, 0xF100033Fu); size_t kpnf = a64c_bcond_ph(c, 11u);
    a64c_adr_sym(c, fl, 11, A64S_UI_TEXTS);
    a64_i(c, 0xD377DB2Au); /* lsl x10, x25, #9 */
    a64c_add_reg(c, 11, 11, 10);
    a64_movz(c, 12, 0, 0);
    size_t kll = c->len;
    a64_i(c, 0x386C696Du); size_t kle = a64c_cbz_ph(c, 13);
    a64c_add_imm(c, 12, 12, 1); a64_i(c, 0xF107FD9Fu); size_t klc = a64c_bcond_ph(c, 2u);
    a64c_b_to(c, kll);
    a64_patch_cb(c, kle, c->len); a64_patch_cb(c, klc, c->len);
    a64_i(c, 0xF9406BEDu); /* keysym @ sp+208 */
    a64c_mov_u32(c, 14, 0xFF08u); a64_i(c, 0xEB0E01BFu); size_t knbs = a64c_bcond_ph(c, 1u);
    size_t kbz = a64c_cbz_ph(c, 12);
    a64c_sub_imm(c, 12, 12, 1); a64_i(c, 0x382C697Fu); a64c_bl_to(c, fn_paint); a64c_b_to(c, evl);
    a64_patch_cb(c, knbs, c->len);
    a64c_mov_u32(c, 14, 0xFF0Du); a64_i(c, 0xEB0E01BFu); size_t kncr = a64c_bcond_ph(c, 1u);
    a64_movz(c, 13, 10, 0); size_t kapp = a64c_b_ph(c);
    a64_patch_cb(c, kncr, c->len);
    a64_i(c, 0x7100031Fu); size_t kno = a64c_bcond_ph(c, 13u);
    a64_i(c, 0x394303EDu); /* keybuf[0] @ sp+192 */
    a64_i(c, 0x710081BFu); size_t klo = a64c_bcond_ph(c, 3u);
    a64_i(c, 0x7101FDBFu); size_t khi = a64c_bcond_ph(c, 2u);
    a64_patch_b(c, kapp, c->len);
    a64_i(c, 0xF107FD9Fu); size_t kfl = a64c_bcond_ph(c, 2u);
    a64_i(c, 0x382C696Du); a64c_add_imm(c, 12, 12, 1); a64_i(c, 0x382C697Fu);
    a64c_bl_to(c, fn_paint);
    a64_patch_cb(c, kpnf, c->len); a64_patch_cb(c, kbz, c->len); a64_patch_cb(c, kno, c->len);
    a64_patch_cb(c, klo, c->len); a64_patch_cb(c, khi, c->len); a64_patch_cb(c, kfl, c->len);
    a64_patch_cb(c, nkp, c->len); a64c_b_to(c, evl);

    if (bye != 0u) a64_patch_cb(c, bye, c->len);
    if (ul->timer_fn_idx >= 0) a64_patch_cb(c, pt_err, c->len);
    a64_i(c, 0xF9400EE0u); a64c_call(c, fl, CA_DESTROY);
    a64_i(c, 0xF9400AE0u); a64c_call(c, fl, CA_SURF_DESTROY);
    a64_i(c, 0xF94002E0u); a64c_call(c, fl, CX_CLOSE_DISPLAY);
    a64_movz(c, 0, 0, 0); size_t cret = a64c_b_ph(c);

    a64_patch_cb(c, df1, c->len); a64_patch_cb(c, df2, c->len); a64_patch_cb(c, df3, c->len);
    a64_patch_cb(c, df4, c->len); a64_patch_cb(c, df5, c->len);
    if (ui_mode == 2u) a64c_bl_to(c, wire_run_off);
    else a64_movz(c, 0, 6, 0);
    a64_patch_b(c, cret, c->len);
    a64c_add_imm(c, 31, 31, 256);
    a64_i(c, 0xF94023F9u); a64_i(c, 0xA94363F7u); a64_i(c, 0xA9425BF5u); a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C57BFDu); a64_i(c, 0xD65F03C0u);
}
