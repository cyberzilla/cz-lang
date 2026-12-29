#ifndef CZ_PAL_WIN_UI_GDIP_WIN_H
#define CZ_PAL_WIN_UI_GDIP_WIN_H

/*
 * Header-only zero-CRT GDI+ Flat C API wrapper (gdiplus.dll).
 * Works natively on Windows 7, 8, 8.1, 10, and 11 with NO extra .lib link flag
 * and NO C++ headers. Falls back cleanly if gdiplus.dll fails to initialize.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdint.h>

typedef struct CzGdipStartupInput {
    uint32_t GdiplusVersion;
    void *DebugEventCallback;
    BOOL SuppressBackgroundThread;
    BOOL SuppressExternalCodecs;
} CzGdipStartupInput;

typedef struct CzGdipRectF {
    float x, y, w, h;
} CzGdipRectF;

typedef int (WINAPI *pfn_GdiplusStartup)(ULONG_PTR *, const CzGdipStartupInput *, void *);
typedef void (WINAPI *pfn_GdiplusShutdown)(ULONG_PTR);
typedef int (WINAPI *pfn_GdipCreateFromHDC)(HDC, void **);
typedef int (WINAPI *pfn_GdipDeleteGraphics)(void *);
typedef int (WINAPI *pfn_GdipSetSmoothingMode)(void *, int);
typedef int (WINAPI *pfn_GdipSetTextRenderingHint)(void *, int);
typedef int (WINAPI *pfn_GdipGraphicsClear)(void *, uint32_t);
typedef int (WINAPI *pfn_GdipCreateSolidFill)(uint32_t, void **);
typedef int (WINAPI *pfn_GdipDeleteBrush)(void *);
typedef int (WINAPI *pfn_GdipCreatePen1)(uint32_t, float, int, void **);
typedef int (WINAPI *pfn_GdipSetPenStartCap)(void *, int);
typedef int (WINAPI *pfn_GdipSetPenEndCap)(void *, int);
typedef int (WINAPI *pfn_GdipSetPenLineJoin)(void *, int);
typedef int (WINAPI *pfn_GdipDeletePen)(void *);
typedef int (WINAPI *pfn_GdipCreatePath)(int, void **);
typedef int (WINAPI *pfn_GdipDeletePath)(void *);
typedef int (WINAPI *pfn_GdipAddPathArc)(void *, float, float, float, float, float, float);
typedef int (WINAPI *pfn_GdipClosePathFigure)(void *);
typedef int (WINAPI *pfn_GdipFillPath)(void *, void *, void *);
typedef int (WINAPI *pfn_GdipDrawPath)(void *, void *, void *);
typedef int (WINAPI *pfn_GdipFillRectangle)(void *, void *, float, float, float, float);
typedef int (WINAPI *pfn_GdipDrawRectangle)(void *, void *, float, float, float, float);
typedef int (WINAPI *pfn_GdipFillEllipse)(void *, void *, float, float, float, float);
typedef int (WINAPI *pfn_GdipDrawEllipse)(void *, void *, float, float, float, float);
typedef int (WINAPI *pfn_GdipDrawLine)(void *, void *, float, float, float, float);
typedef int (WINAPI *pfn_GdipCreateFontFamilyFromName)(const wchar_t *, void *, void **);
typedef int (WINAPI *pfn_GdipDeleteFontFamily)(void *);
typedef int (WINAPI *pfn_GdipCreateFont)(const void *, float, int, int, void **);
typedef int (WINAPI *pfn_GdipDeleteFont)(void *);
typedef int (WINAPI *pfn_GdipCreateStringFormat)(int, uint16_t, void **);
typedef int (WINAPI *pfn_GdipDeleteStringFormat)(void *);
typedef int (WINAPI *pfn_GdipSetStringFormatAlign)(void *, int);
typedef int (WINAPI *pfn_GdipSetStringFormatLineAlign)(void *, int);
typedef int (WINAPI *pfn_GdipSetStringFormatFlags)(void *, int);
typedef int (WINAPI *pfn_GdipSetStringFormatTrimming)(void *, int);
typedef int (WINAPI *pfn_GdipDrawString)(void *, const wchar_t *, int, const void *, const CzGdipRectF *, const void *, const void *);
typedef BOOL (WINAPI *pfn_SetProcessDPIAware)(void);

typedef struct CzGdipApi {
    HMODULE mod;
    ULONG_PTR token;
    int ready;
    void *family_ui;
    void *fmt_left;
    void *fmt_center;
    void *fmt_wrap;
    pfn_GdiplusStartup startup;
    pfn_GdiplusShutdown shutdown;
    pfn_GdipCreateFromHDC create_from_hdc;
    pfn_GdipDeleteGraphics delete_graphics;
    pfn_GdipSetSmoothingMode set_smoothing;
    pfn_GdipSetTextRenderingHint set_text_hint;
    pfn_GdipGraphicsClear clear;
    pfn_GdipCreateSolidFill create_solid_fill;
    pfn_GdipDeleteBrush delete_brush;
    pfn_GdipCreatePen1 create_pen1;
    pfn_GdipSetPenStartCap set_pen_start_cap;
    pfn_GdipSetPenEndCap set_pen_end_cap;
    pfn_GdipSetPenLineJoin set_pen_join;
    pfn_GdipDeletePen delete_pen;
    pfn_GdipCreatePath create_path;
    pfn_GdipDeletePath delete_path;
    pfn_GdipAddPathArc add_arc;
    pfn_GdipClosePathFigure close_fig;
    pfn_GdipFillPath fill_path;
    pfn_GdipDrawPath draw_path;
    pfn_GdipFillRectangle fill_rect;
    pfn_GdipDrawRectangle draw_rect;
    pfn_GdipFillEllipse fill_ellipse;
    pfn_GdipDrawEllipse draw_ellipse;
    pfn_GdipDrawLine draw_line;
    pfn_GdipCreateFontFamilyFromName create_family;
    pfn_GdipDeleteFontFamily delete_family;
    pfn_GdipCreateFont create_font;
    pfn_GdipDeleteFont delete_font;
    pfn_GdipCreateStringFormat create_fmt;
    pfn_GdipDeleteStringFormat delete_fmt;
    pfn_GdipSetStringFormatAlign set_fmt_align;
    pfn_GdipSetStringFormatLineAlign set_fmt_valign;
    pfn_GdipSetStringFormatFlags set_fmt_flags;
    pfn_GdipSetStringFormatTrimming set_fmt_trim;
    pfn_GdipDrawString draw_string;
} CzGdipApi;

static inline void cz_dpi_enable_win7(void) {
    HMODULE u32 = GetModuleHandleA("user32.dll");
    if (!u32) return;
    pfn_SetProcessDPIAware p = (pfn_SetProcessDPIAware)(void *)GetProcAddress(u32, "SetProcessDPIAware");
    if (p) (void)p();
}

static inline int cz_gdip_init(CzGdipApi *g) {
    if (g->ready) return 1;
    HMODULE m = LoadLibraryA("gdiplus.dll");
    if (!m) return 0;
    g->mod = m;
#define CZ_GDIP_LOAD(field, sym) do { \
    g->field = (void *)GetProcAddress(m, sym); \
    if (!g->field) { FreeLibrary(m); g->mod = 0; return 0; } \
} while (0)
    /* Avoid -Wpedantic object/function pointer cast warning via memcpy */
