#include "direct_internal.h"
#include "../common/ui_theme.h"

static void emit_direct_lx_ui_stubs(
    DirectBin *c,
    FixList *fixes,
    const DirectUiLayout *ul,
    UiStubOffs *out,
    size_t *paint_off_out
) {
    /* g_lx_state layout (32B in RW .bss):
     *   [+0]  int64_t fd
     *   [+8]  uint32_t win_id
     *   [+12] uint32_t gc_id
     */
    uint32_t bg_rgb  = ul->dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;
    uint32_t btn_rgb = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc_rgb = CZ_UI_ACCENT;

    /* Helper: lx_wr_all(rdi=buf, rsi=len) */
    size_t wr_off = c->len;
    db_bytes(c, "\x53\x41\x54\x41\x55\x49\x89\xFC\x49\x89\xF5", 11); /* push rbx,r12,r13; r12=buf, r13=len */
    db_bytes(c, "\x48\x8D\x1D", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x1B", 3); /* rbx = fd */
    size_t wr_loop = c->len;
    db_bytes(c, "\x4D\x85\xED", 3);
    size_t wr_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xE6\x4C\x89\xEA\xB8\x01\x00\x00\x00\x0F\x05", 16); /* write */
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t wr_err = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x49\x01\xC4\x49\x29\xC5", 6);
    db_jmp_to(c, wr_loop);
    db_patch_here(c, wr_ok);
    db_bytes(c, "\xB8\x01\x00\x00\x00", 5);
    size_t wr_end = db_jmp_rel32(c);
    db_patch_here(c, wr_err);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, wr_end);
    db_bytes(c, "\x41\x5D\x41\x5C\x5B\xC3", 6);

    /* Helper: lx_rd_all(rdi=buf, rsi=len) */
    size_t rd_off = c->len;
    db_bytes(c, "\x53\x41\x54\x41\x55\x49\x89\xFC\x49\x89\xF5", 11);
    db_bytes(c, "\x48\x8D\x1D", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x1B", 3);
    size_t rd_loop = c->len;
    db_bytes(c, "\x4D\x85\xED", 3);
    size_t rd_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xE6\x4C\x89\xEA\x31\xC0\x0F\x05", 13); /* read */
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t rd_err = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x49\x01\xC4\x49\x29\xC5", 6);
    db_jmp_to(c, rd_loop);
    db_patch_here(c, rd_ok);
    db_bytes(c, "\xB8\x01\x00\x00\x00", 5);
    size_t rd_end = db_jmp_rel32(c);
    db_patch_here(c, rd_err);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, rd_end);
    db_bytes(c, "\x41\x5D\x41\x5C\x5B\xC3", 6);

    /* Helper: lx_box_op(edi=x, esi=y, edx=w, ecx=h, r8d=rgb, r9d=opcode [70=fill, 67=rect]) */
    size_t box_off = c->len;
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x8B\x5A\x08", 4); /* r11d = win_id */
    db_bytes(c, "\x45\x8B\x52\x0C", 4); /* r10d = gc_id */
    /* ChangeGC(gc, GCForeground=4, rgb) at [rsp+0..15] */
    db_bytes(c, "\xC7\x04\x24\x38\x00\x04\x00", 7);
    db_bytes(c, "\x44\x89\x54\x24\x04", 5);
    db_bytes(c, "\xC7\x44\x24\x08\x04\x00\x00\x00", 8);
    db_bytes(c, "\x44\x89\x44\x24\x0C", 5);
    /* PolyFillRectangle/PolyRectangle at [rsp+16..35] */
    db_bytes(c, "\x44\x88\x4C\x24\x10\xC6\x44\x24\x11\x00\x66\xC7\x44\x24\x12\x05\x00", 17);
    db_bytes(c, "\x44\x89\x5C\x24\x14", 5);
    db_bytes(c, "\x44\x89\x54\x24\x18", 5);
    db_bytes(c, "\x66\x89\x7C\x24\x1C\x66\x89\x74\x24\x1E", 10);
    db_bytes(c, "\x66\x89\x54\x24\x20\x66\x89\x4C\x24\x22", 10);
    db_bytes(c, "\x48\x89\xE7\xBE\x24\x00\x00\x00", 8); /* write both 16+20 = 36 bytes at once! */
    db_call_to(c, wr_off);
    db_bytes(c, "\x48\x83\xC4\x28\xC3", 5);

    /* Helper: lx_draw_text(edi=x, esi=y, rdx=cstr, ecx=fg, r8d=bg) */
    size_t txt_off = c->len;
    db_bytes(c, "\x53\x48\x81\xEC\x30\x01\x00\x00", 8); /* push rbx; sub rsp, 304 */
    /* Measure strlen(rdx) -> r9d (clamp 255) */
    db_bytes(c, "\x45\x31\xC9", 3);
    size_t sl_loop = c->len;
    db_bytes(c, "\x42\x80\x3C\x0A\x00", 5); /* cmp byte [rdx+r9], 0 */
    size_t sl_done = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\xFF\xC1", 3);
    db_bytes(c, "\x41\x81\xF9\xFF\x00\x00\x00", 7);
    size_t sl_cap = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, sl_loop);
    db_patch_here(c, sl_done);
    db_patch_here(c, sl_cap);
    db_bytes(c, "\x45\x85\xC9", 3);
    size_t tx_empty = db_jcc_rel32(c, 0x84);
    /* Emit ChangeGC(gc, 12, fg, bg) at [rsp+0..19] */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x8B\x5A\x08", 4); /* r11d = win_id */
    db_bytes(c, "\x45\x8B\x52\x0C", 4); /* r10d = gc_id */
    db_bytes(c, "\xC7\x04\x24\x38\x00\x05\x00", 7);
    db_bytes(c, "\x44\x89\x54\x24\x04", 5);
    db_bytes(c, "\xC7\x44\x24\x08\x0C\x00\x00\x00", 8);
    db_bytes(c, "\x89\x4C\x24\x0C", 4);
    db_bytes(c, "\x44\x89\x44\x24\x10", 5);
    /* ImageText8 header at [rsp+20..35]: padded total = (16 + len + 3) & ~3 */
    db_bytes(c, "\x41\x8D\x59\x13\x83\xE3\xFC", 7); /* ebx = (r9d + 19) & ~3 */
    db_bytes(c, "\xC6\x44\x24\x14\x4C", 5);         /* opcode 76 */
    db_bytes(c, "\x44\x88\x4C\x24\x15", 5);         /* len */
    db_bytes(c, "\x89\xD8\xC1\xE8\x02\x66\x89\x44\x24\x16", 10); /* dwords */
    db_bytes(c, "\x44\x89\x5C\x24\x18", 5);         /* win_id */
    db_bytes(c, "\x44\x89\x54\x24\x1C", 5);         /* gc_id */
    db_bytes(c, "\x66\x89\x7C\x24\x20\x66\x89\x74\x24\x22", 10); /* x, y */
    /* Zero padding bytes at tail + copy string bytes to [rsp+36] */
    db_bytes(c, "\x31\xC0", 2);
    size_t cp_l = c->len;
    db_bytes(c, "\x44\x39\xC8", 3);
    size_t cp_e = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x44\x8A\x14\x02", 4);             /* mov r10b, [rdx+rax] */
    db_bytes(c, "\x44\x88\x54\x04\x24", 5);         /* mov [rsp+rax+36], r10b */
    db_bytes(c, "\xFF\xC0", 2);
    db_jmp_to(c, cp_l);
    db_patch_here(c, cp_e);
    db_bytes(c, "\x83\xC3\x14", 3);                 /* total bytes = 20 (ChangeGC) + ebx */
    db_bytes(c, "\x48\x89\xE7\x89\xDE", 5);
    db_call_to(c, wr_off);
    db_patch_here(c, tx_empty);
    db_bytes(c, "\x48\x81\xC4\x30\x01\x00\x00\x5B\xC3", 9);

    /* cz_ui_set_text(ecx=wid, rdx=ptr, r8=len) — same internal ABI as PE64 */
    out->set_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_loop = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t st_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t st_found = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20", 4);
    db_bytes(c, "\x49\x81\xC2\x00\x02\x00\x00", 7);
    db_bytes(c, "\xFF\xC0", 2);
    db_jmp_to(c, st_loop);
    db_patch_here(c, st_found);
    db_bytes(c, "\x49\x81\xF8\xFF\x01\x00\x00", 7);
    size_t st_lok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x41\xB8\xFF\x01\x00\x00", 6);
    db_patch_here(c, st_lok);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_cp = c->len;
    db_bytes(c, "\x4C\x39\xC0", 3);
    size_t st_cp_end = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8A\x0C\x02", 3);
    db_bytes(c, "\x41\x88\x0C\x02", 4);
    db_bytes(c, "\x48\xFF\xC0", 3);
    db_jmp_to(c, st_cp);
    db_patch_here(c, st_cp_end);
    db_bytes(c, "\x41\xC6\x04\x02\x00", 5);
    db_patch_here(c, st_done);
    db_u8(c, 0xC3);

    /* cz_ui_get_text(ecx=wid) -> rax=ptr, rdx=len */
    out->get_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t lgt_l = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t lgt_miss = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t lgt_hit = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20", 4);
    db_bytes(c, "\x49\x81\xC2\x00\x02\x00\x00", 7);
    db_bytes(c, "\xFF\xC0", 2);
    db_jmp_to(c, lgt_l);
    db_patch_here(c, lgt_hit);
    db_bytes(c, "\x4C\x89\xD0\x31\xD2", 5);
    size_t lgt_ll = c->len;
    db_bytes(c, "\x80\x3C\x10\x00", 4);
    size_t lgt_le = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\xFF\xC2\x48\x81\xFA\xFF\x01\x00\x00", 10);
    size_t lgt_lc = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, lgt_ll);
    db_patch_here(c, lgt_le); db_patch_here(c, lgt_lc);
    db_u8(c, 0xC3);
    db_patch_here(c, lgt_miss);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_RT_FALSE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xD2\xC3", 3);

    /* cz_ui_set_value(ecx=wid, rdx=val) */
    out->set_value_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t lsv_l = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t lsv_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t lsv_f = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\xFF\xC0", 6);
    db_jmp_to(c, lsv_l);
    db_patch_here(c, lsv_f);
    db_bytes(c, "\x41\x89\x51\x1C", 4);
    db_patch_here(c, lsv_d);
    db_u8(c, 0xC3);

    /* cz_ui_get_value(ecx=wid) -> rax */
    out->get_value_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xD2", 3);
    size_t lgv_l = c->len;
    db_bytes(c, "\x41\x81\xFA", 3); db_u32(c, ul->count);
    size_t lgv_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t lgv_f = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\x41\xFF\xC2", 7);
    db_jmp_to(c, lgv_l);
    db_patch_here(c, lgv_f);
    db_bytes(c, "\x49\x63\x41\x1C\xC3", 5);
    db_patch_here(c, lgv_d);
    db_bytes(c, "\x31\xC0\xC3", 3);

    /* lx_paint() */
    *paint_off_out = c->len;
    db_bytes(c, "\x53\x41\x54\x41\x55\x41\x56", 7); /* push rbx,r12,r13,r14 (4 pushes + ret = 8B -> sub rsp, 8) */
    db_bytes(c, "\x48\x83\xEC\x08", 4);
    /* Clear background */
    db_bytes(c, "\x31\xFF\x31\xF6", 4);
    db_u8(c, 0xBA); db_u32(c, (uint32_t)(ul->width + 200));
    db_u8(c, 0xB9); db_u32(c, (uint32_t)(ul->height + 200));
    db_bytes(c, "\x41\xB8", 2); db_u32(c, bg_rgb);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6); /* PolyFillRectangle */
    db_call_to(c, box_off);

    db_bytes(c, "\x49\x8D\x1C\x24", 4); /* ignore */
    c->len -= 4;
    db_bytes(c, "\x4C\x8D\x25", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x2D", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xF6", 3); /* r14d = 0 */
    size_t p_loop = c->len;
    db_bytes(c, "\x41\x81\xFE", 3); db_u32(c, ul->count);
    size_t p_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x8B\x04\x24", 4); /* eax = kind */
    db_bytes(c, "\x83\xF8\x03", 3);
    size_t p_lbl = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x04", 3);
    size_t p_btn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0A", 3);
    size_t p_tab = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3);
    size_t p_inp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x09", 3);
    size_t p_ta = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0B", 3);
    size_t p_lst = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3);
    size_t p_chk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x07", 3);
    size_t p_prg = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x08", 3);
    size_t p_sld = db_jcc_rel32(c, 0x84);
    size_t p_next1 = db_jmp_rel32(c);

    /* LABEL */
    db_patch_here(c, p_lbl);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x83\xC6\x10\x4C\x89\xEA", 16);
    db_bytes(c, "\x41\x8B\x4C\x24\x18", 5); /* fg = rgb */
    db_bytes(c, "\x41\xB8", 2); db_u32(c, bg_rgb);
    db_call_to(c, txt_off);
    size_t p_next2 = db_jmp_rel32(c);

    /* BUTTON / TAB / INPUT / TEXTAREA / LIST */
    db_patch_here(c, p_btn);
    db_patch_here(c, p_tab);
    db_bytes(c, "\xBB", 1); db_u32(c, btn_rgb);
    size_t do_bi = db_jmp_rel32(c);
    db_patch_here(c, p_inp);
    db_patch_here(c, p_ta);
    db_patch_here(c, p_lst);
    db_bytes(c, "\xBB", 1); db_u32(c, inp_rgb);
    db_patch_here(c, do_bi);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x41\x8B\x54\x24\x10\x41\x8B\x4C\x24\x14", 20);
    db_bytes(c, "\x41\x89\xD8\x41\xB9\x46\x00\x00\x00", 9);
    db_call_to(c, box_off);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x41\x8B\x54\x24\x10\x41\x8B\x4C\x24\x14", 20);
    db_bytes(c, "\x41\xFF\xCA", 3); /* ignore */
    c->len -= 3;
    db_bytes(c, "\xFF\xCA\xFF\xC9", 4); /* w-1, h-1 */
    db_bytes(c, "\x41\xB8", 2); db_u32(c, brd_rgb);
    db_bytes(c, "\x41\xB9\x43\x00\x00\x00", 6); /* PolyRectangle */
    db_call_to(c, box_off);
    /* Active indicator for TAB (10) & LIST (11) in Linux x64 direct X11 (dynamic seg count from r13) */
    db_bytes(c, "\x41\x83\x3C\x24\x0A", 5);
    size_t lx_not_tab = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);
    size_t lt_cnt = c->len;
    db_bytes(c, "\x41\x0F\xB6\x74\x05\x00\x40\x84\xF6", 9);
    size_t lt_ce = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x40\x80\xFE\x7C", 4); size_t lt_p1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x40\x80\xFE\x0A", 4); size_t lt_p2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, lt_p1); db_bytes(c, "\xFF\xC1", 2);
    db_patch_here(c, lt_p2); db_bytes(c, "\xFF\xC0\x3D\xFF\x00\x00\x00", 7);
    db_bytes(c, "\x0F\x82", 2);
    db_u32(c, (uint32_t)((int32_t)lt_cnt - (int32_t)(c->len + 4u)));
    db_patch_here(c, lt_ce);
    db_bytes(c, "\x41\x8B\x44\x24\x10\x31\xD2\xF7\xF1\x89\xC2", 11); /* edx=seg=w/segs */
    db_bytes(c, "\x41\x8B\x44\x24\x1C\x85\xC0", 7); size_t lt_g0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, lt_g0); db_bytes(c, "\x39\xC8", 2); size_t lt_lt = db_jcc_rel32(c, 0x8C); db_bytes(c, "\x8D\x41\xFF", 3);
    db_patch_here(c, lt_lt); db_bytes(c, "\x0F\xAF\xC2\x41\x03\x44\x24\x08\x89\xC7", 10);
    db_bytes(c, "\x41\x8B\x74\x24\x0C\x41\x03\x74\x24\x14\x83\xEE\x03\xB9\x03\x00\x00\x00", 18);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, acc_rgb);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6);
    db_call_to(c, box_off);
    db_patch_here(c, lx_not_tab);
    db_bytes(c, "\x41\x83\x3C\x24\x0B", 5);
    size_t lx_not_lst = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x41\x8B\x44\x24\x1C\x85\xC0", 7); size_t ll_g0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, ll_g0);
    db_bytes(c, "\x6B\xC0\x14\x41\x8B\x4C\x24\x14\x83\xE9\x14\x39\xC8", 13);
    size_t ll_ok = db_jcc_rel32(c, 0x8E); db_bytes(c, "\x89\xC8", 2);
    db_patch_here(c, ll_ok);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x03\x44\x24\x0C\x83\xC0\x02\x89\xC6", 15);
    db_bytes(c, "\xBA\x04\x00\x00\x00\xB9\x12\x00\x00\x00", 10);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, acc_rgb);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6);
    db_call_to(c, box_off);
    db_patch_here(c, lx_not_lst);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x83\xC7\x0A\x41\x8B\x74\x24\x0C\x83\xC6\x14\x4C\x89\xEA", 19);
    db_bytes(c, "\x41\x8B\x4C\x24\x18\x41\x89\xD8", 8);
    db_call_to(c, txt_off);
    size_t p_next3 = db_jmp_rel32(c);

    /* CHECKBOX */
    db_patch_here(c, p_chk);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x83\xC6\x04\xBA\x10\x00\x00\x00\xB9\x10\x00\x00\x00", 23);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, btn_rgb);
    db_bytes(c, "\x41\xF6\x44\x24\x1C\x01", 6);
    size_t ck_off = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, acc_rgb);
    db_patch_here(c, ck_off);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6);
    db_call_to(c, box_off);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x83\xC7\x18\x41\x8B\x74\x24\x0C\x83\xC6\x10\x4C\x89\xEA", 19);
    db_bytes(c, "\x41\x8B\x4C\x24\x18", 5);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, bg_rgb);
    db_call_to(c, txt_off);
    size_t p_next4 = db_jmp_rel32(c);

    /* PROGRESS (7) / SLIDER (8): draw track + proportional fill using flags (0..100) */
    db_patch_here(c, p_prg); db_patch_here(c, p_sld);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x83\xC6\x04\x41\x8B\x54\x24\x10\xB9\x0C\x00\x00\x00", 23);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, btn_rgb);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6);
    db_call_to(c, box_off);
    db_bytes(c, "\x41\x8B\x44\x24\x10\x41\x0F\xAF\x44\x24\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1\x89\xC2", 22);
    db_bytes(c, "\x41\x8B\x7C\x24\x08\x41\x8B\x74\x24\x0C\x83\xC6\x04\xB9\x0C\x00\x00\x00", 18);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, acc_rgb);
    db_bytes(c, "\x41\xB9\x46\x00\x00\x00", 6);
    db_call_to(c, box_off);

    db_patch_here(c, p_next1); db_patch_here(c, p_next2); db_patch_here(c, p_next3); db_patch_here(c, p_next4);
    db_bytes(c, "\x49\x83\xC4\x20", 4);
    db_bytes(c, "\x49\x81\xC5\x00\x02\x00\x00", 7);
    db_bytes(c, "\x41\xFF\xC6", 3);
    db_jmp_to(c, p_loop);
    db_patch_here(c, p_done);
    db_bytes(c, "\x48\x83\xC4\x08\x41\x5E\x41\x5D\x41\x5C\x5B\xC3", 12);

    /* cz_ui_mark_dirty(ecx=wid) -> lx_paint() */
    out->mark_dirty_off = c->len;
    db_jmp_to(c, *paint_off_out);

    /* cz_ui_run() -> eax */
    out->run_off = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x48\x81\xEC\x40\x01\x00\x00", 18); /* 5 pushes + 320B frame (16B aligned!) */
    /* socket(AF_UNIX=1, SOCK_STREAM=1, 0) */
    db_bytes(c, "\xBF\x01\x00\x00\x00\xBE\x01\x00\x00\x00\x31\xD2\xB8\x29\x00\x00\x00\x0F\x05", 19);
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t sk_ok = db_jcc_rel32(c, 0x89);
    db_bytes(c, "\xB8\x02\x00\x00\x00", 5);
    size_t run_ret = db_jmp_rel32(c);
    db_patch_here(c, sk_ok);
    db_bytes(c, "\x48\x89\xC3", 3); /* rbx = fd */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x18", 3);
    /* connect(fd, &sockaddr_un, 21) */
    db_bytes(c, "\x48\x89\xDF", 3);
    db_bytes(c, "\x48\x8D\x35", 3); fix_push(fixes, FIX_LEA_LX_SOCK, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xBA\x15\x00\x00\x00\xB8\x2A\x00\x00\x00\x0F\x05", 12);
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t cn_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xB8\x03\x00\x00\x00", 5);
    size_t run_cls = db_jmp_rel32(c);
    db_patch_here(c, cn_ok);
    /* Send X11 setup request (12 bytes little-endian v11.0; tries /tmp/.Xauthority MIT-MAGIC-COOKIE-1 if present) */
    db_bytes(c, "\x48\xC7\xC7\x9C\xFF\xFF\xFF", 7); /* AT_FDCWD */
    db_bytes(c, "\x48\x8D\x35", 3); fix_push(fixes, FIX_LEA_LX_XAUTH, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xD2\x45\x31\xD2\xB8\x01\x01\x00\x00\x0F\x05", 12); /* openat */
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t no_auth = db_jcc_rel32(c, 0x88);
    db_bytes(c, "\x49\x89\xC4", 3); /* r12 = afd */
    db_bytes(c, "\x48\x89\xC7\x48\x8D\xB5", 6); db_u32(c, (uint32_t)-300); /* [rbp-300] buf 256B */
    db_bytes(c, "\xBA\x00\x01\x00\x00\x31\xC0\x0F\x05", 9); /* read */
    db_bytes(c, "\x49\x89\xC5", 3); /* r13 = nread */
    db_bytes(c, "\x4C\x89\xE7\xB8\x03\x00\x00\x00\x0F\x05", 10); /* close(afd) */
    /* Scan for "MIT-MAGIC-COOKIE-1" (18 bytes) followed by 0x00, 0x10 + 16B cookie */
    db_bytes(c, "\x49\x83\xFD\x24", 4);
    size_t no_auth2 = db_jcc_rel32(c, 0x8C);
    db_bytes(c, "\x49\x83\xED\x24\x45\x31\xE4", 7); /* r12 = 0, r13 = nread - 36 */
    size_t sc_loop = c->len;
    db_bytes(c, "\x4D\x39\xEC", 3);
    size_t no_auth3 = db_jcc_rel32(c, 0x8F);
    db_bytes(c, "\x48\x8D\xBD", 3); db_u32(c, (uint32_t)-300);
    db_bytes(c, "\x4C\x01\xE7", 3);
    db_bytes(c, "\x81\x3F\x4D\x49\x54\x2D", 6); /* "MIT-" */
    size_t sc_next = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x66\x81\x7F\x12\x00\x10", 6); /* cookie len == 16 BE */
    size_t sc_next2 = db_jcc_rel32(c, 0x85);
    /* Build 48B auth packet at [rsp+0..47] */
    db_bytes(c, "\x31\xC0", 2);
    for (int z = 0; z < 6; z++) { db_bytes(c, "\x48\x89\x44\x24", 4); db_u8(c, (uint8_t)(z * 8)); }
    db_bytes(c, "\xC7\x04\x24\x6C\x00\x0B\x00", 7);
    db_bytes(c, "\x66\xC7\x44\x24\x06\x12\x00\x66\xC7\x44\x24\x08\x10\x00", 14);
    db_bytes(c, "\x48\x8B\x07\x48\x89\x44\x24\x0C\x48\x8B\x47\x08\x48\x89\x44\x24\x14\x66\x8B\x47\x10\x66\x89\x44\x24\x1C", 26);
    db_bytes(c, "\x48\x8B\x47\x14\x48\x89\x44\x24\x20\x48\x8B\x47\x1C\x48\x89\x44\x24\x28", 18);
    db_bytes(c, "\x48\x89\xE7\xBE\x30\x00\x00\x00", 8);
    db_call_to(c, wr_off);
    size_t sent_setup = db_jmp_rel32(c);
    db_patch_here(c, sc_next); db_patch_here(c, sc_next2);
    db_bytes(c, "\x49\xFF\xC4", 3);
    db_jmp_to(c, sc_loop);

    db_patch_here(c, no_auth); db_patch_here(c, no_auth2); db_patch_here(c, no_auth3);
    db_bytes(c, "\x48\xC7\x04\x24\x6C\x00\x0B\x00\xC7\x44\x24\x08\x00\x00\x00\x00", 16);
    db_bytes(c, "\x48\x89\xE7\xBE\x0C\x00\x00\x00", 8);
    db_call_to(c, wr_off);
    db_patch_here(c, sent_setup);

    /* Read 8B setup header at [rsp] */
    db_bytes(c, "\x48\x89\xE7\xBE\x08\x00\x00\x00", 8);
    db_call_to(c, rd_off);
    db_bytes(c, "\x85\xC0", 2);
    size_t sh_fail1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\x3C\x24\x01", 4);
    size_t sh_fail2 = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x0F\xB7\x74\x24\x06\xC1\xE6\x02", 8); /* esi = slen */
    db_bytes(c, "\x41\x89\xF4", 3); /* r12d = slen */
    db_bytes(c, "\x81\xFE\x00\x40\x00\x00", 6);
    size_t sl_ok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\xBE\x00\x40\x00\x00", 5);
    db_patch_here(c, sl_ok);
    db_bytes(c, "\x41\x29\xF4", 3); /* r12d = rem */
    db_bytes(c, "\x48\x8D\x3D", 3); fix_push(fixes, FIX_LEA_LX_SETUP, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_call_to(c, rd_off);
    /* Drain remaining setup bytes if > 16384 */
    size_t dr_l = c->len;
    db_bytes(c, "\x45\x85\xE4", 3);
    size_t dr_e = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x44\x89\xE6\x81\xFE\x00\x01\x00\x00", 9);
    size_t dc_ok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\xBE\x00\x01\x00\x00", 5);
    db_patch_here(c, dc_ok);
    db_bytes(c, "\x41\x29\xF4", 3);
    db_bytes(c, "\x48\x8D\xBD", 3); db_u32(c, (uint32_t)-300);
    db_call_to(c, rd_off);
    db_jmp_to(c, dr_l);
    db_patch_here(c, dr_e);

    /* Parse rid_base, root_win, root_vis, root_depth from g_lx_setup */
    db_bytes(c, "\x4C\x8D\x2D", 3); fix_push(fixes, FIX_LEA_LX_SETUP, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x8B\x65\x04", 4);         /* r12d = rid_base */
    db_bytes(c, "\x41\x0F\xB7\x45\x10", 5);     /* eax = vlen */
    db_bytes(c, "\x83\xC0\x03\x83\xE0\xFC", 6);
    db_bytes(c, "\x41\x0F\xB6\x4D\x15", 5);     /* ecx = nfmt */
    db_bytes(c, "\xC1\xE1\x03\x01\xC8\x83\xC0\x20", 8);
    db_bytes(c, "\x49\x01\xC5", 3);             /* r13 = screen ptr */
    db_bytes(c, "\x44\x89\xE0\x83\xC8\x01", 6); /* eax = win_id */
    db_bytes(c, "\x44\x89\xE1\x83\xC9\x02", 6); /* ecx = gc_id */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\x89\x42\x08\x41\x89\x4A\x0C", 8);
    /* CreateWindow(40B) at [rsp+0..39] + CreateGC(16B) at [rsp+40..55] + MapWindow(8B) at [rsp+56..63] */
    db_bytes(c, "\x31\xD2", 2);
    for (int z = 0; z < 8; z++) { db_bytes(c, "\x48\x89\x54\x24", 4); db_u8(c, (uint8_t)(z * 8)); }
    db_bytes(c, "\xC6\x04\x24\x01", 4);             /* CreateWindow */
    db_bytes(c, "\x45\x0F\xB6\x55\x26\x88\x54\x24\x01", 9); /* depth */
    db_bytes(c, "\x66\xC7\x44\x24\x02\x0A\x00", 7); /* len=10 */
    db_bytes(c, "\x89\x44\x24\x04", 4);             /* win_id */
    db_bytes(c, "\x45\x8B\x55\x00\x44\x89\x54\x24\x08", 9); /* root_win */
    db_bytes(c, "\x66\xC7\x44\x24\x10", 5); db_u16(c, (uint16_t)ul->width);
    db_bytes(c, "\x66\xC7\x44\x24\x12", 5); db_u16(c, (uint16_t)ul->height);
    db_bytes(c, "\x66\xC7\x44\x24\x16\x01\x00", 7); /* InputOutput */
    db_bytes(c, "\x45\x8B\x55\x20\x44\x89\x54\x24\x18", 9); /* root_vis */
    db_bytes(c, "\xC7\x44\x24\x1C\x02\x08\x00\x00", 8); /* CWBackPixel|CWEventMask */
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, bg_rgb);
    db_bytes(c, "\xC7\x44\x24\x24\x0D\x80\x02\x00", 8); /* KeyPress|ButtonPress|Release|Exposure|StructureNotify */
    /* CreateGC at [rsp+40] */
    db_bytes(c, "\xC7\x44\x24\x28\x37\x00\x04\x00", 8);
    db_bytes(c, "\x89\x4C\x24\x2C", 4); /* gc_id */
    db_bytes(c, "\x89\x44\x24\x30", 4); /* win_id */
    /* Send CreateWindow + CreateGC (56 bytes) */
    db_bytes(c, "\x48\x89\xE7\xBE\x38\x00\x00\x00", 8);
    db_call_to(c, wr_off);
    /* Unpack compact NUL-terminated initial widget texts from ro -> rw .bss ui_texts[i * 512] */
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_INIT_STRS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xC0", 3);
    size_t unp_outer = c->len;
    db_bytes(c, "\x41\x81\xF8", 3); db_u32(c, ul->count);
    size_t unp_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x31\xC9", 2);
    size_t unp_inner = c->len;
    db_bytes(c, "\x41\x8A\x01\x49\xFF\xC1\x84\xC0", 8);
    size_t unp_nul = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6);
    size_t unp_skip = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x88\x04\x0A\xFF\xC1", 6);
    db_patch_here(c, unp_skip);
    db_jmp_to(c, unp_inner);
    db_patch_here(c, unp_nul);
    db_bytes(c, "\x41\xC6\x04\x0A\x00", 5);
    db_bytes(c, "\x49\x81\xC2\x00\x02\x00\x00", 7);
    db_bytes(c, "\x41\xFF\xC0", 3);
    db_jmp_to(c, unp_outer);
    db_patch_here(c, unp_done);
    /* on_load() before MapWindow */
    if (ul->load_fn_idx >= 0) {
        db_u8(c, 0xE8);
        fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->load_fn_idx);
        db_u32(c, 0);
    }
    /* MapWindow(8B) */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\x8B\x42\x08", 4);
    db_bytes(c, "\xC7\x04\x24\x08\x00\x02\x00\x89\x44\x24\x04", 11);
    db_bytes(c, "\x48\x89\xE7\xBE\x08\x00\x00\x00", 8);
    db_call_to(c, wr_off);

    /* Init focus_idx = -1 at [lx_state+16] */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\xC7\x42\x10\xFF\xFF\xFF\xFF", 8);

    /* Event loop (32B X11 events at [rsp], optional SYS_poll timer at [rsp+64]) */
    size_t ev_loop = c->len;
    size_t pt_err_slot = 0;
    bool has_pt_err = (ul->timer_fn_idx >= 0);
    if (ul->timer_fn_idx >= 0) {
        db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
        db_bytes(c, "\x41\x8B\x02", 3); /* eax = fd */
        db_bytes(c, "\x89\x44\x24\x40\xC7\x44\x24\x44\x01\x00\x00\x00", 12); /* pfd = { fd, POLLIN, 0 } */
        db_bytes(c, "\x48\x8D\x7C\x24\x40\xBE\x01\x00\x00\x00", 10);
        db_u8(c, 0xBA); db_u32(c, (uint32_t)ul->tick_ms);
        db_bytes(c, "\xB8\x07\x00\x00\x00\x0F\x05", 7); /* SYS_poll (7) */
        db_bytes(c, "\x85\xC0", 2);
        size_t pt_not_to = db_jcc_rel32(c, 0x85);
        db_u8(c, 0xE8);
        fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->timer_fn_idx);
        db_u32(c, 0);
        db_jmp_to(c, ev_loop);
        db_patch_here(c, pt_not_to);
        db_bytes(c, "\x85\xC0", 2);
        pt_err_slot = db_jcc_rel32(c, 0x88); /* js end */
    }
    db_bytes(c, "\x48\x89\xE7\xBE\x20\x00\x00\x00", 8);
    db_call_to(c, rd_off);
    db_bytes(c, "\x85\xC0", 2);
    size_t ev_end = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x0F\xB6\x04\x24\x24\x7F", 6); /* eax = ev[0] & 0x7F */
    db_bytes(c, "\x3C\x0C", 2);                 /* Expose */
    size_t ev_not_exp = db_jcc_rel32(c, 0x85);
    db_call_to(c, *paint_off_out);
    db_jmp_to(c, ev_loop);

    db_patch_here(c, ev_not_exp);
    db_bytes(c, "\x3C\x11", 2);                 /* DestroyNotify */
    size_t ev_not_des = db_jcc_rel32(c, 0x85);
    size_t ev_bye = db_jmp_rel32(c);

    db_patch_here(c, ev_not_des);
    db_bytes(c, "\x3C\x05", 2);                 /* ButtonRelease */
    size_t ev_not_br = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x44\x0F\xBF\x64\x24\x18", 6); /* r12d = mx */
    db_bytes(c, "\x44\x0F\xBF\x6C\x24\x1A", 6); /* r13d = my */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\xC7\x42\x10\xFF\xFF\xFF\xFF", 8); /* focus_idx = -1 */
    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 &&
            lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11) continue;
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)lf->x);
        size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)(lf->x + lf->w));
        size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)lf->y);
        size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)(lf->y + lf->h));
        size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 5 || lf->kind == 9) {
            db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
            db_bytes(c, "\x41\xC7\x42\x10", 4); db_u32(c, i); /* focus_idx = i */
        } else if (lf->kind == 6) {
            db_bytes(c, "\x41\x83\xB6", 3); db_u32(c, i * 32u + 28u); db_u8(c, 1);
        } else if (lf->kind == 8 && lf->w > 0) {
            db_bytes(c, "\x44\x89\xE0\x2D", 4); db_u32(c, (uint32_t)lf->x);
            db_bytes(c, "\x6B\xC0\x64\x31\xD2\xB9", 6); db_u32(c, (uint32_t)lf->w);
            db_bytes(c, "\xF7\xF1\x41\x89\x86", 5); db_u32(c, i * 32u + 28u);
        } else if (lf->kind == 10 && lf->w > 0) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            db_bytes(c, "\x44\x89\xE0\x2D", 4); db_u32(c, (uint32_t)lf->x);
            db_bytes(c, "\x69\xC0", 2); db_u32(c, segs);
            db_bytes(c, "\x31\xD2\xB9", 3); db_u32(c, (uint32_t)lf->w);
            db_bytes(c, "\xF7\xF1\x41\x89\x86", 5); db_u32(c, i * 32u + 28u);
        } else if (lf->kind == 11) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            db_bytes(c, "\x44\x89\xE8\x2D", 4); db_u32(c, (uint32_t)lf->y);
            db_bytes(c, "\x31\xD2\xB9\x14\x00\x00\x00\xF7\xF1", 9);
            db_u8(c, 0x3D); db_u32(c, segs);
            size_t lo_ok = db_jcc_rel32(c, 0x82);
            db_u8(c, 0xB8); db_u32(c, segs - 1u);
            db_patch_here(c, lo_ok);
            db_bytes(c, "\x41\x89\x86", 3); db_u32(c, i * 32u + 28u);
        }
        if (lf->event_fn_idx >= 0) {
            db_u8(c, 0xE8);
            fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)lf->event_fn_idx);
            db_u32(c, 0);
        }
        db_call_to(c, *paint_off_out);
        db_jmp_to(c, ev_loop);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    db_jmp_to(c, ev_loop);

    /* KeyPress (ev[0] == 2): edit focused input widget text in-place */
    db_patch_here(c, ev_not_br);
    db_bytes(c, "\x3C\x02", 2);
    size_t ev_not_kp = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_LX_STATE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\x8B\x52\x10", 4);                 /* edx = focus_idx */
    db_bytes(c, "\x85\xD2", 2);
    size_t kp_skip1 = db_jcc_rel32(c, 0x88);            /* js skip */
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC1\xE2\x09\x4C\x01\xCA", 6);         /* rdx = texts + focus*512 */
    db_bytes(c, "\x31\xC9", 2);                         /* ecx = len */
    size_t kp_len_l = c->len;
    db_bytes(c, "\x80\x3C\x0A\x00", 4);
    size_t kp_len_e = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xFF\xC1\x81\xF9\xFF\x01\x00\x00", 8);
    size_t kp_len_c = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, kp_len_l);
    db_patch_here(c, kp_len_e); db_patch_here(c, kp_len_c);
    db_bytes(c, "\x0F\xB6\x44\x24\x01", 5);             /* eax = keycode ev[1] */
    db_bytes(c, "\x83\xF8\x16", 3);                     /* Backspace (22) */
    size_t kp_not_bs = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x85\xC9", 2);
    size_t kp_bs_z = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC6\x44\x0A\xFF\x00", 5);
    size_t kp_paint = db_jmp_rel32(c);
    db_patch_here(c, kp_not_bs);
    db_bytes(c, "\x83\xF8\x24", 3);                     /* Enter (36) -> '\n' */
    size_t kp_not_cr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB0\x0A", 2);
    size_t kp_have_cr = db_jmp_rel32(c);
    db_patch_here(c, kp_not_cr);
    db_bytes(c, "\x83\xF8\x41", 3);                     /* Space (65) */
    size_t kp_not_sp = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB0\x20", 2);
    size_t kp_have_ch = db_jmp_rel32(c);
    db_patch_here(c, kp_not_sp);
    db_bytes(c, "\x83\xE8\x08\x83\xF8\x36", 6);         /* kc-8 in 0..53 */
    size_t kp_skip2 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_LX_KEYMAP_N, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xF6\x44\x24\x1C\x01", 5);             /* ShiftMask? ev[28]&1 */
    size_t kp_nosh = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_LX_KEYMAP_S, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_patch_here(c, kp_nosh);
    db_bytes(c, "\x41\x0F\xB6\x04\x00\x84\xC0", 7);     /* al = map[eax]; test al, al */
    size_t kp_skip3 = db_jcc_rel32(c, 0x84);
    db_patch_here(c, kp_have_ch);
    db_patch_here(c, kp_have_cr);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6);
    size_t kp_skip4 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x04\x0A\xC6\x44\x0A\x01\x00", 8); /* [rdx+rcx]=al; [rdx+rcx+1]=0 */
    db_patch_here(c, kp_paint);
    db_call_to(c, *paint_off_out);
    db_patch_here(c, kp_skip1); db_patch_here(c, kp_bs_z); db_patch_here(c, kp_skip2);
    db_patch_here(c, kp_skip3); db_patch_here(c, kp_skip4); db_patch_here(c, ev_not_kp);
    db_jmp_to(c, ev_loop);

    db_patch_here(c, sh_fail1); db_patch_here(c, sh_fail2);
    db_bytes(c, "\xB8\x05\x00\x00\x00", 5);
    size_t run_cls2 = db_jmp_rel32(c);
    db_patch_here(c, ev_end); db_patch_here(c, ev_bye);
    if (has_pt_err) db_patch_here(c, pt_err_slot);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, run_cls); db_patch_here(c, run_cls2);
    db_bytes(c, "\x49\x89\xC4\x48\x89\xDF\xB8\x03\x00\x00\x00\x0F\x05\x4C\x89\xE0", 16);
    db_patch_here(c, run_ret);
    db_bytes(c, "\x48\x81\xC4\x40\x01\x00\x00\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 16);
}


