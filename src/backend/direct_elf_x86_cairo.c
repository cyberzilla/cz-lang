#include "direct_x86_int.h"
#include "direct_cairo_int.h"
#include "../common/ui_theme.h"

/*
 * Direct ELF32 i386 (linux-x86) Cairo + X11 anti-aliased UI emitter (--ui=cairo / --ui=auto).
 * Uses cdecl + 16-byte stack alignment at every call site (required by Ubuntu libcairo2:i386)
 * and compact x87 FPU ops for IEEE-754 double arguments (works even on non-SSE2 CPUs).
 * Reuses CA_DBLS/symbols from build_cairo_rodata() and palette tokens from ui_theme.h.
 */

static void c32_mov_reg_sym(DirectBin *c, X32FixList *fl, uint8_t reg, X32SymId s) {
    db_u8(c, (uint8_t)(0xB8u + reg));
    x32_fix_push(fl, X32F_ABS_SYM, c->len, 0, (uint32_t)s);
    db_u32(c, 0u);
}
static void c32_mov_reg_ro(DirectBin *c, X32FixList *fl, uint8_t reg, uint32_t ro_off) {
    db_u8(c, (uint8_t)(0xB8u + reg));
    x32_fix_push(fl, X32F_ABS_CA_RO, c->len, 0, ro_off);
    db_u32(c, 0u);
}
static void c32_call(DirectBin *c, X32FixList *fl, enum CaSym sym) {
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_PTRS); /* eax = g_cairo_ptrs */
    uint32_t disp = (uint32_t)sym * 4u;
    if (disp < 128u) { db_bytes(c, "\xFF\x50", 2); db_u8(c, (uint8_t)disp); }
    else { db_bytes(c, "\xFF\x90", 2); db_u32(c, disp); }
}
/* x87 helpers */
static void c32_fld_ro(DirectBin *c, X32FixList *fl, enum CaDbl id) {
    db_bytes(c, "\xDD\x05", 2); x32_fix_push(fl, X32F_ABS_CA_RO, c->len, 0, (uint32_t)id * 8u); db_u32(c, 0u);
}
static void c32_fld_ebp(DirectBin *c, int32_t disp) { db_bytes(c, "\xDD\x85", 2); db_u32(c, (uint32_t)disp); }
static void c32_fstp_ebp(DirectBin *c, int32_t disp) { db_bytes(c, "\xDD\x9D", 2); db_u32(c, (uint32_t)disp); }
static void c32_fstp_esp(DirectBin *c, uint32_t disp) {
    if (disp < 128u) { db_bytes(c, "\xDD\x5C\x24", 3); db_u8(c, (uint8_t)disp); }
    else { db_bytes(c, "\xDD\x9C\x24", 3); db_u32(c, disp); }
}
static void c32_fild_ebp(DirectBin *c, int32_t disp) { db_bytes(c, "\xDB\x85", 2); db_u32(c, (uint32_t)disp); }
static void c32_fild_esp(DirectBin *c, uint32_t disp) { db_bytes(c, "\xDB\x44\x24", 3); db_u8(c, (uint8_t)disp); }
static void c32_fild_node(DirectBin *c, uint8_t disp) { db_bytes(c, "\xDB\x46", 2); db_u8(c, disp); } /* [esi+disp] */
static void c32_st_ro_esp(DirectBin *c, X32FixList *fl, enum CaDbl id, uint32_t esp_off) {
    c32_fld_ro(c, fl, id); c32_fstp_esp(c, esp_off);
}
static void c32_st_node_esp(DirectBin *c, uint8_t nd, uint32_t esp_off) {
    c32_fild_node(c, nd); c32_fstp_esp(c, esp_off);
}
static void c32_faddp(DirectBin *c) { db_bytes(c, "\xDE\xC1", 2); }
static void c32_fsubp(DirectBin *c) { db_bytes(c, "\xDE\xE9", 2); }
static void c32_fmulp(DirectBin *c) { db_bytes(c, "\xDE\xC9", 2); }
static void c32_fdivp(DirectBin *c) { db_bytes(c, "\xDE\xF9", 2); }
/* Compare ST(0) <= ST(1) (both popped), returns jbe rel32 patch slot */
static size_t c32_fcmp_pop_jbe(DirectBin *c) {
    db_bytes(c, "\xDF\xF1\xDD\xD8", 4); /* fcomip st0,st1; fstp st0 */
    return db_jcc_rel32(c, 0x86);
}
/* Align stack frame on entry: push ebp; mov ebp,esp; push ebx,esi,edi; and esp,-16; sub esp,frame (multiple of 16) */
static void c32_prolog(DirectBin *c, uint32_t frame_sz) {
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x83\xE4\xF0\x81\xEC", 11);
    db_u32(c, frame_sz);
}
static void c32_epilog(DirectBin *c) {
    db_bytes(c, "\x8D\x65\xF4\x5F\x5E\x5B\x5D\xC3", 8);
}

/* ca32_set_rgb(cr, rgb): [ebp+8]=cr, [ebp+12]=rgb */
static size_t emit_ca32_set_rgb(DirectBin *c, X32FixList *fl) {
    size_t off = c->len;
    c32_prolog(c, 48u);
    db_bytes(c, "\x8B\x45\x08\x89\x04\x24", 6); /* [esp+0]=cr */
    db_bytes(c, "\x8B\x45\x0C\xC1\xE8\x10\x25\xFF\x00\x00\x00\x89\x44\x24\x20", 15);
    c32_fild_esp(c, 32u); c32_fld_ro(c, fl, CD_255); c32_fdivp(c); c32_fstp_esp(c, 4u);
    db_bytes(c, "\x8B\x45\x0C\xC1\xE8\x08\x25\xFF\x00\x00\x00\x89\x44\x24\x20", 15);
    c32_fild_esp(c, 32u); c32_fld_ro(c, fl, CD_255); c32_fdivp(c); c32_fstp_esp(c, 12u);
    db_bytes(c, "\x8B\x45\x0C\x25\xFF\x00\x00\x00\x89\x44\x24\x20", 12);
    c32_fild_esp(c, 32u); c32_fld_ro(c, fl, CD_255); c32_fdivp(c); c32_fstp_esp(c, 20u);
    c32_call(c, fl, CA_SET_SOURCE_RGB);
    c32_epilog(c);
    return off;
}

/* ca32_fill_rect(cr, x:f64, y:f64, w:f64, h:f64, rgb:u32): ebp+8, +12, +20, +28, +36, +44 */
static size_t emit_ca32_fill_rect(DirectBin *c, X32FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    c32_prolog(c, 48u);
    c32_fld_ro(c, fl, CD_0); c32_fld_ebp(c, 28); size_t z1 = c32_fcmp_pop_jbe(c);
    c32_fld_ro(c, fl, CD_0); c32_fld_ebp(c, 36); size_t z2 = c32_fcmp_pop_jbe(c);
    db_bytes(c, "\x8B\x45\x08\x89\x04\x24\x8B\x45\x2C\x89\x44\x24\x04", 13);
    db_call_to(c, fn_rgb);
    db_bytes(c, "\x8B\x45\x08\x89\x04\x24", 6);
    c32_fld_ebp(c, 12); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, 20); c32_fstp_esp(c, 12u);
    c32_fld_ebp(c, 28); c32_fstp_esp(c, 20u);
    c32_fld_ebp(c, 36); c32_fstp_esp(c, 28u);
    c32_call(c, fl, CA_RECTANGLE);
    db_bytes(c, "\x8B\x45\x08\x89\x04\x24", 6);
    c32_call(c, fl, CA_FILL);
    db_patch_here(c, z1); db_patch_here(c, z2);
    c32_epilog(c);
    return off;
}

/* ca32_round_rect(cr, x, y, w, h, r, fill_rgb, brd_rgb, brd_w):
 * ebp+8=cr, +12=x, +20=y, +28=w, +36=h, +44=r, +52=fill, +56=brd, +60=brd_w */