#define CZ_GDIP_FN(field, type, sym) do { \
    FARPROC fp_ = GetProcAddress(m, sym); \
    if (!fp_) { FreeLibrary(m); g->mod = 0; return 0; } \
    { type fn_; __builtin_memcpy(&fn_, &fp_, sizeof(fn_)); g->field = fn_; } \
} while (0)
#ifdef _MSC_VER
#undef CZ_GDIP_FN
#define CZ_GDIP_FN(field, type, sym) do { \
    FARPROC fp_ = GetProcAddress(m, sym); \
    if (!fp_) { FreeLibrary(m); g->mod = 0; return 0; } \
    g->field = (type)fp_; \
} while (0)
#endif
    CZ_GDIP_FN(startup, pfn_GdiplusStartup, "GdiplusStartup");
    CZ_GDIP_FN(shutdown, pfn_GdiplusShutdown, "GdiplusShutdown");
    CZ_GDIP_FN(create_from_hdc, pfn_GdipCreateFromHDC, "GdipCreateFromHDC");
    CZ_GDIP_FN(delete_graphics, pfn_GdipDeleteGraphics, "GdipDeleteGraphics");
    CZ_GDIP_FN(set_smoothing, pfn_GdipSetSmoothingMode, "GdipSetSmoothingMode");
    CZ_GDIP_FN(set_text_hint, pfn_GdipSetTextRenderingHint, "GdipSetTextRenderingHint");
    CZ_GDIP_FN(clear, pfn_GdipGraphicsClear, "GdipGraphicsClear");
    CZ_GDIP_FN(create_solid_fill, pfn_GdipCreateSolidFill, "GdipCreateSolidFill");
    CZ_GDIP_FN(delete_brush, pfn_GdipDeleteBrush, "GdipDeleteBrush");
    CZ_GDIP_FN(create_pen1, pfn_GdipCreatePen1, "GdipCreatePen1");
    CZ_GDIP_FN(set_pen_start_cap, pfn_GdipSetPenStartCap, "GdipSetPenStartCap");
    CZ_GDIP_FN(set_pen_end_cap, pfn_GdipSetPenEndCap, "GdipSetPenEndCap");
    CZ_GDIP_FN(set_pen_join, pfn_GdipSetPenLineJoin, "GdipSetPenLineJoin");
    CZ_GDIP_FN(delete_pen, pfn_GdipDeletePen, "GdipDeletePen");
    CZ_GDIP_FN(create_path, pfn_GdipCreatePath, "GdipCreatePath");
    CZ_GDIP_FN(delete_path, pfn_GdipDeletePath, "GdipDeletePath");
    CZ_GDIP_FN(add_arc, pfn_GdipAddPathArc, "GdipAddPathArc");
    CZ_GDIP_FN(close_fig, pfn_GdipClosePathFigure, "GdipClosePathFigure");
    CZ_GDIP_FN(fill_path, pfn_GdipFillPath, "GdipFillPath");
    CZ_GDIP_FN(draw_path, pfn_GdipDrawPath, "GdipDrawPath");
    CZ_GDIP_FN(fill_rect, pfn_GdipFillRectangle, "GdipFillRectangle");
    CZ_GDIP_FN(draw_rect, pfn_GdipDrawRectangle, "GdipDrawRectangle");
    CZ_GDIP_FN(fill_ellipse, pfn_GdipFillEllipse, "GdipFillEllipse");
    CZ_GDIP_FN(draw_ellipse, pfn_GdipDrawEllipse, "GdipDrawEllipse");
    CZ_GDIP_FN(draw_line, pfn_GdipDrawLine, "GdipDrawLine");
    CZ_GDIP_FN(create_family, pfn_GdipCreateFontFamilyFromName, "GdipCreateFontFamilyFromName");
    CZ_GDIP_FN(delete_family, pfn_GdipDeleteFontFamily, "GdipDeleteFontFamily");
    CZ_GDIP_FN(create_font, pfn_GdipCreateFont, "GdipCreateFont");
    CZ_GDIP_FN(delete_font, pfn_GdipDeleteFont, "GdipDeleteFont");
    CZ_GDIP_FN(create_fmt, pfn_GdipCreateStringFormat, "GdipCreateStringFormat");
    CZ_GDIP_FN(delete_fmt, pfn_GdipDeleteStringFormat, "GdipDeleteStringFormat");
    CZ_GDIP_FN(set_fmt_align, pfn_GdipSetStringFormatAlign, "GdipSetStringFormatAlign");
    CZ_GDIP_FN(set_fmt_valign, pfn_GdipSetStringFormatLineAlign, "GdipSetStringFormatLineAlign");
    CZ_GDIP_FN(set_fmt_flags, pfn_GdipSetStringFormatFlags, "GdipSetStringFormatFlags");
    CZ_GDIP_FN(set_fmt_trim, pfn_GdipSetStringFormatTrimming, "GdipSetStringFormatTrimming");
    CZ_GDIP_FN(draw_string, pfn_GdipDrawString, "GdipDrawString");