bool direct_emit_elf64_x64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags) {
    return direct_emit_elf64_x64_ui(mod, opt_level, 0u, out, diags);
}

typedef struct X64CziJniOffs {
    size_t offs[8];
    size_t sizes[8];
} X64CziJniOffs;

static void emit_x64_czi_so_stubs(
    DirectBin *c, FixList *fixes, const DirectUiLayout *ul,
    UiStubOffs *ui_out, X64CziJniOffs *jni_out
) {
    memset(ui_out, 0, sizeof(*ui_out));
    memset(jni_out, 0, sizeof(*jni_out));

    /* cz_ui_set_text(ecx=wid, rdx=ptr, r8=len) */
    ui_out->set_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t stl = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t st_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t st_hit = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\x49\x81\xC2\x00\x02\x00\x00\xFF\xC0", 13);
    db_jmp_to(c, stl);
    db_patch_here(c, st_hit);
    db_bytes(c, "\x49\x81\xF8\xFF\x01\x00\x00", 7);
    size_t st_lok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x41\xB8\xFF\x01\x00\x00", 6);
    db_patch_here(c, st_lok);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_cp = c->len;
    db_bytes(c, "\x4C\x39\xC0", 3);
    size_t st_ce = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8A\x0C\x02\x41\x88\x0C\x02\x48\xFF\xC0", 10);
    db_jmp_to(c, st_cp);
    db_patch_here(c, st_ce);
    db_bytes(c, "\x41\xC6\x04\x02\x00", 5);
    db_patch_here(c, st_done);
    db_u8(c, 0xC3);

    /* cz_ui_get_text(ecx=wid) -> rax=ptr, rdx=len */
    ui_out->get_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t gtl = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t gt_miss = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t gt_hit = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\x49\x81\xC2\x00\x02\x00\x00\xFF\xC0", 13);
    db_jmp_to(c, gtl);
    db_patch_here(c, gt_hit);
    db_bytes(c, "\x4C\x89\xD0\x31\xD2", 5);
    size_t gt_ll = c->len;
    db_bytes(c, "\x80\x3C\x10\x00", 4);
    size_t gt_le = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\xFF\xC2\x48\x81\xFA\xFF\x01\x00\x00", 10);
    size_t gt_lc = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, gt_ll);
    db_patch_here(c, gt_le); db_patch_here(c, gt_lc);
    db_u8(c, 0xC3);
    db_patch_here(c, gt_miss);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_RT_EMPTY, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xD2\xC3", 3);

    /* cz_ui_set_value(ecx=wid, rdx=val) */
    ui_out->set_value_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t svl = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t svd = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t svf = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\xFF\xC0", 6);
    db_jmp_to(c, svl);
    db_patch_here(c, svf);
    db_bytes(c, "\x41\x89\x51\x1C", 4);
    db_patch_here(c, svd);
    db_u8(c, 0xC3);

    /* cz_ui_get_value(ecx=wid) -> rax */
    ui_out->get_value_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xD2", 3);
    size_t gvl = c->len;
    db_bytes(c, "\x41\x81\xFA", 3); db_u32(c, ul->count);
    size_t gvd = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t gvf = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\x41\xFF\xC2", 7);
    db_jmp_to(c, gvl);
    db_patch_here(c, gvf);
    db_bytes(c, "\x49\x63\x41\x1C\xC3", 5);
    db_patch_here(c, gvd);
    db_bytes(c, "\x31\xC0\xC3", 3);

    /* cz_ui_mark_dirty(ecx=wid) */
    ui_out->mark_dirty_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_DIRTY, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\xC7\x01\x01\x00\x00\x00\xC3", 8);

    /* [0] JNI_OnLoad -> 0x00010006 */
    jni_out->offs[0] = c->len;
    db_bytes(c, "\xB8\x06\x00\x01\x00\xC3", 6);
    jni_out->sizes[0] = c->len - jni_out->offs[0];

    /* [1] czCziSpec(rdi=env, rsi=thiz) */
    jni_out->offs[1] = c->len;
    db_bytes(c, "\x48\x8B\x07", 3);
    db_bytes(c, "\x48\x8D\x35", 3); fix_push(fixes, FIX_LEA_CZI_SPEC, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xFF\xA0\x38\x05\x00\x00", 6);
    jni_out->sizes[1] = c->len - jni_out->offs[1];

    /* [2] czCziLoad */
    jni_out->offs[2] = c->len;
    if (ul->load_fn_idx >= 0) {
        db_u8(c, 0xE9); fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->load_fn_idx); db_u32(c, 0);
    } else {
        db_u8(c, 0xC3);
    }
    jni_out->sizes[2] = c->len - jni_out->offs[2];

    /* [3] czCziEvent(rdi=env, rsi=thiz, edx=wid, ecx=val, r8=jtext) */
    jni_out->offs[3] = c->len;
    db_bytes(c, "\x53\x41\x54\x41\x55\x41\x56\x41\x57", 9); /* 5 pushes -> 16B aligned */
    db_bytes(c, "\x48\x89\xFB\x41\x89\xD4\x41\x89\xCD\x4D\x89\xC6", 12);
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x3D", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t ev_fl = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t ev_miss = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x45\x39\x61\x04", 4);
    size_t ev_hit = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\x49\x81\xC7\x00\x02\x00\x00\xFF\xC0", 13);
    db_jmp_to(c, ev_fl);
    db_patch_here(c, ev_hit);
    db_bytes(c, "\x45\x89\x69\x1C", 4);
    db_bytes(c, "\x4D\x85\xF6", 3);
    size_t ev_ns1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xF6\x31\xD2\x48\x8B\x07\xFF\x90\x48\x05\x00\x00", 17);
    db_bytes(c, "\x48\x85\xC0", 3);
    size_t ev_ns2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x89\xC5\x31\xC9", 5);
    size_t ev_cp = c->len;
    db_bytes(c, "\x48\x81\xF9\xFF\x01\x00\x00", 7);
    size_t ev_ce1 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x45\x8A\x54\x0D\x00", 5); /* mov r10b, [r13 + rcx + 0] */
    db_bytes(c, "\x45\x84\xD2", 3);
    size_t ev_ce2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x45\x88\x14\x0F\x48\xFF\xC1", 7);
    db_jmp_to(c, ev_cp);
    db_patch_here(c, ev_ce1); db_patch_here(c, ev_ce2);
    db_bytes(c, "\x41\xC6\x04\x0F\x00", 5);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xF6\x4C\x89\xEA\x48\x8B\x07\xFF\x90\x50\x05\x00\x00", 18);
    db_patch_here(c, ev_ns1); db_patch_here(c, ev_ns2); db_patch_here(c, ev_miss);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->event_fn_idx < 0 || lf->widget_id < 0) continue;
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)lf->widget_id);
        size_t skip = db_jcc_rel32(c, 0x85);
        db_u8(c, 0xE8); fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)lf->event_fn_idx); db_u32(c, 0);
        db_patch_here(c, skip);
    }
    db_bytes(c, "\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\xC3", 10);
    jni_out->sizes[3] = c->len - jni_out->offs[3];

    /* [4] czCziTick */
    jni_out->offs[4] = c->len;
    if (ul->timer_fn_idx >= 0) {
        db_u8(c, 0xE9); fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->timer_fn_idx); db_u32(c, 0);
    } else {
        db_u8(c, 0xC3);
    }
    jni_out->sizes[4] = c->len - jni_out->offs[4];

    /* [5] czCziGetText(rdi=env, rsi=thiz, edx=wid) */
    jni_out->offs[5] = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t jgtl = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t jgt_miss = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x51\x04", 4);
    size_t jgt_hit = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\x49\x81\xC2\x00\x02\x00\x00\xFF\xC0", 13);
    db_jmp_to(c, jgtl);
    db_patch_here(c, jgt_hit);
    db_bytes(c, "\x4C\x89\xD6", 3);
    size_t jgt_go = db_jmp_rel32(c);
    db_patch_here(c, jgt_miss);
    db_bytes(c, "\x48\x8D\x35", 3); fix_push(fixes, FIX_LEA_RT_EMPTY, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_patch_here(c, jgt_go);
    db_bytes(c, "\x48\x8B\x07\xFF\xA0\x38\x05\x00\x00", 9);
    jni_out->sizes[5] = c->len - jni_out->offs[5];

    /* [6] czCziGetVal(rdi=env, rsi=thiz, edx=wid) */
    jni_out->offs[6] = c->len;
    db_bytes(c, "\x89\xD1", 2);
    db_jmp_to(c, ui_out->get_value_off);
    jni_out->sizes[6] = c->len - jni_out->offs[6];

    /* [7] czCziTakeDirty */
    jni_out->offs[7] = c->len;
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_DIRTY, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0\x87\x01\xC3", 5);
    jni_out->sizes[7] = c->len - jni_out->offs[7];
}