static size_t emit_ca32_round_rect(DirectBin *c, X32FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    c32_prolog(c, 112u); /* locals [ebp-56..-17] (below saved edi@[ebp-12]), call args [esp+0..43] */
    c32_fld_ebp(c, 44); c32_fstp_ebp(c, -56); /* r */
    c32_fld_ebp(c, 28); c32_fld_ro(c, fl, CD_HALF); c32_fmulp(c); c32_fld_ebp(c, -56);
    size_t c1 = c32_fcmp_pop_jbe(c);
    c32_fld_ebp(c, 28); c32_fld_ro(c, fl, CD_HALF); c32_fmulp(c); c32_fstp_ebp(c, -56);
    db_patch_here(c, c1);
    c32_fld_ebp(c, 36); c32_fld_ro(c, fl, CD_HALF); c32_fmulp(c); c32_fld_ebp(c, -56);
    size_t c2 = c32_fcmp_pop_jbe(c);
    c32_fld_ebp(c, 36); c32_fld_ro(c, fl, CD_HALF); c32_fmulp(c); c32_fstp_ebp(c, -56);
    db_patch_here(c, c2);
    c32_fld_ebp(c, 12); c32_fld_ro(c, fl, CD_HALF); c32_faddp(c); c32_fstp_ebp(c, -24); /* bx */
    c32_fld_ebp(c, 20); c32_fld_ro(c, fl, CD_HALF); c32_faddp(c); c32_fstp_ebp(c, -32); /* by */
    c32_fld_ebp(c, 28); c32_fld_ro(c, fl, CD_1); c32_fsubp(c); c32_fstp_ebp(c, -40);    /* bw */
    c32_fld_ebp(c, 36); c32_fld_ro(c, fl, CD_1); c32_fsubp(c); c32_fstp_ebp(c, -48);    /* bh */

    db_bytes(c, "\x8B\x5D\x08\x89\x1C\x24", 6); c32_call(c, fl, CA_NEW_SUB_PATH);
    /* arc 1: (bx+bw-r, by+r, r, -PI/2, 0) */
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, -24); c32_fld_ebp(c, -40); c32_faddp(c); c32_fld_ebp(c, -56); c32_fsubp(c); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, -32); c32_fld_ebp(c, -56); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_fld_ebp(c, -56); c32_fstp_esp(c, 20u);
    c32_st_ro_esp(c, fl, CD_NEG_HALF_PI, 28u); c32_st_ro_esp(c, fl, CD_0, 36u);
    c32_call(c, fl, CA_ARC);
    /* arc 2: (bx+bw-r, by+bh-r, r, 0, PI/2) */
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, -24); c32_fld_ebp(c, -40); c32_faddp(c); c32_fld_ebp(c, -56); c32_fsubp(c); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, -32); c32_fld_ebp(c, -48); c32_faddp(c); c32_fld_ebp(c, -56); c32_fsubp(c); c32_fstp_esp(c, 12u);
    c32_fld_ebp(c, -56); c32_fstp_esp(c, 20u);
    c32_st_ro_esp(c, fl, CD_0, 28u); c32_st_ro_esp(c, fl, CD_HALF_PI, 36u);
    c32_call(c, fl, CA_ARC);
    /* arc 3: (bx+r, by+bh-r, r, PI/2, PI) */
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, -24); c32_fld_ebp(c, -56); c32_faddp(c); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, -32); c32_fld_ebp(c, -48); c32_faddp(c); c32_fld_ebp(c, -56); c32_fsubp(c); c32_fstp_esp(c, 12u);
    c32_fld_ebp(c, -56); c32_fstp_esp(c, 20u);
    c32_st_ro_esp(c, fl, CD_HALF_PI, 28u); c32_st_ro_esp(c, fl, CD_PI, 36u);
    c32_call(c, fl, CA_ARC);
    /* arc 4: (bx+r, by+r, r, PI, 1.5*PI) */
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, -24); c32_fld_ebp(c, -56); c32_faddp(c); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, -32); c32_fld_ebp(c, -56); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_fld_ebp(c, -56); c32_fstp_esp(c, 20u);
    c32_st_ro_esp(c, fl, CD_PI, 28u); c32_st_ro_esp(c, fl, CD_1_5_PI, 36u);
    c32_call(c, fl, CA_ARC);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_CLOSE_PATH);

    db_bytes(c, "\x89\x1C\x24\x8B\x45\x34\x89\x44\x24\x04", 10); db_call_to(c, fn_rgb);
    c32_fld_ro(c, fl, CD_0); c32_fld_ebp(c, 60); size_t nb = c32_fcmp_pop_jbe(c);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_FILL_PRESERVE);
    db_bytes(c, "\x89\x1C\x24\x8B\x45\x38\x89\x44\x24\x04", 10); db_call_to(c, fn_rgb);
    db_bytes(c, "\x89\x1C\x24", 3); c32_fld_ebp(c, 60); c32_fstp_esp(c, 4u); c32_call(c, fl, CA_SET_LINE_WIDTH);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_STROKE);
    size_t re = db_jmp_rel32(c);
    db_patch_here(c, nb);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_FILL);
    db_patch_here(c, re);
    c32_epilog(c);
    return off;
}

/* ca32_checkmark(cr, x, y, rgb): ebp+8, +12, +20, +28 */
static size_t emit_ca32_checkmark(DirectBin *c, X32FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    c32_prolog(c, 32u);
    db_bytes(c, "\x8B\x5D\x08\x89\x1C\x24\x8B\x45\x1C\x89\x44\x24\x04", 13); db_call_to(c, fn_rgb);
    db_bytes(c, "\x89\x1C\x24", 3); c32_st_ro_esp(c, fl, CD_2, 4u); c32_call(c, fl, CA_SET_LINE_WIDTH);
    db_bytes(c, "\x89\x1C\x24\xC7\x44\x24\x04\x01\x00\x00\x00", 11); c32_call(c, fl, CA_SET_LINE_CAP);
    db_bytes(c, "\x89\x1C\x24\xC7\x44\x24\x04\x01\x00\x00\x00", 11); c32_call(c, fl, CA_SET_LINE_JOIN);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, 12); c32_fld_ro(c, fl, CD_4); c32_faddp(c); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, 20); c32_fld_ro(c, fl, CD_9); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_call(c, fl, CA_MOVE_TO);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, 12); c32_fld_ro(c, fl, CD_7_5); c32_faddp(c); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, 20); c32_fld_ro(c, fl, CD_12_8); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_call(c, fl, CA_LINE_TO);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, 12); c32_fld_ro(c, fl, CD_14); c32_faddp(c); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, 20); c32_fld_ro(c, fl, CD_5); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_call(c, fl, CA_LINE_TO);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_STROKE);
    c32_epilog(c);
    return off;
}

/* ca32_draw_text(cr, utf8, x, y, w, h, px, rgb, align):
 * ebp+8=cr, +12=utf8, +16=x, +24=y, +32=w, +40=h, +48=px, +56=rgb, +60=align */
