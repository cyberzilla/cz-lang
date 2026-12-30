#include "direct_cairo_int.h"
#include "direct_rsrc.h"
#include "../common/ui_theme.h"

/*
 * Direct ELF64 x86-64 Cairo + X11 anti-aliased UI emitter (--ui=cairo / --ui=auto).
 * Loads libX11.so.6 and libcairo.so.2 at runtime via dlopen/dlsym (libc.so.6 + libdl.so.2),
 * reusing the exact palette, radii, and typography tokens from ui_theme.h / ui_cairo_linux.h.
 * Zero compile-time -dev header or static link requirement.
 */

static const char *const CA_X11_SYMS[] = {
    "XOpenDisplay", "XCloseDisplay", "XDefaultScreen", "XRootWindow",
    "XDefaultVisual", "XCreateSimpleWindow", "XSelectInput", "XStoreName",
    "XMapWindow", "XNextEvent", "XPending", "XConnectionNumber",
    "XInternAtom", "XSetWMProtocols", "XChangeProperty", "XLookupString", "XFlush"
};

static const char *const CA_CAIRO_SYMS[] = {
    "cairo_xlib_surface_create", "cairo_xlib_surface_set_size",
    "cairo_create", "cairo_destroy", "cairo_surface_destroy", "cairo_surface_flush",
    "cairo_push_group", "cairo_pop_group_to_source", "cairo_paint",
    "cairo_set_source_rgb", "cairo_set_antialias", "cairo_set_line_width",
    "cairo_set_line_cap", "cairo_set_line_join", "cairo_new_sub_path",
    "cairo_arc", "cairo_close_path", "cairo_fill", "cairo_fill_preserve",
    "cairo_stroke", "cairo_rectangle", "cairo_move_to", "cairo_line_to",
    "cairo_save", "cairo_restore", "cairo_clip",
    "cairo_select_font_face", "cairo_set_font_size",
    "cairo_text_extents", "cairo_show_text"
};

static const double CA_DBLS[CD_COUNT] = {
    0.0, 0.5, 1.0, 1.5, 2.0, 3.0, 4.0, 5.0, 6.0,
    7.5, 8.0, 9.0, 10.0, 12.0, 12.8, 13.0, 14.0, 16.0,
    18.0, 20.0, 26.0, 255.0,
    -1.5707963267948966, 1.5707963267948966, 3.1415926535897932,
    4.7123889803846899, 6.2831853071795865
};

void build_cairo_rodata(const DirectUiLayout *ul, DirectBin *ro_seg, CairoRoLayout *lay) {
    memset(ro_seg, 0, sizeof(*ro_seg));
    memset(lay, 0, sizeof(*lay));
    for (int i = 0; i < CD_COUNT; i++) {
        uint64_t bits = 0;
        memcpy(&bits, &CA_DBLS[i], 8u);
        db_u64(ro_seg, bits);
    }
    lay->off_libx11 = (uint32_t)ro_seg->len;
    db_bytes(ro_seg, "libX11.so.6", 12u);
    lay->off_libcairo = (uint32_t)ro_seg->len;
    db_bytes(ro_seg, "libcairo.so.2", 14u);
    lay->off_sans = (uint32_t)ro_seg->len;
    db_bytes(ro_seg, "Sans", 5u);
    lay->off_wm_del = (uint32_t)ro_seg->len;
    db_bytes(ro_seg, "WM_DELETE_WINDOW", 17u);
    lay->off_title = (uint32_t)ro_seg->len;
    {
        size_t tl = strlen(ul->title);
        if (tl > 127u) tl = 127u;
        if (tl > 0) db_bytes(ro_seg, ul->title, tl);
        db_u8(ro_seg, 0u);
    }
    lay->off_net_wm_icon = (uint32_t)ro_seg->len;
    db_bytes(ro_seg, "_NET_WM_ICON", 13u);
    lay->off_cardinal = (uint32_t)ro_seg->len;
    db_bytes(ro_seg, "CARDINAL", 9u);
    {
        uint32_t px[32 * 32];
        cz_icon_fill_argb32(px);
        db_pad_to(ro_seg, 8u);
        lay->off_icon_data32 = (uint32_t)ro_seg->len;
        db_u32(ro_seg, 32u); db_u32(ro_seg, 32u);
        for (int i = 0; i < 32 * 32; i++) db_u32(ro_seg, px[i]);
        db_pad_to(ro_seg, 8u);
        lay->off_icon_data64 = (uint32_t)ro_seg->len;
        db_u64(ro_seg, 32u); db_u64(ro_seg, 32u);
        for (int i = 0; i < 32 * 32; i++) db_u64(ro_seg, (uint64_t)px[i]);
    }
    /* Window chrome hints (_MOTIF_WM_HINTS, WM_NORMAL_HINTS, _NET_WM_WINDOW_TYPE, _NET_WM_STATE_ABOVE) */
    {
        unsigned int wf = cz_win_effective_flags(ul->win_flags);
        unsigned int st = cz_win_get_style(wf);
        unsigned int funcs = 0u, decor = 0u;
        cz_win_to_motif_hints(wf, &funcs, &decor);
        lay->off_motif_atom = (uint32_t)ro_seg->len;
        db_bytes(ro_seg, "_MOTIF_WM_HINTS", 16u);
        lay->off_wm_normal_hints = (uint32_t)ro_seg->len;
        db_bytes(ro_seg, "WM_NORMAL_HINTS", 16u);
        lay->off_wm_size_hints = (uint32_t)ro_seg->len;
        db_bytes(ro_seg, "WM_SIZE_HINTS", 14u);
        lay->off_atom_type = (uint32_t)ro_seg->len;
        db_bytes(ro_seg, "ATOM", 5u);
        lay->off_win_type = (uint32_t)ro_seg->len;
        db_bytes(ro_seg, "_NET_WM_WINDOW_TYPE", 20u);
        lay->off_win_type_val = (uint32_t)ro_seg->len;
        if (st == CZ_WIN_STYLE_TOOL) db_bytes(ro_seg, "_NET_WM_WINDOW_TYPE_UTILITY", 28u);
        else                         db_bytes(ro_seg, "_NET_WM_WINDOW_TYPE_DIALOG", 27u);
        lay->off_win_state = (uint32_t)ro_seg->len;
        db_bytes(ro_seg, "_NET_WM_STATE", 14u);
        lay->off_win_state_above = (uint32_t)ro_seg->len;
        db_bytes(ro_seg, "_NET_WM_STATE_ABOVE", 20u);
        db_pad_to(ro_seg, 8u);
        lay->off_motif_data32 = (uint32_t)ro_seg->len;
        db_u32(ro_seg, 3u); db_u32(ro_seg, funcs); db_u32(ro_seg, decor); db_u32(ro_seg, 0u); db_u32(ro_seg, 0u);
        db_pad_to(ro_seg, 8u);
        lay->off_motif_data64 = (uint32_t)ro_seg->len;
        db_u64(ro_seg, 3u); db_u64(ro_seg, funcs); db_u64(ro_seg, decor); db_u64(ro_seg, 0u); db_u64(ro_seg, 0u);
        db_pad_to(ro_seg, 8u);
        lay->off_size_data32 = (uint32_t)ro_seg->len;
        db_u32(ro_seg, 48u); /* PMinSize(16) | PMaxSize(32) */
        db_zeros(ro_seg, 16u);
        db_u32(ro_seg, (uint32_t)ul->width); db_u32(ro_seg, (uint32_t)ul->height);
        db_u32(ro_seg, (uint32_t)ul->width); db_u32(ro_seg, (uint32_t)ul->height);
        db_zeros(ro_seg, 36u);
        db_pad_to(ro_seg, 8u);
        lay->off_size_data64 = (uint32_t)ro_seg->len;
        db_u64(ro_seg, 48u);
        db_zeros(ro_seg, 32u);
        db_u64(ro_seg, (uint64_t)(uint32_t)ul->width); db_u64(ro_seg, (uint64_t)(uint32_t)ul->height);
        db_u64(ro_seg, (uint64_t)(uint32_t)ul->width); db_u64(ro_seg, (uint64_t)(uint32_t)ul->height);
        db_zeros(ro_seg, 72u);
    }
    lay->x11_sym_count = (uint32_t)(sizeof(CA_X11_SYMS) / sizeof(CA_X11_SYMS[0]));
    lay->off_x11_syms = (uint32_t)ro_seg->len;
    for (uint32_t i = 0; i < lay->x11_sym_count; i++) {
        db_bytes(ro_seg, CA_X11_SYMS[i], strlen(CA_X11_SYMS[i]) + 1u);
    }
    lay->cairo_sym_count = (uint32_t)(sizeof(CA_CAIRO_SYMS) / sizeof(CA_CAIRO_SYMS[0]));
    lay->off_cairo_syms = (uint32_t)ro_seg->len;
    for (uint32_t i = 0; i < lay->cairo_sym_count; i++) {
        db_bytes(ro_seg, CA_CAIRO_SYMS[i], strlen(CA_CAIRO_SYMS[i]) + 1u);
    }
}

/* ---- Compact x86-64 / SSE2 emitter helpers ---- */
static void ca_lea_ro(DirectBin *c, FixList *fl, uint8_t reg, uint32_t ro_off) {
    uint8_t rex = (uint8_t)(0x48u | ((reg >= 8u) ? 4u : 0u));
    db_u8(c, rex); db_u8(c, 0x8Du); db_u8(c, (uint8_t)(0x05u | ((reg & 7u) << 3)));
    fix_push(fl, FIX_LEA_CA_RO, c->len, c->len + 4u, 0, ro_off);
    db_u32(c, 0u);
}

