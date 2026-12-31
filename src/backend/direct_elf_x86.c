#include "direct_x86_int.h"
#include "../common/ui_theme.h"

/*
 * Direct ELF32 (linux-x86 / EM_386) zero-libc executable emitter.
 * Base VA = 0x08048000, pure int 0x80 syscall stubs for all 22 cz_linux_* APIs,
 * pure-protocol X11 wire UI (zero libX11 dependency), and automatic
 * PT_INTERP (/lib/ld-linux.so.2) + PT_DYNAMIC/DT_REL for dynamic .so symbols.
 */

static void e32_mov_reg_sym(DirectBin *c, X32FixList *fl, uint8_t reg, X32SymId s) {
    db_u8(c, (uint8_t)(0xB8u + reg));
    x32_fix_push(fl, X32F_ABS_SYM, c->len, 0, (uint32_t)s);
    db_u32(c, 0);
}

static size_t e32_stub_args(DirectBin *c, uint32_t sys_nr, uint32_t nargs, bool is_mmap2, bool skip_arg2_hi) {
    size_t off = c->len;
    db_bytes(c, "\x53\x56\x57\x55", 4);
    if (is_mmap2) {
        /* cz_linux_mmap(addr, len, prot, flags, fd, off: i64) -> off_pgoff = off >> 12 */
        db_bytes(c, "\x8B\x5C\x24\x14\x8B\x4C\x24\x18\x8B\x54\x24\x1C", 12);
        db_bytes(c, "\x8B\x74\x24\x20\x8B\x7C\x24\x24\x8B\x44\x24\x28\x8B\x6C\x24\x2C", 16);
        db_bytes(c, "\x0F\xAC\xE8\x0C\x89\xC5", 6);
    } else if (skip_arg2_hi) {
        /* cz_linux_ioctl(fd, req: u64, arg: ptr) / cz_linux_lseek(fd, off: i64, whence: i32) */
        db_bytes(c, "\x8B\x5C\x24\x14\x8B\x4C\x24\x18\x8B\x54\x24\x20", 12);
        db_u8(c, 0xB8u); db_u32(c, sys_nr);
        db_bytes(c, "\xCD\x80\x99\x5D\x5F\x5E\x5B\xC3", 8);
        return off;
    } else {
        if (nargs >= 1u) db_bytes(c, "\x8B\x5C\x24\x14", 4);
        if (nargs >= 2u) db_bytes(c, "\x8B\x4C\x24\x18", 4);
        if (nargs >= 3u) db_bytes(c, "\x8B\x54\x24\x1C", 4);
        if (nargs >= 4u) db_bytes(c, "\x8B\x74\x24\x20", 4);
        if (nargs >= 5u) db_bytes(c, "\x8B\x7C\x24\x24", 4);
        if (nargs >= 6u) db_bytes(c, "\x8B\x6C\x24\x28", 4);
    }
    db_u8(c, 0xB8u); db_u32(c, sys_nr);
    db_bytes(c, "\xCD\x80", 2);
    if (sys_nr == 3u || sys_nr == 4u || sys_nr == 369u || sys_nr == 371u) db_u8(c, 0x99u);
    db_bytes(c, "\x5D\x5F\x5E\x5B\xC3", 5);
    return off;
}

static size_t e32_stub_accept(DirectBin *c) {
    size_t off = c->len;
    db_bytes(c, "\x53\x56\x57\x55", 4);
    db_bytes(c, "\x8B\x5C\x24\x14\x8B\x4C\x24\x18\x8B\x54\x24\x1C\x31\xF6", 14);
    db_u8(c, 0xB8u); db_u32(c, 364u);
    db_bytes(c, "\xCD\x80\x5D\x5F\x5E\x5B\xC3", 7);
    return off;
}

/* Pure X11 wire-protocol UI over AF_UNIX /tmp/.X11-unix/X0 (int 0x80, zero libX11).
 * g_lx_state (16B RW .bss): [+0]=fd(i32), [+4]=win_id(u32), [+8]=gc_id(u32), [+12]=focus_idx(i32) */