static size_t emit_ca32_draw_text(DirectBin *c, X32FixList *fl, const CairoRoLayout *lay, size_t fn_rgb) {
    size_t off = c->len;
    c32_prolog(c, 640u); /* [ebp-512..-12] line, [ebp-560..-513] extents, [ebp-568] ly, [esp+0..47] args */
    db_bytes(c, "\x8B\x5D\x08\x8B\x75\x0C\x85\xF6", 8); size_t tnil = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\x3E\x00", 3); size_t temp = db_jcc_rel32(c, 0x84);
    c32_fld_ro(c, fl, CD_0); c32_fld_ebp(c, 32); size_t tzw = c32_fcmp_pop_jbe(c);
    c32_fld_ro(c, fl, CD_0); c32_fld_ebp(c, 40); size_t tzh = c32_fcmp_pop_jbe(c);

    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_SAVE);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fld_ebp(c, 16); c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, 24); c32_fstp_esp(c, 12u);
    c32_fld_ebp(c, 32); c32_fstp_esp(c, 20u);
    c32_fld_ebp(c, 40); c32_fstp_esp(c, 28u);
    c32_call(c, fl, CA_RECTANGLE);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_CLIP);
    db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_sans);
    db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00\xC7\x44\x24\x0C\x00\x00\x00\x00", 20);
    c32_call(c, fl, CA_SELECT_FONT_FACE);
    db_bytes(c, "\x89\x1C\x24", 3); c32_fld_ebp(c, 48); c32_fstp_esp(c, 4u);
    c32_call(c, fl, CA_SET_FONT_SIZE);
    db_bytes(c, "\x89\x1C\x24\x8B\x45\x38\x89\x44\x24\x04", 10); db_call_to(c, fn_rgb);

    db_bytes(c, "\x83\x7D\x3C\x02", 4); size_t nml = db_jcc_rel32(c, 0x85);
    c32_fld_ebp(c, 24); c32_fld_ebp(c, 48); c32_faddp(c); c32_fld_ro(c, fl, CD_1); c32_faddp(c); c32_fstp_ebp(c, -568);
    size_t ml_lp = c->len;
    db_bytes(c, "\x80\x3E\x00", 3); size_t mld1 = db_jcc_rel32(c, 0x84);
    c32_fld_ebp(c, 24); c32_fld_ebp(c, 40); c32_faddp(c); c32_fld_ebp(c, 48); c32_faddp(c);
    c32_fld_ebp(c, -568); db_bytes(c, "\xDF\xF1\xDD\xD8", 4); size_t mld2 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x31\xC9\x8D\xBD", 4); db_u32(c, (uint32_t)-524);
    size_t mc_lp = c->len;
    db_bytes(c, "\x8A\x04\x0E\x84\xC0", 5); size_t me1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x3C\x0A", 2); size_t me2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t me3 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x04\x0F\x41", 4); db_jmp_to(c, mc_lp);
    db_patch_here(c, me1); db_patch_here(c, me2); db_patch_here(c, me3);
    db_bytes(c, "\xC6\x04\x0F\x00\x01\xCE\x80\x3E\x0A", 9); size_t mnn = db_jcc_rel32(c, 0x85); db_u8(c, 0x46u);
    db_patch_here(c, mnn);
    db_bytes(c, "\x89\x1C\x24", 3); c32_fld_ebp(c, 16); c32_fstp_esp(c, 4u); c32_fld_ebp(c, -568); c32_fstp_esp(c, 12u);
    c32_call(c, fl, CA_MOVE_TO);
    db_bytes(c, "\x89\x1C\x24\x89\x7C\x24\x04", 7); c32_call(c, fl, CA_SHOW_TEXT);
    c32_fld_ebp(c, -568); c32_fld_ebp(c, 48); c32_faddp(c); c32_fld_ro(c, fl, CD_4); c32_faddp(c); c32_fstp_ebp(c, -568);
    db_jmp_to(c, ml_lp);
    db_patch_here(c, mld1); db_patch_here(c, mld2);
    size_t mle = db_jmp_rel32(c);

    /* Single line (align=0 left, align=1 center) — extents at [ebp-580..-533] (48B) */
    db_patch_here(c, nml);
    db_bytes(c, "\x31\xC0", 2);
    for (int z = 0; z < 12; z++) { db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)(-580 + z * 4)); }
    db_bytes(c, "\x89\x1C\x24\x89\x74\x24\x04\x8D\x85", 9); db_u32(c, (uint32_t)-580);
    db_bytes(c, "\x89\x44\x24\x08", 4);
    c32_call(c, fl, CA_TEXT_EXTENTS);
    c32_fld_ebp(c, 16);
    db_bytes(c, "\x83\x7D\x3C\x01", 4); size_t all = db_jcc_rel32(c, 0x85);
    c32_fld_ebp(c, 32); c32_fld_ebp(c, -580 + 16); c32_fsubp(c); c32_fld_ro(c, fl, CD_HALF); c32_fmulp(c);
    c32_faddp(c); c32_fld_ebp(c, -580); c32_fsubp(c);
    db_patch_here(c, all);
    c32_fstp_esp(c, 4u);
    c32_fld_ebp(c, 24);
    c32_fld_ebp(c, 40); c32_fld_ebp(c, -580 + 24); c32_faddp(c); c32_fld_ro(c, fl, CD_HALF); c32_fmulp(c);
    c32_faddp(c);
    c32_fld_ebp(c, -580 + 24); c32_fld_ebp(c, -580 + 8); c32_faddp(c); c32_fsubp(c);
    c32_fstp_esp(c, 12u);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_MOVE_TO);
    db_bytes(c, "\x89\x1C\x24\x89\x74\x24\x04", 7); c32_call(c, fl, CA_SHOW_TEXT);

    db_patch_here(c, mle);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_RESTORE);
    db_patch_here(c, tnil); db_patch_here(c, temp); db_patch_here(c, tzw); db_patch_here(c, tzh);
    c32_epilog(c);
    return off;
}