#undef CZ_GDIP_FN
#undef CZ_GDIP_LOAD

    CzGdipStartupInput in = { 1u, NULL, FALSE, FALSE };
    if (g->startup(&g->token, &in, NULL) != 0) { FreeLibrary(m); g->mod = 0; return 0; }
    if (g->create_family(L"Segoe UI", NULL, &g->family_ui) != 0) {
        if (g->create_family(L"Tahoma", NULL, &g->family_ui) != 0) {
            g->family_ui = NULL;
        }
    }
    /* StringFormatFlagsNoWrap = 0x1000, StringTrimmingEllipsisCharacter = 3 */
    if (g->create_fmt(0x1000, 0, &g->fmt_left) == 0 && g->fmt_left) {
        g->set_fmt_align(g->fmt_left, 0);
        g->set_fmt_valign(g->fmt_left, 1);
        g->set_fmt_trim(g->fmt_left, 3);
    }
    if (g->create_fmt(0x1000, 0, &g->fmt_center) == 0 && g->fmt_center) {
        g->set_fmt_align(g->fmt_center, 1);
        g->set_fmt_valign(g->fmt_center, 1);
        g->set_fmt_trim(g->fmt_center, 3);
    }
    if (g->create_fmt(0, 0, &g->fmt_wrap) == 0 && g->fmt_wrap) {
        g->set_fmt_align(g->fmt_wrap, 0);
        g->set_fmt_valign(g->fmt_wrap, 0);
        g->set_fmt_trim(g->fmt_wrap, 3);
    }
    g->ready = 1;
    return 1;
}

static inline void *cz_gdip_begin(const CzGdipApi *g, HDC hdc) {
    void *gr = NULL;
    if (g->create_from_hdc(hdc, &gr) != 0 || !gr) return NULL;
    /* SmoothingModeAntiAlias = 4, TextRenderingHintClearTypeGridFit = 5 */
    g->set_smoothing(gr, 4);
    g->set_text_hint(gr, 5);
    return gr;
}