static void ca_lea_state(DirectBin *c, FixList *fl, uint8_t reg) {
    uint8_t rex = (uint8_t)(0x48u | ((reg >= 8u) ? 4u : 0u));
    db_u8(c, rex); db_u8(c, 0x8Du); db_u8(c, (uint8_t)(0x05u | ((reg & 7u) << 3)));
    fix_push(fl, FIX_LEA_CA_STATE, c->len, c->len + 4u, 0, 0u);
    db_u32(c, 0u);
}

static void ca_lea_ptrs(DirectBin *c, FixList *fl, uint8_t reg) {
    uint8_t rex = (uint8_t)(0x48u | ((reg >= 8u) ? 4u : 0u));
    db_u8(c, rex); db_u8(c, 0x8Du); db_u8(c, (uint8_t)(0x05u | ((reg & 7u) << 3)));
    fix_push(fl, FIX_LEA_CA_PTRS, c->len, c->len + 4u, 0, 0u);
    db_u32(c, 0u);
}

static void ca_call(DirectBin *c, FixList *fl, enum CaSym sym) {
    ca_lea_ptrs(c, fl, 11u); /* r11 = g_cairo_ptrs */
    uint32_t disp = (uint32_t)sym * 8u;
    if (disp < 128u) {
        db_u8(c, 0x41u); db_u8(c, 0xFFu); db_u8(c, 0x53u); db_u8(c, (uint8_t)disp);
    } else {
        db_u8(c, 0x41u); db_u8(c, 0xFFu); db_u8(c, 0x93u); db_u32(c, disp);
    }
}

static void ca_movsd_ro(DirectBin *c, FixList *fl, uint8_t xmm, enum CaDbl id) {
    db_u8(c, 0xF2u); db_u8(c, 0x0Fu); db_u8(c, 0x10u);
    db_u8(c, (uint8_t)(0x05u | ((xmm & 7u) << 3)));
    fix_push(fl, FIX_LEA_CA_RO, c->len, c->len + 4u, 0, (uint32_t)id * 8u);
    db_u32(c, 0u);
}

static void ca_movsd_reg(DirectBin *c, uint8_t dst, uint8_t src) {
    db_u8(c, 0xF2u); db_u8(c, 0x0Fu); db_u8(c, 0x10u); db_u8(c, (uint8_t)(0xC0u | (dst << 3) | src));
}
static void ca_sse_rr(DirectBin *c, uint8_t op, uint8_t dst, uint8_t src) {
    db_u8(c, 0xF2u); db_u8(c, 0x0Fu); db_u8(c, op); db_u8(c, (uint8_t)(0xC0u | (dst << 3) | src));
}
static void ca_addsd(DirectBin *c, uint8_t d, uint8_t s) { ca_sse_rr(c, 0x58u, d, s); }
static void ca_mulsd(DirectBin *c, uint8_t d, uint8_t s) { ca_sse_rr(c, 0x59u, d, s); }
static void ca_subsd(DirectBin *c, uint8_t d, uint8_t s) { ca_sse_rr(c, 0x5Cu, d, s); }
static void ca_divsd(DirectBin *c, uint8_t d, uint8_t s) { ca_sse_rr(c, 0x5Eu, d, s); }
static void ca_cvtsi2sd(DirectBin *c, uint8_t xmm, uint8_t gpr) {
    db_u8(c, 0xF2u); db_u8(c, 0x0Fu); db_u8(c, 0x2Au); db_u8(c, (uint8_t)(0xC0u | (xmm << 3) | gpr));
}
static void ca_st_rbp_sd(DirectBin *c, int32_t disp, uint8_t xmm) {
    db_u8(c, 0xF2u); db_u8(c, 0x0Fu); db_u8(c, 0x11u);
    db_u8(c, (uint8_t)(0x85u | (xmm << 3))); db_u32(c, (uint32_t)disp);
}
static void ca_ld_rbp_sd(DirectBin *c, uint8_t xmm, int32_t disp) {
    db_u8(c, 0xF2u); db_u8(c, 0x0Fu); db_u8(c, 0x10u);
    db_u8(c, (uint8_t)(0x85u | (xmm << 3))); db_u32(c, (uint32_t)disp);
}
static void ca_comisd(DirectBin *c, uint8_t a, uint8_t b) {
    db_u8(c, 0x66u); db_u8(c, 0x0Fu); db_u8(c, 0x2Fu); db_u8(c, (uint8_t)(0xC0u | (a << 3) | b));
}

/* ---- Helpers emitted into .text ---- */

/* ca_set_rgb(rdi=cr, esi=rgb) */
static size_t emit_ca_set_rgb(DirectBin *c, FixList *fl) {
    size_t off = c->len;
    db_bytes(c, "\x48\x83\xEC\x08", 4);
    db_bytes(c, "\x89\xF0\xC1\xE8\x10\x25\xFF\x00\x00\x00", 10); /* eax = R */
    ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x89\xF0\xC1\xE8\x08\x25\xFF\x00\x00\x00", 10); /* eax = G */
    ca_cvtsi2sd(c, 1u, 0u);
    db_bytes(c, "\x89\xF0\x25\xFF\x00\x00\x00", 7);             /* eax = B */
    ca_cvtsi2sd(c, 2u, 0u);
    ca_movsd_ro(c, fl, 3u, CD_255);
    ca_divsd(c, 0u, 3u); ca_divsd(c, 1u, 3u); ca_divsd(c, 2u, 3u);
    ca_call(c, fl, CA_SET_SOURCE_RGB);
    db_bytes(c, "\x48\x83\xC4\x08\xC3", 5);
    return off;
}

/* ca_fill_rect(rdi=cr, xmm0=x, xmm1=y, xmm2=w, xmm3=h, esi=rgb) */
static size_t emit_ca_fill_rect(DirectBin *c, FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    /* push rbp, rbx; sub rsp, 40 (8 + 16 + 40 = 64 -> aligned) */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x48\x83\xEC\x28", 9);
    db_bytes(c, "\x48\x89\xFB", 3);             /* rbx = cr */
    ca_st_rbp_sd(c, -16, 0u); ca_st_rbp_sd(c, -24, 1u);
    ca_st_rbp_sd(c, -32, 2u); ca_st_rbp_sd(c, -40, 3u);
    ca_movsd_ro(c, fl, 4u, CD_0);
    ca_comisd(c, 2u, 4u); size_t z1 = db_jcc_rel32(c, 0x86);
    ca_comisd(c, 3u, 4u); size_t z2 = db_jcc_rel32(c, 0x86);
    db_call_to(c, fn_rgb);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -16); ca_ld_rbp_sd(c, 1u, -24);
    ca_ld_rbp_sd(c, 2u, -32); ca_ld_rbp_sd(c, 3u, -40);
    ca_call(c, fl, CA_RECTANGLE);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_call(c, fl, CA_FILL);
    db_patch_here(c, z1); db_patch_here(c, z2);
    db_bytes(c, "\x48\x83\xC4\x28\x5B\x5D\xC3", 7);
    return off;
}

