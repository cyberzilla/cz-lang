/*
 * pal/linux/cz_ui_x11.c — Zero-libc Native X11 Core Protocol UI Runtime for Cz-lang (*.czi)
 *
 * Speaks X11 core protocol v11 directly over AF_UNIX (/tmp/.X11-unix/X0) using raw
 * Linux syscalls from cz_sys_linux.S / cz_sys_arm64.S:
 *   - ZERO dependency on libX11, GTK, Qt, WebView, or libc
 *   - Identical 48-byte CzUiNodeDesc / CzUiWindowDesc ABI as pal/win/cz_ui_win.c
 *   - Works identically on both linux-x64 and linux-arm64 (compiled with -ffreestanding -nostdlib)
 */

#include <stddef.h>
#include <stdint.h>
#include "../../src/common/ui_theme.h"

extern int64_t cz_linux_open(const char *path, int64_t flags, int64_t mode);
extern int64_t cz_linux_read(int64_t fd, void *buf, uint64_t len);
extern int64_t cz_linux_write(int64_t fd, const void *buf, uint64_t len);
extern int64_t cz_linux_close(int64_t fd);
extern int64_t cz_linux_socket(int64_t domain, int64_t type, int64_t protocol);
extern int64_t cz_linux_connect(int64_t fd, const void *addr, uint64_t addrlen);
extern int64_t cz_linux_poll(void *fds, uint64_t nfds, int32_t timeout_ms);

#define CZ_UI_COLUMN   1
#define CZ_UI_ROW      2
#define CZ_UI_LABEL    3
#define CZ_UI_BUTTON   4
#define CZ_UI_INPUT    5
#define CZ_UI_CHECKBOX 6
#define CZ_UI_PROGRESS 7
#define CZ_UI_SLIDER   8
#define CZ_UI_TEXTAREA 9
#define CZ_UI_TAB      10
#define CZ_UI_LIST     11

#define CZ_UI_TEXT_CAP  512
#define CZ_UI_MAX_NODES 256

typedef void (*CzUiCallback)(void);

typedef struct CzUiNodeDesc {
    int32_t kind;
    int32_t parent_idx;
    int32_t widget_id;
    int32_t padding;
    int32_t gap;
    int32_t font_size;
    int32_t font_bold;
    uint32_t color_rgb;
    const char *text_utf8;
    CzUiCallback on_click;
} CzUiNodeDesc;

typedef struct CzUiWindowDesc {
    const char *title_utf8;
    int32_t width;
    int32_t height;
    int32_t dark_theme;
    int32_t pad0;
    CzUiCallback on_load;
    const CzUiNodeDesc *nodes;
    int32_t node_count;
    int32_t pad1;
} CzUiWindowDesc;

_Static_assert(sizeof(CzUiNodeDesc) == 48u, "CzUiNodeDesc layout mismatch");
_Static_assert(sizeof(CzUiWindowDesc) == 48u, "CzUiWindowDesc layout mismatch");

typedef struct CzRect {
    int32_t left, top, right, bottom;
} CzRect;

typedef struct CzSockAddrUn {
    uint16_t sun_family;
    char sun_path[108];
} CzSockAddrUn;

/* .bss state (0 bytes on disk) */
static int64_t g_fd = -1;
static uint32_t g_win_id;
static uint32_t g_gc_id;
static int32_t g_win_w;
static int32_t g_win_h;
static const CzUiWindowDesc *g_win;
static CzRect g_rects[CZ_UI_MAX_NODES];
static char g_texts[CZ_UI_MAX_NODES][CZ_UI_TEXT_CAP];
static int32_t g_checked[CZ_UI_MAX_NODES];
static int32_t g_values[CZ_UI_MAX_NODES];
static int32_t g_drag_slider = -1;
static CzUiCallback g_timer_cb = NULL;
static int32_t g_timer_ms = 250;
static int32_t g_hover_idx;

static int32_t cz_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int32_t cz_split_count(const char *s, char sep) {
    if (!s || !s[0]) return 1;
    int32_t cnt = 1;
    for (size_t i = 0; s[i]; i++) if (s[i] == sep || (sep == '|' && s[i] == '\n')) cnt++;
    return cnt;
}
static int32_t cz_split_slice(const char *s, char sep, int32_t idx, const char **out_p) {
    int32_t cur = 0; size_t st = 0, i = 0;
    for (;;) {
        char c = s[i];
        if (c == sep || (sep == '|' && c == '\n') || c == '\0') {
            if (cur == idx) { *out_p = s + st; return (int32_t)(i - st); }
            if (c == '\0') break;
            cur++; st = i + 1u;
        }
        i++;
    }
    *out_p = s; return 0;
}
static int32_t g_press_idx;
static int32_t g_focus_idx;
static uint8_t g_min_kc;
static uint8_t g_max_kc;
static uint8_t g_ksyms_per_kc;
static uint32_t g_keymap[256 * 2];
static uint8_t g_setup_buf[16384];

static void cz_zero(void *dst, size_t n) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (size_t i = 0; i < n; i++) p[i] = 0;
}

