#ifndef CZ_COMMON_UI_THEME_H
#define CZ_COMMON_UI_THEME_H

#include <stddef.h>

/* Single source of truth for Cz-lang native UI colors, radii, borders & metrics (Win GDI+ / Linux Cairo / X11). */

/* Dark theme palette (Slate / Blue) */
#define CZ_UI_BG_DARK        0x0F172Au
#define CZ_UI_FG_DARK        0xF8FAFCu
#define CZ_UI_BTN_BG_DARK    0x1E293Bu
#define CZ_UI_BTN_HV_DARK    0x334155u
#define CZ_UI_INP_BG_DARK    0x0B1120u
#define CZ_UI_BORDER_DARK    0x475569u
#define CZ_UI_TAB_ACT_DARK   0x1E3A8Au
#define CZ_UI_BAR_DARK       0x1E293Bu
#define CZ_UI_INSP_DARK      0x172032u
#define CZ_UI_CANVAS_BG_DARK 0x0B1220u

/* Light theme palette (Slate / Blue) */
#define CZ_UI_BG_LIGHT       0xF8FAFCu
#define CZ_UI_FG_LIGHT       0x0F172Au
#define CZ_UI_BTN_BG_LIGHT   0xE2E8F0u
#define CZ_UI_BTN_HV_LIGHT   0xCBD5E1u
#define CZ_UI_INP_BG_LIGHT   0xFFFFFFu
#define CZ_UI_BORDER_LIGHT   0x94A3B8u
#define CZ_UI_TAB_ACT_LIGHT  0xDBEAFEu
#define CZ_UI_TAB_IDLE_LIGHT 0xF1F5F9u

/* Shared accent & state colors */
#define CZ_UI_ACCENT         0x2563EBu
#define CZ_UI_ACCENT_TEXT    0xFFFFFFu

/* Unified geometry tokens (logical px at 96 DPI) */
#define CZ_UI_RADIUS_BTN     6
#define CZ_UI_RADIUS_INPUT   5
#define CZ_UI_RADIUS_CHECK   4
#define CZ_UI_RADIUS_PROG    5
#define CZ_UI_RADIUS_AREA    5
#define CZ_UI_LIST_ROW_H     22
#define CZ_UI_FONT_BASE      13

/* Helper macros for ARGB (GDI+) and normalized RGB floats (Cairo) */
#define CZ_UI_ARGB(rgb)      (0xFF000000u | ((rgb) & 0x00FFFFFFu))
#define CZ_UI_R(rgb)         (((rgb) >> 16) & 0xFFu)
#define CZ_UI_G(rgb)         (((rgb) >> 8) & 0xFFu)
#define CZ_UI_B(rgb)         ((rgb) & 0xFFu)
#define CZ_UI_CREF(rgb)      (((rgb) & 0xFFu) << 16 | ((rgb) & 0xFF00u) | (((rgb) >> 16) & 0xFFu))

/* Shared 32x32 ARGB Cz-lang rounded sapphire badge with crisp white "CZ" glyphs (zero link deps). */
static inline void cz_ui_fill_default_icon32(unsigned int out[32 * 32]) {
    static const unsigned char gc[7] = { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E };
    static const unsigned char gz[7] = { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F };
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            int dx = (x < 7) ? (7 - x) : (x > 24 ? x - 24 : 0);
            int dy = (y < 7) ? (7 - y) : (y > 24 ? y - 24 : 0);
            int d2 = dx * dx + dy * dy;
            if (d2 > 49) { out[y * 32 + x] = 0x00000000u; continue; }
            unsigned int r = (unsigned int)(37 + (15 - 37) * y / 31);
            unsigned int g = (unsigned int)(99 + (23 - 99) * y / 31);
            unsigned int b = (unsigned int)(235 + (42 - 235) * y / 31);
            if (d2 >= 36) { r = 96u; g = 165u; b = 250u; }
            unsigned int px = 0xFF000000u | (r << 16) | (g << 8) | b;
            if (y >= 9 && y < 23) {
                int gy = (y - 9) / 2;
                if (x >= 5 && x < 15 && ((gc[gy] >> (4 - ((x - 5) / 2))) & 1u)) px = 0xFFFFFFFFu;
                else if (x >= 17 && x < 27 && ((gz[gy] >> (4 - ((x - 17) / 2))) & 1u)) px = 0xFFFFFFFFu;
            }
            out[y * 32 + x] = px;
        }
    }
}