static size_t emit_ca32_paint(
    DirectBin *c, X32FixList *fl, const DirectUiLayout *ul,
    size_t fn_rgb, size_t fn_frect, size_t fn_rrect, size_t fn_chk, size_t fn_txt
) {
    uint32_t bg_rgb  = ul->dark ? CZ_UI_BG_DARK     : CZ_UI_BG_LIGHT;
    uint32_t btn_rgb = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc_rgb = CZ_UI_ACCENT;

    /* ca_state (36B on i386): [+0] dpy, [+4] win, [+8] surf, [+12] cr, [+16] w, [+20] h, [+24] focus, [+28] active, [+32] wm_del */
    size_t off = c->len;
    c32_prolog(c, 96u);
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_STATE);
    db_bytes(c, "\x8B\x58\x0C\x85\xDB", 5); size_t no_cr = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_PUSH_GROUP);
    db_bytes(c, "\x89\x1C\x24\xC7\x44\x24\x04\x00\x00\x00\x00", 11); c32_call(c, fl, CA_SET_ANTIALIAS);
    /* Clear background */
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_ro_esp(c, fl, CD_0, 4u); c32_st_ro_esp(c, fl, CD_0, 12u);
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_STATE);
    db_bytes(c, "\xDB\x40\x10", 3); c32_fstp_esp(c, 20u);
    db_bytes(c, "\xDB\x40\x14", 3); c32_fstp_esp(c, 28u);
    db_bytes(c, "\xC7\x44\x24\x24", 4); db_u32(c, bg_rgb);
    db_call_to(c, fn_frect);

    c32_mov_reg_sym(c, fl, 6u, X32S_UI_NODES); /* esi = node */
    c32_mov_reg_sym(c, fl, 7u, X32S_UI_TEXTS); /* edi = text */
    db_bytes(c, "\xC7\x45\xE8\x00\x00\x00\x00", 7); /* [ebp-24] = idx */
    size_t plp = c->len;
    db_bytes(c, "\x81\x7D\xE8", 3); db_u32(c, ul->count); size_t pdone = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8B\x06", 2);
    db_bytes(c, "\x83\xF8\x03", 3); size_t plbl = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x04", 3); size_t pbtn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0A", 3); size_t ptab = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3); size_t pinp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x09", 3); size_t pta  = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0B", 3); size_t plst = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3); size_t pchk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x07", 3); size_t pprg = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x08", 3); size_t psld = db_jcc_rel32(c, 0x84);
    size_t pn1 = db_jmp_rel32(c);

    /* LABEL (3) */
    db_patch_here(c, plbl);
    db_bytes(c, "\x89\x1C\x24\x89\x7C\x24\x04", 7);
    c32_st_node_esp(c, 8, 8u); c32_st_node_esp(c, 12, 16u); c32_st_node_esp(c, 16, 24u); c32_st_node_esp(c, 20, 32u);
    c32_st_ro_esp(c, fl, CD_13, 40u);
    db_bytes(c, "\x8B\x46\x18\x89\x44\x24\x30\xC7\x44\x24\x34\x00\x00\x00\x00", 15);
    db_call_to(c, fn_txt); size_t pn2 = db_jmp_rel32(c);

    /* BUTTON (4) */
    db_patch_here(c, pbtn);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u); c32_st_node_esp(c, 12, 12u); c32_st_node_esp(c, 16, 20u); c32_st_node_esp(c, 20, 28u);
    c32_st_ro_esp(c, fl, CD_6, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, btn_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, brd_rgb);
    c32_st_ro_esp(c, fl, CD_1, 52u);
    db_call_to(c, fn_rrect);
    db_bytes(c, "\x89\x1C\x24\x89\x7C\x24\x04", 7);
    c32_st_node_esp(c, 8, 8u); c32_st_node_esp(c, 12, 16u); c32_st_node_esp(c, 16, 24u); c32_st_node_esp(c, 20, 32u);
    c32_st_ro_esp(c, fl, CD_13, 40u);
    db_bytes(c, "\x8B\x46\x18\x89\x44\x24\x30\xC7\x44\x24\x34\x01\x00\x00\x00", 15);
    db_call_to(c, fn_txt); size_t pn3 = db_jmp_rel32(c);

    /* TAB (10) */
    db_patch_here(c, ptab);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u); c32_st_node_esp(c, 12, 12u); c32_st_node_esp(c, 16, 20u); c32_st_node_esp(c, 20, 28u);
    c32_st_ro_esp(c, fl, CD_5, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, btn_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, brd_rgb);
    c32_st_ro_esp(c, fl, CD_1, 52u);
    db_call_to(c, fn_rrect);
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);
    size_t tcl = c->len;
    db_bytes(c, "\x8A\x14\x07\x84\xD2", 5); size_t tce = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t tcp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t tcn = db_jcc_rel32(c, 0x85);
    db_patch_here(c, tcp); db_u8(c, 0x41u);
    db_patch_here(c, tcn); db_bytes(c, "\x40\x3D\xFF\x00\x00\x00", 6);
    db_bytes(c, "\x0F\x82", 2); db_u32(c, (uint32_t)((int32_t)tcl - (int32_t)(c->len + 4u)));
    db_patch_here(c, tce);
    db_bytes(c, "\x8B\x46\x10\x31\xD2\xF7\xF1\x89\x45\xE0", 10); /* [ebp-32] = seg */
    db_bytes(c, "\x8B\x46\x1C\x85\xC0", 5); size_t tbg = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, tbg); db_bytes(c, "\x39\xC8", 2); size_t tbl = db_jcc_rel32(c, 0x8C); db_bytes(c, "\x8D\x41\xFF", 3);
    db_patch_here(c, tbl); db_bytes(c, "\x0F\xAF\x45\xE0\x03\x46\x08\x89\x45\xDC", 10);
    db_bytes(c, "\x8B\x46\x0C\x03\x46\x14\x83\xE8\x03\x89\x45\xD8", 12);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fild_ebp(c, -36); c32_fstp_esp(c, 4u);
    c32_fild_ebp(c, -40); c32_fstp_esp(c, 12u);
    c32_fild_ebp(c, -32); c32_fstp_esp(c, 20u);
    c32_st_ro_esp(c, fl, CD_3, 28u);
    db_bytes(c, "\xC7\x44\x24\x24", 4); db_u32(c, acc_rgb);
    db_call_to(c, fn_frect);
    db_bytes(c, "\x89\x1C\x24\x89\x7C\x24\x04", 7);
    c32_st_node_esp(c, 8, 8u); c32_st_node_esp(c, 12, 16u); c32_st_node_esp(c, 16, 24u); c32_st_node_esp(c, 20, 32u);
    c32_st_ro_esp(c, fl, CD_13, 40u);
    db_bytes(c, "\x8B\x46\x18\x89\x44\x24\x30\xC7\x44\x24\x34\x01\x00\x00\x00", 15);
    db_call_to(c, fn_txt); size_t pn4 = db_jmp_rel32(c);

    /* INPUT (5) / TEXTAREA (9) / LIST (11) */
    db_patch_here(c, pinp); db_patch_here(c, pta); db_patch_here(c, plst);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u); c32_st_node_esp(c, 12, 12u); c32_st_node_esp(c, 16, 20u); c32_st_node_esp(c, 20, 28u);
    c32_st_ro_esp(c, fl, CD_5, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, inp_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, brd_rgb);
    c32_st_ro_esp(c, fl, CD_1, 52u);
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_STATE);
    db_bytes(c, "\x8B\x40\x18\x3B\x45\xE8", 6); size_t nf = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, acc_rgb);
    c32_st_ro_esp(c, fl, CD_1_5, 52u);
    db_patch_here(c, nf); db_call_to(c, fn_rrect);
    db_bytes(c, "\x83\x3E\x0B", 3); size_t nl = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8B\x46\x1C\x85\xC0", 5); size_t lg = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, lg);
    db_bytes(c, "\x6B\xC0\x14\x8B\x4E\x14\x83\xE9\x14\x39\xC8", 11); size_t lo = db_jcc_rel32(c, 0x8E); db_bytes(c, "\x89\xC8", 2);
    db_patch_here(c, lo);
    db_bytes(c, "\x03\x46\x0C\x83\xC0\x02\x89\x45\xDC\x8B\x46\x08\x83\xC0\x02\x89\x45\xD8", 18);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fild_ebp(c, -40); c32_fstp_esp(c, 4u);
    c32_fild_ebp(c, -36); c32_fstp_esp(c, 12u);
    c32_st_ro_esp(c, fl, CD_4, 20u); c32_st_ro_esp(c, fl, CD_18, 28u);
    db_bytes(c, "\xC7\x44\x24\x24", 4); db_u32(c, acc_rgb);
    db_call_to(c, fn_frect);
    db_patch_here(c, nl);
    db_bytes(c, "\x89\x1C\x24\x89\x7C\x24\x04", 7);
    c32_fild_node(c, 8); c32_fld_ro(c, fl, CD_10); c32_faddp(c); c32_fstp_esp(c, 8u);
    c32_fild_node(c, 12);
    db_bytes(c, "\x83\x3E\x05", 3); size_t iy = db_jcc_rel32(c, 0x84); c32_fld_ro(c, fl, CD_5); c32_faddp(c);
    db_patch_here(c, iy); c32_fstp_esp(c, 16u);
    c32_fild_node(c, 16); c32_fld_ro(c, fl, CD_10); c32_fsubp(c); c32_fstp_esp(c, 24u);
    c32_st_node_esp(c, 20, 32u);
    c32_st_ro_esp(c, fl, CD_13, 40u);
    db_bytes(c, "\x8B\x46\x18\x89\x44\x24\x30\xC7\x44\x24\x34\x00\x00\x00\x00", 15);
    db_bytes(c, "\x83\x3E\x05", 3); size_t ia = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC7\x44\x24\x34\x02\x00\x00\x00", 8);
    db_patch_here(c, ia); db_call_to(c, fn_txt); size_t pn5 = db_jmp_rel32(c);

    /* CHECKBOX (6) */
    db_patch_here(c, pchk);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u);
    c32_fild_node(c, 12); c32_fld_ro(c, fl, CD_3); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_st_ro_esp(c, fl, CD_18, 20u); c32_st_ro_esp(c, fl, CD_18, 28u); c32_st_ro_esp(c, fl, CD_4, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, btn_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, brd_rgb);
    c32_st_ro_esp(c, fl, CD_1, 52u);
    db_bytes(c, "\xF6\x46\x1C\x01", 4); size_t cku1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, acc_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, acc_rgb);
    db_patch_here(c, cku1); db_call_to(c, fn_rrect);
    db_bytes(c, "\xF6\x46\x1C\x01", 4); size_t cku2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u);
    c32_fild_node(c, 12); c32_fld_ro(c, fl, CD_3); c32_faddp(c); c32_fstp_esp(c, 12u);
    db_bytes(c, "\xC7\x44\x24\x14", 4); db_u32(c, CZ_UI_ACCENT_TEXT);
    db_call_to(c, fn_chk);
    db_patch_here(c, cku2);
    db_bytes(c, "\x89\x1C\x24\x89\x7C\x24\x04", 7);
    c32_fild_node(c, 8); c32_fld_ro(c, fl, CD_26); c32_faddp(c); c32_fstp_esp(c, 8u);
    c32_st_node_esp(c, 12, 16u);
    c32_fild_node(c, 16); c32_fld_ro(c, fl, CD_26); c32_fsubp(c); c32_fstp_esp(c, 24u);
    c32_st_node_esp(c, 20, 32u);
    c32_st_ro_esp(c, fl, CD_13, 40u);
    db_bytes(c, "\x8B\x46\x18\x89\x44\x24\x30\xC7\x44\x24\x34\x00\x00\x00\x00", 15);
    db_call_to(c, fn_txt); size_t pn6 = db_jmp_rel32(c);

    /* PROGRESS (7) */
    db_patch_here(c, pprg);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u);
    c32_fild_node(c, 12); c32_fld_ro(c, fl, CD_5); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_st_node_esp(c, 16, 20u); c32_st_ro_esp(c, fl, CD_12, 28u); c32_st_ro_esp(c, fl, CD_5, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, btn_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, brd_rgb);
    c32_st_ro_esp(c, fl, CD_0, 52u); db_call_to(c, fn_rrect);
    db_bytes(c, "\x8B\x46\x10\x0F\xAF\x46\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1\x85\xC0", 18);
    size_t pz = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x89\x45\xE0\x89\x1C\x24", 6);
    c32_st_node_esp(c, 8, 4u);
    c32_fild_node(c, 12); c32_fld_ro(c, fl, CD_5); c32_faddp(c); c32_fstp_esp(c, 12u);
    c32_fild_ebp(c, -32); c32_fstp_esp(c, 20u);
    c32_st_ro_esp(c, fl, CD_12, 28u); c32_st_ro_esp(c, fl, CD_5, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, acc_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, acc_rgb);
    c32_st_ro_esp(c, fl, CD_0, 52u); db_call_to(c, fn_rrect);
    db_patch_here(c, pz); size_t pn7 = db_jmp_rel32(c);

    /* SLIDER (8) */
    db_patch_here(c, psld);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u);
    db_bytes(c, "\x8B\x46\x0C\x83\xC0\x0B\x89\x45\xDC", 9); c32_fild_ebp(c, -36); c32_fstp_esp(c, 12u);
    c32_st_node_esp(c, 16, 20u); c32_st_ro_esp(c, fl, CD_6, 28u); c32_st_ro_esp(c, fl, CD_3, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, btn_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, brd_rgb);
    c32_st_ro_esp(c, fl, CD_0, 52u); db_call_to(c, fn_rrect);
    db_bytes(c, "\x8B\x46\x10\x0F\xAF\x46\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1\x89\x45\xE0", 19); /* [ebp-32] = knob_dx */
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_st_node_esp(c, 8, 4u);
    c32_fild_ebp(c, -36); c32_fstp_esp(c, 12u);
    c32_fild_ebp(c, -32); c32_fstp_esp(c, 20u);
    c32_st_ro_esp(c, fl, CD_6, 28u); c32_st_ro_esp(c, fl, CD_3, 36u);
    db_bytes(c, "\xC7\x44\x24\x2C", 4); db_u32(c, acc_rgb);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, acc_rgb);
    c32_st_ro_esp(c, fl, CD_0, 52u); db_call_to(c, fn_rrect);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_NEW_SUB_PATH);
    db_bytes(c, "\x8B\x46\x08\x03\x45\xE0\x89\x45\xD8\x8B\x46\x0C\x83\xC0\x0E\x89\x45\xDC", 18);
    db_bytes(c, "\x89\x1C\x24", 3);
    c32_fild_ebp(c, -40); c32_fstp_esp(c, 4u);
    c32_fild_ebp(c, -36); c32_fstp_esp(c, 12u);
    c32_st_ro_esp(c, fl, CD_8, 20u); c32_st_ro_esp(c, fl, CD_0, 28u); c32_st_ro_esp(c, fl, CD_2_PI, 36u);
    c32_call(c, fl, CA_ARC);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_CLOSE_PATH);
    db_bytes(c, "\x89\x1C\x24\xC7\x44\x24\x04", 7); db_u32(c, CZ_UI_ACCENT_TEXT); db_call_to(c, fn_rgb);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_FILL_PRESERVE);
    db_bytes(c, "\x89\x1C\x24\xC7\x44\x24\x04", 7); db_u32(c, acc_rgb); db_call_to(c, fn_rgb);
    db_bytes(c, "\x89\x1C\x24", 3); c32_st_ro_esp(c, fl, CD_2, 4u); c32_call(c, fl, CA_SET_LINE_WIDTH);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_STROKE);

    db_patch_here(c, pn1); db_patch_here(c, pn2); db_patch_here(c, pn3);
    db_patch_here(c, pn4); db_patch_here(c, pn5); db_patch_here(c, pn6); db_patch_here(c, pn7);
    db_bytes(c, "\x83\xC6\x20\x81\xC7\x00\x02\x00\x00\xFF\x45\xE8", 12);
    db_jmp_to(c, plp);

    db_patch_here(c, pdone);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_POP_GROUP_TO_SRC);
    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CA_PAINT);
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_STATE);
    db_bytes(c, "\x8B\x48\x08\x89\x0C\x24", 6); c32_call(c, fl, CA_SURF_FLUSH);
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_STATE);
    db_bytes(c, "\x8B\x08\x89\x0C\x24", 5); c32_call(c, fl, CX_FLUSH);
    db_patch_here(c, no_cr);
    c32_epilog(c);
    return off;
}

