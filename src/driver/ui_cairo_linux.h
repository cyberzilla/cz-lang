#ifndef CZ_DRIVER_UI_CAIRO_LINUX_H
#define CZ_DRIVER_UI_CAIRO_LINUX_H

/*
 * Header-only dynamic Cairo + X11 renderer for Linux (dlopen libX11.so.6 + libcairo.so.2).
 * Zero compile-time -dev header or -l linker flag needed; falls back cleanly to raw X11
 * core protocol when running on minimal/headless embedded systems without Cairo.
 */

#ifndef _WIN32
#include "../common/ui_theme.h"
#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* LP64 Linux X11 event prefixes matching Xlib ABI without requiring x11-dev headers. */
typedef struct CzXKeyEv {
    int type; unsigned long serial; int send_event; void *display;
    unsigned long window, root, subwindow, time;
    int x, y, x_root, y_root;
    unsigned int state, code; int same_screen;
} CzXKeyEv;
typedef struct CzXConfEv {
    int type; unsigned long serial; int send_event; void *display;
    unsigned long event, window;
    int x, y, width, height, border_width;
} CzXConfEv;
typedef struct CzXClientEv {
    int type; unsigned long serial; int send_event; void *display;
    unsigned long window, message_type;
    int format;
    long l[5];
} CzXClientEv;
typedef union CzXEvent {
    int type;
    CzXKeyEv key;
    CzXConfEv conf;
    CzXClientEv cli;
    long pad[24];
} CzXEvent;
_Static_assert(sizeof(CzXEvent) == 192u, "CzXEvent size mismatch");
_Static_assert(offsetof(CzXKeyEv, x) == 64u && offsetof(CzXKeyEv, state) == 80u && offsetof(CzXKeyEv, code) == 84u, "CzXKeyEv mismatch");
_Static_assert(offsetof(CzXConfEv, width) == 56u && offsetof(CzXConfEv, height) == 60u, "CzXConfEv mismatch");
_Static_assert(offsetof(CzXClientEv, message_type) == 40u && offsetof(CzXClientEv, format) == 48u && offsetof(CzXClientEv, l) == 56u, "CzXClientEv mismatch");

#define CZ_X_KEY_PRESS       2
#define CZ_X_BUTTON_PRESS    4
#define CZ_X_BUTTON_RELEASE  5
#define CZ_X_MOTION_NOTIFY   6
#define CZ_X_EXPOSE          12
#define CZ_X_CONFIGURE       22
#define CZ_X_CLIENT_MESSAGE  33
#define CZ_X_EVENT_MASK      ((1L<<0)|(1L<<2)|(1L<<3)|(1L<<6)|(1L<<15)|(1L<<17))

typedef struct CzCairoExtents {
    double x_bearing, y_bearing, width, height, x_advance, y_advance;
} CzCairoExtents;

typedef struct CzCairoApi {
    void *xlib;
    void *cairo;
    int ready;
    /* libX11.so.6 */
    void *(*XOpenDisplay)(const char *);
    int (*XCloseDisplay)(void *);
    int (*XDefaultScreen)(void *);
    unsigned long (*XRootWindow)(void *, int);
    void *(*XDefaultVisual)(void *, int);
    unsigned long (*XCreateSimpleWindow)(void *, unsigned long, int, int, unsigned int, unsigned int, unsigned int, unsigned long, unsigned long);
    int (*XSelectInput)(void *, unsigned long, long);
    int (*XStoreName)(void *, unsigned long, const char *);
    int (*XMapWindow)(void *, unsigned long);
    int (*XNextEvent)(void *, void *);
    int (*XPending)(void *);
    int (*XConnectionNumber)(void *);
    unsigned long (*XInternAtom)(void *, const char *, int);
    int (*XSetWMProtocols)(void *, unsigned long, unsigned long *, int);
    int (*XChangeProperty)(void *, unsigned long, unsigned long, unsigned long, int, int, const unsigned char *, int);
    int (*XLookupString)(void *, char *, int, unsigned long *, void *);
    int (*XFlush)(void *);
    /* libcairo.so.2 */
    void *(*xlib_surface_create)(void *, unsigned long, void *, int, int);
    void (*xlib_surface_set_size)(void *, int, int);
    void *(*create)(void *);
    void (*destroy)(void *);
    void (*surface_destroy)(void *);
    void (*surface_flush)(void *);
    void (*push_group)(void *);
    void (*pop_group_to_source)(void *);
    void (*paint)(void *);
    void (*set_source_rgb)(void *, double, double, double);
    void (*set_antialias)(void *, int);
    void (*set_line_width)(void *, double);
    void (*set_line_cap)(void *, int);
    void (*set_line_join)(void *, int);
    void (*new_sub_path)(void *);
    void (*arc)(void *, double, double, double, double, double);
    void (*close_path)(void *);
    void (*fill)(void *);
    void (*fill_preserve)(void *);
    void (*stroke)(void *);
    void (*rectangle)(void *, double, double, double, double);
    void (*move_to)(void *, double, double);
    void (*line_to)(void *, double, double);
    void (*save)(void *);
    void (*restore)(void *);
    void (*clip)(void *);
    void (*select_font_face)(void *, const char *, int, int);
    void (*set_font_size)(void *, double);
    void (*text_extents)(void *, const char *, CzCairoExtents *);
    void (*show_text)(void *, const char *);
} CzCairoApi;