static size_t cz_len(const char *s) {
    size_t n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static void cz_copy_text(char *dst, const char *src, size_t len) {
    if (!dst) return;
    if (!src) { dst[0] = '\0'; return; }
    if (len >= CZ_UI_TEXT_CAP) len = CZ_UI_TEXT_CAP - 1u;
    for (size_t i = 0; i < len; i++) dst[i] = src[i];
    dst[len] = '\0';
}

static void put_u16(uint8_t *b, uint16_t v) { b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); }
static void put_i16(uint8_t *b, int32_t v)  { put_u16(b, (uint16_t)(int16_t)v); }
static void put_u32(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
}
static uint16_t get_u16(const uint8_t *b) { return (uint16_t)b[0] | ((uint16_t)b[1] << 8); }
static uint32_t get_u32(const uint8_t *b) {
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static int x_write_all(const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        int64_t w = cz_linux_write(g_fd, buf + off, (uint64_t)(len - off));
        if (w <= 0) return 0;
        off += (size_t)w;
    }
    return 1;
}

static int x_read_all(uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        int64_t r = cz_linux_read(g_fd, buf + off, (uint64_t)(len - off));
        if (r <= 0) return 0;
        off += (size_t)r;
    }
    return 1;
}

static void x_set_fg(uint32_t rgb) {
    uint8_t req[16];
    req[0] = 56; req[1] = 0; put_u16(req + 2, 4);
    put_u32(req + 4, g_gc_id); put_u32(req + 8, 4u); put_u32(req + 12, rgb & 0xFFFFFFu);
    (void)x_write_all(req, sizeof(req));
}

static void x_set_colors(uint32_t fg, uint32_t bg) {
    uint8_t req[20];
    req[0] = 56; req[1] = 0; put_u16(req + 2, 5);
    put_u32(req + 4, g_gc_id); put_u32(req + 8, 12u);
    put_u32(req + 12, fg & 0xFFFFFFu); put_u32(req + 16, bg & 0xFFFFFFu);
    (void)x_write_all(req, sizeof(req));
}

static void x_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    if (w <= 0 || h <= 0) return;
    x_set_fg(rgb);
    uint8_t req[20];
    req[0] = 70; req[1] = 0; put_u16(req + 2, 5);
    put_u32(req + 4, g_win_id); put_u32(req + 8, g_gc_id);
    put_i16(req + 12, x); put_i16(req + 14, y);
    put_u16(req + 16, (uint16_t)w); put_u16(req + 18, (uint16_t)h);
    (void)x_write_all(req, sizeof(req));
}

static void x_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    if (w <= 0 || h <= 0) return;
    x_set_fg(rgb);
    uint8_t req[20];
    req[0] = 67; req[1] = 0; put_u16(req + 2, 5);
    put_u32(req + 4, g_win_id); put_u32(req + 8, g_gc_id);
    put_i16(req + 12, x); put_i16(req + 14, y);
    put_u16(req + 16, (uint16_t)(w - 1)); put_u16(req + 18, (uint16_t)(h - 1));
    (void)x_write_all(req, sizeof(req));
}

/* Rounded rectangle via X11 Core Protocol PolyFillArc(71)/PolyArc(68) + PolyFillRectangle(70). */
static void x_arc_op(uint8_t opcode, int32_t x, int32_t y, int32_t w, int32_t h, int32_t a1, int32_t a2) {
    uint8_t req[24];
    req[0] = opcode; req[1] = 0; put_u16(req + 2, 6);
    put_u32(req + 4, g_win_id); put_u32(req + 8, g_gc_id);
    put_i16(req + 12, x); put_i16(req + 14, y);
    put_u16(req + 16, (uint16_t)w); put_u16(req + 18, (uint16_t)h);
    put_i16(req + 20, a1); put_i16(req + 22, a2);
    (void)x_write_all(req, sizeof(req));
}

static void x_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint32_t fill, uint32_t brd) {
    if (w <= 2 || h <= 2) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int32_t d = r * 2;
    x_fill_rect(x + r, y, w - d, h, fill);
    x_fill_rect(x, y + r, w, h - d, fill);
    x_set_fg(fill);
    x_arc_op(71, x, y, d, d, 90 * 64, 90 * 64);
    x_arc_op(71, x + w - d - 1, y, d, d, 0, 90 * 64);
    x_arc_op(71, x + w - d - 1, y + h - d - 1, d, d, 270 * 64, 90 * 64);
    x_arc_op(71, x, y + h - d - 1, d, d, 180 * 64, 90 * 64);
    x_set_fg(brd);
    x_arc_op(68, x, y, d, d, 90 * 64, 90 * 64);
    x_arc_op(68, x + w - d - 1, y, d, d, 0, 90 * 64);
    x_arc_op(68, x + w - d - 1, y + h - d - 1, d, d, 270 * 64, 90 * 64);
    x_arc_op(68, x, y + h - d - 1, d, d, 180 * 64, 90 * 64);
    x_fill_rect(x + r, y, w - d, 1, brd);
    x_fill_rect(x + r, y + h - 1, w - d, 1, brd);
    x_fill_rect(x, y + r, 1, h - d, brd);
    x_fill_rect(x + w - 1, y + r, 1, h - d, brd);
}

