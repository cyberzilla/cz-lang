#include "direct_x86_int.h"
#include "direct_rsrc.h"
#include "../common/ui_theme.h"

/*
 * Direct PE32 (win-x86 / IA-32) zero-CRT executable emitter.
 * ImageBase = 0x00400000 (fixed base, DllCharacteristics = 0 -> Win7-11 WoW64 & native 32-bit).
 * Supports arbitrary Win32 stdcall DLL imports and anti-aliased GDI+ declarative UI (*.czi).
 */

typedef struct Pe32Dll {
    char name[64];
    uint32_t tags[64];
    uint32_t count;
} Pe32Dll;

enum Pe32SysIat {
    P32I_EXIT = 0, P32I_GMHA, P32I_MB2W,
    P32I_LOADCUR, P32I_LOADIMG, P32I_SENDMSG, P32I_REGCLS, P32I_CRWIN, P32I_SHOW, P32I_UPD,
    P32I_GETMSG, P32I_TRANSMSG, P32I_DISPMSG, P32I_DEFWP, P32I_POSTQUIT,
    P32I_BGNPNT, P32I_ENDPNT, P32I_FILLRC, P32I_GETCLRC, P32I_INVALRC, P32I_SETTMR, P32I_DPIAWARE,
    P32I_CRBRUSH, P32I_DELOBJ, P32I_CRCDC, P32I_CRCBMP, P32I_SELOBJ, P32I_BITBLT, P32I_DELDC,
    P32I_GP_START, P32I_GP_HDC, P32I_GP_DELG, P32I_GP_SM, P32I_GP_TH, P32I_GP_CLR,
    P32I_GP_FILL, P32I_GP_DELB, P32I_GP_PEN1, P32I_GP_SCAP, P32I_GP_ECAP, P32I_GP_JOIN, P32I_GP_DELP,
    P32I_GP_PATH, P32I_GP_DELPA, P32I_GP_ARC, P32I_GP_CLFIG, P32I_GP_FPATH, P32I_GP_DPATH,
    P32I_GP_FRECT, P32I_GP_FELL, P32I_GP_DELL, P32I_GP_LINE,
    P32I_GP_FAM, P32I_GP_FONT, P32I_GP_FMT, P32I_GP_FALIGN, P32I_GP_FVALIGN, P32I_GP_DSTR,
    P32I_COUNT
};

static const char *const P32I_DLL[P32I_COUNT] = {
    "kernel32.dll","kernel32.dll","kernel32.dll",
    "user32.dll","user32.dll","user32.dll","user32.dll","user32.dll",
    "user32.dll","user32.dll","user32.dll","user32.dll","user32.dll",
    "user32.dll","user32.dll","user32.dll","user32.dll","user32.dll","user32.dll","user32.dll","user32.dll","user32.dll",
    "gdi32.dll","gdi32.dll","gdi32.dll","gdi32.dll","gdi32.dll","gdi32.dll","gdi32.dll",
    "gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll",
    "gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll",
    "gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll",
    "gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll",
    "gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll","gdiplus.dll"
};

static const char *const P32I_SYM[P32I_COUNT] = {
    "ExitProcess","GetModuleHandleA","MultiByteToWideChar",
    "LoadCursorA","LoadImageA","SendMessageA","RegisterClassExA","CreateWindowExA","ShowWindow","UpdateWindow",
    "GetMessageA","TranslateMessage","DispatchMessageA","DefWindowProcA","PostQuitMessage",
    "BeginPaint","EndPaint","FillRect","GetClientRect","InvalidateRect","SetTimer","SetProcessDPIAware",
    "CreateSolidBrush","DeleteObject","CreateCompatibleDC","CreateCompatibleBitmap","SelectObject","BitBlt","DeleteDC",
    "GdiplusStartup","GdipCreateFromHDC","GdipDeleteGraphics","GdipSetSmoothingMode","GdipSetTextRenderingHint","GdipGraphicsClear",
    "GdipCreateSolidFill","GdipDeleteBrush","GdipCreatePen1","GdipSetPenStartCap","GdipSetPenEndCap","GdipSetPenLineJoin","GdipDeletePen",
    "GdipCreatePath","GdipDeletePath","GdipAddPathArc","GdipClosePathFigure","GdipFillPath","GdipDrawPath",
    "GdipFillRectangle","GdipFillEllipse","GdipDrawEllipse","GdipDrawLine",
    "GdipCreateFontFamilyFromName","GdipCreateFont","GdipCreateStringFormat","GdipSetStringFormatAlign","GdipSetStringFormatLineAlign","GdipDrawString"
};

static uint32_t p32_tag(uint32_t s) { return UINT32_MAX - 1u - s; }

static void p32_add_sym(Pe32Dll *grps, uint32_t *gcnt, const char *dll, uint32_t tag) {
    uint32_t gi = UINT32_MAX;
    for (uint32_t g = 0; g < *gcnt; g++) if (strcmp(grps[g].name, dll) == 0) { gi = g; break; }
    if (gi == UINT32_MAX && *gcnt < 16u) { gi = (*gcnt)++; snprintf(grps[gi].name, sizeof(grps[gi].name), "%s", dll); }
    if (gi != UINT32_MAX && grps[gi].count < 64u) grps[gi].tags[grps[gi].count++] = tag;
}

static void p32_call_siat(DirectBin *c, X32FixList *fl, enum Pe32SysIat id) {
    db_bytes(c, "\xFF\x15", 2);
    x32_fix_push(fl, X32F_CALL_EXT, c->len, 0, p32_tag((uint32_t)id));
    db_u32(c, 0);
}

static void p32_push_sym(DirectBin *c, X32FixList *fl, X32SymId s) {
    db_u8(c, 0x68u);
    x32_fix_push(fl, X32F_ABS_SYM, c->len, 0, (uint32_t)s);
    db_u32(c, 0);
}

static void p32_mov_reg_sym(DirectBin *c, X32FixList *fl, uint8_t reg, X32SymId s) {
    db_u8(c, (uint8_t)(0xB8u + reg));
    x32_fix_push(fl, X32F_ABS_SYM, c->len, 0, (uint32_t)s);
    db_u32(c, 0);
}

