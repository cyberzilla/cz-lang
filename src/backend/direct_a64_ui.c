#include "direct_a64_int.h"
#include "../common/ui_theme.h"

void a64_emit_lx_ui_stubs(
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

void a64_emit_czi_so_stubs(
    DirectBin *c, A64FixList *fl, const DirectUiLayout *ul,
    UiStubOffs *ui_out, CziJniOffs *jni_out
) {
    memset(ui_out, 0, sizeof(*ui_out));
    memset(jni_out, 0, sizeof(*jni_out));

    /* cz_ui_set_text(x0=wid, x1=ptr, x2=len) */
    ui_out->set_text_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_adr_sym(c, fl, 10, A64S_UI_TEXTS);
    a64_movz(c, 11, 0, 0);
    size_t stl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu); /* cmp x11, x12 */
    size_t st_done = a64_bcond_ph(c, 2u); /* b.hs */
    a64_i(c, 0xB940052Du); /* ldr w13, [x9, #4] */
    a64_i(c, 0x6B0001BFu); /* cmp w13, w0 */
    size_t st_hit = a64_bcond_ph(c, 0u); /* b.eq */
    a64_add_imm(c, 9, 9, 32); a64_add_imm(c, 10, 10, 512); a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, stl);
    a64_patch_cb(c, st_hit, c->len);
    a64_movz(c, 12, (uint16_t)(CZ_UI_TEXT_CAP - 1u), 0);
    a64_i(c, 0xEB0C005Fu); /* cmp x2, x12 */
    size_t st_len_ok = a64_bcond_ph(c, 9u); /* b.ls */
    a64_mov_reg(c, 2, 12);
    a64_patch_cb(c, st_len_ok, c->len);
    a64_movz(c, 11, 0, 0);
    size_t st_cp = c->len;
    a64_i(c, 0xEB02017Fu); /* cmp x11, x2 */
    size_t st_ce = a64_bcond_ph(c, 2u); /* b.hs */
    a64_i(c, 0x386B682Du); /* ldrb w13, [x1, x11] */
    a64_i(c, 0x382B694Du); /* strb w13, [x10, x11] */
    a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, st_cp);
    a64_patch_cb(c, st_ce, c->len);
    a64_i(c, 0x382B695Fu); /* strb wzr, [x10, x11] */
    a64_patch_cb(c, st_done, c->len);
    a64_i(c, 0xD65F03C0u); /* ret */

    /* cz_ui_get_text(x0=wid) -> x0=ptr, x1=len */
    ui_out->get_text_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_adr_sym(c, fl, 10, A64S_UI_TEXTS);
    a64_movz(c, 11, 0, 0);
    size_t gtl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t gt_miss = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du);
    a64_i(c, 0x6B0001BFu);
    size_t gt_hit = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32); a64_add_imm(c, 10, 10, 512); a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, gtl);
    a64_patch_cb(c, gt_hit, c->len);
    a64_mov_reg(c, 0, 10); a64_movz(c, 1, 0, 0);
    size_t gt_ll = c->len;
    a64_i(c, 0x3861680Du);
    size_t gt_le = a64_cbz_ph(c, 13);
    a64_add_imm(c, 1, 1, 1);
    a64_i(c, 0xF107FC3Fu); /* cmp x1, #511 */
    size_t gt_lc = a64_bcond_ph(c, 2u);
    a64_b_to(c, gt_ll);
    a64_patch_cb(c, gt_le, c->len); a64_patch_cb(c, gt_lc, c->len);
    a64_i(c, 0xD65F03C0u);
    a64_patch_cb(c, gt_miss, c->len);
    a64_adr_sym(c, fl, 0, A64S_RT_EMPTY); a64_movz(c, 1, 0, 0);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_set_value(x0=wid, x1=val) */
    ui_out->set_value_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_movz(c, 11, 0, 0);
    size_t svl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t svd = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du);
    a64_i(c, 0x6B0001BFu);
    size_t svf = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32); a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, svl);
    a64_patch_cb(c, svf, c->len);
    a64_i(c, 0xB9001D21u); /* str w1, [x9, #28] */
    a64_patch_cb(c, svd, c->len);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_get_value(x0=wid) -> x0 */
    ui_out->get_value_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_movz(c, 11, 0, 0);
    size_t gvl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t gvd = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du);
    a64_i(c, 0x6B0001BFu);
    size_t gvf = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32); a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, gvl);
    a64_patch_cb(c, gvf, c->len);
    a64_i(c, 0xB9801D20u); /* ldrsw x0, [x9, #28] */
    a64_i(c, 0xD65F03C0u);
    a64_patch_cb(c, gvd, c->len);
    a64_movz(c, 0, 0, 0);
    a64_i(c, 0xD65F03C0u);

    /* cz_ui_mark_dirty(x0=wid) */
    ui_out->mark_dirty_off = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_DIRTY);
    a64_movz(c, 10, 1, 0);
    a64_i(c, 0xB900012Au); /* str w10, [x9] */
    a64_i(c, 0xD65F03C0u);

    /* [0] JNI_OnLoad(vm, reserved) -> 0x00010006 */
    jni_out->offs[0] = c->len;
    a64_mov_imm64(c, 0, 0x00010006ULL);
    a64_i(c, 0xD65F03C0u);
    jni_out->sizes[0] = c->len - jni_out->offs[0];

    /* [1] czCziSpec(x0=env, x1=thiz) -> NewStringUTF(env, czi_spec) */
    jni_out->offs[1] = c->len;
    a64_i(c, 0xF9400009u); /* ldr x9, [x0] */
    a64_adr_sym(c, fl, 1, A64S_CZI_SPEC);
    a64_i(c, 0xF9400000u | (167u << 10) | (9u << 5) | 16u); /* slot 167 NewStringUTF */
    a64_i(c, 0xD61F0200u); /* br x16 */
    jni_out->sizes[1] = c->len - jni_out->offs[1];

    /* [2] czCziLoad(x0=env, x1=thiz) */
    jni_out->offs[2] = c->len;
    if (ul->load_fn_idx >= 0) {
        a64_i(c, 0xA9BF7BFDu); /* stp x29, x30, [sp, #-16]! */
        a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)ul->load_fn_idx, 0);
        a64_i(c, 0x94000000u);
        a64_i(c, 0xA8C17BFDu); /* ldp x29, x30, [sp], #16 */
    }
    a64_i(c, 0xD65F03C0u);
    jni_out->sizes[2] = c->len - jni_out->offs[2];

    /* [3] czCziEvent(x0=env, x1=thiz, w2=wid, w3=val, x4=jtext) */
    jni_out->offs[3] = c->len;
    a64_i(c, 0xA9BC7BFDu); /* stp x29, x30, [sp, #-64]! */
    a64_i(c, 0xA90153F3u); /* stp x19, x20, [sp, #16] */
    a64_i(c, 0xA9025BF5u); /* stp x21, x22, [sp, #32] */
    a64_i(c, 0xA90363F7u); /* stp x23, x24, [sp, #48] */
    a64_mov_reg(c, 19, 0); /* x19 = env */
    a64_mov_reg(c, 20, 2); /* x20 = wid */
    a64_mov_reg(c, 21, 3); /* x21 = val */
    a64_mov_reg(c, 22, 4); /* x22 = jtext */
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_adr_sym(c, fl, 23, A64S_UI_TEXTS);
    a64_movz(c, 11, 0, 0);
    size_t ev_fl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t ev_miss = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du); /* ldr w13, [x9, #4] */
    a64_i(c, 0x6B1401BFu); /* cmp w13, w20 */
    size_t ev_hit = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32); a64_add_imm(c, 23, 23, 512); a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, ev_fl);
    a64_patch_cb(c, ev_hit, c->len);
    a64_i(c, 0xB9001D35u); /* str w21, [x9, #28] */
    size_t ev_no_str1 = a64_cbz_ph(c, 22);
    a64_mov_reg(c, 0, 19);
    a64_mov_reg(c, 1, 22);
    a64_movz(c, 2, 0, 0);
    a64_i(c, 0xF9400009u); /* ldr x9, [x0] */
    a64_i(c, 0xF9400000u | (169u << 10) | (9u << 5) | 16u); /* slot 169 GetStringUTFChars */
    a64_i(c, 0xD63F0200u); /* blr x16 */
    size_t ev_no_str2 = a64_cbz_ph(c, 0);
    a64_mov_reg(c, 21, 0); /* x21 = utf (val already written) */
    a64_movz(c, 12, 0, 0);
    size_t ev_cp = c->len;
    a64_i(c, 0xF107FD9Fu); /* cmp x12, #511 */
    size_t ev_ce1 = a64_bcond_ph(c, 2u);
    a64_i(c, 0x38606800u | (12u << 16) | (21u << 5) | 13u); /* ldrb w13, [x21, x12] */
    size_t ev_ce2 = a64_cbz_ph(c, 13);
    a64_i(c, 0x38206800u | (12u << 16) | (23u << 5) | 13u); /* strb w13, [x23, x12] */
    a64_add_imm(c, 12, 12, 1);
    a64_b_to(c, ev_cp);
    a64_patch_cb(c, ev_ce1, c->len); a64_patch_cb(c, ev_ce2, c->len);
    a64_i(c, 0x38206800u | (12u << 16) | (23u << 5) | 31u); /* strb wzr, [x23, x12] */
    a64_mov_reg(c, 0, 19);
    a64_mov_reg(c, 1, 22);
    a64_mov_reg(c, 2, 21);
    a64_i(c, 0xF9400009u); /* ldr x9, [x0] */
    a64_i(c, 0xF9400000u | (170u << 10) | (9u << 5) | 16u); /* slot 170 ReleaseStringUTFChars */
    a64_i(c, 0xD63F0200u); /* blr x16 */
    a64_patch_cb(c, ev_no_str1, c->len);
    a64_patch_cb(c, ev_no_str2, c->len);
    a64_patch_cb(c, ev_miss, c->len);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->event_fn_idx < 0 || lf->widget_id < 0) continue;
        a64_movz(c, 12, (uint16_t)lf->widget_id, 0);
        a64_i(c, 0x6B0C029Fu); /* cmp w20, w12 */
        size_t skip = a64_bcond_ph(c, 1u); /* b.ne */
        a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)lf->event_fn_idx, 0);
        a64_i(c, 0x94000000u);
        a64_patch_cb(c, skip, c->len);
    }
    a64_i(c, 0xA94363F7u);
    a64_i(c, 0xA9425BF5u);
    a64_i(c, 0xA94153F3u);
    a64_i(c, 0xA8C47BFDu);
    a64_i(c, 0xD65F03C0u);
    jni_out->sizes[3] = c->len - jni_out->offs[3];

    /* [4] czCziTick(x0=env, x1=thiz) */
    jni_out->offs[4] = c->len;
    if (ul->timer_fn_idx >= 0) {
        a64_i(c, 0xA9BF7BFDu);
        a64_fix(fl, A64F_BL_FN, c->len, 0, (uint32_t)ul->timer_fn_idx, 0);
        a64_i(c, 0x94000000u);
        a64_i(c, 0xA8C17BFDu);
    }
    a64_i(c, 0xD65F03C0u);
    jni_out->sizes[4] = c->len - jni_out->offs[4];

    /* [5] czCziGetText(x0=env, x1=thiz, w2=wid) -> NewStringUTF(env, text) */
    jni_out->offs[5] = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_NODES);
    a64_adr_sym(c, fl, 10, A64S_UI_TEXTS);
    a64_movz(c, 11, 0, 0);
    size_t jgtl = c->len;
    a64_movz(c, 12, (uint16_t)ul->count, 0);
    a64_i(c, 0xEB0C017Fu);
    size_t jgt_miss = a64_bcond_ph(c, 2u);
    a64_i(c, 0xB940052Du); /* ldr w13, [x9, #4] */
    a64_i(c, 0x6B0201BFu); /* cmp w13, w2 */
    size_t jgt_hit = a64_bcond_ph(c, 0u);
    a64_add_imm(c, 9, 9, 32); a64_add_imm(c, 10, 10, 512); a64_add_imm(c, 11, 11, 1);
    a64_b_to(c, jgtl);
    a64_patch_cb(c, jgt_hit, c->len);
    a64_mov_reg(c, 1, 10);
    size_t jgt_go = a64_b_ph(c);
    a64_patch_cb(c, jgt_miss, c->len);
    a64_adr_sym(c, fl, 1, A64S_RT_EMPTY);
    a64_patch_b(c, jgt_go, c->len);
    a64_i(c, 0xF9400009u); /* ldr x9, [x0] */
    a64_i(c, 0xF9400000u | (167u << 10) | (9u << 5) | 16u); /* slot 167 NewStringUTF */
    a64_i(c, 0xD61F0200u); /* br x16 */
    jni_out->sizes[5] = c->len - jni_out->offs[5];

    /* [6] czCziGetVal(x0=env, x1=thiz, w2=wid) -> i32 */
    jni_out->offs[6] = c->len;
    a64_mov_reg(c, 0, 2);
    a64_b_to(c, ui_out->get_value_off);
    jni_out->sizes[6] = c->len - jni_out->offs[6];

    /* [7] czCziTakeDirty(x0=env, x1=thiz) -> i32 */
    jni_out->offs[7] = c->len;
    a64_adr_sym(c, fl, 9, A64S_UI_DIRTY);
    a64_i(c, 0xB9400120u); /* ldr w0, [x9] */
    a64_i(c, 0xB900013Fu); /* str wzr, [x9] */
    a64_i(c, 0xD65F03C0u);
    jni_out->sizes[7] = c->len - jni_out->offs[7];
}