/* ca_round_rect(rdi=cr, xmm0=x, xmm1=y, xmm2=w, xmm3=h, xmm4=r, esi=fill_rgb, edx=brd_rgb, xmm5=brd_w) */
static size_t emit_ca_round_rect(DirectBin *c, FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    /* push rbp, rbx, r12, r13; sub rsp, 64 (8 + 32 + 64 = 104? Wait: entry rsp=16k+8; push rbp->16k; 3 regs=-24; sub 72=-96 -> 16B aligned!) */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x48\x83\xEC\x48", 13);
    db_bytes(c, "\x48\x89\xFB\x41\x89\xF4\x41\x89\xD5", 9); /* rbx=cr, r12d=fill, r13d=brd */
    /* Clamp r <= min(w, h) * 0.5, compute bx=x+0.5, by=y+0.5, bw=w-1, bh=h-1 */
    ca_movsd_ro(c, fl, 6u, CD_HALF);
    ca_movsd_reg(c, 7u, 2u); ca_mulsd(c, 7u, 6u);
    ca_comisd(c, 4u, 7u); size_t c1 = db_jcc_rel32(c, 0x86); ca_movsd_reg(c, 4u, 7u); db_patch_here(c, c1);
    ca_movsd_reg(c, 7u, 3u); ca_mulsd(c, 7u, 6u);
    ca_comisd(c, 4u, 7u); size_t c2 = db_jcc_rel32(c, 0x86); ca_movsd_reg(c, 4u, 7u); db_patch_here(c, c2);
    ca_addsd(c, 0u, 6u); ca_addsd(c, 1u, 6u);
    ca_movsd_ro(c, fl, 6u, CD_1);
    ca_subsd(c, 2u, 6u); ca_subsd(c, 3u, 6u);
    ca_st_rbp_sd(c, -32, 0u); /* bx */
    ca_st_rbp_sd(c, -40, 1u); /* by */
    ca_st_rbp_sd(c, -48, 2u); /* bw */
    ca_st_rbp_sd(c, -56, 3u); /* bh */
    ca_st_rbp_sd(c, -64, 4u); /* r  */
    ca_st_rbp_sd(c, -72, 5u); /* brd_w */

    db_bytes(c, "\x48\x89\xDF", 3);
    ca_call(c, fl, CA_NEW_SUB_PATH);
    /* arc 1: (bx+bw-r, by+r, r, -PI/2, 0) */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -32); ca_ld_rbp_sd(c, 5u, -48); ca_addsd(c, 0u, 5u); ca_ld_rbp_sd(c, 2u, -64); ca_subsd(c, 0u, 2u);
    ca_ld_rbp_sd(c, 1u, -40); ca_addsd(c, 1u, 2u);
    ca_movsd_ro(c, fl, 3u, CD_NEG_HALF_PI); ca_movsd_ro(c, fl, 4u, CD_0);
    ca_call(c, fl, CA_ARC);
    /* arc 2: (bx+bw-r, by+bh-r, r, 0, PI/2) */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -32); ca_ld_rbp_sd(c, 5u, -48); ca_addsd(c, 0u, 5u); ca_ld_rbp_sd(c, 2u, -64); ca_subsd(c, 0u, 2u);
    ca_ld_rbp_sd(c, 1u, -40); ca_ld_rbp_sd(c, 5u, -56); ca_addsd(c, 1u, 5u); ca_subsd(c, 1u, 2u);
    ca_movsd_ro(c, fl, 3u, CD_0); ca_movsd_ro(c, fl, 4u, CD_HALF_PI);
    ca_call(c, fl, CA_ARC);
    /* arc 3: (bx+r, by+bh-r, r, PI/2, PI) */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -32); ca_ld_rbp_sd(c, 2u, -64); ca_addsd(c, 0u, 2u);
    ca_ld_rbp_sd(c, 1u, -40); ca_ld_rbp_sd(c, 5u, -56); ca_addsd(c, 1u, 5u); ca_subsd(c, 1u, 2u);
    ca_movsd_ro(c, fl, 3u, CD_HALF_PI); ca_movsd_ro(c, fl, 4u, CD_PI);
    ca_call(c, fl, CA_ARC);
    /* arc 4: (bx+r, by+r, r, PI, 1.5*PI) */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -32); ca_ld_rbp_sd(c, 2u, -64); ca_addsd(c, 0u, 2u);
    ca_ld_rbp_sd(c, 1u, -40); ca_addsd(c, 1u, 2u);
    ca_movsd_ro(c, fl, 3u, CD_PI); ca_movsd_ro(c, fl, 4u, CD_1_5_PI);
    ca_call(c, fl, CA_ARC);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_call(c, fl, CA_CLOSE_PATH);

    db_bytes(c, "\x48\x89\xDF\x44\x89\xE6", 6);
    db_call_to(c, fn_rgb);
    ca_ld_rbp_sd(c, 0u, -72); ca_movsd_ro(c, fl, 1u, CD_0);
    ca_comisd(c, 0u, 1u); size_t no_brd = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_FILL_PRESERVE);
    db_bytes(c, "\x48\x89\xDF\x44\x89\xEE", 6); db_call_to(c, fn_rgb);
    db_bytes(c, "\x48\x89\xDF", 3); ca_ld_rbp_sd(c, 0u, -72); ca_call(c, fl, CA_SET_LINE_WIDTH);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_STROKE);
    size_t rr_end = db_jmp_rel32(c);
    db_patch_here(c, no_brd);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_FILL);
    db_patch_here(c, rr_end);
    db_bytes(c, "\x48\x83\xC4\x48\x41\x5D\x41\x5C\x5B\x5D\xC3", 11);
    return off;
}

/* ca_checkmark(rdi=cr, xmm0=x, xmm1=y, esi=rgb) */
static size_t emit_ca_checkmark(DirectBin *c, FixList *fl, size_t fn_rgb) {
    size_t off = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x53\x48\x83\xEC\x18", 9); /* push rbp,rbx; sub rsp,24 -> aligned */
    db_bytes(c, "\x48\x89\xFB", 3);
    ca_st_rbp_sd(c, -16, 0u); ca_st_rbp_sd(c, -24, 1u);
    db_call_to(c, fn_rgb);
    db_bytes(c, "\x48\x89\xDF", 3); ca_movsd_ro(c, fl, 0u, CD_2); ca_call(c, fl, CA_SET_LINE_WIDTH);
    db_bytes(c, "\x48\x89\xDF\xBE\x01\x00\x00\x00", 8); ca_call(c, fl, CA_SET_LINE_CAP);
    db_bytes(c, "\x48\x89\xDF\xBE\x01\x00\x00\x00", 8); ca_call(c, fl, CA_SET_LINE_JOIN);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -16); ca_movsd_ro(c, fl, 2u, CD_4); ca_addsd(c, 0u, 2u);
    ca_ld_rbp_sd(c, 1u, -24); ca_movsd_ro(c, fl, 2u, CD_9); ca_addsd(c, 1u, 2u);
    ca_call(c, fl, CA_MOVE_TO);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -16); ca_movsd_ro(c, fl, 2u, CD_7_5); ca_addsd(c, 0u, 2u);
    ca_ld_rbp_sd(c, 1u, -24); ca_movsd_ro(c, fl, 2u, CD_12_8); ca_addsd(c, 1u, 2u);
    ca_call(c, fl, CA_LINE_TO);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -16); ca_movsd_ro(c, fl, 2u, CD_14); ca_addsd(c, 0u, 2u);
    ca_ld_rbp_sd(c, 1u, -24); ca_movsd_ro(c, fl, 2u, CD_5); ca_addsd(c, 1u, 2u);
    ca_call(c, fl, CA_LINE_TO);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_STROKE);
    db_bytes(c, "\x48\x83\xC4\x18\x5B\x5D\xC3", 7);
    return off;
}