static void x_checkmark(int32_t x, int32_t y, uint32_t rgb) {
    x_set_fg(rgb);
    uint8_t req[24];
    req[0] = 65; req[1] = 0; put_u16(req + 2, 6); /* PolyLine Origin */
    put_u32(req + 4, g_win_id); put_u32(req + 8, g_gc_id);
    put_i16(req + 12, x + 4); put_i16(req + 14, y + 8);
    put_i16(req + 16, x + 7); put_i16(req + 18, y + 12);
    put_i16(req + 20, x + 13); put_i16(req + 22, y + 5);
    (void)x_write_all(req, sizeof(req));
}

static void x_draw_text(int32_t x, int32_t y, const char *s, uint32_t fg, uint32_t bg) {
    size_t len = cz_len(s);
    if (len == 0) return;
    if (len > 255u) len = 255u;
    x_set_colors(fg, bg);
    size_t pad = (4u - (len & 3u)) & 3u;
    size_t total = 16u + len + pad;
    uint8_t req[276];
    cz_zero(req, total);
    req[0] = 76; /* ImageText8 */
    req[1] = (uint8_t)len;
    put_u16(req + 2, (uint16_t)(total / 4u));
    put_u32(req + 4, g_win_id);
    put_u32(req + 8, g_gc_id);
    put_i16(req + 12, x);
    put_i16(req + 14, y);
    for (size_t i = 0; i < len; i++) req[16u + i] = (uint8_t)s[i];
    (void)x_write_all(req, total);
}

static void x_set_title(const char *title) {
    size_t len = cz_len(title);
    if (len > 200u) len = 200u;
    size_t pad = (4u - (len & 3u)) & 3u;
    size_t total = 24u + len + pad;
    uint8_t req[232];
    cz_zero(req, total);
    req[0] = 18; /* ChangeProperty */
    req[1] = 0;  /* Replace */
    put_u16(req + 2, (uint16_t)(total / 4u));
    put_u32(req + 4, g_win_id);
    put_u32(req + 8, 39u);  /* WM_NAME */
    put_u32(req + 12, 31u); /* STRING */
    req[16] = 8;
    put_u32(req + 20, (uint32_t)len);
    for (size_t i = 0; i < len; i++) req[24u + i] = (uint8_t)title[i];
    (void)x_write_all(req, total);
}

static int32_t find_node_by_widget_id(int32_t widget_id) {
    if (!g_win) return -1;
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].widget_id == widget_id) return i;
    }
    return -1;
}

static int32_t measure_node_height(int32_t idx) {
    const CzUiNodeDesc *n = &g_win->nodes[idx];
    if (n->kind == CZ_UI_LABEL) return (n->font_size > 0 ? n->font_size : 14) + 12;
    if (n->kind == CZ_UI_BUTTON || n->kind == CZ_UI_INPUT) return 38;
    if (n->kind == CZ_UI_CHECKBOX) return 30;
    if (n->kind == CZ_UI_PROGRESS) return 22;
    if (n->kind == CZ_UI_SLIDER)   return 28;
    if (n->kind == CZ_UI_TEXTAREA) return 68;
    if (n->kind == CZ_UI_TAB)      return 28;
    if (n->kind == CZ_UI_LIST)     return 64;
    if (n->kind == CZ_UI_ROW) {
        int32_t max_h = 0;
        for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
            if (g_win->nodes[i].parent_idx != idx) continue;
            int32_t h = measure_node_height(i);
            if (h > max_h) max_h = h;
        }
        return max_h + n->padding * 2;
    }
    int32_t total = n->padding * 2, ch = 0;
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].parent_idx != idx) continue;
        if (ch > 0) total += n->gap;
        total += measure_node_height(i);
        ch++;
    }
    return total;
}

static void layout_subtree(int32_t idx, CzRect box) {
    g_rects[idx] = box;
    const CzUiNodeDesc *n = &g_win->nodes[idx];
    if (n->kind != CZ_UI_COLUMN && n->kind != CZ_UI_ROW) return;
    int32_t ix = box.left + n->padding, iy = box.top + n->padding;
    int32_t iw = (box.right - box.left) - n->padding * 2;
    if (iw < 0) iw = 0;
    int32_t cc = 0;
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].parent_idx == idx) cc++;
    }
    if (cc == 0) return;
    if (n->kind == CZ_UI_COLUMN) {
        int32_t y = iy;
        for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
            if (g_win->nodes[i].parent_idx != idx) continue;
            int32_t h = measure_node_height(i);
            CzRect cr = { ix, y, ix + iw, y + h };
            layout_subtree(i, cr);
            y += h + n->gap;
        }
    } else {
        int32_t cw = (iw - n->gap * (cc - 1)) / cc;
        if (cw < 20) cw = 20;
        int32_t x = ix;
        for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
            if (g_win->nodes[i].parent_idx != idx) continue;
            int32_t h = measure_node_height(i);
            CzRect cr = { x, iy, x + cw, iy + h };
            layout_subtree(i, cr);
            x += cw + n->gap;
        }
    }
}