static inline int cz_cairo_load(CzCairoApi *c) {
    if (c->ready) return 1;
    void *xl = dlopen("libX11.so.6", RTLD_LAZY);
    void *ca = dlopen("libcairo.so.2", RTLD_LAZY);
    if (!xl || !ca) {
        if (xl) dlclose(xl);
        if (ca) dlclose(ca);
        return 0;
    }
    memset(c, 0, sizeof(*c));
    c->xlib = xl; c->cairo = ca;
#define CZ_DL(mod, field, sym) do { \
    void *s_ = dlsym(mod, sym); \
    if (!s_) { dlclose(xl); dlclose(ca); memset(c, 0, sizeof(*c)); return 0; } \
    memcpy(&c->field, &s_, sizeof(c->field)); \
} while (0)
    CZ_DL(xl, XOpenDisplay, "XOpenDisplay");
    CZ_DL(xl, XCloseDisplay, "XCloseDisplay");
    CZ_DL(xl, XDefaultScreen, "XDefaultScreen");
    CZ_DL(xl, XRootWindow, "XRootWindow");
    CZ_DL(xl, XDefaultVisual, "XDefaultVisual");
    CZ_DL(xl, XCreateSimpleWindow, "XCreateSimpleWindow");
    CZ_DL(xl, XSelectInput, "XSelectInput");
    CZ_DL(xl, XStoreName, "XStoreName");
    CZ_DL(xl, XMapWindow, "XMapWindow");
    CZ_DL(xl, XNextEvent, "XNextEvent");
    CZ_DL(xl, XPending, "XPending");
    CZ_DL(xl, XConnectionNumber, "XConnectionNumber");
    CZ_DL(xl, XInternAtom, "XInternAtom");
    CZ_DL(xl, XSetWMProtocols, "XSetWMProtocols");
    CZ_DL(xl, XChangeProperty, "XChangeProperty");
    CZ_DL(xl, XLookupString, "XLookupString");
    CZ_DL(xl, XFlush, "XFlush");

    CZ_DL(ca, xlib_surface_create, "cairo_xlib_surface_create");
    CZ_DL(ca, xlib_surface_set_size, "cairo_xlib_surface_set_size");
    CZ_DL(ca, create, "cairo_create");
    CZ_DL(ca, destroy, "cairo_destroy");
    CZ_DL(ca, surface_destroy, "cairo_surface_destroy");
    CZ_DL(ca, surface_flush, "cairo_surface_flush");
    CZ_DL(ca, push_group, "cairo_push_group");
    CZ_DL(ca, pop_group_to_source, "cairo_pop_group_to_source");
    CZ_DL(ca, paint, "cairo_paint");
    CZ_DL(ca, set_source_rgb, "cairo_set_source_rgb");
    CZ_DL(ca, set_antialias, "cairo_set_antialias");
    CZ_DL(ca, set_line_width, "cairo_set_line_width");
    CZ_DL(ca, set_line_cap, "cairo_set_line_cap");
    CZ_DL(ca, set_line_join, "cairo_set_line_join");
    CZ_DL(ca, new_sub_path, "cairo_new_sub_path");
    CZ_DL(ca, arc, "cairo_arc");
    CZ_DL(ca, close_path, "cairo_close_path");
    CZ_DL(ca, fill, "cairo_fill");
    CZ_DL(ca, fill_preserve, "cairo_fill_preserve");
    CZ_DL(ca, stroke, "cairo_stroke");
    CZ_DL(ca, rectangle, "cairo_rectangle");
    CZ_DL(ca, move_to, "cairo_move_to");
    CZ_DL(ca, line_to, "cairo_line_to");
    CZ_DL(ca, save, "cairo_save");
    CZ_DL(ca, restore, "cairo_restore");
    CZ_DL(ca, clip, "cairo_clip");
    CZ_DL(ca, select_font_face, "cairo_select_font_face");
    CZ_DL(ca, set_font_size, "cairo_set_font_size");
    CZ_DL(ca, text_extents, "cairo_text_extents");
    CZ_DL(ca, show_text, "cairo_show_text");