/* Window chrome style & button control flags shared across Win32/GDI+, Linux Cairo/X11 & preview. */
#define CZ_WF_RESIZE        (1u << 0)
#define CZ_WF_MINIMIZE      (1u << 1)
#define CZ_WF_MAXIMIZE      (1u << 2)
#define CZ_WF_CLOSE         (1u << 3)
#define CZ_WF_TOPMOST       (1u << 4)
#define CZ_WF_STYLE_SHIFT   8u
#define CZ_WF_STYLE_MASK    (0xFu << CZ_WF_STYLE_SHIFT)
#define CZ_WF_SET           (1u << 31)

#define CZ_WIN_STYLE_NORMAL        0u
#define CZ_WIN_STYLE_FIXED_DIALOG  1u
#define CZ_WIN_STYLE_DIALOG        2u
#define CZ_WIN_STYLE_RESIZE_DIALOG 3u
#define CZ_WIN_STYLE_TOOL          4u
#define CZ_WIN_STYLE_FRAMELESS     5u

#define CZ_WF_DEFAULT (CZ_WF_SET | CZ_WF_RESIZE | CZ_WF_MINIMIZE | CZ_WF_MAXIMIZE | CZ_WF_CLOSE)

static inline unsigned int cz_win_style_from_str(const char *s, size_t len) {
    if (!s || len == 0) return CZ_WIN_STYLE_NORMAL;
    if (len == 5u && s[0]=='f' && s[1]=='i' && s[2]=='x' && s[3]=='e' && s[4]=='d') return CZ_WIN_STYLE_FIXED_DIALOG;
    if (len == 12u && s[0]=='f' && s[5]=='_' && s[6]=='d') return CZ_WIN_STYLE_FIXED_DIALOG;
    if (len == 6u && s[0]=='d' && s[1]=='i' && s[2]=='a' && s[3]=='l' && s[4]=='o' && s[5]=='g') return CZ_WIN_STYLE_DIALOG;
    if ((len == 13u && s[0]=='r' && s[6]=='_' && s[7]=='d') ||
        (len == 14u && s[0]=='s' && s[7]=='_' && s[8]=='d')) return CZ_WIN_STYLE_RESIZE_DIALOG;
    if ((len == 4u && s[0]=='t' && s[1]=='o' && s[2]=='o' && s[3]=='l') ||
        (len == 7u && s[0]=='t' && s[1]=='o' && s[2]=='o' && s[3]=='l' && s[4]=='b' && s[5]=='o' && s[6]=='x')) return CZ_WIN_STYLE_TOOL;
    if ((len == 9u && s[0]=='f' && s[1]=='r' && s[2]=='a' && s[3]=='m' && s[4]=='e' && s[5]=='l' && s[6]=='e' && s[7]=='s' && s[8]=='s') ||
        (len == 4u && s[0]=='n' && s[1]=='o' && s[2]=='n' && s[3]=='e')) return CZ_WIN_STYLE_FRAMELESS;
    return CZ_WIN_STYLE_NORMAL;
}