static inline void cz_gdip_fill_rect(const CzGdipApi *g, void *gr, float x, float y, float w, float h, uint32_t argb) {
    if (w <= 0.0f || h <= 0.0f) return;
    void *br = NULL;
    if (g->create_solid_fill(argb, &br) == 0 && br) {
        g->fill_rect(gr, br, x, y, w, h);
        g->delete_brush(br);
    }
}

static inline void cz_gdip_round_rect(const CzGdipApi *g, void *gr, float x, float y, float w, float h, float r,
                               uint32_t fill_argb, uint32_t border_argb, float border_w) {
    if (w <= 0.0f || h <= 0.0f) return;
    if (r > w * 0.5f) r = w * 0.5f;
    if (r > h * 0.5f) r = h * 0.5f;
    float d = r * 2.0f;
    void *path = NULL;
    if (g->create_path(0, &path) != 0 || !path) return;
    if (d > 0.5f) {
        g->add_arc(path, x, y, d, d, 180.0f, 90.0f);
        g->add_arc(path, x + w - d, y, d, d, 270.0f, 90.0f);
        g->add_arc(path, x + w - d, y + h - d, d, d, 0.0f, 90.0f);
        g->add_arc(path, x, y + h - d, d, d, 90.0f, 90.0f);
        g->close_fig(path);
    }
    if ((fill_argb >> 24) != 0) {
        void *br = NULL;
        if (g->create_solid_fill(fill_argb, &br) == 0 && br) {
            if (d > 0.5f) g->fill_path(gr, br, path);
            else          g->fill_rect(gr, br, x, y, w, h);
            g->delete_brush(br);
        }
    }
    if (border_w > 0.0f && (border_argb >> 24) != 0) {
        void *pen = NULL;
        /* UnitPixel = 2 */
        if (g->create_pen1(border_argb, border_w, 2, &pen) == 0 && pen) {
            if (d > 0.5f) g->draw_path(gr, pen, path);
            else          g->draw_rect(gr, pen, x, y, w, h);
            g->delete_pen(pen);
        }
    }
    g->delete_path(path);
}

static inline void cz_gdip_circle(const CzGdipApi *g, void *gr, float cx, float cy, float rad,
                           uint32_t fill_argb, uint32_t border_argb, float border_w) {
    float d = rad * 2.0f;
    void *br = NULL;
    if (g->create_solid_fill(fill_argb, &br) == 0 && br) {
        g->fill_ellipse(gr, br, cx - rad, cy - rad, d, d);
        g->delete_brush(br);
    }
    if (border_w > 0.0f && (border_argb >> 24) != 0) {
        void *pen = NULL;
        if (g->create_pen1(border_argb, border_w, 2, &pen) == 0 && pen) {
            g->draw_ellipse(gr, pen, cx - rad, cy - rad, d, d);
            g->delete_pen(pen);
        }
    }
}

static inline void cz_gdip_checkmark(const CzGdipApi *g, void *gr, float x, float y, uint32_t argb) {
    void *pen = NULL;
    if (g->create_pen1(argb, 2.0f, 2, &pen) == 0 && pen) {
        g->set_pen_start_cap(pen, 2); /* LineCapRound */
        g->set_pen_end_cap(pen, 2);
        g->set_pen_join(pen, 2);      /* LineJoinRound */
        g->draw_line(gr, pen, x + 4.0f, y + 9.0f, x + 7.5f, y + 12.8f);
        g->draw_line(gr, pen, x + 7.5f, y + 12.8f, x + 14.0f, y + 5.2f);
        g->delete_pen(pen);
    }
}

static inline void cz_gdip_text(const CzGdipApi *g, void *gr, const wchar_t *wtext, int wlen,
                         float x, float y, float w, float h, float px_size, int bold,
                         uint32_t argb, int mode /* 0=left, 1=center, 2=wrap */) {
    if (!g->family_ui || !wtext || wlen <= 0 || w <= 0.0f || h <= 0.0f) return;
    void *font = NULL;
    /* FontStyleRegular = 0, FontStyleBold = 1, UnitPixel = 2 */
    if (g->create_font(g->family_ui, px_size, bold ? 1 : 0, 2, &font) != 0 || !font) return;
    void *br = NULL;
    if (g->create_solid_fill(argb, &br) == 0 && br) {
        CzGdipRectF rf = { x, y, w, h };
        void *fmt = (mode == 1) ? g->fmt_center : ((mode == 2) ? g->fmt_wrap : g->fmt_left);
        g->draw_string(gr, wtext, wlen, font, &rf, fmt, br);
        g->delete_brush(br);
    }
    g->delete_font(font);
}

#endif /* CZ_PAL_WIN_UI_GDIP_WIN_H */