/* x86-32 GDI+ rounded rect helper: cdecl(gr, rect_i4*, radius, fill_argb, border_argb, border_w_i32) */
static size_t p32_emit_round_rect(DirectBin *c, X32FixList *fl) {
    size_t off = c->len;
    /* [ebp+8]=gr, [ebp+12]=rc, [ebp+16]=r, [ebp+20]=fill, [ebp+24]=brd, [ebp+28]=bw
       locals: [ebp-4]=path, [ebp-8]=br/pen, [ebp-12]=x, [ebp-16]=y, [ebp-20]=w, [ebp-24]=h, [ebp-28]=d, [ebp-32]=tmp */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x83\xEC\x30", 9);
    db_bytes(c, "\x8B\x75\x0C", 3);                                 /* esi = rc */
    db_bytes(c, "\xF3\x0F\x2A\x06\xF3\x0F\x11\x45\xE8", 9);         /* [ebp-24]=x */
    db_bytes(c, "\xF3\x0F\x2A\x46\x04\xF3\x0F\x11\x45\xE4", 10);    /* [ebp-28]=y */
    db_bytes(c, "\xF3\x0F\x2A\x46\x08\xF3\x0F\x11\x45\xE0", 10);    /* [ebp-32]=w */
    db_bytes(c, "\xF3\x0F\x2A\x46\x0C\xF3\x0F\x11\x45\xDC", 10);    /* [ebp-36]=h */
    db_bytes(c, "\x8B\x5D\x10", 3);                                 /* ebx = r */
    db_bytes(c, "\x8B\x46\x08\xD1\xF8\x39\xD8", 7);
    size_t r1 = db_jcc_rel32(c, 0x8D); db_bytes(c, "\x89\xC3", 2); db_patch_here(c, r1);
    db_bytes(c, "\x8B\x46\x0C\xD1\xF8\x39\xD8", 7);
    size_t r2 = db_jcc_rel32(c, 0x8D); db_bytes(c, "\x89\xC3", 2); db_patch_here(c, r2);
    db_bytes(c, "\x85\xDB", 2);
    size_t is_rnd = db_jcc_rel32(c, 0x8F);
    /* Flat fill rect when r <= 0: [ebp-16]=path, [ebp-20]=br/pen */
    db_bytes(c, "\xF7\x45\x14\x00\x00\x00\xFF", 7);
    size_t fl_d = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x8D\x45\xEC\x50\xFF\x75\x14", 7);
    p32_call_siat(c, fl, P32I_GP_FILL);
    db_bytes(c, "\x83\x7D\xEC\x00", 4);
    size_t fl_nb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xFF\x75\xDC\xFF\x75\xE0\xFF\x75\xE4\xFF\x75\xE8\xFF\x75\xEC\xFF\x75\x08", 18);
    p32_call_siat(c, fl, P32I_GP_FRECT);
    db_bytes(c, "\xFF\x75\xEC", 3); p32_call_siat(c, fl, P32I_GP_DELB);
    db_patch_here(c, fl_nb); db_patch_here(c, fl_d);
    size_t fl_exit = db_jmp_rel32(c);

    db_patch_here(c, is_rnd);
    db_bytes(c, "\x8D\x04\x1B\xF3\x0F\x2A\xC0\xF3\x0F\x11\x45\xD8", 12); /* [ebp-40]=d */
    db_bytes(c, "\xC7\x45\xF0\x00\x00\x00\x00", 7);
    db_bytes(c, "\x8D\x45\xF0\x50\x6A\x00", 6);
    p32_call_siat(c, fl, P32I_GP_PATH);
    db_bytes(c, "\x8B\x7D\xF0\x85\xFF", 5);
    size_t rr_done = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x68\x00\x00\xB4\x42\x68\x00\x00\x34\x43\xFF\x75\xD8\xFF\x75\xD8\xFF\x75\xE4\xFF\x75\xE8\x57", 23);
    p32_call_siat(c, fl, P32I_GP_ARC);
    db_bytes(c, "\xF3\x0F\x10\x45\xE8\xF3\x0F\x58\x45\xE0\xF3\x0F\x5C\x45\xD8\xF3\x0F\x11\x45\xD4", 20);
    db_bytes(c, "\x68\x00\x00\xB4\x42\x68\x00\x00\x87\x43\xFF\x75\xD8\xFF\x75\xD8\xFF\x75\xE4\xFF\x75\xD4\x57", 23);
    p32_call_siat(c, fl, P32I_GP_ARC);
    db_bytes(c, "\xF3\x0F\x10\x45\xE4\xF3\x0F\x58\x45\xDC\xF3\x0F\x5C\x45\xD8\xF3\x0F\x11\x45\xD0", 20);
    db_bytes(c, "\x68\x00\x00\xB4\x42\x6A\x00\xFF\x75\xD8\xFF\x75\xD8\xFF\x75\xD0\xFF\x75\xD4\x57", 20);
    p32_call_siat(c, fl, P32I_GP_ARC);
    db_bytes(c, "\x68\x00\x00\xB4\x42\x68\x00\x00\xB4\x42\xFF\x75\xD8\xFF\x75\xD8\xFF\x75\xD0\xFF\x75\xE8\x57", 23);
    p32_call_siat(c, fl, P32I_GP_ARC);
    db_bytes(c, "\x57", 1); p32_call_siat(c, fl, P32I_GP_CLFIG);
    db_bytes(c, "\xF7\x45\x14\x00\x00\x00\xFF", 7);
    size_t nf = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x8D\x45\xEC\x50\xFF\x75\x14", 7); p32_call_siat(c, fl, P32I_GP_FILL);
    db_bytes(c, "\x83\x7D\xEC\x00", 4); size_t nbf = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x57\xFF\x75\xEC\xFF\x75\x08", 7); p32_call_siat(c, fl, P32I_GP_FPATH);
    db_bytes(c, "\xFF\x75\xEC", 3); p32_call_siat(c, fl, P32I_GP_DELB);
    db_patch_here(c, nbf); db_patch_here(c, nf);
    db_bytes(c, "\x83\x7D\x1C\x00", 4); size_t nb1 = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\xF7\x45\x18\x00\x00\x00\xFF", 7); size_t nb2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xF3\x0F\x2A\x45\x1C\xF3\x0F\x11\x45\xD4", 10);
    db_bytes(c, "\x8D\x45\xEC\x50\x6A\x02\xFF\x75\xD4\xFF\x75\x18", 12); p32_call_siat(c, fl, P32I_GP_PEN1);
    db_bytes(c, "\x83\x7D\xEC\x00", 4); size_t nbp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x57\xFF\x75\xEC\xFF\x75\x08", 7); p32_call_siat(c, fl, P32I_GP_DPATH);
    db_bytes(c, "\xFF\x75\xEC", 3); p32_call_siat(c, fl, P32I_GP_DELP);
    db_patch_here(c, nbp); db_patch_here(c, nb1); db_patch_here(c, nb2);
    db_bytes(c, "\x57", 1); p32_call_siat(c, fl, P32I_GP_DELPA);
    db_patch_here(c, rr_done); db_patch_here(c, fl_exit);
    db_bytes(c, "\x83\xC4\x30\x5F\x5E\x5B\x5D\xC3", 8);
    return off;
}

/* x86-32 GDI+ text helper: cdecl(gr, utf8*, rect_i4*, argb, font, fmt) */
static size_t p32_emit_draw_text(DirectBin *c, X32FixList *fl) {
    size_t off = c->len;
    /* wbuf[512] at [ebp-1064], rf[4] at [ebp-32], br at [ebp-36] (below saved regs at [ebp-12..-1]!) */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x81\xEC\x30\x04\x00\x00", 12);
    db_bytes(c, "\x68\x00\x02\x00\x00\x8D\x85", 7); db_u32(c, (uint32_t)-1064);
    db_bytes(c, "\x50\x6A\xFF\xFF\x75\x0C\x6A\x00\x68\xE9\xFD\x00\x00", 13);
    p32_call_siat(c, fl, P32I_MB2W);
    db_bytes(c, "\x83\xF8\x01", 3);
    size_t done = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x8D\x58\xFF", 3);
    db_bytes(c, "\x8B\x75\x10", 3);
    db_bytes(c, "\xF3\x0F\x2A\x06\xF3\x0F\x11\x45\xE0", 9);
    db_bytes(c, "\xF3\x0F\x2A\x46\x04\xF3\x0F\x11\x45\xE4", 10);
    db_bytes(c, "\xF3\x0F\x2A\x46\x08\xF3\x0F\x11\x45\xE8", 10);
    db_bytes(c, "\xF3\x0F\x2A\x46\x0C\xF3\x0F\x11\x45\xEC", 10);
    db_bytes(c, "\x8D\x45\xDC\x50\xFF\x75\x14", 7); p32_call_siat(c, fl, P32I_GP_FILL);
    db_bytes(c, "\x83\x7D\xDC\x00", 4); size_t nb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\x7D\x18\x00", 4); size_t nf = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xFF\x75\xDC\xFF\x75\x1C\x8D\x45\xE0\x50\xFF\x75\x18\x53\x8D\x85", 16); db_u32(c, (uint32_t)-1064);
    db_bytes(c, "\x50\xFF\x75\x08", 4);
    p32_call_siat(c, fl, P32I_GP_DSTR);
    db_patch_here(c, nf);
    db_bytes(c, "\xFF\x75\xDC", 3); p32_call_siat(c, fl, P32I_GP_DELB);
    db_patch_here(c, nb); db_patch_here(c, done);
    db_bytes(c, "\x81\xC4\x30\x04\x00\x00\x5F\x5E\x5B\x5D\xC3", 11);
    return off;
}

/* x86-32 tab label splitter: cdecl(gr, utf8*, rect_i4*, argb, font, fmt_center) */
static size_t p32_emit_tab_labels(DirectBin *c, size_t tx_off) {
    size_t off = c->len;
    /* [ebp-548..-37]=tmp, [ebp-36..-21]=cell, [ebp-16]=cnt, [ebp-20]=seg_w (below saved regs at -12..-1!) */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x81\xEC\x30\x02\x00\x00", 12);
    db_bytes(c, "\x8B\x75\x0C\x31\xC0\xB9\x01\x00\x00\x00", 10);
    size_t cl = c->len;
    db_bytes(c, "\x0F\xB6\x14\x06\x84\xD2", 6); size_t ce = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t s1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t s2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, s1); db_bytes(c, "\x41", 1);
    db_patch_here(c, s2); db_bytes(c, "\x40\x3D\xFF\x01\x00\x00", 6);
    size_t cm = db_jcc_rel32(c, 0x83); db_jmp_to(c, cl);
    db_patch_here(c, ce); db_patch_here(c, cm);
    db_bytes(c, "\x89\x4D\xF0", 3);
    db_bytes(c, "\x8B\x5D\x10\x8B\x43\x08\x31\xD2\xF7\xF1\x89\x45\xEC", 13);
    db_bytes(c, "\x31\xFF\x31\xDB", 4);
    size_t seg = c->len;
    db_bytes(c, "\x3B\x7D\xF0", 3); size_t done = db_jcc_rel32(c, 0x8D);
    db_bytes(c, "\x31\xC9", 2);
    size_t cp = c->len;
    db_bytes(c, "\x0F\xB6\x14\x1E\x84\xD2", 6); size_t e0 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t e1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t e2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFE\x01\x00\x00", 6); size_t cf = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-548);
    db_bytes(c, "\x88\x14\x08\x41", 4);
    db_patch_here(c, cf); db_bytes(c, "\x43", 1); db_jmp_to(c, cp);
    db_patch_here(c, e1); db_patch_here(c, e2); db_bytes(c, "\x43", 1);
    db_patch_here(c, e0);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-548);
    db_bytes(c, "\xC6\x04\x08\x00", 4);
    db_bytes(c, "\x53\x8B\x5D\x10", 4); /* preserve scan pos ebx; reload rect_i4* */
    db_bytes(c, "\x89\xF8\x0F\xAF\x45\xEC\x03\x03\x89\x45\xDC", 11);
    db_bytes(c, "\x8B\x43\x04\x89\x45\xE0", 6);
    db_bytes(c, "\x8B\x55\xEC\x8D\x47\x01\x3B\x45\xF0", 9);
    size_t nl = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8B\x13\x03\x53\x08\x2B\x55\xDC", 8);
    db_patch_here(c, nl);
    db_bytes(c, "\x89\x55\xE4\x8B\x43\x0C\x89\x45\xE8\x5B", 10);
    db_bytes(c, "\xFF\x75\x1C\xFF\x75\x18\xFF\x75\x14\x8D\x45\xDC\x50\x8D\x85", 15); db_u32(c, (uint32_t)-548);
    db_bytes(c, "\x50\xFF\x75\x08", 4);
    db_call_to(c, tx_off);
    db_bytes(c, "\x83\xC4\x18\x47", 4); db_jmp_to(c, seg);
    db_patch_here(c, done);
    db_bytes(c, "\x81\xC4\x30\x02\x00\x00\x5F\x5E\x5B\x5D\xC3", 11);
    return off;
}