static inline unsigned int cz_win_flags_from_style(unsigned int style_id) {
    unsigned int f = CZ_WF_SET | (style_id << CZ_WF_STYLE_SHIFT) | CZ_WF_CLOSE;
    switch (style_id) {
        case CZ_WIN_STYLE_FIXED_DIALOG:  return f | CZ_WF_MINIMIZE;
        case CZ_WIN_STYLE_DIALOG:        return f;
        case CZ_WIN_STYLE_RESIZE_DIALOG: return f | CZ_WF_RESIZE;
        case CZ_WIN_STYLE_TOOL:          return f;
        case CZ_WIN_STYLE_FRAMELESS:     return f;
        default:                         return f | CZ_WF_RESIZE | CZ_WF_MINIMIZE | CZ_WF_MAXIMIZE;
    }
}

static inline unsigned int cz_win_effective_flags(unsigned int flags) {
    return (flags & CZ_WF_SET) ? flags : CZ_WF_DEFAULT;
}

static inline unsigned int cz_win_get_style(unsigned int flags) {
    return (cz_win_effective_flags(flags) & CZ_WF_STYLE_MASK) >> CZ_WF_STYLE_SHIFT;
}

static inline void cz_win_to_win32_styles(unsigned int raw_flags, unsigned int *out_style, unsigned int *out_exstyle, unsigned int *out_cls_style) {
    unsigned int f = cz_win_effective_flags(raw_flags);
    unsigned int st = (f & CZ_WF_STYLE_MASK) >> CZ_WF_STYLE_SHIFT;
    unsigned int style = 0u, ex = 0u, cls = 0u;
    if (st == CZ_WIN_STYLE_FRAMELESS) {
        style = 0x80000000u; /* WS_POPUP */
    } else {
        style = 0x00C00000u | 0x00080000u; /* WS_CAPTION | WS_SYSMENU */
        if (f & CZ_WF_RESIZE)   style |= 0x00040000u; /* WS_THICKFRAME */
        if (f & CZ_WF_MINIMIZE) style |= 0x00020000u; /* WS_MINIMIZEBOX */
        if (f & CZ_WF_MAXIMIZE) style |= 0x00010000u; /* WS_MAXIMIZEBOX */
        if (st == CZ_WIN_STYLE_DIALOG || st == CZ_WIN_STYLE_RESIZE_DIALOG) ex |= 0x00000001u; /* WS_EX_DLGMODALFRAME */
        if (st == CZ_WIN_STYLE_TOOL) ex |= 0x00000080u; /* WS_EX_TOOLWINDOW */
    }
    if (f & CZ_WF_TOPMOST) ex |= 0x00000008u; /* WS_EX_TOPMOST */
    if (!(f & CZ_WF_CLOSE)) cls |= 0x0200u; /* CS_NOCLOSE */
    if (out_style) *out_style = style;
    if (out_exstyle) *out_exstyle = ex;
    if (out_cls_style) *out_cls_style = cls;
}

static inline void cz_win_to_motif_hints(unsigned int raw_flags, unsigned int *out_funcs, unsigned int *out_decor) {
    unsigned int f = cz_win_effective_flags(raw_flags);
    unsigned int st = (f & CZ_WF_STYLE_MASK) >> CZ_WF_STYLE_SHIFT;
    unsigned int funcs = 4u; /* MWM_FUNC_MOVE */
    unsigned int decor = 0u;
    if (f & CZ_WF_CLOSE) funcs |= 32u; /* MWM_FUNC_CLOSE */
    if (st != CZ_WIN_STYLE_FRAMELESS) {
        decor = 2u | 8u | 16u; /* BORDER | TITLE | MENU */
        if (f & CZ_WF_RESIZE)   { funcs |= 2u;  decor |= 4u;  } /* RESIZE / RESIZEH */
        if (f & CZ_WF_MINIMIZE) { funcs |= 8u;  decor |= 32u; } /* MINIMIZE */
        if (f & CZ_WF_MAXIMIZE) { funcs |= 16u; decor |= 64u; } /* MAXIMIZE */
    }
    if (out_funcs) *out_funcs = funcs;
    if (out_decor) *out_decor = decor;
}

#endif /* CZ_COMMON_UI_THEME_H */