/* ca32_load_syms(handle, sym_table, count, dst_ptrs) -> eax=1/0 */
static size_t emit_ca32_load_syms(DirectBin *c, X32FixList *fl) {
    size_t off = c->len;
    c32_prolog(c, 32u);
    db_bytes(c, "\x8B\x75\x0C\x8B\x7D\x14\x31\xDB", 8); /* esi=symp, edi=dst, ebx=0 */
    size_t lp = c->len;
    db_bytes(c, "\x3B\x5D\x10", 3); size_t done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8B\x45\x08\x89\x04\x24\x89\x74\x24\x04\xE8", 11);
    x32_fix_push(fl, X32F_CALL_DLSYM, c->len, 0, 0); db_u32(c, 0u);
    db_bytes(c, "\x85\xC0", 2); size_t fail = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\x04\x9F", 3);
    size_t adv = c->len;
    db_bytes(c, "\xAC\x84\xC0", 3);
    db_bytes(c, "\x0F\x85", 2); db_u32(c, (uint32_t)((int32_t)adv - (int32_t)(c->len + 4u)));
    db_u8(c, 0x43u); db_jmp_to(c, lp);
    db_patch_here(c, done); db_bytes(c, "\xB8\x01\x00\x00\x00", 5); size_t re = db_jmp_rel32(c);
    db_patch_here(c, fail); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, re);
    c32_epilog(c);
    return off;
}