/* ca_draw_text(rdi=cr, rsi=utf8, xmm0=x, xmm1=y, xmm2=w, xmm3=h, xmm4=px, edx=rgb, ecx=align) */
static size_t emit_ca_draw_text(DirectBin *c, FixList *fl, const CairoRoLayout *lay, size_t fn_rgb) {
    size_t off = c->len;
    /* push rbp; mov rbp,rsp; push rbx,r12,r13,r14,r15; sub rsp,648 (aligned: 8+40+648=696? entry 16k+8 -> rbp 16k -> -40-648=-688=16k!) */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xEC\x88\x02\x00\x00", 20);
    db_bytes(c, "\x48\x85\xF6", 3); size_t tx_nil = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\x3E\x00", 3); size_t tx_emp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\xFB\x49\x89\xF4\x41\x89\xD5\x41\x89\xCE", 12); /* rbx=cr, r12=utf8, r13d=rgb, r14d=align */
    ca_st_rbp_sd(c, -48, 0u); ca_st_rbp_sd(c, -56, 1u);
    ca_st_rbp_sd(c, -64, 2u); ca_st_rbp_sd(c, -72, 3u);
    ca_st_rbp_sd(c, -80, 4u);
    ca_movsd_ro(c, fl, 5u, CD_0);
    ca_comisd(c, 2u, 5u); size_t tx_zw = db_jcc_rel32(c, 0x86);
    ca_comisd(c, 3u, 5u); size_t tx_zh = db_jcc_rel32(c, 0x86);

    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_SAVE);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -48); ca_ld_rbp_sd(c, 1u, -56);
    ca_ld_rbp_sd(c, 2u, -64); ca_ld_rbp_sd(c, 3u, -72);
    ca_call(c, fl, CA_RECTANGLE);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_CLIP);
    db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_sans);
    db_bytes(c, "\x31\xD2\x31\xC9", 4); ca_call(c, fl, CA_SELECT_FONT_FACE);
    db_bytes(c, "\x48\x89\xDF", 3); ca_ld_rbp_sd(c, 0u, -80); ca_call(c, fl, CA_SET_FONT_SIZE);
    db_bytes(c, "\x48\x89\xDF\x44\x89\xEE", 6); db_call_to(c, fn_rgb);

    db_bytes(c, "\x41\x83\xFE\x02", 4); /* align == 2? multiline */
    size_t not_ml = db_jcc_rel32(c, 0x85);
    /* ly = y + px_size + 1.0 */
    ca_ld_rbp_sd(c, 0u, -56); ca_ld_rbp_sd(c, 1u, -80); ca_addsd(c, 0u, 1u);
    ca_movsd_ro(c, fl, 1u, CD_1); ca_addsd(c, 0u, 1u);
    ca_st_rbp_sd(c, -88, 0u);
    db_bytes(c, "\x4D\x89\xE7", 3); /* r15 = p = utf8 */
    size_t ml_loop = c->len;
    db_bytes(c, "\x41\x80\x3F\x00", 4); size_t ml_done1 = db_jcc_rel32(c, 0x84);
    ca_ld_rbp_sd(c, 0u, -88);
    ca_ld_rbp_sd(c, 1u, -56); ca_ld_rbp_sd(c, 2u, -72); ca_addsd(c, 1u, 2u);
    ca_ld_rbp_sd(c, 2u, -80); ca_addsd(c, 1u, 2u);
    ca_comisd(c, 0u, 1u); size_t ml_done2 = db_jcc_rel32(c, 0x83);
    /* Copy line until '\0' or '\n' into [rbp-648] (max 511) */
    db_bytes(c, "\x31\xC9", 2);
    db_bytes(c, "\x48\x8D\xBD", 3); db_u32(c, (uint32_t)-648);
    size_t mc_loop = c->len;
    db_bytes(c, "\x41\x0F\xB6\x04\x0F\x84\xC0", 7); size_t mc_e1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x3C\x0A", 2); size_t mc_e2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t mc_e3 = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x88\x04\x0F\xFF\xC1", 5);
    db_jmp_to(c, mc_loop);
    db_patch_here(c, mc_e1); db_patch_here(c, mc_e2); db_patch_here(c, mc_e3);
    db_bytes(c, "\xC6\x04\x0F\x00\x49\x01\xCF", 7);
    db_bytes(c, "\x41\x80\x3F\x0A", 4); size_t mc_nonl = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x49\xFF\xC7", 3);
    db_patch_here(c, mc_nonl);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_ld_rbp_sd(c, 0u, -48); ca_ld_rbp_sd(c, 1u, -88);
    ca_call(c, fl, CA_MOVE_TO);
    db_bytes(c, "\x48\x89\xDF\x48\x8D\xB5", 6); db_u32(c, (uint32_t)-648);
    ca_call(c, fl, CA_SHOW_TEXT);
    ca_ld_rbp_sd(c, 0u, -88); ca_ld_rbp_sd(c, 1u, -80); ca_addsd(c, 0u, 1u);
    ca_movsd_ro(c, fl, 1u, CD_4); ca_addsd(c, 0u, 1u);
    ca_st_rbp_sd(c, -88, 0u);
    db_jmp_to(c, ml_loop);
    db_patch_here(c, ml_done1); db_patch_here(c, ml_done2);
    size_t ml_end = db_jmp_rel32(c);

    /* Single line (align=0 left, align=1 center) */
    db_patch_here(c, not_ml);
    /* Zero 48B CzCairoExtents at [rbp-136] */
    db_bytes(c, "\x31\xC0", 2);
    for (int z = 0; z < 6; z++) { db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)(-136 + z * 8)); }
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xE6\x48\x8D\x95", 9); db_u32(c, (uint32_t)-136);
    ca_call(c, fl, CA_TEXT_EXTENTS);
    /* tx = (align == 1) ? (x + (w - ex.width)*0.5 - ex.x_bearing) : x */
    ca_ld_rbp_sd(c, 0u, -48);
    db_bytes(c, "\x41\x83\xFE\x01", 4); size_t al_l = db_jcc_rel32(c, 0x85);
    ca_ld_rbp_sd(c, 2u, -64); ca_ld_rbp_sd(c, 3u, -120); /* ex.width = -136+16 */
    ca_subsd(c, 2u, 3u); ca_movsd_ro(c, fl, 3u, CD_HALF); ca_mulsd(c, 2u, 3u);
    ca_addsd(c, 0u, 2u); ca_ld_rbp_sd(c, 3u, -136); /* ex.x_bearing */
    ca_subsd(c, 0u, 3u);
    db_patch_here(c, al_l);
    /* ty = y + (h + ex.height)*0.5 - (ex.height + ex.y_bearing) */
    ca_ld_rbp_sd(c, 1u, -56);
    ca_ld_rbp_sd(c, 2u, -72); ca_ld_rbp_sd(c, 3u, -112); /* ex.height = -136+24 */
    ca_addsd(c, 2u, 3u); ca_movsd_ro(c, fl, 4u, CD_HALF); ca_mulsd(c, 2u, 4u);
    ca_addsd(c, 1u, 2u);
    ca_ld_rbp_sd(c, 4u, -128); /* ex.y_bearing = -136+8 */
    ca_addsd(c, 3u, 4u);
    ca_subsd(c, 1u, 3u);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_MOVE_TO);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xE6", 6); ca_call(c, fl, CA_SHOW_TEXT);

    db_patch_here(c, ml_end);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_RESTORE);
    db_patch_here(c, tx_nil); db_patch_here(c, tx_emp); db_patch_here(c, tx_zw); db_patch_here(c, tx_zh);
    db_bytes(c, "\x48\x81\xC4\x88\x02\x00\x00\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 18);
    return off;
}