static void e32_emit_x11_ui(
    DirectBin *c,
    X32FixList *fl,
    const DirectUiLayout *ul,
    size_t h_offs[X32H_COUNT]
) {
    uint32_t bg_rgb  = ul->dark ? CZ_UI_BG_DARK     : CZ_UI_BG_LIGHT;
    uint32_t btn_rgb = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc_rgb = CZ_UI_ACCENT;

    /* lx32_wr_all(buf, len) -> eax=1 ok / 0 err */
    size_t wr_off = c->len;
    db_bytes(c, "\x53\x56\x57", 3);
    db_bytes(c, "\x8B\x74\x24\x10\x8B\x7C\x24\x14", 8); /* esi=buf, edi=len */
    e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE);
    db_bytes(c, "\x8B\x18", 2);                         /* ebx=fd */
    size_t wr_l = c->len;
    db_bytes(c, "\x85\xFF", 2); size_t wr_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\xF1\x89\xFA\xB8\x04\x00\x00\x00\xCD\x80", 11); /* SYS_write(4) */
    db_bytes(c, "\x85\xC0", 2); size_t wr_err = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x01\xC6\x29\xC7", 4); db_jmp_to(c, wr_l);
    db_patch_here(c, wr_ok); db_bytes(c, "\xB8\x01\x00\x00\x00", 5); size_t wr_e = db_jmp_rel32(c);
    db_patch_here(c, wr_err); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, wr_e); db_bytes(c, "\x5F\x5E\x5B\xC3", 4);

    /* lx32_rd_all(buf, len) -> eax=1 ok / 0 err */
    size_t rd_off = c->len;
    db_bytes(c, "\x53\x56\x57", 3);
    db_bytes(c, "\x8B\x74\x24\x10\x8B\x7C\x24\x14", 8);
    e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE);
    db_bytes(c, "\x8B\x18", 2);
    size_t rd_l = c->len;
    db_bytes(c, "\x85\xFF", 2); size_t rd_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\xF1\x89\xFA\xB8\x03\x00\x00\x00\xCD\x80", 11); /* SYS_read(3) */
    db_bytes(c, "\x85\xC0", 2); size_t rd_err = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x01\xC6\x29\xC7", 4); db_jmp_to(c, rd_l);
    db_patch_here(c, rd_ok); db_bytes(c, "\xB8\x01\x00\x00\x00", 5); size_t rd_e = db_jmp_rel32(c);
    db_patch_here(c, rd_err); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, rd_e); db_bytes(c, "\x5F\x5E\x5B\xC3", 4);

    /* lx32_box_op(x, y, w, h, rgb, opcode): [ebp+8..28] */
    size_t box_off = c->len;
    db_bytes(c, "\x55\x89\xE5\x83\xEC\x24", 6);
    e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE);
    db_bytes(c, "\x8B\x48\x04\x8B\x50\x08", 6);         /* ecx=win_id, edx=gc_id */
    db_bytes(c, "\xC7\x04\x24\x38\x00\x04\x00", 7);     /* ChangeGC(gc, GCForeground=4, rgb) */
    db_bytes(c, "\x89\x54\x24\x04", 4);
    db_bytes(c, "\xC7\x44\x24\x08\x04\x00\x00\x00", 8);
    db_bytes(c, "\x8B\x45\x18\x89\x44\x24\x0C", 7);
    db_bytes(c, "\x8A\x45\x1C\x88\x44\x24\x10\xC6\x44\x24\x11\x00\x66\xC7\x44\x24\x12\x05\x00", 19);
    db_bytes(c, "\x89\x4C\x24\x14\x89\x54\x24\x18", 8);
    db_bytes(c, "\x66\x8B\x45\x08\x66\x89\x44\x24\x1C", 9);
    db_bytes(c, "\x66\x8B\x45\x0C\x66\x89\x44\x24\x1E", 9);
    db_bytes(c, "\x66\x8B\x45\x10\x66\x89\x44\x24\x20", 9);
    db_bytes(c, "\x66\x8B\x45\x14\x66\x89\x44\x24\x22", 9);
    db_bytes(c, "\x89\xE0\x6A\x24\x50", 5); db_call_to(c, wr_off);
    db_bytes(c, "\x89\xEC\x5D\xC3", 4);

    /* lx32_draw_text(x, y, cstr, fg, bg): [ebp+8..24] */
    size_t txt_off = c->len;
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x81\xEC\x24\x01\x00\x00", 12); /* [esp..esp+291] */
    db_bytes(c, "\x8B\x75\x10\x31\xC9", 5);             /* esi=cstr, ecx=len */
    size_t sl_l = c->len;
    db_bytes(c, "\x80\x3C\x0E\x00", 4); size_t sl_e = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\x81\xF9\xFF\x00\x00\x00", 7); size_t sl_c = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, sl_l);
    db_patch_here(c, sl_e); db_patch_here(c, sl_c);
    db_bytes(c, "\x85\xC9", 2); size_t tx_emp = db_jcc_rel32(c, 0x84);
    e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE);
    db_bytes(c, "\x8B\x58\x04\x8B\x50\x08", 6);         /* ebx=win_id, edx=gc_id */
    db_bytes(c, "\xC7\x04\x24\x38\x00\x05\x00", 7);     /* ChangeGC(gc, 12, fg, bg) */
    db_bytes(c, "\x89\x54\x24\x04", 4);
    db_bytes(c, "\xC7\x44\x24\x08\x0C\x00\x00\x00", 8);
    db_bytes(c, "\x8B\x45\x14\x89\x44\x24\x0C", 7);
    db_bytes(c, "\x8B\x45\x18\x89\x44\x24\x10", 7);
    db_bytes(c, "\x8D\x79\x13\x83\xE7\xFC", 6);         /* edi = (len+19) & ~3 */
    db_bytes(c, "\xC6\x44\x24\x14\x4C\x88\x4C\x24\x15", 9); /* ImageText8(76), len */
    db_bytes(c, "\x89\xF8\xC1\xE8\x02\x66\x89\x44\x24\x16", 10);
    db_bytes(c, "\x89\x5C\x24\x18\x89\x54\x24\x1C", 8);
    db_bytes(c, "\x66\x8B\x45\x08\x66\x89\x44\x24\x20", 9);
    db_bytes(c, "\x66\x8B\x45\x0C\x66\x89\x44\x24\x22", 9);
    db_bytes(c, "\x57\x8D\x7C\x24\x28\xF3\xA4\x5F", 8); /* rep movsb into [esp+36] */
    db_bytes(c, "\x83\xC7\x14\x89\xE0\x57\x50", 7); db_call_to(c, wr_off);
    db_patch_here(c, tx_emp);
    db_bytes(c, "\x8D\x65\xF4\x5F\x5E\x5B\x5D\xC3", 8);

    /* ui_set_text(wid, ptr, len) */
    h_offs[X32H_UI_SET_TEXT] = c->len;
    db_bytes(c, "\x53\x56\x57", 3);
    e32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    e32_mov_reg_sym(c, fl, 7, X32S_UI_TEXTS);
    db_bytes(c, "\x8B\x54\x24\x10\x31\xC0", 6);
    size_t st_l = c->len;
    db_u8(c, 0x3Du); db_u32(c, ul->count); size_t st_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x39\x53\x04", 3); size_t st_f = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xC3\x20\x81\xC7\x00\x02\x00\x00\x40", 10); db_jmp_to(c, st_l);
    db_patch_here(c, st_f);
    db_bytes(c, "\x8B\x74\x24\x14\x8B\x4C\x24\x18\x81\xF9\xFF\x01\x00\x00", 14);
    size_t st_k = db_jcc_rel32(c, 0x86); db_bytes(c, "\xB9\xFF\x01\x00\x00", 5);
    db_patch_here(c, st_k);
    db_bytes(c, "\xF3\xA4\xC6\x07\x00", 5);
    db_patch_here(c, st_d); db_bytes(c, "\x5F\x5E\x5B\xC3", 4);

    /* ui_get_text(sret, wid) */
    h_offs[X32H_UI_GET_TEXT] = c->len;
    db_bytes(c, "\x53\x56", 2);
    e32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    e32_mov_reg_sym(c, fl, 6, X32S_UI_TEXTS);
    db_bytes(c, "\x8B\x54\x24\x10\x31\xC0", 6);
    size_t gt_l = c->len;
    db_u8(c, 0x3Du); db_u32(c, ul->count); size_t gt_m = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x39\x53\x04", 3); size_t gt_f = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xC3\x20\x81\xC6\x00\x02\x00\x00\x40", 10); db_jmp_to(c, gt_l);
    db_patch_here(c, gt_f);
    db_bytes(c, "\x31\xC9", 2);
    size_t gt_len = c->len;
    db_bytes(c, "\x80\x3C\x0E\x00", 4); size_t gt_le = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\x81\xF9\xFF\x01\x00\x00", 7); size_t gt_lc = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, gt_len);
    db_patch_here(c, gt_le); db_patch_here(c, gt_lc);
    db_bytes(c, "\x8B\x44\x24\x0C\x89\x30\x89\x48\x04\x5E\x5B\xC3", 12);
    db_patch_here(c, gt_m);
    db_bytes(c, "\x8B\x44\x24\x0C\xC7\x00\x00\x00\x00\x00\xC7\x40\x04\x00\x00\x00\x00\x5E\x5B\xC3", 20);

    /* ui_set_value(wid, val) / ui_get_value(wid) -> edx:eax (i64) */
    h_offs[X32H_UI_SET_VALUE] = c->len;
    db_bytes(c, "\x53", 1); e32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    db_bytes(c, "\x8B\x54\x24\x08\x8B\x4C\x24\x0C\x31\xC0", 10);
    size_t sv_l = c->len; db_u8(c, 0x3Du); db_u32(c, ul->count); size_t sv_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x39\x53\x04", 3); size_t sv_f = db_jcc_rel32(c, 0x84); db_bytes(c, "\x83\xC3\x20\x40", 4); db_jmp_to(c, sv_l);
    db_patch_here(c, sv_f); db_bytes(c, "\x89\x4B\x1C", 3);
    db_patch_here(c, sv_d); db_bytes(c, "\x5B\xC3", 2);

    h_offs[X32H_UI_GET_VALUE] = c->len;
    db_bytes(c, "\x53", 1); e32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    db_bytes(c, "\x8B\x54\x24\x08\x31\xC0", 6);
    size_t gv_l = c->len; db_u8(c, 0x3Du); db_u32(c, ul->count); size_t gv_m = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x39\x53\x04", 3); size_t gv_f = db_jcc_rel32(c, 0x84); db_bytes(c, "\x83\xC3\x20\x40", 4); db_jmp_to(c, gv_l);
    db_patch_here(c, gv_f); db_bytes(c, "\x8B\x43\x1C\x99\x5B\xC3", 6);
    db_patch_here(c, gv_m); db_bytes(c, "\x31\xC0\x31\xD2\x5B\xC3", 6);

    /* lx32_paint() */
    size_t paint_off = c->len;
    db_bytes(c, "\x53\x56\x57\x55", 4);
    db_bytes(c, "\x6A\x46\x68", 3); db_u32(c, bg_rgb);
    db_u8(c, 0x68u); db_u32(c, (uint32_t)(ul->height + 200));
    db_u8(c, 0x68u); db_u32(c, (uint32_t)(ul->width + 200));
    db_bytes(c, "\x6A\x00\x6A\x00", 4); db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);

    e32_mov_reg_sym(c, fl, 6, X32S_UI_NODES);
    e32_mov_reg_sym(c, fl, 7, X32S_UI_TEXTS);
    db_bytes(c, "\x31\xED", 2); /* ebp = i = 0 */
    size_t p_loop = c->len;
    db_bytes(c, "\x81\xFD", 2); db_u32(c, ul->count); size_t p_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8B\x06", 2);
    db_bytes(c, "\x83\xF8\x03", 3); size_t p_lbl = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x04", 3); size_t p_btn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0A", 3); size_t p_tab = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3); size_t p_inp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x09", 3); size_t p_ta  = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0B", 3); size_t p_lst = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3); size_t p_chk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x07", 3); size_t p_prg = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x08", 3); size_t p_sld = db_jcc_rel32(c, 0x84);
    size_t p_n1 = db_jmp_rel32(c);

    /* LABEL */
    db_patch_here(c, p_lbl);
    db_u8(c, 0x68u); db_u32(c, bg_rgb);
    db_bytes(c, "\xFF\x76\x18\x57", 4);
    db_bytes(c, "\x8B\x46\x0C\x83\xC0\x10\x50\xFF\x76\x08", 10);
    db_call_to(c, txt_off); db_bytes(c, "\x83\xC4\x14", 3);
    size_t p_n2 = db_jmp_rel32(c);

    /* BUTTON / TAB / INPUT / TEXTAREA / LIST */
    db_patch_here(c, p_btn); db_patch_here(c, p_tab);
    db_u8(c, 0xBBu); db_u32(c, btn_rgb);
    size_t do_bi = db_jmp_rel32(c);
    db_patch_here(c, p_inp); db_patch_here(c, p_ta); db_patch_here(c, p_lst);
    db_u8(c, 0xBBu); db_u32(c, inp_rgb);
    db_patch_here(c, do_bi);
    db_bytes(c, "\x6A\x46\x53\xFF\x76\x14\xFF\x76\x10\xFF\x76\x0C\xFF\x76\x08", 15);
    db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_bytes(c, "\x6A\x43\x68", 3); db_u32(c, brd_rgb);
    db_bytes(c, "\x8B\x46\x14\x48\x50\x8B\x46\x10\x48\x50\xFF\x76\x0C\xFF\x76\x08", 16);
    db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);
    /* Active indicator for TAB (10) */
    db_bytes(c, "\x83\x3E\x0A", 3); size_t nt = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);
    size_t tc_l = c->len;
    db_bytes(c, "\x0F\xB6\x14\x07\x84\xD2", 6); size_t tc_e = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t tc1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t tc2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, tc1); db_u8(c, 0x41u);
    db_patch_here(c, tc2); db_bytes(c, "\x40\x3D\xFF\x00\x00\x00", 6); size_t tc_m = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, tc_l);
    db_patch_here(c, tc_e); db_patch_here(c, tc_m);
    db_bytes(c, "\x8B\x46\x10\x31\xD2\xF7\xF1\x89\xC2", 9); /* edx=seg_w */
    db_bytes(c, "\x8B\x46\x1C\x85\xC0", 5); size_t tg0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, tg0); db_bytes(c, "\x39\xC8", 2); size_t tlt = db_jcc_rel32(c, 0x8C); db_bytes(c, "\x8D\x41\xFF", 3);
    db_patch_here(c, tlt); db_bytes(c, "\x0F\xAF\xC2\x03\x46\x08", 6);
    db_bytes(c, "\x6A\x46\x68", 3); db_u32(c, acc_rgb);
    db_bytes(c, "\x6A\x03\x52\x8B\x4E\x0C\x03\x4E\x14\x83\xE9\x03\x51\x50", 14);
    db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_patch_here(c, nt);
    /* Active indicator for LIST (11) */
    db_bytes(c, "\x83\x3E\x0B", 3); size_t nl = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8B\x46\x1C\x85\xC0", 5); size_t lg0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, lg0);
    db_bytes(c, "\x6B\xC0\x14\x8B\x4E\x14\x83\xE9\x14\x39\xC8", 11);
    size_t lok = db_jcc_rel32(c, 0x8E); db_bytes(c, "\x89\xC8", 2);
    db_patch_here(c, lok);
    db_bytes(c, "\x03\x46\x0C\x83\xC0\x02", 6);
    db_bytes(c, "\x6A\x46\x68", 3); db_u32(c, acc_rgb);
    db_bytes(c, "\x6A\x12\x6A\x04\x50\xFF\x76\x08", 8);
    db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_patch_here(c, nl);
    db_bytes(c, "\x53\xFF\x76\x18\x57", 5);
    db_bytes(c, "\x8B\x46\x0C\x83\xC0\x14\x50\x8B\x46\x08\x83\xC0\x0A\x50", 14);
    db_call_to(c, txt_off); db_bytes(c, "\x83\xC4\x14", 3);
    size_t p_n3 = db_jmp_rel32(c);

    /* CHECKBOX */
    db_patch_here(c, p_chk);
    db_bytes(c, "\x6A\x46", 2);
    db_bytes(c, "\xF6\x46\x1C\x01", 4); size_t cko = db_jcc_rel32(c, 0x84);
    db_u8(c, 0x68u); db_u32(c, acc_rgb); size_t ckc = db_jmp_rel32(c);
    db_patch_here(c, cko); db_u8(c, 0x68u); db_u32(c, btn_rgb);
    db_patch_here(c, ckc);
    db_bytes(c, "\x6A\x10\x6A\x10\x8B\x46\x0C\x83\xC0\x04\x50\xFF\x76\x08", 14);
    db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_u8(c, 0x68u); db_u32(c, bg_rgb);
    db_bytes(c, "\xFF\x76\x18\x57\x8B\x46\x0C\x83\xC0\x10\x50\x8B\x46\x08\x83\xC0\x18\x50", 18);
    db_call_to(c, txt_off); db_bytes(c, "\x83\xC4\x14", 3);
    size_t p_n4 = db_jmp_rel32(c);

    /* PROGRESS / SLIDER */
    db_patch_here(c, p_prg); db_patch_here(c, p_sld);
    db_bytes(c, "\x6A\x46\x68", 3); db_u32(c, btn_rgb);
    db_bytes(c, "\x6A\x0C\xFF\x76\x10\x8B\x46\x0C\x83\xC0\x04\x50\xFF\x76\x08", 15);
    db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_bytes(c, "\x8B\x46\x10\x0F\xAF\x46\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1", 16);
    db_bytes(c, "\x6A\x46\x68", 3); db_u32(c, acc_rgb);
    db_bytes(c, "\x6A\x0C\x50\x8B\x46\x0C\x83\xC0\x04\x50\xFF\x76\x08", 13);
    db_call_to(c, box_off); db_bytes(c, "\x83\xC4\x18", 3);

    db_patch_here(c, p_n1); db_patch_here(c, p_n2); db_patch_here(c, p_n3); db_patch_here(c, p_n4);
    db_bytes(c, "\x83\xC6\x20\x81\xC7\x00\x02\x00\x00\x45", 10); db_jmp_to(c, p_loop);
    db_patch_here(c, p_done); db_bytes(c, "\x5D\x5F\x5E\x5B\xC3", 5);

    /* ui_mark_dirty(wid) -> lx32_paint() */
    h_offs[X32H_UI_MARK_DIRTY] = c->len;
    db_jmp_to(c, paint_off);

    /* ui_run() -> eax */
    h_offs[X32H_UI_RUN] = c->len;
    /* [esp+0..71] = pkt/ev/pollfd, [ebp-272..-17] = auth buf (256B) */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x81\xEC\x50\x01\x00\x00", 12);
    /* socket(AF_UNIX=1, SOCK_STREAM=1, 0) via SYS_socket(359) */
    db_bytes(c, "\xBB\x01\x00\x00\x00\xB9\x01\x00\x00\x00\x31\xD2\xB8\x67\x01\x00\x00\xCD\x80", 19);
    db_bytes(c, "\x85\xC0", 2); size_t sk_ok = db_jcc_rel32(c, 0x89);
    db_bytes(c, "\xB8\x02\x00\x00\x00", 5); size_t run_ret = db_jmp_rel32(c);
    db_patch_here(c, sk_ok);
    db_bytes(c, "\x89\xC3", 2); /* ebx=fd */
    e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE); db_bytes(c, "\x89\x18", 2);
    /* connect(fd, &sockaddr_un, 21) via SYS_connect(362) */
    e32_mov_reg_sym(c, fl, 1, X32S_UI_SOCK);
    db_bytes(c, "\xBA\x15\x00\x00\x00\xB8\x6A\x01\x00\x00\xCD\x80", 12);
    db_bytes(c, "\x85\xC0", 2); size_t cn_ok = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xB8\x03\x00\x00\x00", 5); size_t run_cls = db_jmp_rel32(c);
    db_patch_here(c, cn_ok);
    /* open("/tmp/.Xauthority", O_RDONLY=0, 0) via SYS_open(5) */
    e32_mov_reg_sym(c, fl, 3, X32S_UI_XAUTH);
    db_bytes(c, "\x31\xC9\x31\xD2\xB8\x05\x00\x00\x00\xCD\x80", 11);
    db_bytes(c, "\x85\xC0", 2); size_t no_a1 = db_jcc_rel32(c, 0x88);
    db_bytes(c, "\x89\xC3", 2);
    db_bytes(c, "\x8D\x8D", 2); db_u32(c, (uint32_t)-272);
    db_bytes(c, "\xBA\x00\x01\x00\x00\xB8\x03\x00\x00\x00\xCD\x80", 12); /* read */
    db_bytes(c, "\x89\xC6", 2); /* esi=nread */
    db_bytes(c, "\xB8\x06\x00\x00\x00\xCD\x80", 7); /* close */
    db_bytes(c, "\x83\xFE\x24", 3); size_t no_a2 = db_jcc_rel32(c, 0x8C);
    db_bytes(c, "\x83\xEE\x24\x31\xFF", 5);
    size_t sc_l = c->len;
    db_bytes(c, "\x39\xF7", 2); size_t no_a3 = db_jcc_rel32(c, 0x8F);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-272); db_bytes(c, "\x01\xF8", 2);
    db_bytes(c, "\x81\x38\x4D\x49\x54\x2D", 6); size_t sc_n1 = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x66\x81\x78\x12\x00\x10", 6); size_t sc_n2 = db_jcc_rel32(c, 0x85);
    /* Build 48B auth packet at [esp] */
    db_bytes(c, "\x89\xC6\x89\xE7\xB9\x0C\x00\x00\x00\x31\xC0\xF3\xAB", 13);
    db_bytes(c, "\xC7\x04\x24\x6C\x00\x0B\x00\x66\xC7\x44\x24\x06\x12\x00\x66\xC7\x44\x24\x08\x10\x00", 21);
    db_bytes(c, "\x8D\x7C\x24\x0C\xB9\x12\x00\x00\x00\xF3\xA4", 11);
    db_bytes(c, "\x83\xC6\x02\x8D\x7C\x24\x20\xB9\x10\x00\x00\x00\xF3\xA4", 14);
    db_bytes(c, "\x89\xE0\x6A\x30\x50", 5); db_call_to(c, wr_off); db_bytes(c, "\x83\xC4\x08", 3);
    size_t sent_st = db_jmp_rel32(c);
    db_patch_here(c, sc_n1); db_patch_here(c, sc_n2); db_u8(c, 0x47u); db_jmp_to(c, sc_l);

    db_patch_here(c, no_a1); db_patch_here(c, no_a2); db_patch_here(c, no_a3);
    db_bytes(c, "\xC7\x04\x24\x6C\x00\x0B\x00\xC7\x44\x24\x04\x00\x00\x00\x00\xC7\x44\x24\x08\x00\x00\x00\x00", 23);
    db_bytes(c, "\x89\xE0\x6A\x0C\x50", 5); db_call_to(c, wr_off); db_bytes(c, "\x83\xC4\x08", 3);
    db_patch_here(c, sent_st);

    /* Read 8B setup reply header */
    db_bytes(c, "\x89\xE0\x6A\x08\x50", 5); db_call_to(c, rd_off); db_bytes(c, "\x83\xC4\x08", 3);
    db_bytes(c, "\x85\xC0", 2); size_t shf1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\x3C\x24\x01", 4); size_t shf2 = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x0F\xB7\x74\x24\x06\xC1\xE6\x02\x89\xF7", 10); /* esi=slen, edi=slen */
    db_bytes(c, "\x81\xFE\x00\x40\x00\x00", 6); size_t slok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\xBE\x00\x40\x00\x00", 5);
    db_patch_here(c, slok); db_bytes(c, "\x29\xF7", 2);
    e32_mov_reg_sym(c, fl, 0, X32S_UI_SETUP);
    db_bytes(c, "\x56\x50", 2); db_call_to(c, rd_off); db_bytes(c, "\x83\xC4\x08", 3);
    size_t dr_l = c->len;
    db_bytes(c, "\x85\xFF", 2); size_t dr_e = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x89\xFE\x81\xFE\x00\x01\x00\x00", 8); size_t dc_ok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\xBE\x00\x01\x00\x00", 5);
    db_patch_here(c, dc_ok); db_bytes(c, "\x29\xF7", 2);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-272);
    db_bytes(c, "\x56\x50", 2); db_call_to(c, rd_off); db_bytes(c, "\x83\xC4\x08", 3);
    db_jmp_to(c, dr_l);
    db_patch_here(c, dr_e);

    /* Parse rid_base, screen, win_id, gc_id */
    e32_mov_reg_sym(c, fl, 6, X32S_UI_SETUP);
    db_bytes(c, "\x8B\x5E\x04\x0F\xB7\x46\x10\x83\xC0\x03\x83\xE0\xFC", 13);
    db_bytes(c, "\x0F\xB6\x4E\x15\xC1\xE1\x03\x01\xC8\x83\xC0\x20\x01\xC6", 14); /* esi=screen */
    db_bytes(c, "\x89\xD8\x83\xC8\x01\x89\xD9\x83\xC9\x02", 10); /* eax=win, ecx=gc */
    e32_mov_reg_sym(c, fl, 2, X32S_UI_STATE);
    db_bytes(c, "\x89\x42\x04\x89\x4A\x08", 6);
    /* Zero 64B at [esp], build CreateWindow(40B) + CreateGC(16B) */
    db_bytes(c, "\x89\xE7\x50\x51\xB9\x10\x00\x00\x00\x31\xC0\xF3\xAB\x59\x58", 15);
    db_bytes(c, "\xC6\x04\x24\x01\x0F\xB6\x56\x26\x88\x54\x24\x01", 12);
    db_bytes(c, "\x66\xC7\x44\x24\x02\x0A\x00\x89\x44\x24\x04", 11);
    db_bytes(c, "\x8B\x16\x89\x54\x24\x08", 6);
    db_bytes(c, "\x66\xC7\x44\x24\x10", 5); db_u16(c, (uint16_t)ul->width);
    db_bytes(c, "\x66\xC7\x44\x24\x12", 5); db_u16(c, (uint16_t)ul->height);
    db_bytes(c, "\x66\xC7\x44\x24\x16\x01\x00\x8B\x56\x20\x89\x54\x24\x18", 14);
    db_bytes(c, "\xC7\x44\x24\x1C\x02\x08\x00\x00\xC7\x44\x24\x20", 12); db_u32(c, bg_rgb);
    db_bytes(c, "\xC7\x44\x24\x24\x0D\x80\x02\x00", 8);
    db_bytes(c, "\xC7\x44\x24\x28\x37\x00\x04\x00\x89\x4C\x24\x2C\x89\x44\x24\x30", 16);
    db_bytes(c, "\x89\xE0\x6A\x38\x50", 5); db_call_to(c, wr_off); db_bytes(c, "\x83\xC4\x08", 3);

    /* Unpack compact initial strings from ro -> rw .bss ui_texts[i*512] */
    e32_mov_reg_sym(c, fl, 6, X32S_UI_INIT_STRS);
    e32_mov_reg_sym(c, fl, 7, X32S_UI_TEXTS);
    db_bytes(c, "\x31\xD2", 2);
    size_t uo = c->len; db_bytes(c, "\x81\xFA", 2); db_u32(c, ul->count); size_t ud = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x31\xC9", 2);
    size_t ui = c->len; db_bytes(c, "\x8A\x06\x46\x84\xC0", 5); size_t un = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t us = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x04\x0F\x41", 4); db_patch_here(c, us); db_jmp_to(c, ui);
    db_patch_here(c, un); db_bytes(c, "\xC6\x04\x0F\x00\x81\xC7\x00\x02\x00\x00\x42", 11); db_jmp_to(c, uo);
    db_patch_here(c, ud);

    if (ul->load_fn_idx >= 0) { db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)ul->load_fn_idx); db_u32(c, 0); }
    /* MapWindow(8B) + focus_idx = -1 */
    e32_mov_reg_sym(c, fl, 2, X32S_UI_STATE);
    db_bytes(c, "\x8B\x42\x04\xC7\x04\x24\x08\x00\x02\x00\x89\x44\x24\x04", 14);
    db_bytes(c, "\xC7\x42\x0C\xFF\xFF\xFF\xFF", 7);
    db_bytes(c, "\x89\xE0\x6A\x08\x50", 5); db_call_to(c, wr_off); db_bytes(c, "\x83\xC4\x08", 3);

    /* Event loop */
    size_t ev_loop = c->len;
    size_t pt_err = 0; bool has_pt = (ul->timer_fn_idx >= 0);
    if (has_pt) {
        e32_mov_reg_sym(c, fl, 2, X32S_UI_STATE);
        db_bytes(c, "\x8B\x02\x89\x44\x24\x40\xC7\x44\x24\x44\x01\x00\x00\x00", 14);
        db_bytes(c, "\x8D\x5C\x24\x40\xB9\x01\x00\x00\x00\xBA", 10); db_u32(c, (uint32_t)ul->tick_ms);
        db_bytes(c, "\xB8\xA8\x00\x00\x00\xCD\x80", 7); /* SYS_poll(168) */
        db_bytes(c, "\x85\xC0", 2); size_t pn = db_jcc_rel32(c, 0x85);
        db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)ul->timer_fn_idx); db_u32(c, 0);
        db_jmp_to(c, ev_loop);
        db_patch_here(c, pn); db_bytes(c, "\x85\xC0", 2); pt_err = db_jcc_rel32(c, 0x88);
    }
    db_bytes(c, "\x89\xE0\x6A\x20\x50", 5); db_call_to(c, rd_off); db_bytes(c, "\x83\xC4\x08", 3);
    db_bytes(c, "\x85\xC0", 2); size_t ev_end = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x0F\xB6\x04\x24\x24\x7F", 6);
    db_bytes(c, "\x3C\x0C", 2); size_t nexp = db_jcc_rel32(c, 0x85);
    db_call_to(c, paint_off); db_jmp_to(c, ev_loop);
    db_patch_here(c, nexp);
    db_bytes(c, "\x3C\x11", 2); size_t ndes = db_jcc_rel32(c, 0x85);
    size_t ev_bye = db_jmp_rel32(c);

    /* ButtonRelease (5) */
    db_patch_here(c, ndes);
    db_bytes(c, "\x3C\x05", 2); size_t nbr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x0F\xBF\x74\x24\x18\x0F\xBF\x7C\x24\x1A", 10); /* esi=mx, edi=my */
    e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE); db_bytes(c, "\xC7\x40\x0C\xFF\xFF\xFF\xFF", 7);
    e32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 && lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11) continue;
        db_bytes(c, "\x81\xFE", 2); db_u32(c, (uint32_t)lf->x); size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x81\xFE", 2); db_u32(c, (uint32_t)(lf->x + lf->w)); size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x81\xFF", 2); db_u32(c, (uint32_t)lf->y); size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x81\xFF", 2); db_u32(c, (uint32_t)(lf->y + lf->h)); size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 5 || lf->kind == 9) {
            e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE); db_bytes(c, "\xC7\x40\x0C", 3); db_u32(c, i);
        } else if (lf->kind == 6) {
            db_bytes(c, "\x83\xB3", 2); db_u32(c, i * 32u + 28u); db_u8(c, 1);
        } else if (lf->kind == 8 && lf->w > 0) {
            db_bytes(c, "\x89\xF0\x2D", 3); db_u32(c, (uint32_t)lf->x);
            db_bytes(c, "\x6B\xC0\x64\x31\xD2\xB9", 6); db_u32(c, (uint32_t)lf->w);
            db_bytes(c, "\xF7\xF1\x89\x83", 4); db_u32(c, i * 32u + 28u);
        } else if (lf->kind == 10 && lf->w > 0) {
            uint32_t segs = 1u; for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            db_bytes(c, "\x89\xF0\x2D", 3); db_u32(c, (uint32_t)lf->x);
            db_bytes(c, "\x69\xC0", 2); db_u32(c, segs);
            db_bytes(c, "\x31\xD2\xB9", 3); db_u32(c, (uint32_t)lf->w);
            db_bytes(c, "\xF7\xF1\x89\x83", 4); db_u32(c, i * 32u + 28u);
        } else if (lf->kind == 11) {
            uint32_t segs = 1u; for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            db_bytes(c, "\x89\xF8\x2D", 3); db_u32(c, (uint32_t)lf->y);
            db_bytes(c, "\x31\xD2\xB9\x14\x00\x00\x00\xF7\xF1\x3D", 10); db_u32(c, segs);
            size_t lk = db_jcc_rel32(c, 0x82); db_u8(c, 0xB8u); db_u32(c, segs - 1u);
            db_patch_here(c, lk); db_bytes(c, "\x89\x83", 2); db_u32(c, i * 32u + 28u);
        }
        if (lf->event_fn_idx >= 0) { db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)lf->event_fn_idx); db_u32(c, 0); }
        db_call_to(c, paint_off); db_jmp_to(c, ev_loop);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    db_jmp_to(c, ev_loop);

    /* KeyPress (2) */
    db_patch_here(c, nbr);
    db_bytes(c, "\x3C\x02", 2); size_t nkp = db_jcc_rel32(c, 0x85);
    e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE); db_bytes(c, "\x8B\x50\x0C\x85\xD2", 5);
    size_t ks1 = db_jcc_rel32(c, 0x88);
    e32_mov_reg_sym(c, fl, 6, X32S_UI_TEXTS); db_bytes(c, "\xC1\xE2\x09\x01\xD6\x31\xC9", 7);
    size_t kl = c->len; db_bytes(c, "\x80\x3C\x0E\x00", 4); size_t ke = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\x81\xF9\xFF\x01\x00\x00", 7); size_t kc = db_jcc_rel32(c, 0x83); db_jmp_to(c, kl);
    db_patch_here(c, ke); db_patch_here(c, kc);
    db_bytes(c, "\x0F\xB6\x44\x24\x01\x83\xF8\x16", 8); size_t k_nbs = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x85\xC9", 2); size_t k_bsz = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC6\x44\x0E\xFF\x00", 5); size_t k_pt = db_jmp_rel32(c);
    db_patch_here(c, k_nbs); db_bytes(c, "\x83\xF8\x24", 3); size_t k_ncr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB0\x0A", 2); size_t k_hcr = db_jmp_rel32(c);
    db_patch_here(c, k_ncr); db_bytes(c, "\x83\xF8\x41", 3); size_t k_nsp = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB0\x20", 2); size_t k_hch = db_jmp_rel32(c);
    db_patch_here(c, k_nsp); db_bytes(c, "\x83\xE8\x08\x83\xF8\x36", 6); size_t ks2 = db_jcc_rel32(c, 0x83);
    e32_mov_reg_sym(c, fl, 7, X32S_UI_KEYMAP_N);
    db_bytes(c, "\xF6\x44\x24\x1C\x01", 5); size_t k_nsh = db_jcc_rel32(c, 0x84);
    e32_mov_reg_sym(c, fl, 7, X32S_UI_KEYMAP_S);
    db_patch_here(c, k_nsh); db_bytes(c, "\x8A\x04\x07\x84\xC0", 5); size_t ks3 = db_jcc_rel32(c, 0x84);
    db_patch_here(c, k_hch); db_patch_here(c, k_hcr);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t ks4 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x04\x0E\xC6\x44\x0E\x01\x00", 8);
    db_patch_here(c, k_pt); db_call_to(c, paint_off);
    db_patch_here(c, ks1); db_patch_here(c, k_bsz); db_patch_here(c, ks2);
    db_patch_here(c, ks3); db_patch_here(c, ks4); db_patch_here(c, nkp);
    db_jmp_to(c, ev_loop);

    db_patch_here(c, shf1); db_patch_here(c, shf2);
    db_bytes(c, "\xB8\x05\x00\x00\x00", 5); size_t run_cls2 = db_jmp_rel32(c);
    db_patch_here(c, ev_end); db_patch_here(c, ev_bye);
    if (has_pt) db_patch_here(c, pt_err);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, run_cls); db_patch_here(c, run_cls2);
    db_bytes(c, "\x89\xC6", 2); e32_mov_reg_sym(c, fl, 0, X32S_UI_STATE);
    db_bytes(c, "\x8B\x18\xB8\x06\x00\x00\x00\xCD\x80\x89\xF0", 11);
    db_patch_here(c, run_ret);
    db_bytes(c, "\x8D\x65\xF4\x5F\x5E\x5B\x5D\xC3", 8);
}