static void relayout(void) {
    if (!g_win) return;
    CzRect client = { 0, 0, g_win_w, g_win_h };
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].parent_idx < 0) layout_subtree(i, client);
    }
}

static int32_t hit_test(int32_t x, int32_t y) {
    if (!g_win) return -1;
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        int32_t k = g_win->nodes[i].kind;
        CzRect r = g_rects[i];
        if ((k == CZ_UI_BUTTON || k == CZ_UI_INPUT || k == CZ_UI_CHECKBOX ||
             k == CZ_UI_SLIDER || k == CZ_UI_TEXTAREA || k == CZ_UI_TAB || k == CZ_UI_LIST) &&
            x >= r.left && x < r.right && y >= r.top && y < r.bottom) {
            return i;
        }
    }
    return -1;
}

static void paint_ui(void) {
    if (g_fd < 0 || !g_win) return;
    int dark = g_win->dark_theme;
    uint32_t bg     = dark ? CZ_UI_BG_DARK        : CZ_UI_BG_LIGHT;
    uint32_t fg     = dark ? CZ_UI_FG_DARK        : CZ_UI_FG_LIGHT;
    uint32_t btn_bg = dark ? CZ_UI_BTN_BG_DARK    : CZ_UI_BTN_BG_LIGHT;
    uint32_t btn_hv = dark ? CZ_UI_BTN_HV_DARK    : CZ_UI_BTN_HV_LIGHT;
    uint32_t inp_bg = dark ? CZ_UI_INP_BG_DARK    : CZ_UI_INP_BG_LIGHT;
    uint32_t accent = CZ_UI_ACCENT;
    uint32_t border = dark ? CZ_UI_BORDER_DARK    : CZ_UI_BORDER_LIGHT;

    x_fill_rect(0, 0, g_win_w, g_win_h, bg);
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        const CzUiNodeDesc *n = &g_win->nodes[i];
        CzRect r = g_rects[i];
        int32_t w = r.right - r.left, h = r.bottom - r.top;
        if (n->kind == CZ_UI_LABEL) {
            uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : fg;
            x_draw_text(r.left, r.top + (h / 2) + 4, g_texts[i], tc, bg);
        } else if (n->kind == CZ_UI_BUTTON) {
            uint32_t fill = (i == g_press_idx) ? accent : ((i == g_hover_idx) ? btn_hv : btn_bg);
            uint32_t tc   = (i == g_press_idx) ? CZ_UI_ACCENT_TEXT : fg;
            x_round_rect(r.left, r.top, w, h, CZ_UI_RADIUS_BTN, fill, (i == g_press_idx) ? accent : border);
            size_t tlen = cz_len(g_texts[i]);
            int32_t tx = r.left + (w - (int32_t)(tlen * 6u)) / 2;
            if (tx < r.left + 4) tx = r.left + 4;
            x_draw_text(tx, r.top + (h / 2) + 4, g_texts[i], tc, fill);
        } else if (n->kind == CZ_UI_INPUT) {
            x_round_rect(r.left, r.top, w, h, CZ_UI_RADIUS_INPUT, inp_bg, (i == g_focus_idx) ? accent : border);
            x_draw_text(r.left + 8, r.top + (h / 2) + 4, g_texts[i], fg, inp_bg);
        } else if (n->kind == CZ_UI_CHECKBOX) {
            int32_t cy = r.top + h / 2;
            uint32_t cfill = g_checked[i] ? accent : (dark ? btn_bg : CZ_UI_INP_BG_LIGHT);
            x_round_rect(r.left + 2, cy - 8, 17, 17, CZ_UI_RADIUS_CHECK, cfill, g_checked[i] ? accent : border);
            if (g_checked[i]) x_checkmark(r.left + 2, cy - 8, CZ_UI_ACCENT_TEXT);
            x_draw_text(r.left + 26, cy + 4, g_texts[i], fg, bg);
        } else if (n->kind == CZ_UI_PROGRESS) {
            int32_t pct = cz_clamp(g_values[i], 0, 100);
            x_round_rect(r.left, r.top + 3, w, h - 6, CZ_UI_RADIUS_PROG, btn_bg, border);
            int32_t fw = ((w - 4) * pct) / 100;
            if (fw > 4) x_round_rect(r.left + 2, r.top + 5, fw, h - 10, 3, accent, accent);
        } else if (n->kind == CZ_UI_SLIDER) {
            int32_t pct = cz_clamp(g_values[i], 0, 100);
            int32_t cy = r.top + h / 2;
            int32_t tw = w > 14 ? (w - 14) : w;
            int32_t kx = r.left + 7 + (tw * pct) / 100;
            x_fill_rect(r.left + 7, cy - 3, tw, 6, dark ? btn_hv : btn_bg);
            x_fill_rect(r.left + 7, cy - 3, kx - (r.left + 7), 6, accent);
            x_set_fg(CZ_UI_ACCENT_TEXT); x_arc_op(71, kx - 7, cy - 7, 14, 14, 0, 360 * 64);
            x_set_fg(accent); x_arc_op(68, kx - 7, cy - 7, 14, 14, 0, 360 * 64);
        } else if (n->kind == CZ_UI_TEXTAREA || n->kind == CZ_UI_LIST) {
            x_round_rect(r.left, r.top, w, h, CZ_UI_RADIUS_AREA, inp_bg, (i == g_focus_idx) ? accent : border);
            int32_t cnt = cz_split_count(g_texts[i], '|');
            int32_t sel = cz_clamp(g_values[i], 0, cnt > 0 ? cnt - 1 : 0);
            for (int32_t li = 0; li < cnt && r.top + 3 + li * CZ_UI_LIST_ROW_H < r.bottom - 4; li++) {
                const char *sp = NULL; int32_t sl = cz_split_slice(g_texts[i], '|', li, &sp);
                char tmp[CZ_UI_TEXT_CAP]; cz_copy_text(tmp, sp, (size_t)sl);
                uint32_t rbg = inp_bg, rfg = fg;
                if (n->kind == CZ_UI_LIST && li == sel) {
                    x_fill_rect(r.left + 3, r.top + 3 + li * CZ_UI_LIST_ROW_H, w - 6, CZ_UI_LIST_ROW_H - 1, accent);
                    rbg = accent; rfg = CZ_UI_ACCENT_TEXT;
                }
                x_draw_text(r.left + 8, r.top + 17 + li * CZ_UI_LIST_ROW_H, tmp, rfg, rbg);
            }
        } else if (n->kind == CZ_UI_TAB) {
            int32_t cnt = cz_split_count(g_texts[i], '|');
            int32_t sel = cz_clamp(g_values[i], 0, cnt > 0 ? cnt - 1 : 0);
            int32_t tw = w / (cnt > 0 ? cnt : 1);
            for (int32_t ti = 0; ti < cnt; ti++) {
                uint32_t tfill = (ti == sel) ? (dark ? CZ_UI_TAB_ACT_DARK : CZ_UI_TAB_ACT_LIGHT) : (dark ? CZ_UI_BAR_DARK : CZ_UI_TAB_IDLE_LIGHT);
                x_fill_rect(r.left + ti * tw, r.top, tw, h, tfill);
                if (ti == sel) x_fill_rect(r.left + ti * tw, r.bottom - 2, tw, 2, accent);
                const char *sp = NULL; int32_t sl = cz_split_slice(g_texts[i], '|', ti, &sp);
                char tmp[CZ_UI_TEXT_CAP]; cz_copy_text(tmp, sp, (size_t)sl);
                x_draw_text(r.left + ti * tw + 8, r.top + (h / 2) + 4, tmp, fg, tfill);
            }
        }
    }
}