static size_t emit_ca_paint(
    DirectBin *c, FixList *fl, const DirectUiLayout *ul,
    size_t fn_rgb, size_t fn_frect, size_t fn_rrect, size_t fn_chk, size_t fn_txt
) {
    uint32_t bg_rgb  = ul->dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;
    uint32_t btn_rgb = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc_rgb = CZ_UI_ACCENT;

    size_t off = c->len;
    /* push rbp,rbx,r12,r13,r14,r15; sub rsp,24 (8+40+24=72? entry 16k+8 -> rbp 16k -> -40-24=-64 -> 16B aligned!) */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xEC\x18", 17);
    ca_lea_state(c, fl, 15u); /* r15 = g_cairo_state */
    db_bytes(c, "\x49\x8B\x5F\x18", 4); /* rbx = cr */
    db_bytes(c, "\x48\x85\xDB", 3); size_t no_cr = db_jcc_rel32(c, 0x84);

    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_PUSH_GROUP);
    db_bytes(c, "\x48\x89\xDF\x31\xF6", 5); ca_call(c, fl, CA_SET_ANTIALIAS); /* CAIRO_ANTIALIAS_DEFAULT = 0 */
    /* Clear background */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_movsd_ro(c, fl, 0u, CD_0); ca_movsd_ro(c, fl, 1u, CD_0);
    db_bytes(c, "\x41\x8B\x47\x20", 4); ca_cvtsi2sd(c, 2u, 0u);
    db_bytes(c, "\x41\x8B\x47\x24", 4); ca_cvtsi2sd(c, 3u, 0u);
    db_u8(c, 0xBE); db_u32(c, bg_rgb);
    db_call_to(c, fn_frect);

    db_bytes(c, "\x4C\x8D\x25", 3); fix_push(fl, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x2D", 3); fix_push(fl, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xF6", 3); /* r14d = index */
    size_t p_loop = c->len;
    db_bytes(c, "\x41\x81\xFE", 3); db_u32(c, ul->count);
    size_t p_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x8B\x04\x24", 4);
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

    /* Helper macro-like inline sequence: load node x,y,w,h into xmm0..3 */
    #define LOAD_XYWH() do { \
        db_bytes(c, "\x41\x8B\x44\x24\x08", 5); ca_cvtsi2sd(c, 0u, 0u); \
        db_bytes(c, "\x41\x8B\x44\x24\x0C", 5); ca_cvtsi2sd(c, 1u, 0u); \
        db_bytes(c, "\x41\x8B\x44\x24\x10", 5); ca_cvtsi2sd(c, 2u, 0u); \
        db_bytes(c, "\x41\x8B\x44\x24\x14", 5); ca_cvtsi2sd(c, 3u, 0u); \
    } while (0)

    /* LABEL (3) */
    db_patch_here(c, p_lbl);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xEE", 6);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_13);
    db_bytes(c, "\x41\x8B\x54\x24\x18\x31\xC9", 7);
    db_call_to(c, fn_txt);
    size_t p_n2 = db_jmp_rel32(c);

    /* BUTTON (4) */
    db_patch_here(c, p_btn);
    db_bytes(c, "\x48\x89\xDF", 3);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_6); ca_movsd_ro(c, fl, 5u, CD_1);
    db_u8(c, 0xBE); db_u32(c, btn_rgb);
    db_u8(c, 0xBA); db_u32(c, brd_rgb);
    db_call_to(c, fn_rrect);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xEE", 6);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_13);
    db_bytes(c, "\x41\x8B\x54\x24\x18\xB9\x01\x00\x00\x00", 10);
    db_call_to(c, fn_txt);
    size_t p_n3 = db_jmp_rel32(c);

    /* TAB (10) */
    db_patch_here(c, p_tab);
    db_bytes(c, "\x48\x89\xDF", 3);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_5); ca_movsd_ro(c, fl, 5u, CD_1);
    db_u8(c, 0xBE); db_u32(c, btn_rgb);
    db_u8(c, 0xBA); db_u32(c, brd_rgb);
    db_call_to(c, fn_rrect);
    /* Count '|' or '\n' segments in text -> ecx */
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);
    size_t tc_l = c->len;
    db_bytes(c, "\x41\x0F\xB6\x74\x05\x00\x40\x84\xF6", 9); size_t tc_e = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x40\x80\xFE\x7C", 4); size_t tc_p = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x40\x80\xFE\x0A", 4); size_t tc_n = db_jcc_rel32(c, 0x85);
    db_patch_here(c, tc_p); db_bytes(c, "\xFF\xC1", 2);
    db_patch_here(c, tc_n); db_bytes(c, "\xFF\xC0\x3D\xFF\x00\x00\x00", 7);
    db_bytes(c, "\x0F\x82", 2); db_u32(c, (uint32_t)((int32_t)tc_l - (int32_t)(c->len + 4u)));
    db_patch_here(c, tc_e);
    db_bytes(c, "\x41\x8B\x44\x24\x10\x31\xD2\xF7\xF1\x89\xC2", 11); /* edx=seg */
    db_bytes(c, "\x41\x8B\x44\x24\x1C\x85\xC0", 7); size_t tb_g = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, tb_g); db_bytes(c, "\x39\xC8", 2); size_t tb_lt = db_jcc_rel32(c, 0x8C); db_bytes(c, "\x8D\x41\xFF", 3);
    db_patch_here(c, tb_lt); db_bytes(c, "\x0F\xAF\xC2\x41\x03\x44\x24\x08", 8);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x41\x03\x44\x24\x14\x83\xE8\x03", 13); ca_cvtsi2sd(c, 1u, 0u);
    ca_cvtsi2sd(c, 2u, 2u); ca_movsd_ro(c, fl, 3u, CD_3);
    db_u8(c, 0xBE); db_u32(c, acc_rgb);
    db_call_to(c, fn_frect);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xEE", 6);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_13);
    db_bytes(c, "\x41\x8B\x54\x24\x18\xB9\x01\x00\x00\x00", 10);
    db_call_to(c, fn_txt);
    size_t p_n4 = db_jmp_rel32(c);

    /* INPUT (5) / TEXTAREA (9) / LIST (11) */
    db_patch_here(c, p_inp); db_patch_here(c, p_ta); db_patch_here(c, p_lst);
    db_bytes(c, "\x48\x89\xDF", 3);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_5); ca_movsd_ro(c, fl, 5u, CD_1);
    db_u8(c, 0xBE); db_u32(c, inp_rgb);
    db_u8(c, 0xBA); db_u32(c, brd_rgb);
    /* Highlight focused input/textarea with accent border */
    db_bytes(c, "\x45\x3B\x77\x28", 4); /* cmp r14d, [r15+40] focus_idx */
    size_t nf = db_jcc_rel32(c, 0x85);
    db_u8(c, 0xBA); db_u32(c, acc_rgb);
    ca_movsd_ro(c, fl, 5u, CD_1_5);
    db_patch_here(c, nf);
    db_call_to(c, fn_rrect);
    /* LIST (11) / TABLE (12) active row accent bar */
    db_bytes(c, "\x41\x83\x3C\x24\x0B", 5); size_t isl11 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\x83\x3C\x24\x0C", 5); size_t nl = db_jcc_rel32(c, 0x85);
    db_patch_here(c, isl11);
    db_bytes(c, "\x41\x8B\x44\x24\x1C\x85\xC0", 7); size_t lg = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, lg);
    db_bytes(c, "\x6B\xC0\x14\x41\x8B\x4C\x24\x14\x83\xE9\x14\x39\xC8", 13); size_t lo = db_jcc_rel32(c, 0x8E); db_bytes(c, "\x89\xC8", 2);
    db_patch_here(c, lo);
    db_bytes(c, "\x41\x03\x44\x24\x0C\x83\xC0\x02", 8); ca_cvtsi2sd(c, 1u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x08\x83\xC0\x02", 8); ca_cvtsi2sd(c, 0u, 0u);
    ca_movsd_ro(c, fl, 2u, CD_4); ca_movsd_ro(c, fl, 3u, CD_18);
    db_bytes(c, "\x48\x89\xDF", 3);
    db_u8(c, 0xBE); db_u32(c, acc_rgb);
    db_call_to(c, fn_frect);
    db_patch_here(c, nl);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xEE", 6);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_10); ca_addsd(c, 0u, 4u); ca_subsd(c, 2u, 4u);
    ca_movsd_ro(c, fl, 4u, CD_13);
    db_bytes(c, "\x41\x8B\x54\x24\x18", 5);
    db_bytes(c, "\x31\xC9\x41\x83\x3C\x24\x05", 7); size_t is_si = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xB9\x02\x00\x00\x00", 5); /* align=2 multiline for textarea/list */
    ca_movsd_ro(c, fl, 5u, CD_5); ca_addsd(c, 1u, 5u);
    db_patch_here(c, is_si);
    db_call_to(c, fn_txt);
    size_t p_n5 = db_jmp_rel32(c);

    /* CHECKBOX (6) */
    db_patch_here(c, p_chk);
    db_bytes(c, "\x48\x89\xDF", 3);
    db_bytes(c, "\x41\x8B\x44\x24\x08", 5); ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x83\xC0\x03", 8); ca_cvtsi2sd(c, 1u, 0u);
    ca_movsd_ro(c, fl, 2u, CD_18); ca_movsd_ro(c, fl, 3u, CD_18);
    ca_movsd_ro(c, fl, 4u, CD_4); ca_movsd_ro(c, fl, 5u, CD_1);
    db_u8(c, 0xBE); db_u32(c, btn_rgb);
    db_u8(c, 0xBA); db_u32(c, brd_rgb);
    db_bytes(c, "\x41\xF6\x44\x24\x1C\x01", 6); size_t ck_u1 = db_jcc_rel32(c, 0x84);
    db_u8(c, 0xBE); db_u32(c, acc_rgb);
    db_u8(c, 0xBA); db_u32(c, acc_rgb);
    db_patch_here(c, ck_u1);
    db_call_to(c, fn_rrect);
    db_bytes(c, "\x41\xF6\x44\x24\x1C\x01", 6); size_t ck_u2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\xDF", 3);
    db_bytes(c, "\x41\x8B\x44\x24\x08", 5); ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x83\xC0\x03", 8); ca_cvtsi2sd(c, 1u, 0u);
    db_u8(c, 0xBE); db_u32(c, CZ_UI_ACCENT_TEXT);
    db_call_to(c, fn_chk);
    db_patch_here(c, ck_u2);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xEE", 6);
    LOAD_XYWH();
    ca_movsd_ro(c, fl, 4u, CD_26); ca_addsd(c, 0u, 4u); ca_subsd(c, 2u, 4u);
    ca_movsd_ro(c, fl, 4u, CD_13);
    db_bytes(c, "\x41\x8B\x54\x24\x18\x31\xC9", 7);
    db_call_to(c, fn_txt);
    size_t p_n6 = db_jmp_rel32(c);

    /* PROGRESS (7) */
    db_patch_here(c, p_prg);
    db_bytes(c, "\x48\x89\xDF", 3);
    db_bytes(c, "\x41\x8B\x44\x24\x08", 5); ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x83\xC0\x05", 8); ca_cvtsi2sd(c, 1u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x10", 5); ca_cvtsi2sd(c, 2u, 0u);
    ca_movsd_ro(c, fl, 3u, CD_12); ca_movsd_ro(c, fl, 4u, CD_5); ca_movsd_ro(c, fl, 5u, CD_0);
    db_u8(c, 0xBE); db_u32(c, btn_rgb); db_u8(c, 0xBA); db_u32(c, brd_rgb);
    db_call_to(c, fn_rrect);
    db_bytes(c, "\x41\x8B\x44\x24\x10\x41\x0F\xAF\x44\x24\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1", 20);
    db_bytes(c, "\x85\xC0", 2); size_t pz = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_cvtsi2sd(c, 2u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x08", 5); ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x83\xC0\x05", 8); ca_cvtsi2sd(c, 1u, 0u);
    ca_movsd_ro(c, fl, 3u, CD_12); ca_movsd_ro(c, fl, 4u, CD_5); ca_movsd_ro(c, fl, 5u, CD_0);
    db_u8(c, 0xBE); db_u32(c, acc_rgb); db_u8(c, 0xBA); db_u32(c, acc_rgb);
    db_call_to(c, fn_rrect);
    db_patch_here(c, pz);
    size_t p_n7 = db_jmp_rel32(c);

    /* SLIDER (8): track + accent fill + anti-aliased circular knob */
    db_patch_here(c, p_sld);
    db_bytes(c, "\x48\x89\xDF", 3);
    db_bytes(c, "\x41\x8B\x44\x24\x08", 5); ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x83\xC0\x0B", 8); ca_cvtsi2sd(c, 1u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x10", 5); ca_cvtsi2sd(c, 2u, 0u);
    ca_movsd_ro(c, fl, 3u, CD_6); ca_movsd_ro(c, fl, 4u, CD_3); ca_movsd_ro(c, fl, 5u, CD_0);
    db_u8(c, 0xBE); db_u32(c, btn_rgb); db_u8(c, 0xBA); db_u32(c, brd_rgb);
    db_call_to(c, fn_rrect);
    db_bytes(c, "\x41\x8B\x44\x24\x10\x41\x0F\xAF\x44\x24\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1", 20);
    db_bytes(c, "\x89\x45\xD0", 3); /* save knob_dx at [rbp-48] */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_cvtsi2sd(c, 2u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x08", 5); ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x83\xC0\x0B", 8); ca_cvtsi2sd(c, 1u, 0u);
    ca_movsd_ro(c, fl, 3u, CD_6); ca_movsd_ro(c, fl, 4u, CD_3); ca_movsd_ro(c, fl, 5u, CD_0);
    db_u8(c, 0xBE); db_u32(c, acc_rgb); db_u8(c, 0xBA); db_u32(c, acc_rgb);
    db_call_to(c, fn_rrect);
    /* Circle knob at (x + knob_dx, y + 14), r = 8 */
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_NEW_SUB_PATH);
    db_bytes(c, "\x48\x89\xDF", 3);
    db_bytes(c, "\x41\x8B\x44\x24\x08\x03\x45\xD0", 8); ca_cvtsi2sd(c, 0u, 0u);
    db_bytes(c, "\x41\x8B\x44\x24\x0C\x83\xC0\x0E", 8); ca_cvtsi2sd(c, 1u, 0u);
    ca_movsd_ro(c, fl, 2u, CD_8); ca_movsd_ro(c, fl, 3u, CD_0); ca_movsd_ro(c, fl, 4u, CD_2_PI);
    ca_call(c, fl, CA_ARC);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_CLOSE_PATH);
    db_bytes(c, "\x48\x89\xDF", 3); db_u8(c, 0xBE); db_u32(c, CZ_UI_ACCENT_TEXT); db_call_to(c, fn_rgb);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_FILL_PRESERVE);
    db_bytes(c, "\x48\x89\xDF", 3); db_u8(c, 0xBE); db_u32(c, acc_rgb); db_call_to(c, fn_rgb);
    db_bytes(c, "\x48\x89\xDF", 3); ca_movsd_ro(c, fl, 0u, CD_2); ca_call(c, fl, CA_SET_LINE_WIDTH);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_STROKE);
    #undef LOAD_XYWH

    db_patch_here(c, p_n1); db_patch_here(c, p_n2); db_patch_here(c, p_n3);
    db_patch_here(c, p_n4); db_patch_here(c, p_n5); db_patch_here(c, p_n6); db_patch_here(c, p_n7);
    db_bytes(c, "\x49\x83\xC4\x20", 4);
    db_bytes(c, "\x49\x81\xC5\x00\x02\x00\x00", 7);
    db_bytes(c, "\x41\xFF\xC6", 3);
    db_jmp_to(c, p_loop);

    db_patch_here(c, p_done);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_POP_GROUP_TO_SRC);
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CA_PAINT);
    db_bytes(c, "\x49\x8B\x7F\x10", 4); ca_call(c, fl, CA_SURF_FLUSH);
    db_bytes(c, "\x49\x8B\x3F", 3); ca_call(c, fl, CX_FLUSH);
    db_patch_here(c, no_cr);
    db_bytes(c, "\x48\x83\xC4\x18\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 15);
    return off;
}