static void p32_emit_ui(DirectBin *c, X32FixList *fl, const DirectUiLayout *ul, size_t h_offs[X32H_COUNT], size_t *wp_off_out) {
    uint32_t bg_rgb  = ul->dark ? CZ_UI_BG_DARK     : CZ_UI_BG_LIGHT;
    uint32_t fg_rgb  = ul->dark ? CZ_UI_FG_DARK     : CZ_UI_FG_LIGHT;
    uint32_t btn_rgb = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc_argb = CZ_UI_ARGB(CZ_UI_ACCENT);
    size_t rr_off = p32_emit_round_rect(c, fl);
    size_t tx_off = p32_emit_draw_text(c, fl);
    size_t tab_off = p32_emit_tab_labels(c, tx_off);

    /* ui_set_text(wid, ptr, len) */
    h_offs[X32H_UI_SET_TEXT] = c->len;
    db_bytes(c, "\x53\x56\x57", 3);
    p32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    p32_mov_reg_sym(c, fl, 7, X32S_UI_TEXTS);
    db_bytes(c, "\x8B\x54\x24\x10\x31\xC0", 6); /* edx=wid, eax=i */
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
    p32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    p32_mov_reg_sym(c, fl, 6, X32S_UI_TEXTS);
    db_bytes(c, "\x8B\x54\x24\x10\x31\xC0", 6);
    size_t gt_l = c->len;
    db_u8(c, 0x3Du); db_u32(c, ul->count); size_t gt_m = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x39\x53\x04", 3); size_t gt_f = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xC3\x20\x81\xC6\x00\x02\x00\x00\x40", 10); db_jmp_to(c, gt_l);
    db_patch_here(c, gt_f);
    db_bytes(c, "\x31\xC9", 2);
    size_t gt_len = c->len;
    db_bytes(c, "\x80\x3C\x0E\x00", 4); size_t gt_le = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41", 1); db_jmp_to(c, gt_len);
    db_patch_here(c, gt_le);
    db_bytes(c, "\x8B\x44\x24\x0C\x89\x30\x89\x48\x04\x5E\x5B\xC3", 12);
    db_patch_here(c, gt_m);
    db_bytes(c, "\x8B\x44\x24\x0C\xC7\x00\x00\x00\x00\x00\xC7\x40\x04\x00\x00\x00\x00\x5E\x5B\xC3", 20);

    /* ui_set_value(wid, val) / ui_get_value(wid) */
    h_offs[X32H_UI_SET_VALUE] = c->len;
    db_bytes(c, "\x53", 1); p32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    db_bytes(c, "\x8B\x54\x24\x08\x8B\x4C\x24\x0C\x31\xC0", 10);
    size_t sv_l = c->len; db_u8(c, 0x3Du); db_u32(c, ul->count); size_t sv_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x39\x53\x04", 3); size_t sv_f = db_jcc_rel32(c, 0x84); db_bytes(c, "\x83\xC3\x20\x40", 4); db_jmp_to(c, sv_l);
    db_patch_here(c, sv_f); db_bytes(c, "\x89\x4B\x1C", 3);
    db_patch_here(c, sv_d); db_bytes(c, "\x5B\xC3", 2);

    h_offs[X32H_UI_GET_VALUE] = c->len;
    db_bytes(c, "\x53", 1); p32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    db_bytes(c, "\x8B\x54\x24\x08\x31\xC0", 6);
    size_t gv_l = c->len; db_u8(c, 0x3Du); db_u32(c, ul->count); size_t gv_m = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x39\x53\x04", 3); size_t gv_f = db_jcc_rel32(c, 0x84); db_bytes(c, "\x83\xC3\x20\x40", 4); db_jmp_to(c, gv_l);
    db_patch_here(c, gv_f); db_bytes(c, "\x8B\x43\x1C\x99\x5B\xC3", 6); /* cdq -> edx:eax (i64) */
    db_patch_here(c, gv_m); db_bytes(c, "\x31\xC0\x31\xD2\x5B\xC3", 6);

    /* ui_mark_dirty(wid) */
    h_offs[X32H_UI_MARK_DIRTY] = c->len;
    p32_mov_reg_sym(c, fl, 0, X32S_UI_HWND);
    db_bytes(c, "\x8B\x00\x85\xC0", 4); size_t md_s = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x6A\x01\x6A\x00\x50", 5); p32_call_siat(c, fl, P32I_INVALRC);
    db_patch_here(c, md_s); db_u8(c, 0xC3u);

    /* wndproc(hwnd, msg, wp, lp) — __stdcall (ret 16) */
    *wp_off_out = c->len;
    db_bytes(c, "\x8B\x44\x24\x08", 4); /* eax = msg */
    db_bytes(c, "\x83\xF8\x02", 3); size_t nw_des = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x6A\x00", 2); p32_call_siat(c, fl, P32I_POSTQUIT); db_bytes(c, "\x31\xC0\xC2\x10\x00", 5);
    db_patch_here(c, nw_des);
    db_bytes(c, "\x83\xF8\x14", 3); size_t nw_ebg = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB8\x01\x00\x00\x00\xC2\x10\x00", 8);
    /* WM_PAINT (0x0F) */
    db_patch_here(c, nw_ebg);
    db_bytes(c, "\x83\xF8\x0F", 3); size_t nw_pnt = db_jcc_rel32(c, 0x85);
    /* wndproc: WM_PAINT uses [ebp-76..ebp-12] = PAINTSTRUCT (64B) */
    /* Wait: [ebp-12..-1] holds saved ebx/esi/edi? NO! pushes happen BELOW ebp: ebp-4=ebx, ebp-8=esi, ebp-12=edi! */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x81\xEC\xC0\x00\x00\x00", 12);
    /* Safe frame offsets below saved regs (ebp-12):
       [ebp-80..-17] = PAINTSTRUCT (64B)
       [ebp-96..-81] = rc[4] (16B)
       [ebp-100]=hdc, [ebp-104]=memdc, [ebp-108]=membmp, [ebp-112]=oldbmp
       [ebp-116]=cw, [ebp-120]=ch, [ebp-124]=gr, [ebp-128]=i, [ebp-144..-129]=tmp_rc[4] */
    db_bytes(c, "\x8D\x45\xB0\x50\xFF\x75\x08", 7); p32_call_siat(c, fl, P32I_BGNPNT);
    db_bytes(c, "\x89\x45\x9C\x89\xC3", 5); /* hdc, ebx=dst hdc */
    db_bytes(c, "\x8D\x45\xA0\x50\xFF\x75\x08", 7); p32_call_siat(c, fl, P32I_GETCLRC);
    db_bytes(c, "\xC7\x45\x98\x00\x00\x00\x00\xC7\x45\x94\x00\x00\x00\x00", 14);
    db_bytes(c, "\x8B\x45\xA8\x2B\x45\xA0\x89\x45\x8C\x8B\x45\xAC\x2B\x45\xA4\x89\x45\x88", 18);
    db_bytes(c, "\x83\x7D\x8C\x00", 4); size_t db1 = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x83\x7D\x88\x00", 4); size_t db2 = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x53", 1); p32_call_siat(c, fl, P32I_CRCDC); db_bytes(c, "\x85\xC0", 2); size_t db3 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\x45\x98\xFF\x75\x88\xFF\x75\x8C\x53", 10); p32_call_siat(c, fl, P32I_CRCBMP);
    db_bytes(c, "\x85\xC0", 2); size_t db4 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x89\x45\x94\x50\xFF\x75\x98", 7); p32_call_siat(c, fl, P32I_SELOBJ);
    db_bytes(c, "\x89\x45\x90\x8B\x5D\x98", 6);
    db_patch_here(c, db1); db_patch_here(c, db2); db_patch_here(c, db3); db_patch_here(c, db4);
    db_bytes(c, "\xC7\x45\x84\x00\x00\x00\x00\x8D\x45\x84\x50\x53", 12); p32_call_siat(c, fl, P32I_GP_HDC);
    db_bytes(c, "\x83\x7D\x84\x00", 4); size_t gp_ok = db_jcc_rel32(c, 0x85);
    db_u8(c, 0x68u); db_u32(c, rgb_to_cref(bg_rgb)); p32_call_siat(c, fl, P32I_CRBRUSH);
    db_bytes(c, "\x89\xC6\x50\x8D\x45\xA0\x50\x53", 8); p32_call_siat(c, fl, P32I_FILLRC);
    db_bytes(c, "\x56", 1); p32_call_siat(c, fl, P32I_DELOBJ);
    size_t gp_fb = db_jmp_rel32(c);
    db_patch_here(c, gp_ok);
    db_bytes(c, "\x6A\x04\xFF\x75\x84", 5); p32_call_siat(c, fl, P32I_GP_SM);
    db_bytes(c, "\x6A\x05\xFF\x75\x84", 5); p32_call_siat(c, fl, P32I_GP_TH);
    db_bytes(c, "\x68", 1); db_u32(c, CZ_UI_ARGB(bg_rgb)); db_bytes(c, "\xFF\x75\x84", 3); p32_call_siat(c, fl, P32I_GP_CLR);
    p32_mov_reg_sym(c, fl, 6, X32S_UI_NODES);
    p32_mov_reg_sym(c, fl, 7, X32S_UI_TEXTS);
    db_bytes(c, "\xC7\x45\x80\x00\x00\x00\x00", 7);
    size_t dl = c->len;
    db_bytes(c, "\x81\x7D\x80", 3); db_u32(c, ul->count); size_t dd = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8B\x46\x08\x89\x45\xA0\x8B\x46\x0C\x89\x45\xA4\x8B\x46\x10\x89\x45\xA8\x8B\x46\x14\x89\x45\xAC", 24);
    db_bytes(c, "\x8B\x06", 2);
    db_bytes(c, "\x83\xF8\x04", 3); size_t kb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0A", 3); size_t kt = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3); size_t ki = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x09", 3); size_t ka = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0B", 3); size_t kl = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3); size_t kc = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x07", 3); size_t kp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x08", 3); size_t ks = db_jcc_rel32(c, 0x84);
    size_t go_lb = db_jmp_rel32(c);

    /* BUTTON/TAB */
    db_patch_here(c, kb); db_patch_here(c, kt);
    db_bytes(c, "\x6A\x01\x68", 3); db_u32(c, CZ_UI_ARGB(brd_rgb));
    db_bytes(c, "\x68", 1); db_u32(c, CZ_UI_ARGB(btn_rgb));
    db_bytes(c, "\x6A", 1); db_u8(c, (uint8_t)CZ_UI_RADIUS_BTN);
    db_bytes(c, "\x8D\x45\xA0\x50\xFF\x75\x84", 7); db_call_to(c, rr_off); db_bytes(c, "\x83\xC4\x18", 3);
    /* Clear stack frame + check tab/list! */
    /* Wait: also check P32I_GP_FPATH/DPATH args in p32_emit_tab_labels and p32_emit_ui! */
    db_bytes(c, "\x83\x3E\x0A", 3); size_t nt = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);
    size_t tcl = c->len; db_bytes(c, "\x0F\xB6\x14\x07\x84\xD2", 6); size_t tce = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t tc1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t tc2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, tc1); db_bytes(c, "\x41", 1);
    db_patch_here(c, tc2); db_bytes(c, "\x40\x3D\xFF\x00\x00\x00", 6); size_t tcm = db_jcc_rel32(c, 0x83); db_jmp_to(c, tcl);
    db_patch_here(c, tce); db_patch_here(c, tcm);
    /* TAB (10) bottom accent bar: count segments in ecx, seg_w = w / ecx */
    db_bytes(c, "\x8B\x46\x10\x31\xD2\xF7\xF1\x89\xC2", 9); /* eax=seg_w, edx=seg_w */
    db_bytes(c, "\x8B\x46\x1C\x85\xC0", 5);
    size_t tg0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, tg0); db_bytes(c, "\x39\xC8", 2); size_t tlt = db_jcc_rel32(c, 0x8C); db_bytes(c, "\x8D\x41\xFF", 3);
    db_patch_here(c, tlt); db_bytes(c, "\x0F\xAF\xC2\x03\x46\x08\x89\x85", 8); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x8B\x46\x0C\x03\x46\x14\x83\xE8\x03\x89\x85", 11); db_u32(c, (uint32_t)-140);
    db_bytes(c, "\x89\x95", 2); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-132); db_u32(c, 3u);
    db_bytes(c, "\x6A\x00\x6A\x00\x68", 5); db_u32(c, acc_argb);
    db_bytes(c, "\x6A\x00\x8D\x85", 4); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x50\xFF\x75\x84", 4); db_call_to(c, rr_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_patch_here(c, nt);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_HWND);
    db_bytes(c, "\xFF\x70\x0C\xFF\x70\x14\x68", 7); db_u32(c, CZ_UI_ARGB(fg_rgb));
    db_bytes(c, "\x8D\x4D\xA0\x51\x57\xFF\x75\x84", 8);
    db_bytes(c, "\x83\x3E\x0A", 3); size_t it = db_jcc_rel32(c, 0x84);
    db_call_to(c, tx_off); size_t itd = db_jmp_rel32(c);
    db_patch_here(c, it); db_call_to(c, tab_off);
    db_patch_here(c, itd); db_bytes(c, "\x83\xC4\x18", 3);
    size_t sk_bt = db_jmp_rel32(c);

    /* INPUT/TEXTAREA/LIST */
    db_patch_here(c, ki); db_patch_here(c, ka); db_patch_here(c, kl);
    db_bytes(c, "\x6A\x01\x68", 3); db_u32(c, CZ_UI_ARGB(brd_rgb));
    db_bytes(c, "\x68", 1); db_u32(c, CZ_UI_ARGB(inp_rgb));
    db_bytes(c, "\x6A", 1); db_u8(c, (uint8_t)CZ_UI_RADIUS_INPUT);
    db_bytes(c, "\x8D\x45\xA0\x50\xFF\x75\x84", 7); db_call_to(c, rr_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_bytes(c, "\x83\x45\xA0\x0A\x83\x6D\xA8\x14", 8);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_HWND);
    db_bytes(c, "\xFF\x70\x08\xFF\x70\x10\x68", 7); db_u32(c, CZ_UI_ARGB(fg_rgb));
    db_bytes(c, "\x8D\x4D\xA0\x51\x57\xFF\x75\x84", 8); db_call_to(c, tx_off); db_bytes(c, "\x83\xC4\x18", 3);
    size_t sk_in = db_jmp_rel32(c);

    /* CHECKBOX */
    db_patch_here(c, kc);
    db_bytes(c, "\x8B\x46\x08\x83\xC0\x02\x89\x85", 8); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x8B\x4E\x0C\x8B\x56\x14\xD1\xFA\x01\xD1\x83\xE9\x09\x89\x8D", 15); db_u32(c, (uint32_t)-140);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-136); db_u32(c, 18u);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-132); db_u32(c, 18u);
    db_bytes(c, "\x6A\x01", 2);
    db_bytes(c, "\xF6\x46\x1C\x01", 4); size_t cu = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x68", 1); db_u32(c, acc_argb); db_bytes(c, "\x68", 1); db_u32(c, acc_argb);
    size_t cc = db_jmp_rel32(c);
    db_patch_here(c, cu);
    db_bytes(c, "\x68", 1); db_u32(c, CZ_UI_ARGB(brd_rgb));
    db_bytes(c, "\x68", 1); db_u32(c, CZ_UI_ARGB(ul->dark ? btn_rgb : CZ_UI_INP_BG_LIGHT));
    db_patch_here(c, cc);
    db_bytes(c, "\x6A", 1); db_u8(c, (uint8_t)CZ_UI_RADIUS_CHECK);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-144); db_bytes(c, "\x50\xFF\x75\x84", 4);
    db_call_to(c, rr_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_bytes(c, "\x83\x45\xA0\x1C\x83\x6D\xA8\x1C", 8);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_HWND);
    db_bytes(c, "\xFF\x70\x08\xFF\x70\x10\x68", 7); db_u32(c, CZ_UI_ARGB(fg_rgb));
    db_bytes(c, "\x8D\x4D\xA0\x51\x57\xFF\x75\x84", 8); db_call_to(c, tx_off); db_bytes(c, "\x83\xC4\x18", 3);
    size_t sk_ck = db_jmp_rel32(c);

    /* PROGRESS / SLIDER: use [ebp-144] */
    db_patch_here(c, kp); db_patch_here(c, ks);
    db_bytes(c, "\x8B\x46\x0C\x8B\x4E\x14\xD1\xF9\x01\xC8\x83\xE8\x03\x89\x45\xA4\xC7\x45\xAC\x06\x00\x00\x00", 23);
    db_bytes(c, "\x6A\x00\x6A\x00\x68", 5); db_u32(c, CZ_UI_ARGB(btn_rgb));
    db_bytes(c, "\x6A\x03\x8D\x45\xA0\x50\xFF\x75\x84", 9); db_call_to(c, rr_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_bytes(c, "\x8B\x46\x10\x0F\xAF\x46\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1\x89\x45\xA8\x83\xF8\x02", 22);
    size_t pfs = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x6A\x00\x6A\x00\x68", 5); db_u32(c, acc_argb);
    db_bytes(c, "\x6A\x03\x8D\x45\xA0\x50\xFF\x75\x84", 9); db_call_to(c, rr_off); db_bytes(c, "\x83\xC4\x18", 3);
    db_patch_here(c, pfs);
    size_t sk_ps = db_jmp_rel32(c);

    /* LABEL */
    db_patch_here(c, go_lb);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_HWND);
    db_bytes(c, "\x8B\x4E\x18\x0F\xC9\xC1\xE9\x08\x81\xC9\x00\x00\x00\xFF", 14); /* COLORREF BGR -> ARGB */
    db_bytes(c, "\xFF\x70\x08\xFF\x70\x10\x51\x8D\x55\xA0\x52\x57\xFF\x75\x84", 15);
    db_call_to(c, tx_off); db_bytes(c, "\x83\xC4\x18", 3);

    db_patch_here(c, sk_bt); db_patch_here(c, sk_in); db_patch_here(c, sk_ck); db_patch_here(c, sk_ps);
    db_bytes(c, "\x83\xC6\x20\x81\xC7\x00\x02\x00\x00\xFF\x45\x80", 12); db_jmp_to(c, dl);
    db_patch_here(c, dd);
    db_bytes(c, "\xFF\x75\x84", 3); p32_call_siat(c, fl, P32I_GP_DELG);
    db_patch_here(c, gp_fb);
    db_bytes(c, "\x83\x7D\x98\x00", 4); size_t nbb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\x7D\x94\x00", 4); size_t nbb2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x68\x20\x00\xCC\x00\x6A\x00\x6A\x00\xFF\x75\x98\xFF\x75\x88\xFF\x75\x8C\x6A\x00\x6A\x00\xFF\x75\x9C", 25);
    p32_call_siat(c, fl, P32I_BITBLT);
    db_bytes(c, "\xFF\x75\x90\xFF\x75\x98", 6); p32_call_siat(c, fl, P32I_SELOBJ);
    db_bytes(c, "\xFF\x75\x94", 3); p32_call_siat(c, fl, P32I_DELOBJ);
    db_bytes(c, "\xFF\x75\x98", 3); p32_call_siat(c, fl, P32I_DELDC);
    db_patch_here(c, nbb); db_patch_here(c, nbb2);
    db_bytes(c, "\x8D\x45\xB0\x50\xFF\x75\x08", 7); p32_call_siat(c, fl, P32I_ENDPNT);
    db_bytes(c, "\x31\xC0\x81\xC4\xC0\x00\x00\x00\x5F\x5E\x5B\x5D\xC2\x10\x00", 15);

    /* WM_LBUTTONUP (0x202) */
    db_patch_here(c, nw_pnt);
    db_bytes(c, "\x3D\x02\x02\x00\x00", 5); size_t nw_lbu = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x53\x56\x57", 3);
    db_bytes(c, "\x8B\x5C\x24\x1C\x0F\xBF\xF3\xC1\xFB\x10\x89\xDF", 12); /* esi=mx, edi=my */
    p32_mov_reg_sym(c, fl, 0, X32S_UI_FOCUS); db_bytes(c, "\xC7\x00\xFF\xFF\xFF\xFF", 6);
    p32_mov_reg_sym(c, fl, 3, X32S_UI_NODES);
    size_t hdj[256]; size_t hdn = 0;
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 && lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11) continue;
        db_bytes(c, "\x81\xFE", 2); db_u32(c, (uint32_t)lf->x); size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x81\xFE", 2); db_u32(c, (uint32_t)(lf->x + lf->w)); size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x81\xFF", 2); db_u32(c, (uint32_t)lf->y); size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x81\xFF", 2); db_u32(c, (uint32_t)(lf->y + lf->h)); size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 5 || lf->kind == 9) {
            p32_mov_reg_sym(c, fl, 0, X32S_UI_FOCUS); db_bytes(c, "\xC7\x00", 2); db_u32(c, i);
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
        db_bytes(c, "\x6A\x01\x6A\x00\xFF\x74\x24\x18", 8); p32_call_siat(c, fl, P32I_INVALRC);
        if (hdn < 256u) hdj[hdn++] = db_jmp_rel32(c);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    for (size_t k = 0; k < hdn; k++) db_patch_here(c, hdj[k]);
    db_bytes(c, "\x5F\x5E\x5B\x31\xC0\xC2\x10\x00", 8);

    /* WM_CHAR (0x102): also clear focused field on Ctrl+Backspace (0x7F) */
    db_patch_here(c, nw_lbu);
    db_bytes(c, "\x3D\x02\x01\x00\x00", 5); size_t nw_ch = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x53\x56", 2);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_FOCUS); db_bytes(c, "\x8B\x10\x85\xD2", 4);
    size_t cd1 = db_jcc_rel32(c, 0x88);
    p32_mov_reg_sym(c, fl, 6, X32S_UI_TEXTS); db_bytes(c, "\xC1\xE2\x09\x01\xD6\x31\xC0", 7);
    size_t cll = c->len; db_bytes(c, "\x80\x3C\x06\x00", 4); size_t cle = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x40\x3D\xFF\x01\x00\x00", 6); size_t clm = db_jcc_rel32(c, 0x83); db_jmp_to(c, cll);
    db_patch_here(c, cle); db_patch_here(c, clm);
    db_bytes(c, "\x8B\x4C\x24\x14\x83\xF9\x7F", 7); size_t cnd = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xC6\x06\x00", 3); size_t crd0 = db_jmp_rel32(c);
    db_patch_here(c, cnd);
    db_bytes(c, "\x83\xF9\x08", 3); size_t cnb = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x85\xC0", 2); size_t cbs = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC6\x44\x06\xFF\x00", 5); size_t crd = db_jmp_rel32(c);
    db_patch_here(c, cnb);
    db_bytes(c, "\x83\xF9\x20", 3); size_t csk1 = db_jcc_rel32(c, 0x82);
    db_bytes(c, "\x83\xF9\x7E", 3); size_t csk2 = db_jcc_rel32(c, 0x87);
    db_bytes(c, "\x3D\xFF\x01\x00\x00", 5); size_t csk3 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x0C\x06\xC6\x44\x06\x01\x00", 8);
    db_patch_here(c, crd0); db_patch_here(c, crd);
    db_bytes(c, "\x6A\x01\x6A\x00\xFF\x74\x24\x14", 8); p32_call_siat(c, fl, P32I_INVALRC);
    db_patch_here(c, cd1); db_patch_here(c, cbs); db_patch_here(c, csk1); db_patch_here(c, csk2); db_patch_here(c, csk3);
    db_bytes(c, "\x5E\x5B\x31\xC0\xC2\x10\x00", 7);

    /* WM_KEYDOWN (0x100): VK_TAB focus cycling across input/textarea/list */
    db_patch_here(c, nw_ch);
    db_bytes(c, "\x3D\x00\x01\x00\x00", 5); size_t nw_kd = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x83\x7C\x24\x0C\x09", 5); size_t kd_nt = db_jcc_rel32(c, 0x85);
    {
        uint32_t f_ids[64], nf = 0;
        for (uint32_t i = 0; i < ul->count && nf < 64u; i++) {
            int k = ul->leaves[i].kind;
            if (k == 5 || k == 9 || k == 11 || k == 12) f_ids[nf++] = i;
        }
        if (nf > 0) {
            p32_mov_reg_sym(c, fl, 0, X32S_UI_FOCUS);
            db_bytes(c, "\x8B\x10", 2);
            size_t tdone[64];
            for (uint32_t fi = 0; fi < nf; fi++) {
                db_bytes(c, "\x81\xFA", 2); db_u32(c, f_ids[fi]);
                size_t neq = db_jcc_rel32(c, 0x85);
                db_bytes(c, "\xC7\x00", 2); db_u32(c, f_ids[(fi + 1u) % nf]);
                tdone[fi] = db_jmp_rel32(c);
                db_patch_here(c, neq);
            }
            db_bytes(c, "\xC7\x00", 2); db_u32(c, f_ids[0]);
            for (uint32_t fi = 0; fi < nf; fi++) db_patch_here(c, tdone[fi]);
            db_bytes(c, "\x6A\x01\x6A\x00\xFF\x74\x24\x0C", 8);
            p32_call_siat(c, fl, P32I_INVALRC);
        }
    }
    db_patch_here(c, kd_nt);
    db_bytes(c, "\x31\xC0\xC2\x10\x00", 5);

    /* WM_TIMER (0x113) */
    db_patch_here(c, nw_kd);
    db_bytes(c, "\x3D\x13\x01\x00\x00", 5); size_t nw_def = db_jcc_rel32(c, 0x85);
    if (ul->timer_fn_idx >= 0) { db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)ul->timer_fn_idx); db_u32(c, 0); }
    db_bytes(c, "\x31\xC0\xC2\x10\x00", 5);

    db_patch_here(c, nw_def);
    if (!(cz_win_effective_flags(ul->win_flags) & CZ_WF_CLOSE)) {
        db_bytes(c, "\x83\xF8\x10", 3); /* cmp eax, WM_CLOSE */
        size_t ncl32 = db_jcc_rel32(c, 0x85);
        db_bytes(c, "\x31\xC0\xC2\x10\x00", 5);
        db_patch_here(c, ncl32);
    }
    db_bytes(c, "\xFF\x25", 2); x32_fix_push(fl, X32F_CALL_EXT, c->len, 0, p32_tag(P32I_DEFWP)); db_u32(c, 0);

    /* ui_run() */
    h_offs[X32H_UI_RUN] = c->len;
    /* [ebp-28]=GdiplusStartupInput(16B), [ebp-76]=WNDCLASSEXA(48B), [ebp-104]=MSG(28B), [ebp-140]=wname[32], [ebp-144]=ff, [ebp-148]=hInst */
    db_bytes(c, "\x55\x89\xE5\x53\x56\x57\x81\xEC\xC0\x00\x00\x00", 12);
    p32_call_siat(c, fl, P32I_DPIAWARE);
    db_bytes(c, "\xC7\x45\xE4\x01\x00\x00\x00\xC7\x45\xE8\x00\x00\x00\x00\xC7\x45\xEC\x00\x00\x00\x00\xC7\x45\xF0\x00\x00\x00\x00", 28);
    p32_mov_reg_sym(c, fl, 3, X32S_UI_HWND); /* [ebx]=hwnd, +4=focus, +8=fmt_l, +12=fmt_c, +16=font_r, +20=font_b, +24=tok */
    db_bytes(c, "\x6A\x00\x8D\x45\xE4\x50\x8D\x43\x18\x50", 10); p32_call_siat(c, fl, P32I_GP_START);
    db_bytes(c, "\x8D\x43\x08\x50\x6A\x00\x68\x00\x10\x00\x00", 11); p32_call_siat(c, fl, P32I_GP_FMT);
    db_bytes(c, "\x6A\x01\xFF\x73\x08", 5); p32_call_siat(c, fl, P32I_GP_FVALIGN);
    db_bytes(c, "\x8D\x43\x0C\x50\x6A\x00\x68\x00\x10\x00\x00", 11); p32_call_siat(c, fl, P32I_GP_FMT);
    db_bytes(c, "\x6A\x01\xFF\x73\x0C", 5); p32_call_siat(c, fl, P32I_GP_FALIGN);
    db_bytes(c, "\x6A\x01\xFF\x73\x0C", 5); p32_call_siat(c, fl, P32I_GP_FVALIGN);
    db_bytes(c, "\x6A\x10\x8D\x85", 4); db_u32(c, (uint32_t)-140);
    db_bytes(c, "\x50\x6A\xFF", 3);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_CLS); db_bytes(c, "\x83\xC0\x0C\x50\x6A\x00\x68\xE9\xFD\x00\x00", 11);
    p32_call_siat(c, fl, P32I_MB2W);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-144); db_u32(c, 0);
    db_bytes(c, "\x8D\x85", 2); db_u32(c, (uint32_t)-144); db_bytes(c, "\x50\x6A\x00\x8D\x85", 5);
    db_u32(c, (uint32_t)-140); db_bytes(c, "\x50", 1);
    p32_call_siat(c, fl, P32I_GP_FAM);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-144); db_bytes(c, "\x85\xC0", 2); size_t fsk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x8D\x4B\x10\x51\x6A\x02\x6A\x00\x68\x00\x00\x50\x41\x50", 14); p32_call_siat(c, fl, P32I_GP_FONT);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x8D\x4B\x14\x51\x6A\x02\x6A\x01\x68\x00\x00\x50\x41\x50", 14); p32_call_siat(c, fl, P32I_GP_FONT);
    db_patch_here(c, fsk);
    unsigned int win_style = 0x00CF0000u, win_exstyle = 0u, win_cls_extra = 0u;
    cz_win_to_win32_styles(ul->win_flags, &win_style, &win_exstyle, &win_cls_extra);
    /* Zero WNDCLASSEXA(48B) at [ebp-76] */
    db_bytes(c, "\x8D\x7D\xB4\xB9\x0C\x00\x00\x00\x31\xC0\xF3\xAB", 12);
    db_bytes(c, "\xC7\x45\xB4\x30\x00\x00\x00\xC7\x45\xB8", 10); db_u32(c, 3u | win_cls_extra);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_WNDPROC); db_bytes(c, "\x89\x45\xBC", 3);
    db_bytes(c, "\x6A\x00", 2); p32_call_siat(c, fl, P32I_GMHA);
    db_bytes(c, "\x89\x45\xC8\x89\x85", 5); db_u32(c, (uint32_t)-148);
    db_bytes(c, "\x68\x00\x7F\x00\x00\x6A\x00", 7); p32_call_siat(c, fl, P32I_LOADCUR);
    db_bytes(c, "\x89\x45\xD0", 3);
    /* LoadImageA(hInst, 1, IMAGE_ICON=1, 32, 32, 0) -> wc.hIcon ([ebp-52]=0xCC) & [ebp-152] */
    db_bytes(c, "\x6A\x00\x6A\x20\x6A\x20\x6A\x01\x6A\x01\xFF\xB5", 12); db_u32(c, (uint32_t)-148);
    p32_call_siat(c, fl, P32I_LOADIMG);
    db_bytes(c, "\x89\x45\xCC\x89\x85", 5); db_u32(c, (uint32_t)-152);
    /* LoadImageA(hInst, 1, IMAGE_ICON=1, 16, 16, 0) -> wc.hIconSm ([ebp-32]=0xE0) & [ebp-156] */
    db_bytes(c, "\x6A\x00\x6A\x10\x6A\x10\x6A\x01\x6A\x01\xFF\xB5", 12); db_u32(c, (uint32_t)-148);
    p32_call_siat(c, fl, P32I_LOADIMG);
    db_bytes(c, "\x89\x45\xE0\x89\x85", 5); db_u32(c, (uint32_t)-156);
    p32_mov_reg_sym(c, fl, 0, X32S_UI_CLS); db_bytes(c, "\x89\x45\xDC", 3);
    db_bytes(c, "\x8D\x45\xB4\x50", 4); p32_call_siat(c, fl, P32I_REGCLS);
    /* Unpack compact initial strings BEFORE CreateWindowExA */
    p32_mov_reg_sym(c, fl, 6, X32S_UI_INIT_STRS);
    p32_mov_reg_sym(c, fl, 7, X32S_UI_TEXTS);
    db_bytes(c, "\x31\xD2", 2);
    size_t uo = c->len; db_u8(c, 0x81u); db_u8(c, 0xFAu); db_u32(c, ul->count); size_t ud = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x31\xC9", 2);
    size_t ui = c->len; db_bytes(c, "\x8A\x06\x46\x84\xC0", 5); size_t un = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t us = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x04\x0F\x41", 4); db_patch_here(c, us); db_jmp_to(c, ui);
    db_patch_here(c, un); db_bytes(c, "\xC6\x04\x0F\x00\x81\xC7\x00\x02\x00\x00\x42", 11); db_jmp_to(c, uo);
    db_patch_here(c, ud);
    db_bytes(c, "\xC7\x43\x04\xFF\xFF\xFF\xFF", 7); /* focus=-1 */
    if (ul->load_fn_idx >= 0) { db_u8(c, 0xE8u); x32_fix_push(fl, X32F_CALL_FN, c->len, 0, (uint32_t)ul->load_fn_idx); db_u32(c, 0); }
    db_bytes(c, "\x6A\x00\xFF\xB5", 4); db_u32(c, (uint32_t)-148);
    db_bytes(c, "\x6A\x00\x6A\x00", 4);
    db_u8(c, 0x68u); db_u32(c, (uint32_t)ul->height);
    db_u8(c, 0x68u); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\x68\x00\x00\x00\x80\x68\x00\x00\x00\x80\x68", 11); db_u32(c, win_style);
    p32_push_sym(c, fl, X32S_UI_TITLE); p32_push_sym(c, fl, X32S_UI_CLS);
    db_u8(c, 0x68u); db_u32(c, win_exstyle);
    p32_call_siat(c, fl, P32I_CRWIN);
    db_bytes(c, "\x89\x03", 2); /* hwnd=eax */
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-152); db_bytes(c, "\x85\xC0", 2); size_t i32b = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x50\x6A\x01\x68\x80\x00\x00\x00\xFF\x33", 10); p32_call_siat(c, fl, P32I_SENDMSG);
    db_patch_here(c, i32b);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-156); db_bytes(c, "\x85\xC0", 2); size_t i32s = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x50\x6A\x00\x68\x80\x00\x00\x00\xFF\x33", 10); p32_call_siat(c, fl, P32I_SENDMSG);
    db_patch_here(c, i32s);
    if (ul->timer_fn_idx >= 0) {
        db_bytes(c, "\x6A\x00\x68", 3); db_u32(c, (uint32_t)ul->tick_ms);
        db_bytes(c, "\x6A\x2A\xFF\x33", 4); p32_call_siat(c, fl, P32I_SETTMR);
    }
    db_bytes(c, "\x6A\x05\xFF\x33", 4); p32_call_siat(c, fl, P32I_SHOW);
    db_bytes(c, "\xFF\x33", 2); p32_call_siat(c, fl, P32I_UPD);
    size_t ml = c->len;
    db_bytes(c, "\x6A\x00\x6A\x00\x6A\x00\x8D\x45\x98\x50", 10); p32_call_siat(c, fl, P32I_GETMSG);
    db_bytes(c, "\x85\xC0", 2); size_t md = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x8D\x45\x98\x50", 4); p32_call_siat(c, fl, P32I_TRANSMSG);
    db_bytes(c, "\x8D\x45\x98\x50", 4); p32_call_siat(c, fl, P32I_DISPMSG);
    db_jmp_to(c, ml);
    db_patch_here(c, md);
    db_bytes(c, "\x31\xC0\x81\xC4\xC0\x00\x00\x00\x5F\x5E\x5B\x5D\xC3", 13);
}