void cz_ui_set_text(int32_t widget_id, const char *utf8_ptr, uint64_t utf8_len) {
    int32_t idx = find_node_by_widget_id(widget_id);
    if (idx < 0) return;
    cz_copy_text(g_texts[idx], utf8_ptr, (size_t)utf8_len);
}

const char *cz_ui_get_text(int32_t widget_id) {
    int32_t idx = find_node_by_widget_id(widget_id);
    if (idx < 0) return "";
    return g_texts[idx];
}

uint64_t cz_ui_get_text_len(int32_t widget_id) {
    int32_t idx = find_node_by_widget_id(widget_id);
    if (idx < 0) return 0;
    return (uint64_t)cz_len(g_texts[idx]);
}

void cz_ui_set_value(int32_t widget_id, int64_t val) {
    int32_t idx = find_node_by_widget_id(widget_id);
    if (idx < 0) return;
    g_values[idx] = (int32_t)val;
    if (g_win && g_win->nodes[idx].kind == CZ_UI_CHECKBOX) g_checked[idx] = val ? 1 : 0;
}

int64_t cz_ui_get_value(int32_t widget_id) {
    int32_t idx = find_node_by_widget_id(widget_id);
    if (idx < 0) return 0;
    if (g_win && g_win->nodes[idx].kind == CZ_UI_CHECKBOX) return g_checked[idx] ? 1 : 0;
    return (int64_t)g_values[idx];
}

void cz_ui_set_timer(CzUiCallback cb, int32_t interval_ms) {
    g_timer_cb = cb;
    g_timer_ms = interval_ms > 10 ? interval_ms : 250;
}

void cz_ui_mark_dirty(int32_t widget_id) {
    (void)widget_id;
    paint_ui();
}

static void fetch_keymap(void) {
    if (g_max_kc <= g_min_kc) return;
    uint8_t count = (uint8_t)(g_max_kc - g_min_kc + 1u);
    uint8_t req[8];
    req[0] = 101; req[1] = 0; put_u16(req + 2, 2);
    req[4] = g_min_kc; req[5] = count; req[6] = 0; req[7] = 0;
    if (!x_write_all(req, sizeof(req))) return;
    uint8_t hdr[32];
    if (!x_read_all(hdr, sizeof(hdr))) return;
    if (hdr[0] != 1) return;
    g_ksyms_per_kc = hdr[1];
    uint32_t extra = get_u32(hdr + 4) * 4u;
    size_t k = 0;
    while (extra >= 4u) {
        uint8_t kb[4];
        if (!x_read_all(kb, 4u)) return;
        extra -= 4u;
        if (g_ksyms_per_kc > 0) {
            size_t kc_idx = k / g_ksyms_per_kc;
            size_t col = k % g_ksyms_per_kc;
            if (kc_idx < 256u && col < 2u) {
                g_keymap[kc_idx * 2u + col] = get_u32(kb);
            }
        }
        k++;
    }
}