/* Helper: load N nul-separated symbols from handle (rdi) into g_cairo_ptrs[base..] via rsi=sym_table, edx=count */
static size_t emit_ca_load_syms(DirectBin *c, FixList *fl) {
    size_t off = c->len;
    /* push rbp,rbx,r12,r13,r14,r15; sub rsp,8 (entry 16k+8 -> rbp 16k -> -40-8=-48 -> aligned!) */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57\x48\x83\xEC\x08", 17);
    db_bytes(c, "\x49\x89\xFC\x49\x89\xF5\x41\x89\xD6\x49\x89\xCF", 12); /* r12=h, r13=symp, r14d=cnt, r15=dst */
    db_bytes(c, "\x31\xDB", 2); /* ebx = 0 */
    size_t lp = c->len;
    db_bytes(c, "\x44\x39\xF3", 3); size_t done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x4C\x89\xE7\x4C\x89\xEE", 6);
    db_u8(c, 0xE8); fix_push(fl, FIX_CALL_DLSYM, c->len, c->len + 4u, 0, 0u); db_u32(c, 0u);
    db_bytes(c, "\x48\x85\xC0", 3); size_t fail = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x89\x04\xDF", 4); /* dst[rbx] = rax */
    /* advance r13 past '\0' */
    size_t adv = c->len;
    db_bytes(c, "\x41\x8A\x45\x00\x49\xFF\xC5\x84\xC0", 9);
    db_bytes(c, "\x0F\x85", 2); db_u32(c, (uint32_t)((int32_t)adv - (int32_t)(c->len + 4u)));
    db_bytes(c, "\xFF\xC3", 2);
    db_jmp_to(c, lp);
    db_patch_here(c, done);
    db_bytes(c, "\xB8\x01\x00\x00\x00", 5);
    size_t ret = db_jmp_rel32(c);
    db_patch_here(c, fail);
    db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, ret);
    db_bytes(c, "\x48\x83\xC4\x08\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 15);
    return off;
}