void e32_emit_lx_cairo_ui_stubs(
    DirectBin *c, X32FixList *fl, const DirectUiLayout *ul,
    const CairoRoLayout *lay, uint32_t ui_mode,
    size_t wire_run_off, size_t wire_mark_dirty_off,
    size_t *cairo_run_off_out, size_t *cairo_mark_dirty_off_out
) {
    uint32_t bg_rgb = ul->dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;
    size_t fn_rgb   = emit_ca32_set_rgb(c, fl);
    size_t fn_frect = emit_ca32_fill_rect(c, fl, fn_rgb);
    size_t fn_rrect = emit_ca32_round_rect(c, fl, fn_rgb);
    size_t fn_chk   = emit_ca32_checkmark(c, fl, fn_rgb);
    size_t fn_txt   = emit_ca32_draw_text(c, fl, lay, fn_rgb);
    size_t fn_paint = emit_ca32_paint(c, fl, ul, fn_rgb, fn_frect, fn_rrect, fn_chk, fn_txt);
    size_t fn_ldsym = emit_ca32_load_syms(c, fl);

    *cairo_mark_dirty_off_out = c->len;
    if (ui_mode == 2u) {
        c32_mov_reg_sym(c, fl, 0u, X32S_CA_STATE);
        db_bytes(c, "\x83\x78\x1C\x00", 4);
        size_t uw = db_jcc_rel32(c, 0x84);
        db_jmp_to(c, fn_paint);
        db_patch_here(c, uw);
        db_jmp_to(c, wire_mark_dirty_off);
    } else {
        db_jmp_to(c, fn_paint);
    }

    *cairo_run_off_out = c->len;
    /* Frame: [ebp-108..-13]=XEvent(96B), [ebp-128..-113]=keybuf(16B), [ebp-132]=keysym, [ebp-140]=pollfd, [ebp-144]=scr, [ebp-148]=root, [ebp-152]=vis, [ebp-156]=mx, [ebp-160]=my; call args at [esp+0..47] */
    c32_prolog(c, 224u);
    c32_mov_reg_ro(c, fl, 0u, lay->off_libx11);
    db_bytes(c, "\x89\x04\x24\xC7\x44\x24\x04\x01\x00\x00\x00\xE8", 12);
    x32_fix_push(fl, X32F_CALL_DLOPEN, c->len, 0, 0); db_u32(c, 0u);
    db_bytes(c, "\x85\xC0", 2); size_t df1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\xC6", 2); /* esi = hx11 */

    c32_mov_reg_ro(c, fl, 0u, lay->off_libcairo);
    db_bytes(c, "\x89\x04\x24\xC7\x44\x24\x04\x01\x00\x00\x00\xE8", 12);
    x32_fix_push(fl, X32F_CALL_DLOPEN, c->len, 0, 0); db_u32(c, 0u);
    db_bytes(c, "\x85\xC0", 2); size_t df2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\xC7", 2); /* edi = hcairo */

    db_bytes(c, "\x89\x34\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_x11_syms);
    db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08", 8); db_u32(c, lay->x11_sym_count);
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_PTRS); db_bytes(c, "\x89\x44\x24\x0C", 4);
    db_call_to(c, fn_ldsym); db_bytes(c, "\x85\xC0", 2); size_t df3 = db_jcc_rel32(c, 0x84);

    db_bytes(c, "\x89\x3C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_cairo_syms);
    db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08", 8); db_u32(c, lay->cairo_sym_count);
    c32_mov_reg_sym(c, fl, 0u, X32S_CA_PTRS);
    db_bytes(c, "\x05", 1); db_u32(c, lay->x11_sym_count * 4u); db_bytes(c, "\x89\x44\x24\x0C", 4);
    db_call_to(c, fn_ldsym); db_bytes(c, "\x85\xC0", 2); size_t df4 = db_jcc_rel32(c, 0x84);

    db_bytes(c, "\xC7\x04\x24\x00\x00\x00\x00", 7); c32_call(c, fl, CX_OPEN_DISPLAY);
    db_bytes(c, "\x85\xC0", 2); size_t df5 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\xC3", 2); /* ebx = dpy */
    c32_mov_reg_sym(c, fl, 6u, X32S_CA_STATE); /* esi = state */
    db_bytes(c, "\x89\x1E", 2);

    db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CX_DEFAULT_SCREEN); db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x89\x1C\x24\x89\x44\x24\x04", 7); c32_call(c, fl, CX_ROOT_WINDOW); db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-148);
    db_bytes(c, "\x89\x1C\x24\x8B\x85", 5); db_u32(c, (uint32_t)-144); db_bytes(c, "\x89\x44\x24\x04", 4);
    c32_call(c, fl, CX_DEFAULT_VISUAL); db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-152);

    /* XCreateSimpleWindow(dpy, root, 0, 0, w, h, 0, 0, bg_rgb) */
    db_bytes(c, "\x89\x1C\x24\x8B\x85", 5); db_u32(c, (uint32_t)-148); db_bytes(c, "\x89\x44\x24\x04", 4);
    db_bytes(c, "\xC7\x44\x24\x08\x00\x00\x00\x00\xC7\x44\x24\x0C\x00\x00\x00\x00", 16);
    db_bytes(c, "\xC7\x44\x24\x10", 4); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\xC7\x44\x24\x14", 4); db_u32(c, (uint32_t)ul->height);
    db_bytes(c, "\xC7\x44\x24\x18\x00\x00\x00\x00\xC7\x44\x24\x1C\x00\x00\x00\x00", 16);
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, bg_rgb);
    c32_call(c, fl, CX_CREATE_SIMPLE_WIN); db_bytes(c, "\x89\x46\x04", 3);

    db_bytes(c, "\x89\x1C\x24\x89\x44\x24\x04\xC7\x44\x24\x08\x4D\x80\x02\x00", 15);
    c32_call(c, fl, CX_SELECT_INPUT);

    db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_wm_del);
    db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
    c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x46\x20", 3); /* wm_del @ +32 */
    db_bytes(c, "\x89\x1C\x24\x8B\x46\x04\x89\x44\x24\x04\x8D\x46\x20\x89\x44\x24\x08\xC7\x44\x24\x0C\x01\x00\x00\x00", 25);
    c32_call(c, fl, CX_SET_WM_PROTOCOLS);

    db_bytes(c, "\x89\x1C\x24\x8B\x46\x04\x89\x44\x24\x04", 10); c32_mov_reg_ro(c, fl, 0u, lay->off_title);
    db_bytes(c, "\x89\x44\x24\x08", 4); c32_call(c, fl, CX_STORE_NAME);

    /* _NET_WM_ICON (32x32 ARGB CARDINAL[], 32-bit longs on ILP32) */
    db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_net_wm_icon);
    db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
    c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x45\xE0", 3);
    db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_cardinal);
    db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
    c32_call(c, fl, CX_INTERN_ATOM);
    db_bytes(c, "\x89\x1C\x24\x8B\x4E\x04\x89\x4C\x24\x04\x8B\x4D\xE0\x89\x4C\x24\x08\x89\x44\x24\x0C", 21);
    db_bytes(c, "\xC7\x44\x24\x10\x20\x00\x00\x00\xC7\x44\x24\x14\x00\x00\x00\x00", 16);
    c32_mov_reg_ro(c, fl, 0u, lay->off_icon_data32);
    db_bytes(c, "\x89\x44\x24\x18\xC7\x44\x24\x1C", 8); db_u32(c, 2u + 32u * 32u);
    c32_call(c, fl, CX_CHANGE_PROPERTY);

    /* Apply window chrome hints (_MOTIF_WM_HINTS, WM_NORMAL_HINTS, _NET_WM_WINDOW_TYPE, _NET_WM_STATE_ABOVE) */
    {
        unsigned int wf = cz_win_effective_flags(ul->win_flags);
        unsigned int st = cz_win_get_style(wf);
        if (wf != CZ_WF_DEFAULT) {
            db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_motif_atom);
            db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
            c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x45\xE0", 3);
            db_bytes(c, "\x89\x1C\x24\x8B\x4E\x04\x89\x4C\x24\x04\x8B\x4D\xE0\x89\x4C\x24\x08\x89\x4C\x24\x0C", 21);
            db_bytes(c, "\xC7\x44\x24\x10\x20\x00\x00\x00\xC7\x44\x24\x14\x00\x00\x00\x00", 16);
            c32_mov_reg_ro(c, fl, 0u, lay->off_motif_data32);
            db_bytes(c, "\x89\x44\x24\x18\xC7\x44\x24\x1C\x05\x00\x00\x00", 12);
            c32_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (!(wf & CZ_WF_RESIZE)) {
            db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_wm_normal_hints);
            db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
            c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x45\xE0", 3);
            db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_wm_size_hints);
            db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
            c32_call(c, fl, CX_INTERN_ATOM);
            db_bytes(c, "\x89\x1C\x24\x8B\x4E\x04\x89\x4C\x24\x04\x8B\x4D\xE0\x89\x4C\x24\x08\x89\x44\x24\x0C", 21);
            db_bytes(c, "\xC7\x44\x24\x10\x20\x00\x00\x00\xC7\x44\x24\x14\x00\x00\x00\x00", 16);
            c32_mov_reg_ro(c, fl, 0u, lay->off_size_data32);
            db_bytes(c, "\x89\x44\x24\x18\xC7\x44\x24\x1C\x12\x00\x00\x00", 12);
            c32_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (st == CZ_WIN_STYLE_FIXED_DIALOG || st == CZ_WIN_STYLE_DIALOG || st == CZ_WIN_STYLE_RESIZE_DIALOG || st == CZ_WIN_STYLE_TOOL) {
            db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_win_type);
            db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
            c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x45\xE0", 3);
            db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_win_type_val);
            db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
            c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x45\xE4", 3);
            db_bytes(c, "\x89\x1C\x24\x8B\x4E\x04\x89\x4C\x24\x04\x8B\x4D\xE0\x89\x4C\x24\x08", 17);
            db_bytes(c, "\xC7\x44\x24\x0C\x04\x00\x00\x00\xC7\x44\x24\x10\x20\x00\x00\x00\xC7\x44\x24\x14\x00\x00\x00\x00", 24);
            db_bytes(c, "\x8D\x45\xE4\x89\x44\x24\x18\xC7\x44\x24\x1C\x01\x00\x00\x00", 15);
            c32_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (wf & CZ_WF_TOPMOST) {
            db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_win_state);
            db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
            c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x45\xE0", 3);
            db_bytes(c, "\x89\x1C\x24", 3); c32_mov_reg_ro(c, fl, 0u, lay->off_win_state_above);
            db_bytes(c, "\x89\x44\x24\x04\xC7\x44\x24\x08\x00\x00\x00\x00", 12);
            c32_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x89\x45\xE4", 3);
            db_bytes(c, "\x89\x1C\x24\x8B\x4E\x04\x89\x4C\x24\x04\x8B\x4D\xE0\x89\x4C\x24\x08", 17);
            db_bytes(c, "\xC7\x44\x24\x0C\x04\x00\x00\x00\xC7\x44\x24\x10\x20\x00\x00\x00\xC7\x44\x24\x14\x00\x00\x00\x00", 24);
            db_bytes(c, "\x8D\x45\xE4\x89\x44\x24\x18\xC7\x44\x24\x1C\x01\x00\x00\x00", 15);
            c32_call(c, fl, CX_CHANGE_PROPERTY);
        }
    }

    /* Unpack ui_init_strs -> ui_texts[i * 512] */
    c32_mov_reg_sym(c, fl, 0u, X32S_UI_INIT_STRS);
    c32_mov_reg_sym(c, fl, 7u, X32S_UI_TEXTS);
    db_bytes(c, "\xC7\x45\xE4\x00\x00\x00\x00", 7); /* [ebp-28] = idx */
    size_t uo = c->len;
    db_bytes(c, "\x81\x7D\xE4", 3); db_u32(c, ul->count); size_t ud = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x31\xC9", 2);
    size_t ui = c->len;
    db_bytes(c, "\x8A\x10\x40\x84\xD2", 5); size_t uz = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t us = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x14\x0F\x41", 4); db_patch_here(c, us); db_jmp_to(c, ui);
    db_patch_here(c, uz); db_bytes(c, "\xC6\x04\x0F\x00\x81\xC7\x00\x02\x00\x00\xFF\x45\xE4", 13); db_jmp_to(c, uo);
    db_patch_here(c, ud);

    db_bytes(c, "\xC7\x46\x10", 3); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\xC7\x46\x14", 3); db_u32(c, (uint32_t)ul->height);
    db_bytes(c, "\xC7\x46\x18\xFF\xFF\xFF\xFF\xC7\x46\x1C\x01\x00\x00\x00", 14);

    if (ul->load_fn_idx >= 0) {
        db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)ul->load_fn_idx); db_u32(c, 0u);
    }

    db_bytes(c, "\x89\x1C\x24\x8B\x46\x04\x89\x44\x24\x04", 10); c32_call(c, fl, CX_MAP_WINDOW);
    db_bytes(c, "\x89\x1C\x24\x8B\x46\x04\x89\x44\x24\x04\x8B\x85", 12); db_u32(c, (uint32_t)-152);
    db_bytes(c, "\x89\x44\x24\x08\xC7\x44\x24\x0C", 8); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\xC7\x44\x24\x10", 4); db_u32(c, (uint32_t)ul->height);
    c32_call(c, fl, CA_XLIB_SURF_CREATE); db_bytes(c, "\x89\x46\x08\x89\x04\x24", 6);
    c32_call(c, fl, CA_CREATE); db_bytes(c, "\x89\x46\x0C", 3);
    db_call_to(c, fn_paint);

    /* Event loop */
    size_t evl = c->len;
    size_t pt_err = 0;
    if (ul->timer_fn_idx >= 0) {
        db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CX_PENDING);
        db_bytes(c, "\x85\xC0", 2); size_t hev = db_jcc_rel32(c, 0x85);
        db_bytes(c, "\x89\x1C\x24", 3); c32_call(c, fl, CX_CONN_NUMBER);
        db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-140);
        db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-136); db_u32(c, 1u);
        db_bytes(c, "\x8D\x9D", 2); db_u32(c, (uint32_t)-140);
        db_bytes(c, "\xB9\x01\x00\x00\x00\xBA", 6); db_u32(c, (uint32_t)ul->tick_ms);
        db_bytes(c, "\xB8\xA8\x00\x00\x00\xCD\x80", 7); /* SYS_poll (168) */
        db_bytes(c, "\x8B\x1E", 2); /* reload dpy into ebx! */
        db_bytes(c, "\x85\xC0", 2); size_t pnz = db_jcc_rel32(c, 0x85);
        db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)ul->timer_fn_idx); db_u32(c, 0u);
        db_jmp_to(c, evl);
        db_patch_here(c, pnz); db_bytes(c, "\x85\xC0", 2); pt_err = db_jcc_rel32(c, 0x88);
        db_patch_here(c, hev);
    }
    db_bytes(c, "\x89\x1C\x24\x8D\x85", 5); db_u32(c, (uint32_t)-108);
    db_bytes(c, "\x89\x44\x24\x04", 4); c32_call(c, fl, CX_NEXT_EVENT);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-108);

    /* Expose (12) */
    db_bytes(c, "\x83\xF8\x0C", 3); size_t ne = db_jcc_rel32(c, 0x85);
    db_call_to(c, fn_paint); db_jmp_to(c, evl);

    /* ConfigureNotify (22): width@+32, height@+36 on ILP32 */
    db_patch_here(c, ne);
    db_bytes(c, "\x83\xF8\x16", 3); size_t nc = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)(-108 + 32));
    db_bytes(c, "\x8B\x8D", 2); db_u32(c, (uint32_t)(-108 + 36));
    db_bytes(c, "\x89\x46\x10\x89\x4E\x14\x8B\x56\x08\x89\x14\x24\x89\x44\x24\x04\x89\x4C\x24\x08", 20);
    c32_call(c, fl, CA_XLIB_SURF_SET_SIZE);
    db_call_to(c, fn_paint); db_jmp_to(c, evl);

    /* ClientMessage (33): data.l[0]@+28 on ILP32 */
    db_patch_here(c, nc);
    db_bytes(c, "\x83\xF8\x21", 3); size_t nm = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)(-108 + 28));
    db_bytes(c, "\x3B\x46\x20", 3); size_t bye = (cz_win_effective_flags(ul->win_flags) & CZ_WF_CLOSE) ? db_jcc_rel32(c, 0x84) : 0u;
    db_jmp_to(c, evl);

    /* ButtonRelease (5): x@+32, y@+36 on ILP32 */
    db_patch_here(c, nm);
    db_bytes(c, "\x83\xF8\x05", 3); size_t nbr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)(-108 + 32)); db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)(-108 + 36)); db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\xC7\x46\x18\xFF\xFF\xFF\xFF", 7);
    c32_mov_reg_sym(c, fl, 7u, X32S_UI_NODES);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 &&
            lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11) continue;
        db_bytes(c, "\x81\xBD", 2); db_u32(c, (uint32_t)-156); db_u32(c, (uint32_t)lf->x); size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x81\xBD", 2); db_u32(c, (uint32_t)-156); db_u32(c, (uint32_t)(lf->x + lf->w)); size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x81\xBD", 2); db_u32(c, (uint32_t)-160); db_u32(c, (uint32_t)lf->y); size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x81\xBD", 2); db_u32(c, (uint32_t)-160); db_u32(c, (uint32_t)(lf->y + lf->h)); size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 5 || lf->kind == 9) {
            db_bytes(c, "\xC7\x46\x18", 3); db_u32(c, i);
        } else if (lf->kind == 6) {
            db_bytes(c, "\x83\xB7", 2); db_u32(c, i * 32u + 28u); db_u8(c, 1);
        } else if (lf->kind == 8 && lf->w > 0) {
            db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-156);
            db_bytes(c, "\x2D", 1); db_u32(c, (uint32_t)lf->x);
            db_bytes(c, "\x6B\xC0\x64\x31\xD2\xB9", 6); db_u32(c, (uint32_t)lf->w);
            db_bytes(c, "\xF7\xF1\x89\x87", 4); db_u32(c, i * 32u + 28u);
        } else if (lf->kind == 10 && lf->w > 0) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-156);
            db_bytes(c, "\x2D", 1); db_u32(c, (uint32_t)lf->x);
            db_bytes(c, "\x69\xC0", 2); db_u32(c, segs);
            db_bytes(c, "\x31\xD2\xB9", 3); db_u32(c, (uint32_t)lf->w);
            db_bytes(c, "\xF7\xF1\x89\x87", 4); db_u32(c, i * 32u + 28u);
        } else if (lf->kind == 11 || lf->kind == 12) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            if (lf->kind == 12) {
                segs = 1u;
                for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '\n') segs++;
                if (segs > 1u) segs--;
            }
            db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-160);
            db_bytes(c, "\x2D", 1); db_u32(c, (uint32_t)(lf->y + (lf->kind == 12 ? 22 : 0)));
            db_bytes(c, "\x31\xD2\xB9\x14\x00\x00\x00\xF7\xF1\x3D", 10); db_u32(c, segs);
            size_t ok_l = db_jcc_rel32(c, 0x82); db_u8(c, 0xB8u); db_u32(c, segs - 1u);
            db_patch_here(c, ok_l); db_bytes(c, "\x89\x87", 2); db_u32(c, i * 32u + 28u);
        }
        if (lf->event_fn_idx >= 0) {
            db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)lf->event_fn_idx); db_u32(c, 0u);
        }
        db_call_to(c, fn_paint); db_jmp_to(c, evl);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    db_jmp_to(c, evl);

    /* KeyPress (2): XLookupString -> Tab focus cycling + edit focused widget text */
    db_patch_here(c, nbr);
    db_bytes(c, "\x83\xF8\x02", 3); size_t nkp = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-108); db_bytes(c, "\x89\x04\x24", 3);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-128); db_bytes(c, "\x89\x44\x24\x04", 4);
    db_bytes(c, "\xC7\x44\x24\x08\x10\x00\x00\x00", 8);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-132); db_bytes(c, "\x89\x44\x24\x0C", 4);
    db_bytes(c, "\xC7\x44\x24\x10\x00\x00\x00\x00", 8);
    c32_call(c, fl, CX_LOOKUP_STRING); db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-132);
    db_bytes(c, "\x3D\x09\xFF\x00\x00", 5); size_t kp_ntab = db_jcc_rel32(c, 0x85);
    {
        uint32_t f_ids[64], nf = 0;
        for (uint32_t i = 0; i < ul->count && nf < 64u; i++) {
            int k = ul->leaves[i].kind;
            if (k == 5 || k == 9 || k == 11) f_ids[nf++] = i;
        }
        if (nf > 0) {
            db_bytes(c, "\x8B\x7E\x18", 3); /* edi = focus */
            size_t tdone[64];
            for (uint32_t fi = 0; fi < nf; fi++) {
                db_bytes(c, "\x81\xFF", 2); db_u32(c, f_ids[fi]);
                size_t neq = db_jcc_rel32(c, 0x85);
                db_bytes(c, "\xC7\x46\x18", 3); db_u32(c, f_ids[(fi + 1u) % nf]);
                tdone[fi] = db_jmp_rel32(c);
                db_patch_here(c, neq);
            }
            db_bytes(c, "\xC7\x46\x18", 3); db_u32(c, f_ids[0]);
            for (uint32_t fi = 0; fi < nf; fi++) db_patch_here(c, tdone[fi]);
            db_call_to(c, fn_paint);
        }
    }
    db_jmp_to(c, evl);
    db_patch_here(c, kp_ntab);
    db_bytes(c, "\x8B\x7E\x18\x85\xFF", 5); size_t kpnf = db_jcc_rel32(c, 0x88);
    c32_mov_reg_sym(c, fl, 2u, X32S_UI_TEXTS);
    db_bytes(c, "\xC1\xE7\x09\x01\xFA\x31\xC9", 7);
    size_t kll = c->len;
    db_bytes(c, "\x80\x3C\x0A\x00", 4); size_t kle = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\x81\xF9\xFF\x01\x00\x00", 7); size_t klc = db_jcc_rel32(c, 0x83); db_jmp_to(c, kll);
    db_patch_here(c, kle); db_patch_here(c, klc);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-132);
    db_bytes(c, "\x3D\x08\xFF\x00\x00", 5); size_t knbs = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x85\xC9", 2); size_t kbz = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC6\x44\x0A\xFF\x00", 5); db_call_to(c, fn_paint); db_jmp_to(c, evl);
    db_patch_here(c, knbs);
    db_bytes(c, "\x3D\x0D\xFF\x00\x00", 5); size_t kncr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB0\x0A", 2); size_t kapp = db_jmp_rel32(c);
    db_patch_here(c, kncr);
    db_bytes(c, "\x83\xBD", 2); db_u32(c, (uint32_t)-156); db_u8(c, 0); size_t kno = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x8A\x85", 2); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x3C\x20", 2); size_t klo = db_jcc_rel32(c, 0x82);
    db_bytes(c, "\x3C\x7F", 2); size_t khi = db_jcc_rel32(c, 0x83);
    db_patch_here(c, kapp);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t kfl = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x04\x0A\xC6\x44\x0A\x01\x00", 8); db_call_to(c, fn_paint);
    db_patch_here(c, kpnf); db_patch_here(c, kbz); db_patch_here(c, kno);
    db_patch_here(c, klo); db_patch_here(c, khi); db_patch_here(c, kfl); db_patch_here(c, nkp);
    db_jmp_to(c, evl);

    if (bye != 0u) db_patch_here(c, bye);
    if (ul->timer_fn_idx >= 0) db_patch_here(c, pt_err);
    db_bytes(c, "\x8B\x46\x0C\x89\x04\x24", 6); c32_call(c, fl, CA_DESTROY);
    db_bytes(c, "\x8B\x46\x08\x89\x04\x24", 6); c32_call(c, fl, CA_SURF_DESTROY);
    db_bytes(c, "\x8B\x06\x89\x04\x24", 5); c32_call(c, fl, CX_CLOSE_DISPLAY);
    db_bytes(c, "\x31\xC0", 2); size_t cret = db_jmp_rel32(c);

    db_patch_here(c, df1); db_patch_here(c, df2); db_patch_here(c, df3);
    db_patch_here(c, df4); db_patch_here(c, df5);
    if (ui_mode == 2u) db_call_to(c, wire_run_off);
    else db_bytes(c, "\xB8\x06\x00\x00\x00", 5);
    db_patch_here(c, cret);
    c32_epilog(c);
}
