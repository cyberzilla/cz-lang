#ifndef CZ_COMMON_UI_THEME_H
#define CZ_COMMON_UI_THEME_H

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

#endif /* CZ_COMMON_UI_THEME_H */