#undef CZ_DL
    c->ready = 1;
    return 1;
}

static inline void cz_cairo_rgb(const CzCairoApi *c, void *cr, uint32_t rgb) {
    c->set_source_rgb(cr,
        (double)CZ_UI_R(rgb) / 255.0,
        (double)CZ_UI_G(rgb) / 255.0,
        (double)CZ_UI_B(rgb) / 255.0);
}

static inline void cz_cairo_fill_rect(const CzCairoApi *c, void *cr, double x, double y, double w, double h, uint32_t rgb) {
    if (w <= 0.0 || h <= 0.0) return;
    cz_cairo_rgb(c, cr, rgb);
    c->rectangle(cr, x, y, w, h);
    c->fill(cr);
}

static inline void cz_cairo_round_rect(const CzCairoApi *c, void *cr, double x, double y, double w, double h, double r,
                                uint32_t fill_rgb, int has_fill, uint32_t border_rgb, double border_w) {
    static const double PI = 3.14159265358979323846;
    if (w <= 0.0 || h <= 0.0) return;
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    double bx = x + 0.5, by = y + 0.5, bw = w - 1.0, bh = h - 1.0;
    c->new_sub_path(cr);
    c->arc(cr, bx + bw - r, by + r, r, -PI * 0.5, 0.0);
    c->arc(cr, bx + bw - r, by + bh - r, r, 0.0, PI * 0.5);
    c->arc(cr, bx + r, by + bh - r, r, PI * 0.5, PI);
    c->arc(cr, bx + r, by + r, r, PI, PI * 1.5);
    c->close_path(cr);
    if (has_fill) {
        cz_cairo_rgb(c, cr, fill_rgb);
        if (border_w > 0.0) c->fill_preserve(cr);
        else                c->fill(cr);
    }
    if (border_w > 0.0) {
        cz_cairo_rgb(c, cr, border_rgb);
        c->set_line_width(cr, border_w);
        c->stroke(cr);
    }
}

static inline void cz_cairo_circle(const CzCairoApi *c, void *cr, double cx, double cy, double rad,
                            uint32_t fill_rgb, uint32_t border_rgb, double border_w) {
    static const double TWO_PI = 6.28318530717958647692;
    c->new_sub_path(cr);
    c->arc(cr, cx, cy, rad, 0.0, TWO_PI);
    c->close_path(cr);
    cz_cairo_rgb(c, cr, fill_rgb);
    if (border_w > 0.0) {
        c->fill_preserve(cr);
        cz_cairo_rgb(c, cr, border_rgb);
        c->set_line_width(cr, border_w);
        c->stroke(cr);
    } else {
        c->fill(cr);
    }
}

static inline void cz_cairo_checkmark(const CzCairoApi *c, void *cr, double x, double y, uint32_t rgb) {
    cz_cairo_rgb(c, cr, rgb);
    c->set_line_width(cr, 2.0);
    c->set_line_cap(cr, 1);  /* CAIRO_LINE_CAP_ROUND */
    c->set_line_join(cr, 1); /* CAIRO_LINE_JOIN_ROUND */
    c->move_to(cr, x + 4.0, y + 9.0);
    c->line_to(cr, x + 7.5, y + 12.8);
    c->line_to(cr, x + 14.0, y + 5.2);
    c->stroke(cr);
}

static inline void cz_cairo_text(const CzCairoApi *c, void *cr, const char *utf8,
                          double x, double y, double w, double h,
                          double px_size, int bold, uint32_t rgb, int align /* 0=left, 1=center, 2=top-left wrap */) {
    if (!utf8 || !utf8[0] || w <= 0.0 || h <= 0.0) return;
    c->save(cr);
    c->rectangle(cr, x, y, w, h);
    c->clip(cr);
    c->select_font_face(cr, "Sans", 0, bold ? 1 : 0);
    c->set_font_size(cr, px_size);
    cz_cairo_rgb(c, cr, rgb);
    if (align == 2) {
        /* Line-by-line split on '\n' */
        double ly = y + px_size + 1.0;
        const char *p = utf8;
        char line[512];
        while (*p && ly < y + h + px_size) {
            size_t n = 0;
            while (p[n] && p[n] != '\n' && n + 1 < sizeof(line)) n++;
            memcpy(line, p, n); line[n] = '\0';
            c->move_to(cr, x, ly);
            c->show_text(cr, line);
            ly += px_size + 4.0;
            p += n;
            if (*p == '\n') p++;
        }
    } else {
        CzCairoExtents ex;
        memset(&ex, 0, sizeof(ex));
        c->text_extents(cr, utf8, &ex);
        double tx = (align == 1) ? (x + (w - ex.width) * 0.5 - ex.x_bearing) : x;
        double ty = y + (h + ex.height) * 0.5 - (ex.height + ex.y_bearing);
        c->move_to(cr, tx, ty);
        c->show_text(cr, utf8);
    }
    c->restore(cr);
}