/* Read MIT-MAGIC-COOKIE-1 from Xauthority files (zero-libc) if present. */
static int x_load_mit_cookie(uint8_t out_cookie[16], uint16_t *out_len) {
    static const char *CANDS[3] = {
        "/tmp/.Xauthority",
        "/root/.Xauthority",
        ".Xauthority"
    };
    *out_len = 0;
    for (int ci = 0; ci < 3; ci++) {
        int64_t fd = cz_linux_open(CANDS[ci], 0 /* O_RDONLY */, 0);
        if (fd < 0) continue;
        uint8_t buf[512];
        int64_t n = cz_linux_read(fd, buf, sizeof(buf));
        cz_linux_close(fd);
        if (n <= 12) continue;
        size_t pos = 0;
        while (pos + 4 <= (size_t)n) {
            pos += 2;
            uint16_t alen = ((uint16_t)buf[pos] << 8) | buf[pos + 1]; pos += 2;
            if (pos + alen + 2 > (size_t)n) break;
            pos += alen;
            uint16_t nlen = ((uint16_t)buf[pos] << 8) | buf[pos + 1]; pos += 2;
            if (pos + nlen + 2 > (size_t)n) break;
            pos += nlen;
            uint16_t prlen = ((uint16_t)buf[pos] << 8) | buf[pos + 1]; pos += 2;
            if (pos + prlen + 2 > (size_t)n) break;
            const uint8_t *pr = buf + pos; pos += prlen;
            uint16_t dlen = ((uint16_t)buf[pos] << 8) | buf[pos + 1]; pos += 2;
            if (pos + dlen > (size_t)n) break;
            const uint8_t *dd = buf + pos; pos += dlen;
            if (prlen == 18 && dlen == 16 &&
                pr[0] == 'M' && pr[1] == 'I' && pr[2] == 'T' && pr[3] == '-' && pr[4] == 'M') {
                for (uint16_t k = 0; k < 16; k++) out_cookie[k] = dd[k];
                *out_len = 16;
                return 1;
            }
        }
    }
    return 0;
}