void emit_direct_lx_cairo_ui_stubs(
    DirectBin *c,
    FixList *fl,
    const DirectUiLayout *ul,
    const CairoRoLayout *lay,
    uint32_t ui_mode,
    size_t wire_run_off,
    size_t wire_mark_dirty_off,
    size_t *cairo_run_off_out,
    size_t *cairo_mark_dirty_off_out
) {
    uint32_t bg_rgb = ul->dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;

    size_t fn_rgb   = emit_ca_set_rgb(c, fl);
    size_t fn_frect = emit_ca_fill_rect(c, fl, fn_rgb);
    size_t fn_rrect = emit_ca_round_rect(c, fl, fn_rgb);
    size_t fn_chk   = emit_ca_checkmark(c, fl, fn_rgb);
    size_t fn_txt   = emit_ca_draw_text(c, fl, lay, fn_rgb);
    size_t fn_paint = emit_ca_paint(c, fl, ul, fn_rgb, fn_frect, fn_rrect, fn_chk, fn_txt);
    size_t fn_ldsym = emit_ca_load_syms(c, fl);

    /* mark_dirty: dispatch to Cairo paint if active (or always in ui_mode==1) */
    *cairo_mark_dirty_off_out = c->len;
    if (ui_mode == 2u) {
        ca_lea_state(c, fl, 11u);
        db_bytes(c, "\x41\x83\x7B\x2C\x00", 5); /* cmp dword [r11+44], 0 */
        size_t use_w = db_jcc_rel32(c, 0x84);
        db_jmp_to(c, fn_paint);
        db_patch_here(c, use_w);
        db_jmp_to(c, wire_mark_dirty_off);
    } else {
        db_jmp_to(c, fn_paint);
    }

    /* cairo_run(): entry rsp = 16k+8; push rbp,rbx,r12,r13,r14,r15; sub rsp, 264 -> aligned (rbp-48..rbp-304) */
    *cairo_run_off_out = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57\x48\x81\xEC\x08\x01\x00\x00", 20);
    /* dlopen("libX11.so.6", RTLD_LAZY=1) */
    ca_lea_ro(c, fl, 7u, lay->off_libx11);
    db_bytes(c, "\xBE\x01\x00\x00\x00\xE8", 6);
    fix_push(fl, FIX_CALL_DLOPEN, c->len, c->len + 4u, 0, 0u); db_u32(c, 0u);
    db_bytes(c, "\x48\x85\xC0", 3); size_t dl_f1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x89\xC4", 3); /* r12 = hx11 */
    ca_lea_ro(c, fl, 7u, lay->off_libcairo);
    db_bytes(c, "\xBE\x01\x00\x00\x00\xE8", 6);
    fix_push(fl, FIX_CALL_DLOPEN, c->len, c->len + 4u, 0, 0u); db_u32(c, 0u);
    db_bytes(c, "\x48\x85\xC0", 3); size_t dl_f2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x89\xC5", 3); /* r13 = hcairo */

    /* Load X11 symbols into g_cairo_ptrs[0..15] */
    db_bytes(c, "\x4C\x89\xE7", 3);
    ca_lea_ro(c, fl, 6u, lay->off_x11_syms);
    db_u8(c, 0xBA); db_u32(c, lay->x11_sym_count);
    ca_lea_ptrs(c, fl, 1u);
    db_call_to(c, fn_ldsym);
    db_bytes(c, "\x85\xC0", 2); size_t dl_f3 = db_jcc_rel32(c, 0x84);
    /* Load Cairo symbols into g_cairo_ptrs[16..45] */
    db_bytes(c, "\x4C\x89\xEF", 3);
    ca_lea_ro(c, fl, 6u, lay->off_cairo_syms);
    db_u8(c, 0xBA); db_u32(c, lay->cairo_sym_count);
    ca_lea_ptrs(c, fl, 1u);
    db_bytes(c, "\x48\x81\xC1", 3); db_u32(c, lay->x11_sym_count * 8u);
    db_call_to(c, fn_ldsym);
    db_bytes(c, "\x85\xC0", 2); size_t dl_f4 = db_jcc_rel32(c, 0x84);

    /* dpy = XOpenDisplay(NULL) */
    db_bytes(c, "\x31\xFF", 2);
    ca_call(c, fl, CX_OPEN_DISPLAY);
    db_bytes(c, "\x48\x85\xC0", 3); size_t dpy_f = db_jcc_rel32(c, 0x84);
    ca_lea_state(c, fl, 15u); /* r15 = g_cairo_state */
    db_bytes(c, "\x49\x89\x07", 3); /* state.dpy = dpy */
    db_bytes(c, "\x48\x89\xC3", 3); /* rbx = dpy */
    db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CX_DEFAULT_SCREEN);
    db_bytes(c, "\x41\x89\xC4", 3); /* r12d = scr */
    db_bytes(c, "\x48\x89\xDF\x44\x89\xE6", 6); ca_call(c, fl, CX_ROOT_WINDOW);
    db_bytes(c, "\x49\x89\xC5", 3); /* r13 = root */
    db_bytes(c, "\x48\x89\xDF\x44\x89\xE6", 6); ca_call(c, fl, CX_DEFAULT_VISUAL);
    db_bytes(c, "\x49\x89\xC6", 3); /* r14 = vis */

    /* XCreateSimpleWindow(dpy, root, 0, 0, w, h, 0, 0, bg_rgb) — 3 stack args at [rsp+0..16] */
    db_bytes(c, "\x48\xC7\x04\x24\x00\x00\x00\x00", 8);
    db_bytes(c, "\x48\xC7\x44\x24\x08\x00\x00\x00\x00", 9);
    db_bytes(c, "\x48\xC7\x44\x24\x10", 5); db_u32(c, bg_rgb);
    db_bytes(c, "\x48\x89\xDF\x4C\x89\xEE\x31\xD2\x31\xC9", 10);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, (uint32_t)ul->height);
    ca_call(c, fl, CX_CREATE_SIMPLE_WIN);
    db_bytes(c, "\x49\x89\x47\x08", 4); /* state.win = win */

    /* XSelectInput(dpy, win, CZ_X_EVENT_MASK = 0x2804D) */
    db_bytes(c, "\x48\x89\xDF\x48\x89\xC6\xBA\x4D\x80\x02\x00", 11);
    ca_call(c, fl, CX_SELECT_INPUT);

    /* state.wm_del @ +48, state.dpy @ +0, state.win @ +8, state.surf @ +16, state.cr @ +24, width @ +32, height @ +36, focus @ +40, active @ +44 */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_lea_ro(c, fl, 6u, lay->off_wm_del);
    db_bytes(c, "\x31\xD2", 2);
    ca_call(c, fl, CX_INTERN_ATOM);
    db_bytes(c, "\x49\x89\x47\x30", 4);
    db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08\x49\x8D\x57\x30\xB9\x01\x00\x00\x00", 16);
    ca_call(c, fl, CX_SET_WM_PROTOCOLS);

    /* XStoreName + _NET_WM_ICON complete (r14 preserved) */
    db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08", 7);
    ca_lea_ro(c, fl, 2u, lay->off_title);
    ca_call(c, fl, CX_STORE_NAME);

    /* _NET_WM_ICON (32x32 ARGB CARDINAL[], 64-bit longs on LP64) — r14 (vis) is preserved across calls */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_lea_ro(c, fl, 6u, lay->off_net_wm_icon);
    db_bytes(c, "\x31\xD2", 2);
    ca_call(c, fl, CX_INTERN_ATOM);
    db_bytes(c, "\x49\x89\xC4", 3); /* r12 = atom _NET_WM_ICON */
    db_bytes(c, "\x48\x89\xDF", 3);
    ca_lea_ro(c, fl, 6u, lay->off_cardinal);
    db_bytes(c, "\x31\xD2", 2);
    ca_call(c, fl, CX_INTERN_ATOM);
    db_bytes(c, "\x49\x89\xC5", 3); /* r13 = atom CARDINAL */
    db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08\x4C\x89\xE2\x4C\x89\xE9", 13);
    db_bytes(c, "\x41\xB8\x20\x00\x00\x00\x41\xB9\x00\x00\x00\x00", 12); /* format=32, mode=PropModeReplace(0) */
    ca_lea_ro(c, fl, 0u, lay->off_icon_data64);
    db_bytes(c, "\x48\x89\x04\x24", 4);
    db_bytes(c, "\x48\xC7\x44\x24\x08", 5); db_u32(c, 2u + 32u * 32u);
    ca_call(c, fl, CX_CHANGE_PROPERTY);

    /* Apply window chrome hints (_MOTIF_WM_HINTS, WM_NORMAL_HINTS, _NET_WM_WINDOW_TYPE, _NET_WM_STATE_ABOVE) */
    {
        unsigned int wf = cz_win_effective_flags(ul->win_flags);
        unsigned int st = cz_win_get_style(wf);
        if (wf != CZ_WF_DEFAULT) {
            db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_motif_atom); db_bytes(c, "\x31\xD2", 2);
            ca_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x49\x89\xC4", 3);
            db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08\x4C\x89\xE2\x4C\x89\xE1\x41\xB8\x20\x00\x00\x00\x45\x31\xC9", 22);
            ca_lea_ro(c, fl, 0u, lay->off_motif_data64);
            db_bytes(c, "\x48\x89\x04\x24\x48\xC7\x44\x24\x08\x05\x00\x00\x00", 13);
            ca_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (!(wf & CZ_WF_RESIZE)) {
            db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_wm_normal_hints); db_bytes(c, "\x31\xD2", 2);
            ca_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x49\x89\xC4", 3);
            db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_wm_size_hints); db_bytes(c, "\x31\xD2", 2);
            ca_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x49\x89\xC5", 3);
            db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08\x4C\x89\xE2\x4C\x89\xE9\x41\xB8\x20\x00\x00\x00\x45\x31\xC9", 22);
            ca_lea_ro(c, fl, 0u, lay->off_size_data64);
            db_bytes(c, "\x48\x89\x04\x24\x48\xC7\x44\x24\x08\x12\x00\x00\x00", 13);
            ca_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (st == CZ_WIN_STYLE_FIXED_DIALOG || st == CZ_WIN_STYLE_DIALOG || st == CZ_WIN_STYLE_RESIZE_DIALOG || st == CZ_WIN_STYLE_TOOL) {
            db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_win_type); db_bytes(c, "\x31\xD2", 2);
            ca_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x49\x89\xC4", 3);
            db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_win_type_val); db_bytes(c, "\x31\xD2", 2);
            ca_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-264);
            db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08\x4C\x89\xE2\xB9\x04\x00\x00\x00\x41\xB8\x20\x00\x00\x00\x45\x31\xC9", 24);
            db_bytes(c, "\x48\x8D\x85", 3); db_u32(c, (uint32_t)-264);
            db_bytes(c, "\x48\x89\x04\x24\x48\xC7\x44\x24\x08\x01\x00\x00\x00", 13);
            ca_call(c, fl, CX_CHANGE_PROPERTY);
        }
        if (wf & CZ_WF_TOPMOST) {
            db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_win_state); db_bytes(c, "\x31\xD2", 2);
            ca_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x49\x89\xC4", 3);
            db_bytes(c, "\x48\x89\xDF", 3); ca_lea_ro(c, fl, 6u, lay->off_win_state_above); db_bytes(c, "\x31\xD2", 2);
            ca_call(c, fl, CX_INTERN_ATOM); db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-264);
            db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08\x4C\x89\xE2\xB9\x04\x00\x00\x00\x41\xB8\x20\x00\x00\x00\x45\x31\xC9", 24);
            db_bytes(c, "\x48\x8D\x85", 3); db_u32(c, (uint32_t)-264);
            db_bytes(c, "\x48\x89\x04\x24\x48\xC7\x44\x24\x08\x01\x00\x00\x00", 13);
            ca_call(c, fl, CX_CHANGE_PROPERTY);
        }
    }

    /* Unpack ui_init_strs -> ui_texts[i * 512] */
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fl, FIX_LEA_UI_INIT_STRS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fl, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xC0", 3);
    size_t unp_o = c->len;
    db_bytes(c, "\x41\x81\xF8", 3); db_u32(c, ul->count); size_t unp_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x31\xC9", 2);
    size_t unp_i = c->len;
    db_bytes(c, "\x41\x8A\x01\x49\xFF\xC1\x84\xC0", 8); size_t unp_z = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t unp_s = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x88\x04\x0A\xFF\xC1", 6);
    db_patch_here(c, unp_s); db_jmp_to(c, unp_i);
    db_patch_here(c, unp_z);
    db_bytes(c, "\x41\xC6\x04\x0A\x00\x49\x81\xC2\x00\x02\x00\x00\x41\xFF\xC0", 15);
    db_jmp_to(c, unp_o);
    db_patch_here(c, unp_d);

    /* Init state width/height/focus=-1/active=1 */
    db_bytes(c, "\x41\xC7\x47\x20", 4); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\x41\xC7\x47\x24", 4); db_u32(c, (uint32_t)ul->height);
    db_bytes(c, "\x41\xC7\x47\x28\xFF\xFF\xFF\xFF", 8);
    db_bytes(c, "\x41\xC7\x47\x2C\x01\x00\x00\x00", 8);

    /* on_load() before XMapWindow */
    if (ul->load_fn_idx >= 0) {
        db_u8(c, 0xE8); fix_push(fl, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->load_fn_idx); db_u32(c, 0u);
    }

    /* XMapWindow + cairo_xlib_surface_create + cairo_create */
    db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08", 7); ca_call(c, fl, CX_MAP_WINDOW);
    db_bytes(c, "\x48\x89\xDF\x49\x8B\x77\x08\x4C\x89\xF2", 10);
    db_u8(c, 0xB9); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, (uint32_t)ul->height);
    ca_call(c, fl, CA_XLIB_SURF_CREATE);
    db_bytes(c, "\x49\x89\x47\x10\x48\x89\xC7", 7);
    ca_call(c, fl, CA_CREATE);
    db_bytes(c, "\x49\x89\x47\x18", 4);
    db_call_to(c, fn_paint);

    /* Event loop: CzXEvent (192B) at [rbp-240..-49], pollfd/keybuf at [rbp-288..-241] */
    size_t ev_loop = c->len;
    size_t pt_err = 0;
    if (ul->timer_fn_idx >= 0) {
        db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CX_PENDING);
        db_bytes(c, "\x85\xC0", 2); size_t have_ev = db_jcc_rel32(c, 0x85);
        db_bytes(c, "\x48\x89\xDF", 3); ca_call(c, fl, CX_CONN_NUMBER);
        db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-256);
        db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-252); db_u32(c, 1u);
        db_bytes(c, "\x48\x8D\xBD", 3); db_u32(c, (uint32_t)-256);
        db_bytes(c, "\xBE\x01\x00\x00\x00", 5);
        db_u8(c, 0xBA); db_u32(c, (uint32_t)ul->tick_ms);
        db_bytes(c, "\xB8\x07\x00\x00\x00\x0F\x05", 7);
        db_bytes(c, "\x85\xC0", 2); size_t pt_nz = db_jcc_rel32(c, 0x85);
        db_u8(c, 0xE8); fix_push(fl, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->timer_fn_idx); db_u32(c, 0u);
        db_jmp_to(c, ev_loop);
        db_patch_here(c, pt_nz);
        db_bytes(c, "\x85\xC0", 2); pt_err = db_jcc_rel32(c, 0x88);
        db_patch_here(c, have_ev);
    }
    db_bytes(c, "\x48\x89\xDF\x48\x8D\xB5", 6); db_u32(c, (uint32_t)-240);
    ca_call(c, fl, CX_NEXT_EVENT);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-240); /* ev.type */

    /* Expose (12) */
    db_bytes(c, "\x83\xF8\x0C", 3); size_t n_exp = db_jcc_rel32(c, 0x85);
    db_call_to(c, fn_paint); db_jmp_to(c, ev_loop);

    /* ConfigureNotify (22): update win_w/win_h @ +56/+60 */
    db_patch_here(c, n_exp);
    db_bytes(c, "\x83\xF8\x16", 3); size_t n_cfg = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)(-240 + 56));
    db_bytes(c, "\x8B\x8D", 2); db_u32(c, (uint32_t)(-240 + 60));
    db_bytes(c, "\x41\x89\x47\x20\x41\x89\x4F\x24", 8);
    db_bytes(c, "\x49\x8B\x7F\x10\x89\xC6\x89\xCA", 8);
    ca_call(c, fl, CA_XLIB_SURF_SET_SIZE);
    db_call_to(c, fn_paint); db_jmp_to(c, ev_loop);

    /* ClientMessage (33): WM_DELETE_WINDOW @ +56 */
    db_patch_here(c, n_cfg);
    db_bytes(c, "\x83\xF8\x21", 3); size_t n_cli = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)(-240 + 56));
    db_bytes(c, "\x49\x3B\x47\x30", 4);
    size_t ev_bye = (cz_win_effective_flags(ul->win_flags) & CZ_WF_CLOSE) ? db_jcc_rel32(c, 0x84) : 0u;
    db_jmp_to(c, ev_loop);

    /* ButtonRelease (5): x @ +64, y @ +68 */
    db_patch_here(c, n_cli);
    db_bytes(c, "\x83\xF8\x05", 3); size_t n_br = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x44\x8B\xA5", 3); db_u32(c, (uint32_t)(-240 + 64)); /* r12d = mx */
    db_bytes(c, "\x44\x8B\xAD", 3); db_u32(c, (uint32_t)(-240 + 68)); /* r13d = my */
    db_bytes(c, "\x41\xC7\x47\x28\xFF\xFF\xFF\xFF", 8);
    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fl, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 &&
            lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11 && lf->kind != 12) continue;
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)lf->x); size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)(lf->x + lf->w)); size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)lf->y); size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)(lf->y + lf->h)); size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 5 || lf->kind == 9) {
            db_bytes(c, "\x41\xC7\x47\x28", 4); db_u32(c, i);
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
        } else if (lf->kind == 11 || lf->kind == 12) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            if (lf->kind == 12) {
                segs = 1u;
                for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '\n') segs++;
                if (segs > 1u) segs--;
            }
            db_bytes(c, "\x44\x89\xE8\x2D", 4); db_u32(c, (uint32_t)(lf->y + (lf->kind == 12 ? 22 : 0)));
            db_bytes(c, "\x31\xD2\xB9\x14\x00\x00\x00\xF7\xF1", 9);
            db_u8(c, 0x3D); db_u32(c, segs); size_t ok_l = db_jcc_rel32(c, 0x82);
            db_u8(c, 0xB8); db_u32(c, segs - 1u);
            db_patch_here(c, ok_l);
            db_bytes(c, "\x41\x89\x86", 3); db_u32(c, i * 32u + 28u);
        }
        if (lf->event_fn_idx >= 0) {
            db_u8(c, 0xE8); fix_push(fl, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)lf->event_fn_idx); db_u32(c, 0u);
        }
        db_call_to(c, fn_paint); db_jmp_to(c, ev_loop);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    db_jmp_to(c, ev_loop);

    /* KeyPress (2): XLookupString -> Tab focus cycling + edit focused widget text */
    db_patch_here(c, n_br);
    db_bytes(c, "\x83\xF8\x02", 3); size_t n_kp = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x8D\xBD", 3); db_u32(c, (uint32_t)-240);
    db_bytes(c, "\x48\x8D\xB5", 3); db_u32(c, (uint32_t)-264); /* buf[16] */
    db_bytes(c, "\xBA\x10\x00\x00\x00", 5);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-280); /* keysym */
    db_bytes(c, "\x45\x31\xC0", 3);
    ca_call(c, fl, CX_LOOKUP_STRING);
    db_bytes(c, "\x41\x89\xC5", 3); /* r13d = n */
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-280); /* keysym */
    /* XK_Tab (0xFF09): cycle focus across INPUT(5)/TEXTAREA(9)/LIST(11) */
    db_bytes(c, "\x48\x3D\x09\xFF\x00\x00", 6); size_t kp_ntab = db_jcc_rel32(c, 0x85);
    {
        uint32_t f_ids[64], nf = 0;
        for (uint32_t i = 0; i < ul->count && nf < 64u; i++) {
            int k = ul->leaves[i].kind;
            if (k == 5 || k == 9 || k == 11 || k == 12) f_ids[nf++] = i;
        }
        if (nf > 0) {
            db_bytes(c, "\x45\x8B\x67\x28", 4); /* r12d = focus */
            size_t tdone[64];
            for (uint32_t fi = 0; fi < nf; fi++) {
                db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, f_ids[fi]);
                size_t neq = db_jcc_rel32(c, 0x85);
                db_bytes(c, "\x41\xC7\x47\x28", 4); db_u32(c, f_ids[(fi + 1u) % nf]);
                tdone[fi] = db_jmp_rel32(c);
                db_patch_here(c, neq);
            }
            db_bytes(c, "\x41\xC7\x47\x28", 4); db_u32(c, f_ids[0]);
            for (uint32_t fi = 0; fi < nf; fi++) db_patch_here(c, tdone[fi]);
            db_call_to(c, fn_paint);
        }
    }
    db_jmp_to(c, ev_loop);
    db_patch_here(c, kp_ntab);
    db_bytes(c, "\x45\x8B\x67\x28\x45\x85\xE4", 7); size_t kp_nf = db_jcc_rel32(c, 0x88);
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fl, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x89\xE2\x41\xC1\xE2\x09\x4D\x01\xD1", 10); /* r9 = texts + focus*512 */
    db_bytes(c, "\x31\xC9", 2);
    size_t kl_l = c->len;
    db_bytes(c, "\x41\x80\x3C\x09\x00", 5); size_t kl_e = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xFF\xC1\x81\xF9\xFF\x01\x00\x00", 8); size_t kl_c = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, kl_l);
    db_patch_here(c, kl_e); db_patch_here(c, kl_c);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-280); /* keysym */
    db_bytes(c, "\x48\x3D\x08\xFF\x00\x00", 6); size_t kp_nbs = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x85\xC9", 2); size_t kp_bz = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\xC6\x44\x09\xFF\x00", 6); db_call_to(c, fn_paint); db_jmp_to(c, ev_loop);
    db_patch_here(c, kp_nbs);
    db_bytes(c, "\x48\x3D\x0D\xFF\x00\x00", 6); size_t kp_ncr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB0\x0A", 2); size_t kp_app = db_jmp_rel32(c);
    db_patch_here(c, kp_ncr);
    db_bytes(c, "\x45\x85\xED", 3); size_t kp_no = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x0F\xB6\x85", 3); db_u32(c, (uint32_t)-264);
    db_bytes(c, "\x3C\x20", 2); size_t kp_lo = db_jcc_rel32(c, 0x82);
    db_bytes(c, "\x3C\x7F", 2); size_t kp_hi = db_jcc_rel32(c, 0x83);
    db_patch_here(c, kp_app);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); size_t kp_full = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x88\x04\x09\x41\xC6\x44\x09\x01\x00", 10);
    db_call_to(c, fn_paint);
    db_patch_here(c, kp_nf); db_patch_here(c, kp_bz); db_patch_here(c, kp_no);
    db_patch_here(c, kp_lo); db_patch_here(c, kp_hi); db_patch_here(c, kp_full); db_patch_here(c, n_kp);
    db_jmp_to(c, ev_loop);

    /* Normal close cleanup */
    if (ev_bye != 0u) db_patch_here(c, ev_bye);
    if (ul->timer_fn_idx >= 0) db_patch_here(c, pt_err);
    db_bytes(c, "\x49\x8B\x7F\x18", 4); ca_call(c, fl, CA_DESTROY);
    db_bytes(c, "\x49\x8B\x7F\x10", 4); ca_call(c, fl, CA_SURF_DESTROY);
    db_bytes(c, "\x49\x8B\x3F", 3); ca_call(c, fl, CX_CLOSE_DISPLAY);
    db_bytes(c, "\x31\xC0", 2);
    size_t ca_ret = db_jmp_rel32(c);

    /* Fallback (auto) or exit code 6 (explicit --ui=cairo) */
    db_patch_here(c, dl_f1); db_patch_here(c, dl_f2); db_patch_here(c, dl_f3); db_patch_here(c, dl_f4); db_patch_here(c, dpy_f);
    if (ui_mode == 2u) {
        db_call_to(c, wire_run_off);
    } else {
        db_bytes(c, "\xB8\x06\x00\x00\x00", 5);
    }
    db_patch_here(c, ca_ret);
    db_bytes(c, "\x48\x81\xC4\x08\x01\x00\x00\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 18);
}