bool direct_emit_elf64_x64_ui(const IrModule *mod, uint32_t opt_level, uint32_t ui_mode, DirectBin *out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    bool is_so = (mod && mod->is_shared_lib);
    if (!mod || (!is_so && mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ui_layout;
    memset(&ui_layout, 0, sizeof(ui_layout));
    bool has_ui = !is_so && build_direct_ui_layout(mod, &ui_layout);
    bool has_czi_so = is_so && build_direct_ui_layout(mod, &ui_layout);
    bool use_cairo = has_ui && (ui_mode == 1u || ui_mode == 2u);
    FmtStubOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));
    X64CziJniOffs czi_jni; memset(&czi_jni, 0, sizeof(czi_jni));
    size_t lx_paint_off = 0;
    DirectBin ca_ro; memset(&ca_ro, 0, sizeof(ca_ro));
    CairoRoLayout ca_lay; memset(&ca_lay, 0, sizeof(ca_lay));
    size_t dlopen_stub_off = 0, dlsym_stub_off = 0;

    if (!is_so) {
        /* _start at VA 0x401000 */
        db_u8(&code, 0x31); db_u8(&code, 0xED);                         /* xor ebp, ebp */
        db_u8(&code, 0x48); db_u8(&code, 0x83); db_u8(&code, 0xE4); db_u8(&code, 0xF0); /* and rsp, -16 */
        if (mod->main_func_index >= 0) {
            db_u8(&code, 0xE8);
            fix_push(&fixes, FIX_CALL_FN, code.len, code.len + 4u, 0, (uint32_t)mod->main_func_index);
            db_u32(&code, 0);
        } else {
            db_u8(&code, 0xE8);
            fix_push(&fixes, FIX_CALL_UI_RUN, code.len, code.len + 4u, 0, 0);
            db_u32(&code, 0);
        }
        db_u8(&code, 0x89); db_u8(&code, 0xC7);                         /* mov edi, eax */
        db_u8(&code, 0xB8); db_u32(&code, 60u);                         /* mov eax, 60 */
        db_u8(&code, 0x0F); db_u8(&code, 0x05);                         /* syscall */
        db_u8(&code, 0x0F); db_u8(&code, 0x0B);                         /* ud2 */
    }

    /* Inline Linux syscall stubs */
    size_t stub_read = code.len;
    db_u8(&code, 0x31); db_u8(&code, 0xC0); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_write = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 1u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_open = code.len;
    db_bytes(&code, "\x49\x89\xD2\x48\x89\xF2\x48\x89\xFE\x48\xC7\xC7\x9C\xFF\xFF\xFF\xB8\x01\x01\x00\x00\x0F\x05\xC3", 24);
    size_t stub_close = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 3u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_mmap = code.len;
    db_bytes(&code, "\x49\x89\xCA\xB8\x09\x00\x00\x00\x0F\x05\xC3", 11);
    size_t stub_munmap = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 11u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_socket = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 41u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_connect = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 42u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_accept = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 43u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_bind = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 49u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_listen = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 50u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_setsockopt = code.len;
    db_bytes(&code, "\x49\x89\xCA\xB8\x36\x00\x00\x00\x0F\x05\xC3", 11);
    size_t stub_sendto = code.len;
    db_bytes(&code, "\x49\x89\xCA\xB8\x2C\x00\x00\x00\x0F\x05\xC3", 11);
    size_t stub_recvfrom = code.len;
    db_bytes(&code, "\x49\x89\xCA\xB8\x2D\x00\x00\x00\x0F\x05\xC3", 11);
    size_t stub_clock = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 228u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_sleep = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 35u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_poll = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 7u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_unlink = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 87u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_mkdir = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 83u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_lseek = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 8u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_ioctl = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 16u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0xC3);
    size_t stub_exit = code.len;
    db_u8(&code, 0xB8); db_u32(&code, 60u); db_u8(&code, 0x0F); db_u8(&code, 0x05); db_u8(&code, 0x0F); db_u8(&code, 0x0B);

    if (mod->needs_fmt_rt) emit_fmt_stubs(&code, &fixes, &fmt_offs);
    if (has_czi_so) {
        emit_x64_czi_so_stubs(&code, &fixes, &ui_layout, &ui_offs, &czi_jni);
    }
    if (has_ui) {
        emit_direct_lx_ui_stubs(&code, &fixes, &ui_layout, &ui_offs, &lx_paint_off);
        if (use_cairo) {
            size_t ca_run_off = 0, ca_mark_off = 0;
            build_cairo_rodata(&ui_layout, &ca_ro, &ca_lay);
            emit_direct_lx_cairo_ui_stubs(
                &code, &fixes, &ui_layout, &ca_lay, ui_mode,
                ui_offs.run_off, ui_offs.mark_dirty_off,
                &ca_run_off, &ca_mark_off
            );
            ui_offs.run_off = ca_run_off;
            ui_offs.mark_dirty_off = ca_mark_off;
        }
    }

    LineList lines; memset(&lines, 0, sizeof(lines));
    bool ok = emit_direct_code(mod, false, opt_level, &code, &fixes, fn_offs, lbl_offs, &lines, diags);
    if (!ok) goto cleanup;

    /* Detect referenced external dynamic .so symbols (heap-grown table, zero ld/gcc/zig). */
    ElfDynTable dt;
    memset(&dt, 0, sizeof(dt));
    dt.is_android = mod->is_android;
    bool *reach = elf_compute_reachable(mod);
    bool *ext_used = (bool *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(bool));
    if (!reach || !ext_used || !elf_dyn_init(&dt, mod->extern_count)) {
        free(reach);
        free(ext_used);
        elf_dyn_destroy(&dt);
        ok = false;
        goto cleanup;
    }
    for (size_t i = 0; i < fixes.count; i++) {
        if (fixes.items[i].kind == FIX_CALL_SYSCALL && fixes.items[i].target_id < mod->extern_count &&
            fixes.items[i].fn_idx < mod->func_count && reach[fixes.items[i].fn_idx]) {
            ext_used[fixes.items[i].target_id] = true;
        }
    }
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        if (!ext_used[i]) continue;
        StrView sn = mod->externs[i].sym_name;
        if (is_cz_linux_syscall(sn)) continue;
        size_t stub_off = code.len;
        db_u8(&code, 0xFF); db_u8(&code, 0x25); /* jmp qword ptr [rip + got_slot] */
        size_t jmp_off = code.len;
        db_u32(&code, 0);
        if (!elf_dyn_push(&dt, i, mod->externs[i].lib_name, stub_off, jmp_off)) {
            free(reach);
            free(ext_used);
            elf_dyn_destroy(&dt);
            ok = false;
            goto cleanup;
        }
    }
    if (use_cairo) {
        dlopen_stub_off = code.len;
        db_u8(&code, 0xFF); db_u8(&code, 0x25);
        size_t dl_jmp = code.len; db_u32(&code, 0);
        dlsym_stub_off = code.len;
        db_u8(&code, 0xFF); db_u8(&code, 0x25);
        size_t ds_jmp = code.len; db_u32(&code, 0);
        if (!elf_dyn_push_raw(&dt, "dlopen", "libc.so.6", dlopen_stub_off, dl_jmp) ||
            !elf_dyn_push_raw(&dt, "dlsym", "libc.so.6", dlsym_stub_off, ds_jmp)) {
            free(reach);
            free(ext_used);
            elf_dyn_destroy(&dt);
            ok = false;
            goto cleanup;
        }
    }
    free(ext_used);

    uint64_t page_align = mod->is_android ? 0x4000ULL : 0x1000ULL;
    uint64_t base_va = is_so ? 0ULL : 0x400000ULL;
    uint64_t text_va = base_va + page_align;
    size_t text_file_off = (size_t)page_align;
    size_t ro_file_off = text_file_off + align_up(code.len, (size_t)page_align);
    uint64_t ro_va = text_va + align_up(code.len, page_align);

    DirectBin ro; memset(&ro, 0, sizeof(ro));
    uint64_t *str_vas = (uint64_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&ro, 8u);
        str_vas[i] = ro_va + ro.len;
        if (mod->strings[i].data.len > 0) db_bytes(&ro, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&ro, 0);
    }
    uint64_t rt_true_va = ro_va + ro.len;
    db_bytes(&ro, "true", 4);
    uint64_t rt_false_va = ro_va + ro.len;
    db_bytes(&ro, "false", 5);
    uint64_t rt_empty_va = ro_va + ro.len;
    db_u8(&ro, 0);
    uint64_t czi_spec_va = 0;
    if (has_czi_so) {
        StrBuf czi_spec;
        (void)build_czi_tree_spec(mod, &ui_layout, &czi_spec);
        czi_spec_va = ro_va + ro.len;
        if (czi_spec.len > 0) db_bytes(&ro, czi_spec.data, czi_spec.len);
        db_u8(&ro, 0);
        strbuf_destroy(&czi_spec);
    }
    uint64_t ui_init_strs_va = 0;
    if (has_ui) {
        ui_init_strs_va = ro_va + ro.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const char *tx = ui_layout.leaves[i].text;
            size_t tlen = 0;
            while (tlen < CZ_UI_TEXT_CAP - 1u && tx[tlen] != '\0') tlen++;
            if (tlen > 0) db_bytes(&ro, tx, tlen);
            db_u8(&ro, 0);
        }
    }
    uint64_t lx_sock_va = 0, lx_xauth_va = 0, lx_km_n_va = 0, lx_km_s_va = 0, ca_ro_va = 0;
    if (has_ui) {
        lx_sock_va = ro_va + ro.len;
        db_u16(&ro, 1u); /* AF_UNIX */
        db_bytes(&ro, "/tmp/.X11-unix/X0\0", 18);
        lx_xauth_va = ro_va + ro.len;
        db_bytes(&ro, "/tmp/.Xauthority\0", 17);
        lx_km_n_va = ro_va + ro.len;
        db_bytes(&ro, X11_KEYMAP_NORM, sizeof(X11_KEYMAP_NORM));
        lx_km_s_va = ro_va + ro.len;
        db_bytes(&ro, X11_KEYMAP_SHIFT, sizeof(X11_KEYMAP_SHIFT));
        if (use_cairo) {
            db_pad_to(&ro, 8u);
            ca_ro_va = ro_va + ro.len;
            db_bytes(&ro, ca_ro.data, ca_ro.len);
        }
    }

    uint32_t *exp_idx = NULL, exp_cnt = 0u;
    if (is_so) (void)cz_collect_exports(mod, &exp_idx, &exp_cnt);
    bool emit_dyn = is_so || (dt.dyn_cnt > 0);
    size_t interp_off = 0, interp_len = 0, dynstr_off = 0, dynstr_sz = 0, dynsym_off = 0, dynsym_sz = 0;
    size_t hash_off = 0, hash_sz = 0, rela_off = 0, soname_off = 0;
    if (emit_dyn) {
        if (!is_so && dt.dyn_cnt > 0) {
            interp_off = ro.len;
            const char *ip = mod->is_android ? "/system/bin/linker64" : "/lib64/ld-linux-x86-64.so.2";
            interp_len = strlen(ip) + 1u;
            db_bytes(&ro, ip, interp_len);
        }
        dynstr_off = ro.len;
        db_u8(&ro, 0);
        if (is_so && mod->shared_lib_name && mod->shared_lib_name[0]) {
            soname_off = ro.len - dynstr_off;
            db_bytes(&ro, mod->shared_lib_name, strlen(mod->shared_lib_name) + 1u);
        }
        for (uint32_t li = 0; li < dt.lib_cnt; li++) {
            dt.lib_str_offs[li] = (uint32_t)(ro.len - dynstr_off);
            db_bytes(&ro, dt.libs[li], strlen(dt.libs[li]) + 1u);
        }
        static const char *const CZI_JNI_NAMES[9] = {
            "JNI_OnLoad",
            "Java_com_czlang_host_CzCziActivity_czCziSpec",
            "Java_com_czlang_host_CzCziActivity_czCziLoad",
            "Java_com_czlang_host_CzCziActivity_czCziEvent",
            "Java_com_czlang_host_CzCziActivity_czCziTick",
            "Java_com_czlang_host_CzCziActivity_czCziGetText",
            "Java_com_czlang_host_CzCziActivity_czCziGetVal",
            "Java_com_czlang_host_CzCziActivity_czCziTakeDirty",
            "Java_com_czlang_host_CzActivity_czCziSpec"
        };
        static const uint8_t CZI_JNI_SLOT[9] = { 0, 1, 2, 3, 4, 5, 6, 7, 1 };
        uint32_t czi_map[9];
        uint32_t czi_exp_cnt = 0u;
        if (has_czi_so) {
            for (uint32_t c = 0; c < 9u; c++) {
                bool dup = false;
                for (uint32_t e = 0; e < exp_cnt; e++) {
                    if (str_eq_cstr(mod->funcs[exp_idx[e]].name, CZI_JNI_NAMES[c])) { dup = true; break; }
                }
                if (!dup) czi_map[czi_exp_cnt++] = c;
            }
        }
        uint32_t total_syms = dt.dyn_cnt + exp_cnt + czi_exp_cnt;
        uint32_t *all_name_offs = (uint32_t *)calloc(total_syms ? total_syms : 1u, sizeof(uint32_t));
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            if (dt.dyn_raw_names[k]) {
                dt.sym_str_offs[k] = (uint32_t)(ro.len - dynstr_off);
                db_bytes(&ro, dt.dyn_raw_names[k], strlen(dt.dyn_raw_names[k]) + 1u);
            } else {
                StrView sn = mod->externs[dt.dyn_ext_ids[k]].sym_name;
                dt.sym_str_offs[k] = (uint32_t)(ro.len - dynstr_off);
                db_bytes(&ro, sn.data, sn.len);
                db_u8(&ro, 0);
            }
            if (all_name_offs) all_name_offs[k] = dt.sym_str_offs[k];
        }
        for (uint32_t e = 0; e < exp_cnt; e++) {
            StrView fn_name = mod->funcs[exp_idx[e]].name;
            uint32_t noff = (uint32_t)(ro.len - dynstr_off);
            db_bytes(&ro, fn_name.data, fn_name.len);
            db_u8(&ro, 0);
            if (all_name_offs) all_name_offs[dt.dyn_cnt + e] = noff;
        }
        for (uint32_t c = 0; c < czi_exp_cnt; c++) {
            uint32_t ci = czi_map[c];
            uint32_t noff = (uint32_t)(ro.len - dynstr_off);
            db_bytes(&ro, CZI_JNI_NAMES[ci], strlen(CZI_JNI_NAMES[ci]) + 1u);
            if (all_name_offs) all_name_offs[dt.dyn_cnt + exp_cnt + c] = noff;
        }
        dynstr_sz = ro.len - dynstr_off;
        db_pad_to(&ro, 8u);
        dynsym_off = ro.len;
        db_zeros(&ro, 24u); /* STN_UNDEF */
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            db_u32(&ro, dt.sym_str_offs[k]);
            db_u8(&ro, 0x12u); /* STB_GLOBAL | STT_FUNC */
            db_u8(&ro, 0u);
            db_u16(&ro, 0u);
            db_u64(&ro, 0u);
            db_u64(&ro, 0u);
        }
        for (uint32_t e = 0; e < exp_cnt; e++) {
            uint32_t fi = exp_idx[e];
            uint64_t fsz = (fi + 1u < mod->func_count && fn_offs[fi + 1u] >= fn_offs[fi])
                ? (uint64_t)(fn_offs[fi + 1u] - fn_offs[fi]) : (uint64_t)(code.len - fn_offs[fi]);
            db_u32(&ro, all_name_offs ? all_name_offs[dt.dyn_cnt + e] : 0u);
            db_u8(&ro, 0x12u);
            db_u8(&ro, 0u);
            db_u16(&ro, 1u); /* SHN=1 (.text) */
            db_u64(&ro, text_va + fn_offs[fi]);
            db_u64(&ro, fsz);
        }
        for (uint32_t c = 0; c < czi_exp_cnt; c++) {
            uint32_t slot = CZI_JNI_SLOT[czi_map[c]];
            db_u32(&ro, all_name_offs ? all_name_offs[dt.dyn_cnt + exp_cnt + c] : 0u);
            db_u8(&ro, 0x12u);
            db_u8(&ro, 0u);
            db_u16(&ro, 1u);
            db_u64(&ro, text_va + czi_jni.offs[slot]);
            db_u64(&ro, (uint64_t)czi_jni.sizes[slot]);
        }
        dynsym_sz = ro.len - dynsym_off;
        db_pad_to(&ro, 4u);
        hash_off = ro.len;
        cz_elf_emit_hash_table(&ro, dynstr_off, total_syms, all_name_offs);
        hash_sz = ro.len - hash_off;
        free(all_name_offs);
        if (dt.dyn_cnt > 0) {
            db_pad_to(&ro, 8u);
            rela_off = ro.len;
            db_zeros(&ro, (size_t)dt.dyn_cnt * 24u);
        }
    }

    size_t rw_file_off = ro_file_off + align_up(ro.len, (size_t)page_align);
    uint64_t rw_va = ro_va + align_up(ro.len, page_align);
    DirectBin rw; memset(&rw, 0, sizeof(rw));
    uint64_t *glob_vas = (uint64_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = rw_va + rw.len;
        db_u64(&rw, mod->globals[i].init_u64);
    }
    uint64_t ui_nodes_va = 0, ui_dirty_va = 0, czi_texts_va = 0;
    if (has_ui || has_czi_so) {
        db_pad_to(&rw, 8u);
        ui_nodes_va = rw_va + rw.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const DirectUiLeaf *lf = &ui_layout.leaves[i];
            db_u32(&rw, (uint32_t)lf->kind);
            db_u32(&rw, (uint32_t)lf->widget_id);
            db_u32(&rw, (uint32_t)lf->x);
            db_u32(&rw, (uint32_t)lf->y);
            db_u32(&rw, (uint32_t)lf->w);
            db_u32(&rw, (uint32_t)lf->h);
            db_u32(&rw, lf->rgb);
            db_u32(&rw, (uint32_t)lf->flags);
        }
    }
    if (has_czi_so) {
        db_pad_to(&rw, 8u);
        ui_dirty_va = rw_va + rw.len;
        db_u64(&rw, 0ULL);
        czi_texts_va = rw_va + rw.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const char *tx = ui_layout.leaves[i].text;
            size_t tlen = 0;
            while (tlen < CZ_UI_TEXT_CAP - 1u && tx[tlen] != '\0') tlen++;
            if (tlen > 0) db_bytes(&rw, tx, tlen);
            db_zeros(&rw, CZ_UI_TEXT_CAP - tlen);
        }
    }
    size_t got_off = 0, dyn_off = 0, dyn_sz = 0;
    if (emit_dyn) {
        if (dt.dyn_cnt > 0) {
            db_pad_to(&rw, 8u);
            got_off = rw.len;
            db_zeros(&rw, (size_t)dt.dyn_cnt * 8u);
        }
        db_pad_to(&rw, 8u);
        dyn_off = rw.len;
        for (uint32_t li = 0; li < dt.lib_cnt; li++) {
            db_u64(&rw, 1ULL); db_u64(&rw, (uint64_t)dt.lib_str_offs[li]); /* DT_NEEDED */
        }
        if (soname_off > 0) { db_u64(&rw, 14ULL); db_u64(&rw, (uint64_t)soname_off); } /* DT_SONAME */
        db_u64(&rw, 4ULL); db_u64(&rw, ro_va + hash_off);         /* DT_HASH */
        db_u64(&rw, 5ULL); db_u64(&rw, ro_va + dynstr_off);       /* DT_STRTAB */
        db_u64(&rw, 6ULL); db_u64(&rw, ro_va + dynsym_off);       /* DT_SYMTAB */
        if (dt.dyn_cnt > 0) {
            db_u64(&rw, 7ULL); db_u64(&rw, ro_va + rela_off);     /* DT_RELA */
            db_u64(&rw, 8ULL); db_u64(&rw, (uint64_t)dt.dyn_cnt * 24ULL); /* DT_RELASZ */
            db_u64(&rw, 9ULL); db_u64(&rw, 24ULL);                /* DT_RELAENT */
        }
        db_u64(&rw, 10ULL); db_u64(&rw, (uint64_t)dynstr_sz);     /* DT_STRSZ */
        db_u64(&rw, 11ULL); db_u64(&rw, 24ULL);                   /* DT_SYMENT */
        if (!is_so) { db_u64(&rw, 0x6ffffffbULL); db_u64(&rw, 1ULL); } /* DT_FLAGS_1 = DF_1_NOW */
        db_u64(&rw, 0ULL); db_u64(&rw, 0ULL);                     /* DT_NULL */
        dyn_sz = rw.len - dyn_off;

        /* Populate Elf64_Rela (R_X86_64_GLOB_DAT = 6) and patch .plt jmp [rip + got] */
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            uint64_t gslot_va = rw_va + got_off + (uint64_t)k * 8ULL;
            size_t re = rela_off + (size_t)k * 24u;
            patch_u64(&ro, re + 0u, gslot_va);
            patch_u64(&ro, re + 8u, ((uint64_t)(k + 1u) << 32) | 6ULL);
            patch_u64(&ro, re + 16u, 0ULL);
            uint64_t next_ip_va = text_va + dt.dyn_jmp_offs[k] + 4ULL;
            patch_i32(&code, dt.dyn_jmp_offs[k], (int32_t)((int64_t)gslot_va - (int64_t)next_ip_va));
        }
    }
    size_t rw_filesz = rw.len;
    uint64_t fmt_pos_va = rw_va + align_up(rw.len, 8u);
    uint64_t fmt_buf_va = fmt_pos_va + 8u;
    uint64_t lx_state_va = fmt_buf_va + 16384u;
    uint64_t ca_state_va = lx_state_va + 32u;
    uint64_t ca_ptrs_va  = ca_state_va + (use_cairo ? 64u : 0u);
    uint64_t lx_setup_va = ca_ptrs_va + (use_cairo ? 512u : 0u);
    uint64_t ui_texts_va = has_czi_so ? czi_texts_va : (lx_setup_va + (has_ui ? 16384u : 0u));
    size_t ui_texts_sz = has_ui ? ((size_t)ui_layout.count * CZ_UI_TEXT_CAP) : 0u;
    size_t rw_memsz = align_up(rw.len, 8u) + 8u + 16384u + 32u + (use_cairo ? 576u : 0u) + (has_ui ? 16384u : 0u) + ui_texts_sz;

    for (size_t i = 0; i < fixes.count; i++) {
        const Fixup *fx = &fixes.items[i];
        int64_t target_va = 0;
        if (fx->kind == FIX_JMP_LABEL)         target_va = (int64_t)(text_va + lbl_offs[fx->fn_idx][fx->target_id]);
        else if (fx->kind == FIX_CALL_FN)      target_va = (int64_t)(text_va + fn_offs[fx->target_id]);
        else if (fx->kind == FIX_LEA_STR)      target_va = (int64_t)str_vas[fx->target_id];
        else if (fx->kind == FIX_LEA_GLOBAL)   target_va = (int64_t)glob_vas[fx->target_id];
        else if (fx->kind == FIX_LEA_FN)       target_va = (int64_t)(text_va + fn_offs[fx->target_id]);
        else if (fx->kind == FIX_LEA_FMT_POS)  target_va = (int64_t)fmt_pos_va;
        else if (fx->kind == FIX_LEA_FMT_BUF)  target_va = (int64_t)fmt_buf_va;
        else if (fx->kind == FIX_LEA_RT_TRUE)  target_va = (int64_t)rt_true_va;
        else if (fx->kind == FIX_LEA_RT_FALSE) target_va = (int64_t)rt_false_va;
        else if (fx->kind == FIX_LEA_RT_EMPTY) target_va = (int64_t)rt_empty_va;
        else if (fx->kind == FIX_LEA_UI_DIRTY) target_va = (int64_t)ui_dirty_va;
        else if (fx->kind == FIX_LEA_CZI_SPEC) target_va = (int64_t)czi_spec_va;
        else if (fx->kind == FIX_CALL_FMT_BEGIN)  target_va = (int64_t)(text_va + fmt_offs.begin_off);
        else if (fx->kind == FIX_CALL_FMT_STR)    target_va = (int64_t)(text_va + fmt_offs.str_off);
        else if (fx->kind == FIX_CALL_FMT_INT)    target_va = (int64_t)(text_va + fmt_offs.int_off);
        else if (fx->kind == FIX_CALL_FMT_FINISH) target_va = (int64_t)(text_va + fmt_offs.fin_off);
        else if (fx->kind == FIX_CALL_UI_SET_TEXT)   target_va = (int64_t)(text_va + ui_offs.set_text_off);
        else if (fx->kind == FIX_CALL_UI_GET_TEXT)   target_va = (int64_t)(text_va + ui_offs.get_text_off);
        else if (fx->kind == FIX_CALL_UI_SET_VALUE)  target_va = (int64_t)(text_va + ui_offs.set_value_off);
        else if (fx->kind == FIX_CALL_UI_GET_VALUE)  target_va = (int64_t)(text_va + ui_offs.get_value_off);
        else if (fx->kind == FIX_CALL_UI_MARK_DIRTY) target_va = (int64_t)(text_va + ui_offs.mark_dirty_off);
        else if (fx->kind == FIX_CALL_UI_RUN)     target_va = (int64_t)(text_va + ui_offs.run_off);
        else if (fx->kind == FIX_LEA_UI_NODES)     target_va = (int64_t)ui_nodes_va;
        else if (fx->kind == FIX_LEA_UI_TEXTS)     target_va = (int64_t)ui_texts_va;
        else if (fx->kind == FIX_LEA_UI_INIT_STRS) target_va = (int64_t)ui_init_strs_va;
        else if (fx->kind == FIX_LEA_LX_STATE)    target_va = (int64_t)lx_state_va;
        else if (fx->kind == FIX_LEA_LX_SETUP)    target_va = (int64_t)lx_setup_va;
        else if (fx->kind == FIX_LEA_LX_SOCK)     target_va = (int64_t)lx_sock_va;
        else if (fx->kind == FIX_LEA_LX_XAUTH)    target_va = (int64_t)lx_xauth_va;
        else if (fx->kind == FIX_LEA_LX_KEYMAP_N) target_va = (int64_t)lx_km_n_va;
        else if (fx->kind == FIX_LEA_LX_KEYMAP_S) target_va = (int64_t)lx_km_s_va;
        else if (fx->kind == FIX_LEA_CA_STATE)    target_va = (int64_t)ca_state_va;
        else if (fx->kind == FIX_LEA_CA_PTRS)     target_va = (int64_t)ca_ptrs_va;
        else if (fx->kind == FIX_LEA_CA_RO)       target_va = (int64_t)(ca_ro_va + fx->target_id);
        else if (fx->kind == FIX_CALL_DLOPEN)     target_va = (int64_t)(text_va + dlopen_stub_off);
        else if (fx->kind == FIX_CALL_DLSYM)      target_va = (int64_t)(text_va + dlsym_stub_off);
        else if (fx->kind == FIX_CALL_SYSCALL) {
            StrView sn = mod->externs[fx->target_id].sym_name;
            if (str_eq_cstr(sn, "cz_linux_read"))        target_va = (int64_t)(text_va + stub_read);
            else if (str_eq_cstr(sn, "cz_linux_write"))  target_va = (int64_t)(text_va + stub_write);
            else if (str_eq_cstr(sn, "cz_linux_open"))   target_va = (int64_t)(text_va + stub_open);
            else if (str_eq_cstr(sn, "cz_linux_close"))  target_va = (int64_t)(text_va + stub_close);
            else if (str_eq_cstr(sn, "cz_linux_mmap"))   target_va = (int64_t)(text_va + stub_mmap);
            else if (str_eq_cstr(sn, "cz_linux_munmap")) target_va = (int64_t)(text_va + stub_munmap);
            else if (str_eq_cstr(sn, "cz_linux_socket")) target_va = (int64_t)(text_va + stub_socket);
            else if (str_eq_cstr(sn, "cz_linux_connect")) target_va = (int64_t)(text_va + stub_connect);
            else if (str_eq_cstr(sn, "cz_linux_bind"))   target_va = (int64_t)(text_va + stub_bind);
            else if (str_eq_cstr(sn, "cz_linux_listen")) target_va = (int64_t)(text_va + stub_listen);
            else if (str_eq_cstr(sn, "cz_linux_accept")) target_va = (int64_t)(text_va + stub_accept);
            else if (str_eq_cstr(sn, "cz_linux_setsockopt")) target_va = (int64_t)(text_va + stub_setsockopt);
            else if (str_eq_cstr(sn, "cz_linux_sendto"))     target_va = (int64_t)(text_va + stub_sendto);
            else if (str_eq_cstr(sn, "cz_linux_recvfrom"))   target_va = (int64_t)(text_va + stub_recvfrom);
            else if (str_eq_cstr(sn, "cz_linux_clock_gettime")) target_va = (int64_t)(text_va + stub_clock);
            else if (str_eq_cstr(sn, "cz_linux_nanosleep")) target_va = (int64_t)(text_va + stub_sleep);
            else if (str_eq_cstr(sn, "cz_linux_poll"))      target_va = (int64_t)(text_va + stub_poll);
            else if (str_eq_cstr(sn, "cz_linux_unlink"))    target_va = (int64_t)(text_va + stub_unlink);
            else if (str_eq_cstr(sn, "cz_linux_mkdir"))     target_va = (int64_t)(text_va + stub_mkdir);
            else if (str_eq_cstr(sn, "cz_linux_lseek"))     target_va = (int64_t)(text_va + stub_lseek);
            else if (str_eq_cstr(sn, "cz_linux_ioctl"))     target_va = (int64_t)(text_va + stub_ioctl);
            else if (str_eq_cstr(sn, "cz_linux_exit"))   target_va = (int64_t)(text_va + stub_exit);
            else if (fx->target_id < dt.ext_count && dt.ext_to_dyn[fx->target_id] >= 0) {
                target_va = (int64_t)(text_va + dt.dyn_stub_offs[dt.ext_to_dyn[fx->target_id]]);
            } else if (fx->fn_idx < mod->func_count && !reach[fx->fn_idx]) {
                target_va = (int64_t)(text_va + stub_exit);
            } else {
                SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                      "--direct linux-x64 tidak mengenal extern '%.*s'", (int)sn.len, sn.data);
                ok = false;
                break;
            }
        }
        patch_i32(&code, fx->patch_off, (int32_t)(target_va - (int64_t)(text_va + fx->next_ip)));
    }

    if (ok) {
        /* Elf64_Ehdr (64 B) */
        db_bytes(out, "\x7F" "ELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16);
        db_u16(out, is_so ? 3u : 2u); /* ET_DYN / ET_EXEC */
        db_u16(out, 62u);             /* EM_X86_64 */
        db_u32(out, 1u);              /* EV_CURRENT */
        db_u64(out, is_so ? 0ULL : text_va); /* e_entry */
        db_u64(out, 64u);             /* e_phoff */
        db_u64(out, 0u);
        db_u32(out, 0u);
        uint16_t phnum = is_so ? 6u : ((dt.dyn_cnt > 0) ? 8u : 4u);
        db_u16(out, 64u);
        db_u16(out, 56u);
        db_u16(out, phnum);
        db_u16(out, 0u); db_u16(out, 0u); db_u16(out, 0u);
        if (!is_so && dt.dyn_cnt > 0) {
            /* PT_PHDR (6) */
            db_u32(out, 6u); db_u32(out, 4u);
            db_u64(out, 64u); db_u64(out, base_va + 64ULL); db_u64(out, base_va + 64ULL);
            db_u64(out, (uint64_t)phnum * 56ULL); db_u64(out, (uint64_t)phnum * 56ULL); db_u64(out, 8u);
            /* PT_INTERP (3) */
            db_u32(out, 3u); db_u32(out, 4u);
            db_u64(out, ro_file_off + interp_off); db_u64(out, ro_va + interp_off); db_u64(out, ro_va + interp_off);
            db_u64(out, interp_len); db_u64(out, interp_len); db_u64(out, 1u);
        }
        if (emit_dyn) {
            /* PT_LOAD 0: headers page (PF_R = 4) */
            db_u32(out, 1u); db_u32(out, 4u);
            db_u64(out, 0u); db_u64(out, base_va); db_u64(out, base_va);
            db_u64(out, page_align); db_u64(out, page_align); db_u64(out, page_align);
        }
        /* PT_LOAD: .text (PF_R | PF_X = 5) */
        db_u32(out, 1u); db_u32(out, 5u);
        db_u64(out, text_file_off); db_u64(out, text_va); db_u64(out, text_va);
        db_u64(out, code.len); db_u64(out, code.len); db_u64(out, page_align);
        /* PT_LOAD: .rodata (PF_R = 4) */
        db_u32(out, 1u); db_u32(out, 4u);
        db_u64(out, ro_file_off); db_u64(out, ro_va); db_u64(out, ro_va);
        db_u64(out, ro.len ? ro.len : 1u); db_u64(out, ro.len ? ro.len : 1u); db_u64(out, page_align);
        /* PT_LOAD: .data/.bss (PF_R | PF_W = 6) */
        db_u32(out, 1u); db_u32(out, 6u);
        db_u64(out, rw_file_off); db_u64(out, rw_va); db_u64(out, rw_va);
        db_u64(out, rw_filesz); db_u64(out, rw_memsz); db_u64(out, page_align);
        if (emit_dyn) {
            /* PT_DYNAMIC (2) */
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
        if (code.oom || ro.oom || rw.oom || fixes.oom || out->oom) ok = false;
    }

    free(exp_idx);
    elf_dyn_destroy(&dt);
    free(reach);
    free(str_vas);
    free(glob_vas);
    direct_bin_destroy(&rw);
    direct_bin_destroy(&ro);
cleanup:
    direct_bin_destroy(&ca_ro);
    free(lines.items);
    free(ui_layout.leaves);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fixes.items);
    direct_bin_destroy(&code);
    return ok;
}