bool direct_emit_elf32_x86(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags) {
    return direct_emit_elf32_x86_ui(mod, opt_level, 0u, out, diags);
}

bool direct_emit_elf32_x86_ui(const IrModule *mod, uint32_t opt_level, uint32_t ui_mode, DirectBin *out, DiagList *diags) {
    (void)opt_level;
    memset(out, 0, sizeof(*out));
    bool is_so = (mod && mod->is_shared_lib);
    if (!mod || (!is_so && mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    const uint32_t base_va = is_so ? 0u : 0x08048000u;
    DirectBin code; memset(&code, 0, sizeof(code));
    X32FixList fl; memset(&fl, 0, sizeof(fl));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ul;
    memset(&ul, 0, sizeof(ul));
    bool has_ui = !is_so && build_direct_ui_layout(mod, &ul);
    bool use_cairo = has_ui && (ui_mode == 1u || ui_mode == 2u);
    size_t h_offs[X32H_COUNT]; memset(h_offs, 0, sizeof(h_offs));
    DirectBin ca_ro; memset(&ca_ro, 0, sizeof(ca_ro));
    CairoRoLayout ca_lay; memset(&ca_lay, 0, sizeof(ca_lay));
    size_t dlopen_stub_off = 0, dlsym_stub_off = 0;

    if (!is_so) {
        /* _start (align stack to 16B for SysV i386 / libcairo2 SSE2 ABI) */
        db_bytes(&code, "\x31\xED\x83\xE4\xF0", 5);
        if (mod->main_func_index >= 0) {
            db_u8(&code, 0xE8u); x32_fix_push(&fl, X32F_CALL_FN, code.len, 0, (uint32_t)mod->main_func_index); db_u32(&code, 0);
        } else {
            db_u8(&code, 0xE8u); x32_fix_push(&fl, X32F_CALL_HELPER, code.len, 0, X32H_UI_RUN); db_u32(&code, 0);
        }
        db_bytes(&code, "\x89\xC3\xB8\x01\x00\x00\x00\xCD\x80\x0F\x0B", 11);
    }

    x32_emit_helpers(&code, &fl, h_offs, mod->needs_fmt_rt);
    if (has_ui) {
        e32_emit_x11_ui(&code, &fl, &ul, h_offs);
        if (use_cairo) {
            size_t ca_run_off = 0, ca_mark_off = 0;
            build_cairo_rodata(&ul, &ca_ro, &ca_lay);
            e32_emit_lx_cairo_ui_stubs(
                &code, &fl, &ul, &ca_lay, ui_mode,
                h_offs[X32H_UI_RUN], h_offs[X32H_UI_MARK_DIRTY],
                &ca_run_off, &ca_mark_off
            );
            h_offs[X32H_UI_RUN] = ca_run_off;
            h_offs[X32H_UI_MARK_DIRTY] = ca_mark_off;
        }
    }

    /* Linux i386 int 0x80 syscall stubs */
    size_t s_read  = e32_stub_args(&code, 3u,   3u, false, false);
    size_t s_write = e32_stub_args(&code, 4u,   3u, false, false);
    size_t s_open  = e32_stub_args(&code, 5u,   3u, false, false);
    size_t s_close = e32_stub_args(&code, 6u,   1u, false, false);
    size_t s_mmap  = e32_stub_args(&code, 192u, 6u, true,  false);
    size_t s_munm  = e32_stub_args(&code, 91u,  2u, false, false);
    size_t s_sock  = e32_stub_args(&code, 359u, 3u, false, false);
    size_t s_bind  = e32_stub_args(&code, 361u, 3u, false, false);
    size_t s_conn  = e32_stub_args(&code, 362u, 3u, false, false);
    size_t s_lstn  = e32_stub_args(&code, 363u, 2u, false, false);
    size_t s_acpt  = e32_stub_accept(&code);
    size_t s_ssopt = e32_stub_args(&code, 366u, 5u, false, false);
    size_t s_snto  = e32_stub_args(&code, 369u, 6u, false, false);
    size_t s_rcvf  = e32_stub_args(&code, 371u, 6u, false, false);
    size_t s_clk   = e32_stub_args(&code, 265u, 2u, false, false);
    size_t s_nslp  = e32_stub_args(&code, 162u, 2u, false, false);
    size_t s_poll  = e32_stub_args(&code, 168u, 3u, false, false);
    size_t s_unlk  = e32_stub_args(&code, 10u,  1u, false, false);
    size_t s_mkdr  = e32_stub_args(&code, 39u,  2u, false, false);
    size_t s_lsek  = e32_stub_args(&code, 19u,  3u, false, true);
    size_t s_ioct  = e32_stub_args(&code, 54u,  3u, false, true);
    size_t s_exit  = e32_stub_args(&code, 1u,   1u, false, false);

    ElfDynTable dt;
    bool ok = elf_dyn_init(&dt, mod->extern_count);
    if (!ok) goto cleanup;

    bool *used_ext = (bool *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(bool));
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        for (uint32_t k = 0; k < fn->instr_count; k++) {
            if (fn->instrs[k].op == IR_EXTERN_CALL && fn->instrs[k].sym_index < mod->extern_count)
                used_ext[fn->instrs[k].sym_index] = true;
        }
    }
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        if (!used_ext[i] || is_cz_linux_syscall(mod->externs[i].sym_name)) continue;
        size_t stub_off = code.len;
        db_bytes(&code, "\xFF\x25", 2);
        size_t jmp_off = code.len;
        db_u32(&code, 0);
        if (!elf_dyn_push(&dt, i, mod->externs[i].lib_name, stub_off, jmp_off)) { ok = false; break; }
    }
    if (ok && use_cairo) {
        dlopen_stub_off = code.len;
        db_bytes(&code, "\xFF\x25", 2); size_t dl_jmp = code.len; db_u32(&code, 0);
        dlsym_stub_off = code.len;
        db_bytes(&code, "\xFF\x25", 2); size_t ds_jmp = code.len; db_u32(&code, 0);
        if (!elf_dyn_push_raw(&dt, "dlopen", "libc.so.6", dlopen_stub_off, dl_jmp) ||
            !elf_dyn_push_raw(&dt, "dlsym", "libc.so.6", dlsym_stub_off, ds_jmp)) ok = false;
    }
    free(used_ext);
    if (!ok) goto cleanup;

    LineList lines; memset(&lines, 0, sizeof(lines));
    ok = x32_emit_module(mod, false, opt_level, &code, &fl, fn_offs, lbl_offs, &lines, diags);
    if (!ok) { free(lines.items); goto cleanup; }

    uint32_t *exp_idx = NULL, exp_cnt = 0u;
    if (is_so) (void)cz_collect_exports(mod, &exp_idx, &exp_cnt);
    bool has_dyn = is_so || (dt.dyn_cnt > 0);
    uint32_t ph_count = is_so ? 6u : (has_dyn ? 8u : 4u);
    size_t hdr_sz = 52u + (size_t)ph_count * 32u;
    size_t text_file_off = align_up(hdr_sz, 0x1000u);
    uint32_t text_va = base_va + (uint32_t)text_file_off;
    uint32_t abs_rel_cnt = 0u;
    if (is_so) {
        for (size_t i = 0; i < fl.count; i++) {
            X32FixKind fk = fl.items[i].kind;
            if (fk == X32F_ABS_STR || fk == X32F_ABS_GLOBAL || fk == X32F_ABS_FN || fk == X32F_ABS_SYM || fk == X32F_ABS_CA_RO) {
                abs_rel_cnt++;
            }
        }
    }

    size_t ro_file_off = text_file_off + align_up(code.len, 0x1000u);
    uint32_t ro_va = text_va + (uint32_t)align_up(code.len, 0x1000u);
    DirectBin ro; memset(&ro, 0, sizeof(ro));
    uint32_t *str_vas = (uint32_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&ro, 8u);
        str_vas[i] = ro_va + (uint32_t)ro.len;
        if (mod->strings[i].data.len > 0) db_bytes(&ro, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&ro, 0);
    }
    uint32_t sym_vas[X32S_COUNT]; memset(sym_vas, 0, sizeof(sym_vas));
    sym_vas[X32S_RT_TRUE] = ro_va + (uint32_t)ro.len; db_bytes(&ro, "true", 4);
    sym_vas[X32S_RT_FALSE] = ro_va + (uint32_t)ro.len; db_bytes(&ro, "false", 5);
    if (has_ui) {
        sym_vas[X32S_UI_INIT_STRS] = ro_va + (uint32_t)ro.len;
        for (uint32_t i = 0; i < ul.count; i++) {
            const char *tx = ul.leaves[i].text;
            size_t tl = 0; while (tl < CZ_UI_TEXT_CAP - 1u && tx[tl]) tl++;
            if (tl > 0) db_bytes(&ro, tx, tl);
            db_u8(&ro, 0);
        }
        sym_vas[X32S_UI_SOCK] = ro_va + (uint32_t)ro.len;
        db_u16(&ro, 1u); db_bytes(&ro, "/tmp/.X11-unix/X0\0", 18);
        sym_vas[X32S_UI_XAUTH] = ro_va + (uint32_t)ro.len;
        db_bytes(&ro, "/tmp/.Xauthority\0", 17);
        sym_vas[X32S_UI_KEYMAP_N] = ro_va + (uint32_t)ro.len;
        db_bytes(&ro, X11_KEYMAP_NORM, sizeof(X11_KEYMAP_NORM));
        sym_vas[X32S_UI_KEYMAP_S] = ro_va + (uint32_t)ro.len;
        db_bytes(&ro, X11_KEYMAP_SHIFT, sizeof(X11_KEYMAP_SHIFT));
        if (use_cairo) {
            db_pad_to(&ro, 8u);
            sym_vas[X32S_CA_RO] = ro_va + (uint32_t)ro.len;
            db_bytes(&ro, ca_ro.data, ca_ro.len);
        }
    }

    size_t interp_off = 0, dynstr_off = 0, dynstr_sz = 0, dynsym_off = 0, dynsym_sz = 0;
    size_t hash_off = 0, hash_sz = 0, rel_off = 0, soname_off = 0;
    uint32_t total_rel = dt.dyn_cnt + abs_rel_cnt;
    if (has_dyn) {
        if (!is_so && dt.dyn_cnt > 0) {
            interp_off = ro.len; db_bytes(&ro, "/lib/ld-linux.so.2\0", 19);
        }
        dynstr_off = ro.len; db_u8(&ro, 0);
        if (is_so && mod->shared_lib_name && mod->shared_lib_name[0]) {
            soname_off = ro.len - dynstr_off;
            db_bytes(&ro, mod->shared_lib_name, strlen(mod->shared_lib_name) + 1u);
        }
        for (uint32_t li = 0; li < dt.lib_cnt; li++) {
            dt.lib_str_offs[li] = (uint32_t)(ro.len - dynstr_off);
            db_bytes(&ro, dt.libs[li], strlen(dt.libs[li]) + 1u);
        }
        uint32_t total_syms = dt.dyn_cnt + exp_cnt;
        uint32_t *all_offs = (uint32_t *)calloc(total_syms ? total_syms : 1u, sizeof(uint32_t));
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            if (dt.dyn_raw_names[k]) {
                dt.sym_str_offs[k] = (uint32_t)(ro.len - dynstr_off);
                db_bytes(&ro, dt.dyn_raw_names[k], strlen(dt.dyn_raw_names[k]) + 1u);
            } else {
                StrView sn = mod->externs[dt.dyn_ext_ids[k]].sym_name;
                dt.sym_str_offs[k] = (uint32_t)(ro.len - dynstr_off);
                db_bytes(&ro, sn.data, sn.len); db_u8(&ro, 0);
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
        db_pad_to(&ro, 4u); dynsym_off = ro.len; db_zeros(&ro, 16u);
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            db_u32(&ro, dt.sym_str_offs[k]); db_u32(&ro, 0u); db_u32(&ro, 0u);
            db_u8(&ro, 0x12u); db_u8(&ro, 0u); db_u16(&ro, 0u);
        }
        for (uint32_t e = 0; e < exp_cnt; e++) {
            uint32_t fi = exp_idx[e];
            uint32_t fsz = (fi + 1u < mod->func_count && fn_offs[fi + 1u] >= fn_offs[fi])
                ? (uint32_t)(fn_offs[fi + 1u] - fn_offs[fi]) : (uint32_t)(code.len - fn_offs[fi]);
            db_u32(&ro, all_offs ? all_offs[dt.dyn_cnt + e] : 0u);
            db_u32(&ro, text_va + (uint32_t)fn_offs[fi]); db_u32(&ro, fsz);
            db_u8(&ro, 0x12u); db_u8(&ro, 0u); db_u16(&ro, 1u);
        }
        dynsym_sz = ro.len - dynsym_off;
        db_pad_to(&ro, 4u); hash_off = ro.len;
        cz_elf_emit_hash_table(&ro, dynstr_off, total_syms, all_offs);
        hash_sz = ro.len - hash_off;
        free(all_offs);
        if (total_rel > 0u) {
            db_pad_to(&ro, 4u); rel_off = ro.len; db_zeros(&ro, (size_t)total_rel * 8u);
        }
    }

    size_t rw_file_off = ro_file_off + align_up(ro.len, 0x1000u);
    uint32_t rw_va = ro_va + (uint32_t)align_up(ro.len, 0x1000u);
    DirectBin rw; memset(&rw, 0, sizeof(rw));
    uint32_t *glob_vas = (uint32_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = rw_va + (uint32_t)rw.len; db_u64(&rw, mod->globals[i].init_u64);
    }
    if (has_ui) {
        db_pad_to(&rw, 4u); sym_vas[X32S_UI_NODES] = rw_va + (uint32_t)rw.len;
        for (uint32_t i = 0; i < ul.count; i++) {
            const DirectUiLeaf *lf = &ul.leaves[i];
            db_u32(&rw, (uint32_t)lf->kind); db_u32(&rw, (uint32_t)lf->widget_id);
            db_u32(&rw, (uint32_t)lf->x); db_u32(&rw, (uint32_t)lf->y);
            db_u32(&rw, (uint32_t)lf->w); db_u32(&rw, (uint32_t)lf->h);
            db_u32(&rw, lf->rgb); db_u32(&rw, (uint32_t)lf->flags);
        }
    }
    size_t got_off = 0, dyn_off = 0, dyn_sz = 0;
    if (has_dyn) {
        if (dt.dyn_cnt > 0) { db_pad_to(&rw, 4u); got_off = rw.len; db_zeros(&rw, (size_t)dt.dyn_cnt * 4u); }
        db_pad_to(&rw, 4u); dyn_off = rw.len;
        for (uint32_t li = 0; li < dt.lib_cnt; li++) { db_u32(&rw, 1u); db_u32(&rw, dt.lib_str_offs[li]); }
        if (soname_off > 0) { db_u32(&rw, 14u); db_u32(&rw, (uint32_t)soname_off); }
        db_u32(&rw, 4u);  db_u32(&rw, ro_va + (uint32_t)hash_off);
        db_u32(&rw, 5u);  db_u32(&rw, ro_va + (uint32_t)dynstr_off);
        db_u32(&rw, 6u);  db_u32(&rw, ro_va + (uint32_t)dynsym_off);
        if (total_rel > 0u) {
            db_u32(&rw, 17u); db_u32(&rw, ro_va + (uint32_t)rel_off);
            db_u32(&rw, 18u); db_u32(&rw, total_rel * 8u);
            db_u32(&rw, 19u); db_u32(&rw, 8u);
        }
        if (abs_rel_cnt > 0u) {
            db_u32(&rw, 22u); db_u32(&rw, 0u);  /* DT_TEXTREL */
            db_u32(&rw, 30u); db_u32(&rw, 4u);  /* DT_FLAGS = DF_TEXTREL */
        }
        db_u32(&rw, 10u); db_u32(&rw, (uint32_t)dynstr_sz);
        db_u32(&rw, 11u); db_u32(&rw, 16u);
        if (!is_so) { db_u32(&rw, 0x6ffffffbu); db_u32(&rw, 1u); }
        db_u32(&rw, 0u);  db_u32(&rw, 0u);
        dyn_sz = rw.len - dyn_off;
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            uint32_t gva = rw_va + (uint32_t)got_off + k * 4u;
            patch_u32(&ro, rel_off + (size_t)k * 8u + 0u, gva);
            patch_u32(&ro, rel_off + (size_t)k * 8u + 4u, ((k + 1u) << 8) | 6u);
            patch_u32(&code, dt.dyn_jmp_offs[k], gva);
        }
    }
    size_t rw_filesz = rw.len;
    size_t bss_off = align_up(rw.len, 8u);
    sym_vas[X32S_FMT_POS]  = rw_va + (uint32_t)bss_off;
    sym_vas[X32S_FMT_BUF]  = sym_vas[X32S_FMT_POS] + 8u;
    sym_vas[X32S_UI_STATE] = sym_vas[X32S_FMT_BUF] + 16384u;
    sym_vas[X32S_CA_STATE] = sym_vas[X32S_UI_STATE] + 16u;
    sym_vas[X32S_CA_PTRS]  = sym_vas[X32S_CA_STATE] + (use_cairo ? 40u : 0u);
    sym_vas[X32S_UI_SETUP] = sym_vas[X32S_CA_PTRS] + (use_cairo ? 256u : 0u);
    sym_vas[X32S_UI_TEXTS] = sym_vas[X32S_UI_SETUP] + (has_ui ? 16384u : 0u);
    size_t rw_memsz = bss_off + 8u + 16384u + 16u + (use_cairo ? 296u : 0u) + (has_ui ? (16384u + (size_t)ul.count * CZ_UI_TEXT_CAP) : 0u);

    uint32_t rel_seq = dt.dyn_cnt;
    for (size_t i = 0; i < fl.count; i++) {
        const X32Fix *fx = &fl.items[i];
        if (is_so && (fx->kind == X32F_ABS_STR || fx->kind == X32F_ABS_GLOBAL || fx->kind == X32F_ABS_FN || fx->kind == X32F_ABS_SYM || fx->kind == X32F_ABS_CA_RO)) {
            patch_u32(&ro, rel_off + (size_t)rel_seq * 8u + 0u, text_va + (uint32_t)fx->off);
            patch_u32(&ro, rel_off + (size_t)rel_seq * 8u + 4u, 8u); /* R_386_RELATIVE */
            rel_seq++;
        }
        if (fx->kind == X32F_JMP_LABEL) patch_i32(&code, fx->off, (int32_t)((int64_t)lbl_offs[fx->fn_idx][fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_FN) patch_i32(&code, fx->off, (int32_t)((int64_t)fn_offs[fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_HELPER) patch_i32(&code, fx->off, (int32_t)((int64_t)h_offs[fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_EXT) {
            StrView sn = mod->externs[fx->target].sym_name;
            size_t t = 0;
            if (str_eq_cstr(sn, "cz_linux_read")) t = s_read;
            else if (str_eq_cstr(sn, "cz_linux_write")) t = s_write;
            else if (str_eq_cstr(sn, "cz_linux_open")) t = s_open;
            else if (str_eq_cstr(sn, "cz_linux_close")) t = s_close;
            else if (str_eq_cstr(sn, "cz_linux_mmap")) t = s_mmap;
            else if (str_eq_cstr(sn, "cz_linux_munmap")) t = s_munm;
            else if (str_eq_cstr(sn, "cz_linux_socket")) t = s_sock;
            else if (str_eq_cstr(sn, "cz_linux_bind")) t = s_bind;
            else if (str_eq_cstr(sn, "cz_linux_connect")) t = s_conn;
            else if (str_eq_cstr(sn, "cz_linux_listen")) t = s_lstn;
            else if (str_eq_cstr(sn, "cz_linux_accept")) t = s_acpt;
            else if (str_eq_cstr(sn, "cz_linux_setsockopt")) t = s_ssopt;
            else if (str_eq_cstr(sn, "cz_linux_sendto")) t = s_snto;
            else if (str_eq_cstr(sn, "cz_linux_recvfrom")) t = s_rcvf;
            else if (str_eq_cstr(sn, "cz_linux_clock_gettime")) t = s_clk;
            else if (str_eq_cstr(sn, "cz_linux_nanosleep")) t = s_nslp;
            else if (str_eq_cstr(sn, "cz_linux_poll")) t = s_poll;
            else if (str_eq_cstr(sn, "cz_linux_unlink")) t = s_unlk;
            else if (str_eq_cstr(sn, "cz_linux_mkdir")) t = s_mkdr;
            else if (str_eq_cstr(sn, "cz_linux_lseek")) t = s_lsek;
            else if (str_eq_cstr(sn, "cz_linux_ioctl")) t = s_ioct;
            else if (str_eq_cstr(sn, "cz_linux_exit")) t = s_exit;
            else if (dt.ext_to_dyn[fx->target] >= 0) t = dt.dyn_stub_offs[dt.ext_to_dyn[fx->target]];
            patch_i32(&code, fx->off, (int32_t)((int64_t)t - (int64_t)(fx->off + 4u)));
        } else if (fx->kind == X32F_ABS_STR) patch_u32(&code, fx->off, str_vas[fx->target]);
        else if (fx->kind == X32F_ABS_GLOBAL) patch_u32(&code, fx->off, glob_vas[fx->target]);
        else if (fx->kind == X32F_ABS_FN) patch_u32(&code, fx->off, text_va + (uint32_t)fn_offs[fx->target]);
        else if (fx->kind == X32F_ABS_SYM) patch_u32(&code, fx->off, sym_vas[fx->target]);
        else if (fx->kind == X32F_ABS_CA_RO) patch_u32(&code, fx->off, sym_vas[X32S_CA_RO] + fx->target);
        else if (fx->kind == X32F_CALL_DLOPEN) patch_i32(&code, fx->off, (int32_t)((int64_t)dlopen_stub_off - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_DLSYM) patch_i32(&code, fx->off, (int32_t)((int64_t)dlsym_stub_off - (int64_t)(fx->off + 4u)));
    }

    db_bytes(out, "\x7F" "ELF\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16);
    db_u16(out, is_so ? 3u : 2u); db_u16(out, 3u); db_u32(out, 1u);
    db_u32(out, is_so ? 0u : text_va); db_u32(out, 52u); db_u32(out, 0u); db_u32(out, 0u);
    db_u16(out, 52u); db_u16(out, 32u); db_u16(out, (uint16_t)ph_count);
    db_u16(out, 0u); db_u16(out, 0u); db_u16(out, 0u);
    if (!is_so && has_dyn) {
        /* PT_PHDR (6) */
        db_u32(out, 6u); db_u32(out, 52u); db_u32(out, base_va + 52u); db_u32(out, base_va + 52u);
        db_u32(out, ph_count * 32u); db_u32(out, ph_count * 32u); db_u32(out, 4u); db_u32(out, 4u);
        /* PT_INTERP (3) */
        db_u32(out, 3u); db_u32(out, (uint32_t)(ro_file_off + interp_off));
        db_u32(out, ro_va + (uint32_t)interp_off); db_u32(out, ro_va + (uint32_t)interp_off);
        db_u32(out, 19u); db_u32(out, 19u); db_u32(out, 4u); db_u32(out, 1u);
    }
    if (has_dyn) {
        /* PT_LOAD 0: headers page (PF_R = 4) */
        db_u32(out, 1u); db_u32(out, 0u); db_u32(out, base_va); db_u32(out, base_va);
        db_u32(out, 0x1000u); db_u32(out, 0x1000u); db_u32(out, 4u); db_u32(out, 0x1000u);
    }
    db_u32(out, 1u); db_u32(out, (uint32_t)text_file_off); db_u32(out, text_va); db_u32(out, text_va);
    db_u32(out, (uint32_t)code.len); db_u32(out, (uint32_t)code.len); db_u32(out, 5u); db_u32(out, 0x1000u);
    db_u32(out, 1u); db_u32(out, (uint32_t)ro_file_off); db_u32(out, ro_va); db_u32(out, ro_va);
    db_u32(out, (uint32_t)ro.len); db_u32(out, (uint32_t)ro.len); db_u32(out, 4u); db_u32(out, 0x1000u);
    db_u32(out, 1u); db_u32(out, (uint32_t)rw_file_off); db_u32(out, rw_va); db_u32(out, rw_va);
    db_u32(out, (uint32_t)rw_filesz); db_u32(out, (uint32_t)rw_memsz); db_u32(out, 6u); db_u32(out, 0x1000u);
    if (has_dyn) {
        db_u32(out, 2u); db_u32(out, (uint32_t)(rw_file_off + dyn_off));
        db_u32(out, rw_va + (uint32_t)dyn_off); db_u32(out, rw_va + (uint32_t)dyn_off);
        db_u32(out, (uint32_t)dyn_sz); db_u32(out, (uint32_t)dyn_sz); db_u32(out, 6u); db_u32(out, 4u);
    }
    /* PT_GNU_STACK (0x6474e551): PF_R | PF_W (non-executable stack) */
    db_u32(out, 0x6474e551u); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
    db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 6u); db_u32(out, 4u);

    db_pad_to(out, 0x1000u); db_bytes(out, code.data, code.len);
    db_pad_to(out, 0x1000u); if (ro.len > 0) db_bytes(out, ro.data, ro.len);
    db_pad_to(out, 0x1000u); if (rw.len > 0) db_bytes(out, rw.data, rw.len);
    if (is_so) {
        cz_elf32_write_so_shdrs(out, text_file_off, text_va, code.len,
                                ro_file_off, ro_va, dynsym_off, dynsym_sz,
                                dynstr_off, dynstr_sz, hash_off, hash_sz,
                                rw_file_off, rw_va, dyn_off, dyn_sz);
        if (code.oom || ro.oom || rw.oom || fl.oom || out->oom) ok = false;
    } else if (mod->app_meta.debug_info && !mod->app_meta.strip_symbols) {
    /* Emit ELF32 .symtab + .strtab + optional DWARF v4 (.debug_abbrev/.debug_info/.debug_line) + .shstrtab */
    DirectBin shstr, symstr, symtab, dbg_ab, dbg_in, dbg_ln;
    memset(&shstr, 0, sizeof(shstr)); memset(&symstr, 0, sizeof(symstr)); memset(&symtab, 0, sizeof(symtab));
    memset(&dbg_ab, 0, sizeof(dbg_ab)); memset(&dbg_in, 0, sizeof(dbg_in)); memset(&dbg_ln, 0, sizeof(dbg_ln));
    bool has_dbg = (lines.count > 0);
    db_u8(&shstr, 0u);
    uint32_t sh_text_n = (uint32_t)shstr.len; db_bytes(&shstr, ".text\0", 6);
    uint32_t sh_sym_n  = (uint32_t)shstr.len; db_bytes(&shstr, ".symtab\0", 8);
    uint32_t sh_str_n  = (uint32_t)shstr.len; db_bytes(&shstr, ".strtab\0", 8);
    uint32_t sh_da_n = 0, sh_di_n = 0, sh_dl_n = 0;
    if (has_dbg) {
        sh_da_n = (uint32_t)shstr.len; db_bytes(&shstr, ".debug_abbrev\0", 14);
        sh_di_n = (uint32_t)shstr.len; db_bytes(&shstr, ".debug_info\0", 12);
        sh_dl_n = (uint32_t)shstr.len; db_bytes(&shstr, ".debug_line\0", 12);
    }
    uint32_t sh_sh_n   = (uint32_t)shstr.len; db_bytes(&shstr, ".shstrtab\0", 10);
    db_u8(&symstr, 0u);
    db_zeros(&symtab, 16u); /* STN_UNDEF (Elf32_Sym = 16B) */
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        uint32_t noff = (uint32_t)symstr.len;
        if (mod->funcs[fi].name.len > 0) db_bytes(&symstr, mod->funcs[fi].name.data, mod->funcs[fi].name.len);
        db_u8(&symstr, 0u);
        db_u32(&symtab, noff);
        db_u32(&symtab, text_va + (uint32_t)fn_offs[fi]);
        uint32_t fsz = (fi + 1u < mod->func_count) ? (uint32_t)(fn_offs[fi + 1u] - fn_offs[fi]) : (uint32_t)(code.len - fn_offs[fi]);
        db_u32(&symtab, fsz);
        db_u8(&symtab, 0x12u); db_u8(&symtab, 0u); db_u16(&symtab, 1u);
    }
    if (has_dbg) {
        const char *fname = "main.cz";
        size_t flen = 7u;
        if (mod->source_file.len > 0) {
            fname = mod->source_file.data; flen = mod->source_file.len;
            for (size_t k = flen; k > 0; k--) {
                if (fname[k - 1u] == '/' || fname[k - 1u] == '\\') { fname += k; flen -= k; break; }
            }
            if (flen == 0) { fname = "main.cz"; flen = 7u; }
        }
        /* .debug_abbrev: DW_TAG_compile_unit (0x11) */
        db_bytes(&dbg_ab, "\x01\x11\x00\x10\x17\x11\x01\x12\x01\x03\x08\x00\x00\x00", 14u);
        /* .debug_info: DWARF v4 32-bit addr */
        uint32_t cu_len = (uint32_t)(2u + 4u + 1u + 1u + 4u + 4u + 4u + flen + 1u);
        db_u32(&dbg_in, cu_len);
        db_u16(&dbg_in, 4u); db_u32(&dbg_in, 0u); db_u8(&dbg_in, 4u);
        db_u8(&dbg_in, 1u); db_u32(&dbg_in, 0u);
        db_u32(&dbg_in, text_va); db_u32(&dbg_in, text_va + (uint32_t)code.len);
        db_bytes(&dbg_in, fname, flen); db_u8(&dbg_in, 0u);
        /* .debug_line: DWARF v4 32-bit addresses */
        DirectBin hdr, prog; memset(&hdr, 0, sizeof(hdr)); memset(&prog, 0, sizeof(prog));
        db_u8(&hdr, 1u); db_u8(&hdr, 1u); db_u8(&hdr, 1u);
        db_u8(&hdr, (uint8_t)-5); db_u8(&hdr, 14u); db_u8(&hdr, 13u);
        static const uint8_t sop[12] = {0,1,1,1,1,0,0,0,1,0,0,1};
        db_bytes(&hdr, sop, 12u); db_u8(&hdr, 0u);
        db_bytes(&hdr, fname, flen); db_bytes(&hdr, "\0\0\0\0\0", 5u);
        uint32_t cur_addr = text_va + (uint32_t)lines.items[0].off;
        int32_t cur_line = 1;
        /* DW_LNE_set_address (len 5: op=2 + 4B addr) */
        db_bytes(&prog, "\x00\x05\x02", 3u); db_u32(&prog, cur_addr);
        for (size_t i = 0; i < lines.count; i++) {
            uint32_t addr = text_va + (uint32_t)lines.items[i].off;
            uint32_t da = addr - cur_addr;
            int32_t dl = (int32_t)lines.items[i].line - cur_line;
            if (da > 0) {
                db_u8(&prog, 2u);
                uint32_t v = da; do { uint8_t b = (uint8_t)(v & 0x7Fu); v >>= 7; if (v) b |= 0x80u; db_u8(&prog, b); } while (v);
            }
            if (dl != 0) {
                db_u8(&prog, 3u);
                int32_t v = dl; bool m = true;
                while (m) {
                    uint8_t b = (uint8_t)(v & 0x7Fu); v >>= 7;
                    bool sg = (b & 0x40u) != 0;
                    if ((v == 0 && !sg) || (v == -1 && sg)) m = false; else b |= 0x80u;
                    db_u8(&prog, b);
                }
            }
            db_u8(&prog, 1u); cur_addr = addr; cur_line = (int32_t)lines.items[i].line;
        }
        uint32_t end_addr = text_va + (uint32_t)code.len;
        if (end_addr > cur_addr) {
            db_u8(&prog, 2u);
            uint32_t v = end_addr - cur_addr; do { uint8_t b = (uint8_t)(v & 0x7Fu); v >>= 7; if (v) b |= 0x80u; db_u8(&prog, b); } while (v);
        }
        db_bytes(&prog, "\x00\x01\x01", 3u);
        db_u32(&dbg_ln, (uint32_t)(2u + 4u + hdr.len + prog.len));
        db_u16(&dbg_ln, 4u); db_u32(&dbg_ln, (uint32_t)hdr.len);
        db_bytes(&dbg_ln, hdr.data, hdr.len); db_bytes(&dbg_ln, prog.data, prog.len);
        direct_bin_destroy(&hdr); direct_bin_destroy(&prog);
    }
    db_pad_to(out, 4u);
    uint32_t symtab_off = (uint32_t)out->len; db_bytes(out, symtab.data, symtab.len);
    uint32_t symstr_off = (uint32_t)out->len; db_bytes(out, symstr.data, symstr.len);
    uint32_t da_off = 0, di_off = 0, dl_off = 0;
    if (has_dbg) {
        da_off = (uint32_t)out->len; db_bytes(out, dbg_ab.data, dbg_ab.len);
        di_off = (uint32_t)out->len; db_bytes(out, dbg_in.data, dbg_in.len);
        dl_off = (uint32_t)out->len; db_bytes(out, dbg_ln.data, dbg_ln.len);
    }
    uint32_t shstr_off  = (uint32_t)out->len; db_bytes(out, shstr.data, shstr.len);
    db_pad_to(out, 4u);
    uint32_t shoff = (uint32_t)out->len;
    uint16_t shnum = has_dbg ? 8u : 5u;
    uint16_t shstrndx = has_dbg ? 7u : 4u;
    db_zeros(out, 40u);
    db_u32(out, sh_text_n); db_u32(out, 1u); db_u32(out, 6u); db_u32(out, text_va);
    db_u32(out, (uint32_t)text_file_off); db_u32(out, (uint32_t)code.len); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 16u); db_u32(out, 0u);
    db_u32(out, sh_sym_n); db_u32(out, 2u); db_u32(out, 0u); db_u32(out, 0u);
    db_u32(out, symtab_off); db_u32(out, (uint32_t)symtab.len); db_u32(out, 3u); db_u32(out, 1u); db_u32(out, 4u); db_u32(out, 16u);
    db_u32(out, sh_str_n); db_u32(out, 3u); db_u32(out, 0u); db_u32(out, 0u);
    db_u32(out, symstr_off); db_u32(out, (uint32_t)symstr.len); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 1u); db_u32(out, 0u);
    if (has_dbg) {
        db_u32(out, sh_da_n); db_u32(out, 1u); db_u32(out, 0u); db_u32(out, 0u);
        db_u32(out, da_off); db_u32(out, (uint32_t)dbg_ab.len); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 1u); db_u32(out, 0u);
        db_u32(out, sh_di_n); db_u32(out, 1u); db_u32(out, 0u); db_u32(out, 0u);
        db_u32(out, di_off); db_u32(out, (uint32_t)dbg_in.len); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 1u); db_u32(out, 0u);
        db_u32(out, sh_dl_n); db_u32(out, 1u); db_u32(out, 0u); db_u32(out, 0u);
        db_u32(out, dl_off); db_u32(out, (uint32_t)dbg_ln.len); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 1u); db_u32(out, 0u);
    }
    db_u32(out, sh_sh_n); db_u32(out, 3u); db_u32(out, 0u); db_u32(out, 0u);
    db_u32(out, shstr_off); db_u32(out, (uint32_t)shstr.len); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 1u); db_u32(out, 0u);
    patch_u32(out, 32u, shoff);
    out->data[46] = 40u; out->data[47] = 0u;
    out->data[48] = (uint8_t)(shnum & 0xFFu); out->data[49] = (uint8_t)(shnum >> 8);
    out->data[50] = (uint8_t)(shstrndx & 0xFFu); out->data[51] = (uint8_t)(shstrndx >> 8);
    if (shstr.oom || symstr.oom || symtab.oom || dbg_ab.oom || dbg_in.oom || dbg_ln.oom || code.oom || ro.oom || rw.oom || fl.oom || out->oom) ok = false;
    direct_bin_destroy(&shstr); direct_bin_destroy(&symstr); direct_bin_destroy(&symtab);
    direct_bin_destroy(&dbg_ab); direct_bin_destroy(&dbg_in); direct_bin_destroy(&dbg_ln);
    } else if (code.oom || ro.oom || rw.oom || fl.oom || out->oom) {
        ok = false;
    }
    free(exp_idx);
    free(lines.items);
    free(str_vas); free(glob_vas); direct_bin_destroy(&ro); direct_bin_destroy(&rw);
cleanup:
    direct_bin_destroy(&ca_ro);
    free(ul.leaves);
    elf_dyn_destroy(&dt);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fl.items); direct_bin_destroy(&code);
    return ok;
}