int32_t cz_ui_run(const CzUiWindowDesc *desc) {
    if (!desc) return 1;
    g_win = desc;
    g_hover_idx = -1;
    g_press_idx = -1;
    g_focus_idx = -1;
    g_win_w = desc->width > 100 ? desc->width : 400;
    g_win_h = desc->height > 80 ? desc->height : 260;
    cz_zero(g_checked, sizeof(g_checked));
    for (int32_t i = 0; i < desc->node_count && i < CZ_UI_MAX_NODES; i++) {
        cz_copy_text(g_texts[i], desc->nodes[i].text_utf8, cz_len(desc->nodes[i].text_utf8));
        int32_t k = desc->nodes[i].kind;
        g_values[i] = (k == CZ_UI_PROGRESS || k == CZ_UI_SLIDER || k == CZ_UI_TAB || k == CZ_UI_LIST)
            ? desc->nodes[i].font_size : 0;
    }

    g_fd = cz_linux_socket(1, 1, 0); /* AF_UNIX, SOCK_STREAM */
    if (g_fd < 0) return 2;

    CzSockAddrUn addr;
    cz_zero(&addr, sizeof(addr));
    addr.sun_family = 1;
    const char *sock_path = "/tmp/.X11-unix/X0";
    size_t sp_len = cz_len(sock_path);
    for (size_t i = 0; i < sp_len; i++) addr.sun_path[i] = sock_path[i];
    if (cz_linux_connect(g_fd, &addr, (uint64_t)(2u + sp_len + 1u)) != 0) {
        cz_linux_close(g_fd);
        g_fd = -1;
        return 3;
    }

    /* X11 Core Protocol Setup (little-endian, v11.0, optional MIT-MAGIC-COOKIE-1) */
    uint8_t cookie[16];
    uint16_t cookie_len = 0;
    if (x_load_mit_cookie(cookie, &cookie_len) && cookie_len == 16u) {
        static const uint8_t proto[20] = "MIT-MAGIC-COOKIE-1\0";
        uint8_t auth_req[48];
        cz_zero(auth_req, sizeof(auth_req));
        auth_req[0] = 'l';
        put_u16(auth_req + 2, 11);
        put_u16(auth_req + 6, 18); /* proto len */
        put_u16(auth_req + 8, 16); /* data len */
        for (int k = 0; k < 18; k++) auth_req[12 + k] = proto[k];
        for (int k = 0; k < 16; k++) auth_req[32 + k] = cookie[k];
        if (!x_write_all(auth_req, sizeof(auth_req))) { cz_linux_close(g_fd); return 4; }
    } else {
        uint8_t setup_req[12] = { 'l', 0, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        if (!x_write_all(setup_req, sizeof(setup_req))) { cz_linux_close(g_fd); return 4; }
    }

    uint8_t shdr[8];
    if (!x_read_all(shdr, sizeof(shdr)) || shdr[0] != 1) { cz_linux_close(g_fd); return 5; }
    uint32_t slen = (uint32_t)get_u16(shdr + 6) * 4u;
    uint32_t keep = slen < sizeof(g_setup_buf) ? slen : (uint32_t)sizeof(g_setup_buf);
    if (!x_read_all(g_setup_buf, keep)) { cz_linux_close(g_fd); return 7; }
    uint32_t rem = slen - keep;
    uint8_t sink[256];
    while (rem > 0) {
        uint32_t chunk = rem < sizeof(sink) ? rem : (uint32_t)sizeof(sink);
        if (!x_read_all(sink, chunk)) { cz_linux_close(g_fd); return 7; }
        rem -= chunk;
    }

    uint32_t rid_base = get_u32(g_setup_buf + 4);
    g_min_kc = g_setup_buf[26];
    g_max_kc = g_setup_buf[27];
    uint16_t vlen = get_u16(g_setup_buf + 16);
    uint8_t nfmt = g_setup_buf[21];
    size_t scr_off = 32u + ((vlen + 3u) & ~3u) + (size_t)nfmt * 8u;
    if (scr_off + 40u > keep) { cz_linux_close(g_fd); return 8; }

    const uint8_t *scr = g_setup_buf + scr_off;
    uint32_t root_win = get_u32(scr + 0);
    uint32_t root_vis = get_u32(scr + 32);
    uint8_t root_depth = scr[38];

    g_win_id = rid_base | 1u;
    g_gc_id  = rid_base | 2u;

    /* CreateWindow (opcode 1, len=10 dwords = 40 bytes) */
    uint32_t bg = desc->dark_theme ? 0x0F172Au : 0xF8FAFCu;
    uint8_t cw[40];
    cz_zero(cw, sizeof(cw));
    cw[0] = 1; cw[1] = root_depth; put_u16(cw + 2, 10);
    put_u32(cw + 4, g_win_id); put_u32(cw + 8, root_win);
    put_i16(cw + 12, 0); put_i16(cw + 14, 0);
    put_u16(cw + 16, (uint16_t)g_win_w); put_u16(cw + 18, (uint16_t)g_win_h);
    put_u16(cw + 20, 0); put_u16(cw + 22, 1); /* InputOutput */
    put_u32(cw + 24, root_vis);
    put_u32(cw + 28, 0x00000002u | 0x00000800u); /* CWBackPixel | CWEventMask */
    put_u32(cw + 32, bg);
    put_u32(cw + 36, 0x00000001u | 0x00000004u | 0x00000008u | 0x00000040u | 0x00008000u | 0x00020000u);
    if (!x_write_all(cw, sizeof(cw))) { cz_linux_close(g_fd); return 9; }

    x_set_title(desc->title_utf8 ? desc->title_utf8 : "Cz-lang");

    /* CreateGC (opcode 55, len=6 dwords = 24 bytes) */
    uint8_t cgc[24];
    cz_zero(cgc, sizeof(cgc));
    cgc[0] = 55; cgc[1] = 0; put_u16(cgc + 2, 6);
    put_u32(cgc + 4, g_gc_id); put_u32(cgc + 8, g_win_id);
    put_u32(cgc + 12, 12u); /* GCForeground | GCBackground */
    put_u32(cgc + 16, desc->dark_theme ? 0xF8FAFCu : 0x0F172Au);
    put_u32(cgc + 20, bg);
    if (!x_write_all(cgc, sizeof(cgc))) { cz_linux_close(g_fd); return 10; }

    fetch_keymap();

    /* MapWindow (opcode 8) */
    uint8_t mw[8];
    mw[0] = 8; mw[1] = 0; put_u16(mw + 2, 2); put_u32(mw + 4, g_win_id);
    if (!x_write_all(mw, sizeof(mw))) { cz_linux_close(g_fd); return 11; }

    relayout();
    if (desc->on_load) desc->on_load();
    paint_ui();

    uint8_t ev[32];
    for (;;) {
        if (g_timer_cb) {
            struct { int32_t fd; int16_t events; int16_t revents; } pfd;
            pfd.fd = (int32_t)g_fd; pfd.events = 1; pfd.revents = 0; /* POLLIN */
            int64_t prc = cz_linux_poll(&pfd, 1u, g_timer_ms > 10 ? g_timer_ms : 250);
            if (prc == 0) { g_timer_cb(); continue; }
            if (prc < 0) break;
        }
        if (!x_read_all(ev, sizeof(ev))) break;
        uint8_t et = ev[0] & 0x7Fu;
        if (et == 12) { /* Expose */
            paint_ui();
        } else if (et == 22) { /* ConfigureNotify */
            int32_t nw = (int32_t)get_u16(ev + 20);
            int32_t nh = (int32_t)get_u16(ev + 22);
            if (nw > 0 && nh > 0) { g_win_w = nw; g_win_h = nh; relayout(); paint_ui(); }
        } else if (et == 6) { /* MotionNotify */
            int32_t mx = (int16_t)get_u16(ev + 24);
            if (g_drag_slider >= 0) {
                int32_t tw = (g_rects[g_drag_slider].right - g_rects[g_drag_slider].left) - 12;
                g_values[g_drag_slider] = tw > 0 ? cz_clamp(((mx - (g_rects[g_drag_slider].left + 6)) * 100) / tw, 0, 100) : 0;
                paint_ui();
            } else {
                int32_t hit = hit_test(mx, (int16_t)get_u16(ev + 26));
                if (hit != g_hover_idx) { g_hover_idx = hit; paint_ui(); }
            }
        } else if (et == 4) { /* ButtonPress */
            int32_t mx = (int16_t)get_u16(ev + 24), my = (int16_t)get_u16(ev + 26);
            int32_t hit = hit_test(mx, my);
            g_focus_idx = (hit >= 0 && (g_win->nodes[hit].kind == CZ_UI_INPUT ||
                                        g_win->nodes[hit].kind == CZ_UI_TEXTAREA ||
                                        g_win->nodes[hit].kind == CZ_UI_LIST)) ? hit : -1;
            if (hit >= 0) {
                int32_t k = g_win->nodes[hit].kind;
                if (k == CZ_UI_SLIDER) {
                    g_drag_slider = hit;
                    int32_t tw = (g_rects[hit].right - g_rects[hit].left) - 12;
                    g_values[hit] = tw > 0 ? cz_clamp(((mx - (g_rects[hit].left + 6)) * 100) / tw, 0, 100) : 0;
                } else if (k == CZ_UI_TAB) {
                    int32_t cnt = cz_split_count(g_texts[hit], '|');
                    int32_t w = g_rects[hit].right - g_rects[hit].left;
                    if (w > 0 && cnt > 0) g_values[hit] = cz_clamp(((mx - g_rects[hit].left) * cnt) / w, 0, cnt - 1);
                    if (g_win->nodes[hit].on_click) g_win->nodes[hit].on_click();
                } else if (k == CZ_UI_LIST) {
                    int32_t cnt = cz_split_count(g_texts[hit], '|');
                    g_values[hit] = cz_clamp((my - g_rects[hit].top - 3) / CZ_UI_LIST_ROW_H, 0, cnt > 0 ? cnt - 1 : 0);
                    if (g_win->nodes[hit].on_click) g_win->nodes[hit].on_click();
                } else if (k == CZ_UI_BUTTON || k == CZ_UI_CHECKBOX) {
                    g_press_idx = hit;
                }
            }
            paint_ui();
        } else if (et == 5) { /* ButtonRelease */
            if (g_drag_slider >= 0) {
                int32_t si = g_drag_slider; g_drag_slider = -1;
                if (g_win->nodes[si].on_click) g_win->nodes[si].on_click();
                paint_ui();
                continue;
            }
            int32_t pressed = g_press_idx;
            g_press_idx = -1;
            int32_t hit = hit_test((int16_t)get_u16(ev + 24), (int16_t)get_u16(ev + 26));
            if (pressed >= 0 && hit == pressed) {
                if (g_win->nodes[pressed].kind == CZ_UI_CHECKBOX) {
                    g_checked[pressed] = g_checked[pressed] ? 0 : 1;
                }
                if (g_win->nodes[pressed].on_click) g_win->nodes[pressed].on_click();
            }
            paint_ui();
        } else if (et == 2 && g_focus_idx >= 0) { /* KeyPress */
            uint8_t kc = ev[1];
            uint16_t state = get_u16(ev + 28);
            int shift = (state & 1u) ? 1 : 0;
            uint32_t ks = (kc >= g_min_kc && kc <= g_max_kc)
                ? g_keymap[(size_t)(kc - g_min_kc) * 2u + (size_t)shift] : 0;
            if (g_win->nodes[g_focus_idx].kind == CZ_UI_LIST) {
                int32_t cnt = cz_split_count(g_texts[g_focus_idx], '|');
                if (ks == 0xFF52u && g_values[g_focus_idx] > 0) g_values[g_focus_idx]--;
                else if (ks == 0xFF54u && g_values[g_focus_idx] + 1 < cnt) g_values[g_focus_idx]++;
                if (g_win->nodes[g_focus_idx].on_click) g_win->nodes[g_focus_idx].on_click();
                paint_ui();
            } else {
                char *buf = g_texts[g_focus_idx];
                size_t len = cz_len(buf);
                if (ks == 0xFF08u && len > 0) { /* BackSpace */
                    buf[--len] = '\0';
                    paint_ui();
                } else if (ks == 0xFF0Du && g_win->nodes[g_focus_idx].kind == CZ_UI_TEXTAREA && len + 1u < CZ_UI_TEXT_CAP) {
                    buf[len++] = '\n'; buf[len] = '\0';
                    paint_ui();
                } else if (ks >= 32u && ks < 127u && len + 1u < CZ_UI_TEXT_CAP) {
                    buf[len++] = (char)ks;
                    buf[len] = '\0';
                    paint_ui();
                }
            }
        }
    }

    cz_linux_close(g_fd);
    g_fd = -1;
    return 0;
}