static inline void cz_cairo_set_window_icon(const CzCairoApi *c, void *dpy, unsigned long win, const uint32_t px32[32 * 32]) {
    if (!c || !c->XChangeProperty || !c->XInternAtom || !dpy || !win || !px32) return;
    unsigned long prop = c->XInternAtom(dpy, "_NET_WM_ICON", 0);
    unsigned long card = c->XInternAtom(dpy, "CARDINAL", 0);
    if (!prop || !card) return;
    /* Xlib expects unsigned long per element when format=32 (64-bit on LP64, 32-bit on ILP32). */
    unsigned long icon_data[2 + 32 * 32];
    icon_data[0] = 32ul;
    icon_data[1] = 32ul;
    for (int i = 0; i < 32 * 32; i++) icon_data[2 + i] = (unsigned long)px32[i];
    (void)c->XChangeProperty(dpy, win, prop, card, 32, 0 /* PropModeReplace */,
                             (const unsigned char *)icon_data, 2 + 32 * 32);
}

static inline void cz_cairo_apply_window_hints(const CzCairoApi *c, void *dpy, unsigned long win,
                                               unsigned int raw_flags, int w, int h) {
    if (!c || !c->XChangeProperty || !c->XInternAtom || !dpy || !win) return;
    unsigned int f = cz_win_effective_flags(raw_flags);
    if (f == CZ_WF_DEFAULT) return;
    unsigned int st = cz_win_get_style(f);
    unsigned int funcs = 0u, decor = 0u;
    cz_win_to_motif_hints(f, &funcs, &decor);
    unsigned long motif = c->XInternAtom(dpy, "_MOTIF_WM_HINTS", 0);
    if (motif) {
        unsigned long mdata[5] = { 3ul /* FUNCTIONS | DECORATIONS */, funcs, decor, 0ul, 0ul };
        (void)c->XChangeProperty(dpy, win, motif, motif, 32, 0, (const unsigned char *)mdata, 5);
    }
    if (!(f & CZ_WF_RESIZE) && w > 0 && h > 0) {
        unsigned long nh = c->XInternAtom(dpy, "WM_NORMAL_HINTS", 0);
        unsigned long sh = c->XInternAtom(dpy, "WM_SIZE_HINTS", 0);
        if (nh && sh) {
            unsigned long sdata[18];
            memset(sdata, 0, sizeof(sdata));
            sdata[0] = 16ul | 32ul; /* PMinSize | PMaxSize */
            sdata[5] = (unsigned long)w; sdata[6] = (unsigned long)h;
            sdata[7] = (unsigned long)w; sdata[8] = (unsigned long)h;
            (void)c->XChangeProperty(dpy, win, nh, sh, 32, 0, (const unsigned char *)sdata, 18);
        }
    }
    unsigned long atom_t = c->XInternAtom(dpy, "ATOM", 0);
    if (atom_t && (st == CZ_WIN_STYLE_FIXED_DIALOG || st == CZ_WIN_STYLE_DIALOG ||
                   st == CZ_WIN_STYLE_RESIZE_DIALOG || st == CZ_WIN_STYLE_TOOL)) {
        unsigned long wt = c->XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", 0);
        unsigned long wv = c->XInternAtom(dpy, (st == CZ_WIN_STYLE_TOOL) ? "_NET_WM_WINDOW_TYPE_UTILITY" : "_NET_WM_WINDOW_TYPE_DIALOG", 0);
        if (wt && wv) {
            (void)c->XChangeProperty(dpy, win, wt, atom_t, 32, 0, (const unsigned char *)&wv, 1);
        }
    }
    if (atom_t && (f & CZ_WF_TOPMOST)) {
        unsigned long ws = c->XInternAtom(dpy, "_NET_WM_STATE", 0);
        unsigned long wv = c->XInternAtom(dpy, "_NET_WM_STATE_ABOVE", 0);
        if (ws && wv) {
            (void)c->XChangeProperty(dpy, win, ws, atom_t, 32, 0, (const unsigned char *)&wv, 1);
        }
    }
}

#endif /* !_WIN32 */
#endif /* CZ_DRIVER_UI_CAIRO_LINUX_H */