bool direct_emit_pe32(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, bool aslr, DirectBin *out, StrBuf *map_out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    bool is_dll = (mod && mod->is_shared_lib);
    if (!mod || (!is_dll && mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    const uint32_t img_base = is_dll ? 0x10000000u : 0x00400000u;
    bool need_reloc = aslr || is_dll;
    DirectBin code; memset(&code, 0, sizeof(code));
    X32FixList fl; memset(&fl, 0, sizeof(fl));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ul;
    memset(&ul, 0, sizeof(ul));
    bool has_ui = !is_dll && build_direct_ui_layout(mod, &ul);
    size_t h_offs[X32H_COUNT]; memset(h_offs, 0, sizeof(h_offs));
    size_t wp_off = 0;

    /* _start / DllMain(hinstDLL, fdwReason, lpvReserved) [stdcall ret 12] */
    if (is_dll) {
        db_bytes(&code, "\xB8\x01\x00\x00\x00\xC2\x0C\x00", 8);
    } else {
        if (mod->main_func_index >= 0) {
            db_u8(&code, 0xE8u); x32_fix_push(&fl, X32F_CALL_FN, code.len, 0, (uint32_t)mod->main_func_index); db_u32(&code, 0);
        } else {
            db_u8(&code, 0xE8u); x32_fix_push(&fl, X32F_CALL_HELPER, code.len, 0, X32H_UI_RUN); db_u32(&code, 0);
        }
        db_u8(&code, 0x50u);
        p32_call_siat(&code, &fl, P32I_EXIT);
        db_bytes(&code, "\x0F\x0B", 2);
    }

    x32_emit_helpers(&code, &fl, h_offs, mod->needs_fmt_rt);
    if (has_ui) p32_emit_ui(&code, &fl, &ul, h_offs, &wp_off);
    LineList lines; memset(&lines, 0, sizeof(lines));
    bool ok = x32_emit_module(mod, true, opt_level, &code, &fl, fn_offs, lbl_offs, &lines, diags);
    if (!ok) { free(lines.items); goto cleanup; }

    Pe32Dll grps[16]; uint32_t gcnt = 0; memset(grps, 0, sizeof(grps));
    uint32_t exit_idx = UINT32_MAX;
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        char dn[64];
        size_t dl = mod->externs[i].lib_name.len < 63u ? mod->externs[i].lib_name.len : 63u;
        memcpy(dn, mod->externs[i].lib_name.data, dl); dn[dl] = '\0';
        if (dl == 0) memcpy(dn, "kernel32.dll", 13u);
        if (str_eq_cstr(mod->externs[i].sym_name, "ExitProcess")) exit_idx = i;
        p32_add_sym(grps, &gcnt, dn, i);
    }
    if (!is_dll && exit_idx == UINT32_MAX) p32_add_sym(grps, &gcnt, P32I_DLL[P32I_EXIT], p32_tag(P32I_EXIT));
    if (has_ui) {
        for (uint32_t s = 1; s < P32I_COUNT; s++) p32_add_sym(grps, &gcnt, P32I_DLL[s], p32_tag(s));
    }

    uint32_t text_rva = 0x1000u;
    size_t text_vsize = code.len;
    size_t text_rsize = align_up(text_vsize, 0x200u);
    uint32_t rdata_rva = text_rva + (uint32_t)align_up(text_vsize, 0x1000u);

    DirectBin rdata; memset(&rdata, 0, sizeof(rdata));
    uint32_t *str_vas = (uint32_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&rdata, 8u);
        str_vas[i] = img_base + rdata_rva + (uint32_t)rdata.len;
        if (mod->strings[i].data.len > 0) db_bytes(&rdata, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&rdata, 0);
    }
    uint32_t sym_vas[X32S_COUNT]; memset(sym_vas, 0, sizeof(sym_vas));
    sym_vas[X32S_RT_TRUE] = img_base + rdata_rva + (uint32_t)rdata.len; db_bytes(&rdata, "true", 4);
    sym_vas[X32S_RT_FALSE] = img_base + rdata_rva + (uint32_t)rdata.len; db_bytes(&rdata, "false", 5);
    db_pad_to(&rdata, 8u);
    uint32_t *glob_vas = (uint32_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = img_base + rdata_rva + (uint32_t)rdata.len;
        db_u64(&rdata, mod->globals[i].init_u64);
    }
    if (has_ui) {
        sym_vas[X32S_UI_CLS] = img_base + rdata_rva + (uint32_t)rdata.len; db_bytes(&rdata, "CzDirectW32\0Segoe UI\0", 21);
        sym_vas[X32S_UI_TITLE] = img_base + rdata_rva + (uint32_t)rdata.len; db_bytes(&rdata, ul.title, strlen(ul.title) + 1u);
        db_pad_to(&rdata, 4u);
        sym_vas[X32S_UI_NODES] = img_base + rdata_rva + (uint32_t)rdata.len;
        for (uint32_t i = 0; i < ul.count; i++) {
            const DirectUiLeaf *lf = &ul.leaves[i];
            db_u32(&rdata, (uint32_t)lf->kind); db_u32(&rdata, (uint32_t)lf->widget_id);
            db_u32(&rdata, (uint32_t)lf->x); db_u32(&rdata, (uint32_t)lf->y);
            db_u32(&rdata, (uint32_t)lf->w); db_u32(&rdata, (uint32_t)lf->h);
            db_u32(&rdata, lf->colorref); db_u32(&rdata, (uint32_t)lf->flags);
        }
        sym_vas[X32S_UI_INIT_STRS] = img_base + rdata_rva + (uint32_t)rdata.len;
        for (uint32_t i = 0; i < ul.count; i++) {
            const char *tx = ul.leaves[i].text;
            size_t tl = 0; while (tl < CZ_UI_TEXT_CAP - 1u && tx[tl]) tl++;
            if (tl > 0) db_bytes(&rdata, tx, tl);
            db_u8(&rdata, 0);
        }
    }
    sym_vas[X32S_UI_WNDPROC] = img_base + text_rva + (uint32_t)wp_off;

    db_pad_to(&rdata, 4u);
    size_t idt_off = rdata.len, idt_rva = rdata_rva + idt_off;
    size_t idt_sz = (gcnt > 0u) ? ((size_t)(gcnt + 1u) * 20u) : 0u;
    if (idt_sz > 0u) db_zeros(&rdata, idt_sz);
    uint32_t *ext_iat_va = (uint32_t *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(uint32_t));
    uint32_t sys_iat_va[P32I_COUNT]; memset(sys_iat_va, 0, sizeof(sys_iat_va));
    size_t iat_s = 0, iat_e = 0;
    for (uint32_t g = 0; g < gcnt; g++) {
        db_pad_to(&rdata, 4u);
        size_t ilt_off = rdata.len, ilt_rva = rdata_rva + ilt_off;
        db_zeros(&rdata, (size_t)(grps[g].count + 1u) * 4u);
        size_t iat_off = rdata.len, iat_rva = rdata_rva + iat_off;
        if (g == 0) iat_s = iat_off;
        db_zeros(&rdata, (size_t)(grps[g].count + 1u) * 4u);
        iat_e = rdata.len;
        size_t dn_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, grps[g].name, strlen(grps[g].name) + 1u);
        for (uint32_t k = 0; k < grps[g].count; k++) {
            uint32_t ei = grps[g].tags[k];
            bool is_sys = (ei >= UINT32_MAX - P32I_COUNT);
            uint32_t sid = is_sys ? (UINT32_MAX - 1u - ei) : 0u;
            db_pad_to(&rdata, 2u);
            uint32_t hn_rva = rdata_rva + (uint32_t)rdata.len;
            db_u16(&rdata, 0);
            if (is_sys) db_bytes(&rdata, P32I_SYM[sid], strlen(P32I_SYM[sid]) + 1u);
            else { db_bytes(&rdata, mod->externs[ei].sym_name.data, mod->externs[ei].sym_name.len); db_u8(&rdata, 0); }
            patch_u32(&rdata, ilt_off + (size_t)k * 4u, hn_rva);
            patch_u32(&rdata, iat_off + (size_t)k * 4u, hn_rva);
            if (is_sys) sys_iat_va[sid] = img_base + (uint32_t)(iat_rva + (size_t)k * 4u);
            else        ext_iat_va[ei] = img_base + (uint32_t)(iat_rva + (size_t)k * 4u);
        }
        size_t d = idt_off + (size_t)g * 20u;
        patch_u32(&rdata, d + 0, (uint32_t)ilt_rva);
        patch_u32(&rdata, d + 12, (uint32_t)dn_rva);
        patch_u32(&rdata, d + 16, (uint32_t)iat_rva);
    }
    if (exit_idx != UINT32_MAX) sys_iat_va[P32I_EXIT] = ext_iat_va[exit_idx];

    uint32_t exp_rva = 0u, exp_sz = 0u;
    if (is_dll) {
        uint32_t *exp_idx = NULL, exp_cnt = 0u;
        (void)cz_collect_exports(mod, &exp_idx, &exp_cnt);
        cz_pe_append_export_dir(&rdata, rdata_rva, mod, mod->shared_lib_name, exp_idx, exp_cnt, text_rva, fn_offs, &exp_rva, &exp_sz);
        free(exp_idx);
    }

    size_t rdata_vsize = rdata.len, rdata_rsize = align_up(rdata_vsize, 0x200u);
    uint32_t bss_rva = rdata_rva + (uint32_t)align_up(rdata_vsize, 0x1000u);
    sym_vas[X32S_FMT_POS] = img_base + bss_rva;
    sym_vas[X32S_FMT_BUF] = img_base + bss_rva + 8u;
    sym_vas[X32S_UI_HWND] = img_base + bss_rva + 8u + 16384u;
    sym_vas[X32S_UI_FOCUS] = sym_vas[X32S_UI_HWND] + 4u;
    sym_vas[X32S_UI_TEXTS] = sym_vas[X32S_UI_HWND] + 64u;
    size_t bss_vsize = 8u + 16384u + 64u + (has_ui ? (size_t)ul.count * CZ_UI_TEXT_CAP : 0u);

    size_t reloc_count = 0;
    uint32_t *reloc_rvas = need_reloc ? (uint32_t *)calloc(fl.count ? fl.count : 1u, sizeof(uint32_t)) : NULL;
    for (size_t i = 0; i < fl.count; i++) {
        const X32Fix *fx = &fl.items[i];
        if (fx->kind == X32F_JMP_LABEL) patch_i32(&code, fx->off, (int32_t)((int64_t)lbl_offs[fx->fn_idx][fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_FN) patch_i32(&code, fx->off, (int32_t)((int64_t)fn_offs[fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_HELPER) patch_i32(&code, fx->off, (int32_t)((int64_t)h_offs[fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_EXT) {
            bool is_sys = (fx->target >= UINT32_MAX - P32I_COUNT);
            patch_u32(&code, fx->off, is_sys ? sys_iat_va[UINT32_MAX - 1u - fx->target] : ext_iat_va[fx->target]);
            if (reloc_rvas) reloc_rvas[reloc_count++] = text_rva + (uint32_t)fx->off;
        } else if (fx->kind == X32F_ABS_STR) {
            patch_u32(&code, fx->off, str_vas[fx->target]);
            if (reloc_rvas) reloc_rvas[reloc_count++] = text_rva + (uint32_t)fx->off;
        } else if (fx->kind == X32F_ABS_GLOBAL) {
            patch_u32(&code, fx->off, glob_vas[fx->target]);
            if (reloc_rvas) reloc_rvas[reloc_count++] = text_rva + (uint32_t)fx->off;
        } else if (fx->kind == X32F_ABS_FN) {
            patch_u32(&code, fx->off, img_base + text_rva + (uint32_t)fn_offs[fx->target]);
            if (reloc_rvas) reloc_rvas[reloc_count++] = text_rva + (uint32_t)fx->off;
        } else if (fx->kind == X32F_ABS_SYM) {
            patch_u32(&code, fx->off, sym_vas[fx->target]);
            if (reloc_rvas) reloc_rvas[reloc_count++] = text_rva + (uint32_t)fx->off;
        }
    }

    /* Build optional PE32 .reloc section (IMAGE_REL_BASED_HIGHLOW = 3) when --aslr is enabled. */
    DirectBin reloc; memset(&reloc, 0, sizeof(reloc));
    uint32_t reloc_rva = bss_rva + (uint32_t)align_up(bss_vsize, 0x1000u);
    if (need_reloc && reloc_rvas && reloc_count > 0) {
        /* Insertion/qsort reloc_rvas ascending */
        for (size_t a = 1; a < reloc_count; a++) {
            uint32_t v = reloc_rvas[a]; size_t b = a;
            while (b > 0 && reloc_rvas[b - 1u] > v) { reloc_rvas[b] = reloc_rvas[b - 1u]; b--; }
            reloc_rvas[b] = v;
        }
        size_t idx = 0;
        while (idx < reloc_count) {
            uint32_t page = reloc_rvas[idx] & 0xFFFFF000u;
            size_t end = idx;
            while (end < reloc_count && (reloc_rvas[end] & 0xFFFFF000u) == page) end++;
            size_t nent = end - idx;
            if (nent & 1u) nent++; /* pad block to 4-byte boundary */
            db_u32(&reloc, page);
            db_u32(&reloc, (uint32_t)(8u + nent * 2u));
            for (size_t k = idx; k < end; k++) db_u16(&reloc, (uint16_t)(0x3000u | (reloc_rvas[k] & 0x0FFFu)));
            if ((end - idx) & 1u) db_u16(&reloc, 0u);
            idx = end;
        }
    }
    free(reloc_rvas);
    bool emit_reloc = (need_reloc && reloc.len > 0);
    size_t reloc_vsize = reloc.len;
    size_t reloc_rsize = emit_reloc ? align_up(reloc_vsize, 0x200u) : 0u;
    uint16_t eff_sub = (uint16_t)((subsystem == 2u || subsystem == 3u) ? subsystem : (has_ui ? 2u : 3u));
    uint32_t rsrc_rva = emit_reloc ? (reloc_rva + (uint32_t)align_up(reloc_vsize, 0x1000u)) : reloc_rva;
    DirectBin rsrc; memset(&rsrc, 0, sizeof(rsrc));
    bool has_rsrc = !is_dll && cz_pe_build_rsrc(mod, eff_sub == 2u, rsrc_rva, &rsrc);
    size_t rsrc_vsize = has_rsrc ? rsrc.len : 0u;
    size_t rsrc_rsize = has_rsrc ? align_up(rsrc_vsize, 0x200u) : 0u;
    uint32_t size_of_image = has_rsrc ? (rsrc_rva + (uint32_t)align_up(rsrc_vsize, 0x1000u)) : rsrc_rva;
    uint16_t nsec = (uint16_t)(3u + (emit_reloc ? 1u : 0u) + (has_rsrc ? 1u : 0u));
    db_u8(out, 'M'); db_u8(out, 'Z'); db_zeros(out, 58); db_u32(out, 0x40u);
    db_bytes(out, "PE\0\0", 4);
    db_u16(out, 0x014Cu);          /* Machine: I386 */
    db_u16(out, nsec);
    db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
    db_u16(out, 224u);             /* SizeOfOptionalHeader (PE32) */
    db_u16(out, is_dll ? 0x2102u : 0x0102u); /* EXECUTABLE_IMAGE | 32BIT_MACHINE [| DLL] */
    db_u16(out, 0x010Bu);          /* PE32 */
    db_u8(out, 1); db_u8(out, 0);
    db_u32(out, (uint32_t)text_rsize);
    db_u32(out, (uint32_t)(rdata_rsize + reloc_rsize + rsrc_rsize));
    db_u32(out, (uint32_t)align_up(bss_vsize, 0x200u));
    db_u32(out, text_rva);
    db_u32(out, text_rva);
    db_u32(out, rdata_rva);
    db_u32(out, img_base);
    db_u32(out, 0x1000u); db_u32(out, 0x200u);
    db_u16(out, 6); db_u16(out, 0); db_u16(out, 0); db_u16(out, 0); db_u16(out, 6); db_u16(out, 0);
    db_u32(out, 0); db_u32(out, size_of_image); db_u32(out, 0x200u); db_u32(out, 0);
    db_u16(out, eff_sub);
    db_u16(out, emit_reloc ? 0x0140u : 0x0000u); /* DYNAMIC_BASE | NX_COMPAT when --aslr */
    db_u32(out, 0x400000u); db_u32(out, 0x1000u); db_u32(out, 0x100000u); db_u32(out, 0x1000u);
    db_u32(out, 0); db_u32(out, 16u);
    for (int d = 0; d < 16; d++) {
        if (d == 0 && exp_sz > 0u)      { db_u32(out, exp_rva); db_u32(out, exp_sz); }
        else if (d == 1 && idt_sz > 0u) { db_u32(out, (uint32_t)idt_rva); db_u32(out, (uint32_t)idt_sz); }
        else if (d == 2 && has_rsrc)    { db_u32(out, rsrc_rva); db_u32(out, (uint32_t)rsrc_vsize); }
        else if (d == 5 && emit_reloc)  { db_u32(out, reloc_rva); db_u32(out, (uint32_t)reloc_vsize); }
        else if (d == 12 && iat_e > iat_s) { db_u32(out, (uint32_t)(rdata_rva + iat_s)); db_u32(out, (uint32_t)(iat_e - iat_s)); }
        else                            { db_u32(out, 0); db_u32(out, 0); }
    }
    db_bytes(out, ".text\0\0\0", 8);
    db_u32(out, (uint32_t)text_vsize); db_u32(out, text_rva); db_u32(out, (uint32_t)text_rsize); db_u32(out, 0x200u);
    db_zeros(out, 12); db_u32(out, 0x60000020u);
    db_bytes(out, ".rdata\0\0", 8);
    db_u32(out, (uint32_t)rdata_vsize); db_u32(out, rdata_rva); db_u32(out, (uint32_t)rdata_rsize); db_u32(out, (uint32_t)(0x200u + text_rsize));
    db_zeros(out, 12); db_u32(out, 0xC0000040u);
    db_bytes(out, ".bss\0\0\0\0", 8);
    db_u32(out, (uint32_t)bss_vsize); db_u32(out, bss_rva); db_u32(out, 0u); db_u32(out, 0u);
    db_zeros(out, 12); db_u32(out, 0xC0000080u);
    if (emit_reloc) {
        db_bytes(out, ".reloc\0\0", 8);
        db_u32(out, (uint32_t)reloc_vsize); db_u32(out, reloc_rva); db_u32(out, (uint32_t)reloc_rsize);
        db_u32(out, (uint32_t)(0x200u + text_rsize + rdata_rsize));
        db_zeros(out, 12); db_u32(out, 0x42000040u);
    }
    if (has_rsrc) {
        db_bytes(out, ".rsrc\0\0\0", 8);
        db_u32(out, (uint32_t)rsrc_vsize); db_u32(out, rsrc_rva); db_u32(out, (uint32_t)rsrc_rsize);
        db_u32(out, (uint32_t)(0x200u + text_rsize + rdata_rsize + reloc_rsize));
        db_zeros(out, 12); db_u32(out, 0x40000040u);
    }
    db_pad_to(out, 0x200u); db_bytes(out, code.data, code.len);
    db_pad_to(out, 0x200u); db_bytes(out, rdata.data, rdata.len);
    if (emit_reloc) { db_pad_to(out, 0x200u); db_bytes(out, reloc.data, reloc.len); }
    if (has_rsrc) { db_pad_to(out, 0x200u); db_bytes(out, rsrc.data, rsrc.len); }
    db_pad_to(out, 0x200u);
    if (code.oom || rdata.oom || reloc.oom || rsrc.oom || fl.oom || out->oom) ok = false;
    direct_bin_destroy(&rsrc);
    if (ok && map_out) {
        strbuf_clear(map_out);
        const char *sf = (mod->source_file.len > 0 && mod->source_file.data) ? mod->source_file.data : "<unknown>";
        int sfl = (mod->source_file.len > 0 && mod->source_file.data) ? (int)mod->source_file.len : 9;
        strbuf_push_fmt(map_out, "# Cz-lang PE32 Debug Map (imageBase=0x00400000 textRVA=0x%x aslr=%d)\nSOURCE %.*s\n", text_rva, emit_reloc ? 1 : 0, sfl, sf);
        for (uint32_t fi = 0; fi < mod->func_count; fi++) {
            uint32_t rva = text_rva + (uint32_t)fn_offs[fi];
            strbuf_push_fmt(map_out, "FN 0x%x 0x%x %.*s\n", rva, img_base + rva,
                            (int)mod->funcs[fi].name.len, mod->funcs[fi].name.data);
        }
        for (size_t li = 0; li < lines.count; li++) {
            uint32_t rva = text_rva + (uint32_t)lines.items[li].off;
            strbuf_push_fmt(map_out, "LINE 0x%x 0x%x %u\n", rva, img_base + rva, lines.items[li].line);
        }
    }
    direct_bin_destroy(&reloc);
    free(lines.items);
    free(str_vas); free(glob_vas); free(ext_iat_va); direct_bin_destroy(&rdata);
cleanup:
    free(ul.leaves);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fl.items); direct_bin_destroy(&code);
    return ok;
}
