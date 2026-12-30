/*
 * pal/win/cz_ui_win.c — Zero-CRT Native Win32/GDI UI Runtime for Cz-lang (*.czi)
 *
 * Designed for tiny standalone PE64 GUI executables:
 *   - ZERO dependency on MSVCRT / ucrt / WebView / Electron
 *   - Compiled with /GS- /Zl /O2 (MSVC) -> linked directly with user32.lib + gdi32.lib + kernel32.lib
 *   - UTF-8 internally; converts to UTF-16 strictly at Win32 W API boundaries (SPEC §5.4)
 *   - Static dirty-region repaint via InvalidateRect on cz_ui_mark_dirty(widget_id)
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include "../../src/common/ui_theme.h"
#include "ui_gdip_win.h"

#ifdef _MSC_VER
/* Satisfy zero-CRT MSVC /Zl /O2 link when using float math or struct copies. */
int _fltused = 0;
#pragma function(memcpy)
void *memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    return dst;
}
#endif

static CzGdipApi g_gdip;

/* Node kinds matching codegen table emitted by emit_x64_win.c */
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
#define CZ_UI_TABLE    12

#define CZ_UI_TEXT_CAP  512
#define CZ_UI_MAX_NODES 256

typedef void (*CzUiCallback)(void);

typedef struct CzUiNodeDesc {
    int32_t kind;
    int32_t parent_idx;
    int32_t widget_id;      /* >= 0 if addressable by `Window.id` */
    int32_t padding;
    int32_t gap;
    int32_t font_size;
    int32_t font_bold;
    uint32_t color_rgb;     /* 0x00RRGGBB (0xFFFFFFFF = theme default) */
    const char *text_utf8;  /* initial UTF-8 text (or NULL) */
    CzUiCallback on_click;  /* NULL if unbound (no-op default!) */
} CzUiNodeDesc;

typedef struct CzUiWindowDesc {
    const char *title_utf8;
    int32_t width;
    int32_t height;
    int32_t dark_theme;     /* 1 = dark, 0 = light */
    int32_t pad0;
    CzUiCallback on_load;   /* NULL if unbound */
    const CzUiNodeDesc *nodes;
    int32_t node_count;
    uint32_t win_flags;     /* 0 = legacy default normal window; else CZ_WF_* bitmask */
} CzUiWindowDesc;

_Static_assert(sizeof(CzUiNodeDesc) == 48u, "CzUiNodeDesc layout mismatch");
_Static_assert(offsetof(CzUiNodeDesc, text_utf8) == 32u, "CzUiNodeDesc.text_utf8 offset mismatch");
_Static_assert(offsetof(CzUiNodeDesc, on_click) == 40u, "CzUiNodeDesc.on_click offset mismatch");
_Static_assert(sizeof(CzUiWindowDesc) == 48u, "CzUiWindowDesc layout mismatch");
_Static_assert(offsetof(CzUiWindowDesc, on_load) == 24u, "CzUiWindowDesc.on_load offset mismatch");
_Static_assert(offsetof(CzUiWindowDesc, nodes) == 32u, "CzUiWindowDesc.nodes offset mismatch");
_Static_assert(offsetof(CzUiWindowDesc, node_count) == 40u, "CzUiWindowDesc.node_count offset mismatch");

/* Runtime state (in .bss — zero bytes on disk) */
static HWND g_hwnd;
static const CzUiWindowDesc *g_win;
static RECT g_rects[CZ_UI_MAX_NODES];
static char g_texts[CZ_UI_MAX_NODES][CZ_UI_TEXT_CAP];
static int32_t g_hover_idx;
static int32_t g_press_idx;
static int32_t g_focus_idx;
static int32_t g_checked[CZ_UI_MAX_NODES];
static int32_t g_values[CZ_UI_MAX_NODES];
static int32_t g_scroll[CZ_UI_MAX_NODES];
static int32_t g_drag_slider = -1;
static CzUiCallback g_timer_cb = NULL;
static int32_t g_timer_ms = 250;
static int32_t g_tracking_mouse;

static int32_t cz_split_count(const char *s, char sep) {
    if (!s || !s[0]) return 1;
    int32_t cnt = 1;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] == sep || (sep == '|' && s[i] == '\n')) cnt++;
    }
    return cnt;
}

static int32_t cz_split_slice(const char *s, char sep, int32_t idx, const char **out_p) {
    int32_t cur = 0;
    size_t start = 0, i = 0;
    while (1) {
        char c = s[i];
        int is_sep = (c == sep) || (sep == '|' && c == '\n') || (c == '\0');
        if (is_sep) {
            if (cur == idx) { *out_p = s + start; return (int32_t)(i - start); }
            if (c == '\0') break;
            cur++; start = i + 1u;
        }
        i++;
    }
    *out_p = s; return 0;
}

static int32_t cz_clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void cz_zero_bytes(void *dst, size_t n) {
    volatile unsigned char *p = (volatile unsigned char *)dst;
    for (size_t i = 0; i < n; i++) p[i] = 0;
}

static size_t cz_cstr_len(const char *s) {
    size_t n = 0;
    if (!s) return 0;
    while (s[n] != '\0') n++;
    return n;
}

static void cz_copy_text(char *dst, const char *src, size_t len) {
    if (!dst) return;
    if (!src) { dst[0] = '\0'; return; }
    if (len >= CZ_UI_TEXT_CAP) len = CZ_UI_TEXT_CAP - 1u;
    for (size_t i = 0; i < len; i++) dst[i] = src[i];
    dst[len] = '\0';
}

static int cz_utf8_to_wide(const char *utf8, wchar_t *out, int out_cap) {
    if (!utf8 || utf8[0] == '\0') { out[0] = 0; return 0; }
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, out_cap);
    if (n <= 0) { out[0] = 0; return 0; }
    return n - 1;
}

static int32_t find_node_by_widget_id(int32_t widget_id) {
    if (!g_win) return -1;
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].widget_id == widget_id) return i;
    }
    return -1;
}

/* Exposed to generated Cz-lang Assembly */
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
    return (uint64_t)cz_cstr_len(g_texts[idx]);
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
    if (g_hwnd && g_timer_cb) SetTimer(g_hwnd, 42u, (UINT)g_timer_ms, NULL);
}

void cz_ui_mark_dirty(int32_t widget_id) {
    if (!g_hwnd) return;
    int32_t idx = find_node_by_widget_id(widget_id);
    if (idx >= 0) {
        InvalidateRect(g_hwnd, &g_rects[idx], FALSE);
    } else {
        InvalidateRect(g_hwnd, NULL, FALSE);
    }
}

static int32_t measure_node_height(int32_t idx) {
    const CzUiNodeDesc *n = &g_win->nodes[idx];
    if (n->kind == CZ_UI_LABEL) {
        int32_t fs = n->font_size > 0 ? n->font_size : 14;
        return fs + 12;
    }
    if (n->kind == CZ_UI_BUTTON || n->kind == CZ_UI_INPUT) {
        return 38;
    }
    if (n->kind == CZ_UI_CHECKBOX) {
        return 30;
    }
    if (n->kind == CZ_UI_PROGRESS) return 22;
    if (n->kind == CZ_UI_SLIDER)   return 28;
    if (n->kind == CZ_UI_TEXTAREA) return 68;
    if (n->kind == CZ_UI_TAB)      return 28;
    if (n->kind == CZ_UI_LIST)     return 64;
    if (n->kind == CZ_UI_TABLE)    return 108;
    if (n->kind == CZ_UI_ROW) {
        int32_t max_h = 0;
        for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
            if (g_win->nodes[i].parent_idx != idx) continue;
            int32_t h = measure_node_height(i);
            if (h > max_h) max_h = h;
        }
        return max_h + n->padding * 2;
    }
    /* Column */
    int32_t total = n->padding * 2;
    int32_t ch = 0;
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].parent_idx != idx) continue;
        if (ch > 0) total += n->gap;
        total += measure_node_height(i);
        ch++;
    }
    return total;
}

static void layout_subtree(int32_t idx, RECT box) {
    g_rects[idx] = box;
    const CzUiNodeDesc *n = &g_win->nodes[idx];
    if (n->kind != CZ_UI_COLUMN && n->kind != CZ_UI_ROW) return;

    int32_t pad = n->padding;
    int32_t gap = n->gap;
    int32_t inner_x = box.left + pad;
    int32_t inner_y = box.top + pad;
    int32_t inner_w = (box.right - box.left) - pad * 2;
    int32_t inner_h = (box.bottom - box.top) - pad * 2;
    if (inner_w < 0) inner_w = 0;
    if (inner_h < 0) inner_h = 0;

    int32_t child_count = 0;
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].parent_idx == idx) child_count++;
    }
    if (child_count == 0) return;

    if (n->kind == CZ_UI_COLUMN) {
        int32_t y = inner_y;
        for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
            if (g_win->nodes[i].parent_idx != idx) continue;
            int32_t h = measure_node_height(i);
            RECT cr = { inner_x, y, inner_x + inner_w, y + h };
            layout_subtree(i, cr);
            y += h + gap;
        }
    } else {
        int32_t total_gap = gap * (child_count - 1);
        int32_t cw = (inner_w - total_gap) / child_count;
        if (cw < 20) cw = 20;
        int32_t x = inner_x;
        for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
            if (g_win->nodes[i].parent_idx != idx) continue;
            int32_t h = measure_node_height(i);
            RECT cr = { x, inner_y, x + cw, inner_y + h };
            layout_subtree(i, cr);
            x += cw + gap;
        }
    }
}

static void relayout(HWND hwnd) {
    if (!g_win) return;
    RECT client;
    GetClientRect(hwnd, &client);
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].parent_idx < 0) {
            layout_subtree(i, client);
        }
    }
}

static int32_t is_focusable_kind(int32_t k) {
    return (k == CZ_UI_BUTTON || k == CZ_UI_INPUT || k == CZ_UI_CHECKBOX ||
            k == CZ_UI_SLIDER || k == CZ_UI_TEXTAREA || k == CZ_UI_TAB || k == CZ_UI_LIST || k == CZ_UI_TABLE);
}

static void move_focus(HWND hwnd, int32_t delta) {
    if (!g_win || g_win->node_count <= 0) return;
    int32_t n = g_win->node_count < CZ_UI_MAX_NODES ? g_win->node_count : CZ_UI_MAX_NODES;
    int32_t start = g_focus_idx;
    for (int32_t step = 1; step <= n; step++) {
        int32_t idx = (start + delta * step) % n;
        if (idx < 0) idx += n;
        if (start < 0 && delta > 0) idx = (step - 1) % n;
        if (start < 0 && delta < 0) idx = (n - step) % n;
        if (is_focusable_kind(g_win->nodes[idx].kind)) {
            int32_t old = g_focus_idx;
            g_focus_idx = idx;
            if (old >= 0 && old != idx) InvalidateRect(hwnd, &g_rects[old], FALSE);
            InvalidateRect(hwnd, &g_rects[idx], FALSE);
            return;
        }
    }
}

static void clip_copy_utf8(HWND hwnd, const char *utf8) {
    if (!utf8 || !OpenClipboard(hwnd)) return;
    EmptyClipboard();
    wchar_t tmp[CZ_UI_TEXT_CAP + 2];
    int wlen = cz_utf8_to_wide(utf8, tmp, CZ_UI_TEXT_CAP);
    size_t bytes = ((size_t)wlen + 1u) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        wchar_t *dst = (wchar_t *)GlobalLock(mem);
        if (dst) {
            for (int i = 0; i <= wlen; i++) dst[i] = tmp[i];
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

static void clip_paste_utf8(HWND hwnd, char *dst, int allow_newline) {
    if (!dst || !OpenClipboard(hwnd)) return;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t *ws = (const wchar_t *)GlobalLock(h);
        if (ws) {
            char tmp[CZ_UI_TEXT_CAP];
            int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, tmp, CZ_UI_TEXT_CAP, NULL, NULL);
            GlobalUnlock(h);
            if (n > 1) {
                size_t len = cz_cstr_len(dst);
                for (int i = 0; i < n - 1 && len + 1u < CZ_UI_TEXT_CAP; i++) {
                    char c = tmp[i];
                    if (c == '\r') continue;
                    if (c == '\n' && !allow_newline) continue;
                    dst[len++] = c;
                }
                dst[len] = '\0';
            }
        }
    }
    CloseClipboard();
}

static int32_t hit_test_interactive(int x, int y) {
    if (!g_win) return -1;
    POINT pt = { x, y };
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (is_focusable_kind(g_win->nodes[i].kind) && PtInRect(&g_rects[i], pt)) {
            return i;
        }
    }
    return -1;
}

static void paint_ui(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT client;
    GetClientRect(hwnd, &client);
    int cw = client.right - client.left;
    int ch = client.bottom - client.top;
    if (cw <= 0 || ch <= 0) { EndPaint(hwnd, &ps); return; }

    /* Offscreen double buffer prevents flicker on resize, typing, and timers. */
    HDC memdc = CreateCompatibleDC(hdc);
    HBITMAP membmp = memdc ? CreateCompatibleBitmap(hdc, cw, ch) : NULL;
    HBITMAP oldbmp = (memdc && membmp) ? (HBITMAP)SelectObject(memdc, membmp) : NULL;
    HDC dst = (memdc && membmp) ? memdc : hdc;

    int dark = g_win && g_win->dark_theme;
    uint32_t bg_rgb     = dark ? CZ_UI_BG_DARK      : CZ_UI_BG_LIGHT;
    uint32_t fg_rgb     = dark ? CZ_UI_FG_DARK      : CZ_UI_FG_LIGHT;
    uint32_t btn_rgb    = dark ? CZ_UI_BTN_BG_DARK  : CZ_UI_BTN_BG_LIGHT;
    uint32_t btnhv_rgb  = dark ? CZ_UI_BTN_HV_DARK  : CZ_UI_BTN_HV_LIGHT;
    uint32_t inp_rgb    = dark ? CZ_UI_INP_BG_DARK  : CZ_UI_INP_BG_LIGHT;
    uint32_t border_rgb = dark ? CZ_UI_BORDER_DARK  : CZ_UI_BORDER_LIGHT;
    uint32_t tabact_rgb = dark ? CZ_UI_TAB_ACT_DARK : CZ_UI_TAB_ACT_LIGHT;
    uint32_t tabidl_rgb = dark ? CZ_UI_BTN_BG_DARK  : CZ_UI_TAB_IDLE_LIGHT;
    uint32_t acc_rgb    = CZ_UI_ACCENT;

    int dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    if (dpi_y <= 0) dpi_y = 96;
    float dscale = (float)dpi_y / 96.0f;
    wchar_t wbuf[CZ_UI_TEXT_CAP + 2];

    if (g_win && cz_gdip_init(&g_gdip)) {
        void *gr = cz_gdip_begin(&g_gdip, dst);
        if (gr) {
            g_gdip.clear(gr, CZ_UI_ARGB(bg_rgb));
            for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
                const CzUiNodeDesc *n = &g_win->nodes[i];
                RECT r = g_rects[i];
                float x = (float)r.left, y = (float)r.top;
                float w = (float)(r.right - r.left), h = (float)(r.bottom - r.top);
                if (w <= 0.0f || h <= 0.0f) continue;

                if (n->kind == CZ_UI_LABEL) {
                    float fs = (float)(n->font_size > 0 ? n->font_size : 14) * dscale * (96.0f / 72.0f) * 0.78f;
                    uint32_t tc = (n->color_rgb != 0xFFFFFFFFu) ? (n->color_rgb & 0xFFFFFFu) : fg_rgb;
                    int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
                    cz_gdip_text(&g_gdip, gr, wbuf, wlen, x, y, w, h, fs, n->font_bold, CZ_UI_ARGB(tc), 0);
                } else if (n->kind == CZ_UI_BUTTON) {
                    uint32_t fill = (i == g_press_idx) ? acc_rgb : ((i == g_hover_idx) ? btnhv_rgb : btn_rgb);
                    uint32_t tc   = (i == g_press_idx) ? CZ_UI_ACCENT_TEXT : fg_rgb;
                    uint32_t brd  = (i == g_press_idx || i == g_focus_idx) ? acc_rgb : border_rgb;
                    float bw      = (i == g_focus_idx) ? 2.0f : 1.0f;
                    cz_gdip_round_rect(&g_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)CZ_UI_RADIUS_BTN,
                                       CZ_UI_ARGB(fill), CZ_UI_ARGB(brd), bw);
                    int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
                    cz_gdip_text(&g_gdip, gr, wbuf, wlen, x + 4.0f, y, w - 8.0f, h, (float)CZ_UI_FONT_BASE * dscale, 1, CZ_UI_ARGB(tc), 1);
                } else if (n->kind == CZ_UI_INPUT) {
                    uint32_t brd = (i == g_focus_idx) ? acc_rgb : border_rgb;
                    float bw = (i == g_focus_idx) ? 2.0f : 1.0f;
                    cz_gdip_round_rect(&g_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)CZ_UI_RADIUS_INPUT,
                                       CZ_UI_ARGB(inp_rgb), CZ_UI_ARGB(brd), bw);
                    int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
                    if (i == g_focus_idx && wlen < CZ_UI_TEXT_CAP) { wbuf[wlen++] = L'|'; wbuf[wlen] = 0; }
                    cz_gdip_text(&g_gdip, gr, wbuf, wlen, x + 9.0f, y, w - 18.0f, h, (float)CZ_UI_FONT_BASE * dscale, 0, CZ_UI_ARGB(fg_rgb), 0);
                } else if (n->kind == CZ_UI_CHECKBOX) {
                    float cy = y + h * 0.5f;
                    uint32_t cfill = g_checked[i] ? acc_rgb : (dark ? btn_rgb : CZ_UI_INP_BG_LIGHT);
                    uint32_t cbrd  = (g_checked[i] || i == g_focus_idx) ? acc_rgb : border_rgb;
                    cz_gdip_round_rect(&g_gdip, gr, x + 2.0f, cy - 9.0f, 18.0f, 18.0f, (float)CZ_UI_RADIUS_CHECK,
                                       CZ_UI_ARGB(cfill), CZ_UI_ARGB(cbrd), (i == g_focus_idx) ? 2.0f : 1.0f);
                    if (g_checked[i]) cz_gdip_checkmark(&g_gdip, gr, x + 2.0f, cy - 9.0f, CZ_UI_ARGB(CZ_UI_ACCENT_TEXT));
                    int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
                    cz_gdip_text(&g_gdip, gr, wbuf, wlen, x + 28.0f, y, w - 28.0f, h, (float)CZ_UI_FONT_BASE * dscale, 0, CZ_UI_ARGB(fg_rgb), 0);
                } else if (n->kind == CZ_UI_PROGRESS) {
                    int32_t pct = cz_clamp_i32(g_values[i], 0, 100);
                    cz_gdip_round_rect(&g_gdip, gr, x + 0.5f, y + 3.5f, w - 1.0f, h - 7.0f, (float)CZ_UI_RADIUS_PROG,
                                       CZ_UI_ARGB(btn_rgb), CZ_UI_ARGB(border_rgb), 1.0f);
                    float fw = ((w - 5.0f) * (float)pct) / 100.0f;
                    if (fw > 2.0f) {
                        cz_gdip_round_rect(&g_gdip, gr, x + 2.5f, y + 5.5f, fw, h - 11.0f, 3.0f,
                                           CZ_UI_ARGB(acc_rgb), 0u, 0.0f);
                    }
                } else if (n->kind == CZ_UI_SLIDER) {
                    int32_t pct = cz_clamp_i32(g_values[i], 0, 100);
                    float cy = y + h * 0.5f;
                    float tw = (w > 14.0f) ? (w - 14.0f) : w;
                    float kx = x + 7.0f + (tw * (float)pct) / 100.0f;
                    cz_gdip_round_rect(&g_gdip, gr, x + 7.0f, cy - 3.0f, tw, 6.0f, 3.0f,
                                       CZ_UI_ARGB(dark ? btnhv_rgb : btn_rgb), 0u, 0.0f);
                    if (kx > x + 7.0f) {
                        cz_gdip_round_rect(&g_gdip, gr, x + 7.0f, cy - 3.0f, kx - (x + 7.0f), 6.0f, 3.0f,
                                           CZ_UI_ARGB(acc_rgb), 0u, 0.0f);
                    }
                    cz_gdip_circle(&g_gdip, gr, kx, cy, 7.0f, CZ_UI_ARGB(CZ_UI_ACCENT_TEXT), CZ_UI_ARGB(acc_rgb), (i == g_focus_idx) ? 3.0f : 2.0f);
                } else if (n->kind == CZ_UI_TEXTAREA || n->kind == CZ_UI_LIST || n->kind == CZ_UI_TABLE) {
                    uint32_t brd = (i == g_focus_idx) ? acc_rgb : border_rgb;
                    cz_gdip_round_rect(&g_gdip, gr, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)CZ_UI_RADIUS_AREA,
                                       CZ_UI_ARGB(inp_rgb), CZ_UI_ARGB(brd), (i == g_focus_idx) ? 2.0f : 1.0f);
                    if (n->kind == CZ_UI_TABLE) {
                        int32_t rcnt = cz_split_count(g_texts[i], '\n');
                        int32_t sel = cz_clamp_i32(g_values[i], 0, rcnt > 1 ? rcnt - 2 : 0);
                        float rh = (float)CZ_UI_LIST_ROW_H;
                        int32_t body_cnt = rcnt > 1 ? rcnt - 1 : 0;
                        int32_t vis = (int32_t)((h - rh - 6.0f) / rh);
                        if (vis < 1) vis = 1;
                        int32_t max_sc = body_cnt > vis ? body_cnt - vis : 0;
                        g_scroll[i] = cz_clamp_i32(g_scroll[i], 0, max_sc);
                        const char *hdr_p = NULL;
                        int32_t hdr_l = cz_split_slice(g_texts[i], '\n', 0, &hdr_p);
                        static char hdr_buf[CZ_UI_TEXT_CAP];
                        static char rbuf[CZ_UI_TEXT_CAP];
                        static char cell[CZ_UI_TEXT_CAP];
                        cz_copy_text(hdr_buf, hdr_p, (size_t)hdr_l);
                        int32_t cols = cz_split_count(hdr_buf, '|');
                        if (cols < 1) cols = 1;
                        float inner_w = w - (max_sc > 0 ? 12.0f : 4.0f);
                        float cw_col = inner_w / (float)cols;
                        cz_gdip_fill_rect(&g_gdip, gr, x + 2.0f, y + 2.0f, inner_w, rh, CZ_UI_ARGB(dark ? btnhv_rgb : btn_rgb));
                        for (int32_t ci = 0; ci < cols; ci++) {
                            const char *cp = NULL;
                            int32_t cl = cz_split_slice(hdr_buf, '|', ci, &cp);
                            cz_copy_text(cell, cp, (size_t)cl);
                            int wlen = cz_utf8_to_wide(cell, wbuf, CZ_UI_TEXT_CAP);
                            cz_gdip_text(&g_gdip, gr, wbuf, wlen, x + 6.0f + (float)ci * cw_col, y + 2.0f, cw_col - 8.0f, rh, 11.5f * dscale, 1, CZ_UI_ARGB(fg_rgb), 0);
                            if (ci > 0) cz_gdip_fill_rect(&g_gdip, gr, x + 2.0f + (float)ci * cw_col, y + 2.0f, 1.0f, h - 4.0f, CZ_UI_ARGB(border_rgb));
                        }
                        for (int32_t ri = 0; ri < vis && (1 + g_scroll[i] + ri) < rcnt; ri++) {
                            int32_t row_idx = g_scroll[i] + ri;
                            float ry = y + 2.0f + rh * (float)(ri + 1);
                            if (ry + 4.0f >= y + h) break;
                            float rlh = (ry + rh > y + h - 2.0f) ? ((y + h - 2.0f) - ry) : rh;
                            uint32_t tc = fg_rgb;
                            if (row_idx == sel) {
                                cz_gdip_fill_rect(&g_gdip, gr, x + 2.0f, ry, inner_w, rlh, CZ_UI_ARGB(acc_rgb));
                                tc = CZ_UI_ACCENT_TEXT;
                            } else if ((row_idx & 1) == 1) {
                                cz_gdip_fill_rect(&g_gdip, gr, x + 2.0f, ry, inner_w, rlh, CZ_UI_ARGB(dark ? 0x162033u : 0xF1F5F9u));
                            }
                            const char *rp = NULL;
                            int32_t rl = cz_split_slice(g_texts[i], '\n', 1 + row_idx, &rp);
                            cz_copy_text(rbuf, rp, (size_t)rl);
                            for (int32_t ci = 0; ci < cols; ci++) {
                                const char *cp = NULL;
                                int32_t cl = cz_split_slice(rbuf, '|', ci, &cp);
                                cz_copy_text(cell, cp, (size_t)cl);
                                int wlen = cz_utf8_to_wide(cell, wbuf, CZ_UI_TEXT_CAP);
                                cz_gdip_text(&g_gdip, gr, wbuf, wlen, x + 6.0f + (float)ci * cw_col, ry, cw_col - 8.0f, rlh, 11.5f * dscale, 0, CZ_UI_ARGB(tc), 0);
                            }
                        }
                        if (max_sc > 0) {
                            float track_h = h - rh - 8.0f;
                            float thumb_h = (track_h * (float)vis) / (float)body_cnt;
                            if (thumb_h < 14.0f) thumb_h = 14.0f;
                            float thumb_y = y + rh + 4.0f + ((track_h - thumb_h) * (float)g_scroll[i]) / (float)max_sc;
                            cz_gdip_round_rect(&g_gdip, gr, x + w - 7.0f, thumb_y, 4.0f, thumb_h, 2.0f,
                                               CZ_UI_ARGB(border_rgb), 0u, 0.0f);
                        }
                    } else if (n->kind == CZ_UI_LIST) {
                        int32_t cnt = cz_split_count(g_texts[i], '|');
                        int32_t sel = cz_clamp_i32(g_values[i], 0, cnt > 0 ? cnt - 1 : 0);
                        float rh = (float)CZ_UI_LIST_ROW_H;
                        int32_t vis = (int32_t)((h - 6.0f) / rh);
                        if (vis < 1) vis = 1;
                        int32_t max_sc = cnt > vis ? cnt - vis : 0;
                        g_scroll[i] = cz_clamp_i32(g_scroll[i], 0, max_sc);
                        int32_t first = g_scroll[i];
                        for (int32_t li = first; li < cnt && y + 3.0f + (float)(li - first) * rh < y + h - 3.0f; li++) {
                            float ly = y + 3.0f + (float)(li - first) * rh;
                            float lh = rh; if (ly + lh > y + h - 2.0f) lh = (y + h - 2.0f) - ly;
                            uint32_t tc = fg_rgb;
                            if (li == sel) {
                                cz_gdip_round_rect(&g_gdip, gr, x + 3.0f, ly, w - (max_sc > 0 ? 12.0f : 6.0f), lh, 3.0f,
                                                   CZ_UI_ARGB(acc_rgb), 0u, 0.0f);
                                tc = CZ_UI_ACCENT_TEXT;
                            }
                            const char *sp = NULL; int32_t sl = cz_split_slice(g_texts[i], '|', li, &sp);
                            char tmp[CZ_UI_TEXT_CAP]; cz_copy_text(tmp, sp, (size_t)sl);
                            int wlen = cz_utf8_to_wide(tmp, wbuf, CZ_UI_TEXT_CAP);
                            cz_gdip_text(&g_gdip, gr, wbuf, wlen, x + 10.0f, ly, w - (max_sc > 0 ? 26.0f : 20.0f), lh, 12.0f * dscale, 0, CZ_UI_ARGB(tc), 0);
                        }
                        if (max_sc > 0) {
                            float track_h = h - 8.0f;
                            float thumb_h = (track_h * (float)vis) / (float)cnt;
                            if (thumb_h < 14.0f) thumb_h = 14.0f;
                            float thumb_y = y + 4.0f + ((track_h - thumb_h) * (float)first) / (float)max_sc;
                            cz_gdip_round_rect(&g_gdip, gr, x + w - 7.0f, thumb_y, 4.0f, thumb_h, 2.0f,
                                               CZ_UI_ARGB(border_rgb), 0u, 0.0f);
                        }
                    } else {
                        int32_t lcnt = cz_split_count(g_texts[i], '\n');
                        int32_t line_h = (int32_t)(16.0f * dscale);
                        if (line_h < 14) line_h = 14;
                        int32_t vis = (int32_t)((h - 10.0f) / (float)line_h);
                        if (vis < 1) vis = 1;
                        int32_t max_sc = lcnt > vis ? lcnt - vis : 0;
                        g_scroll[i] = cz_clamp_i32(g_scroll[i], 0, max_sc);
                        const char *disp = g_texts[i];
                        if (g_scroll[i] > 0) {
                            int32_t skip = g_scroll[i];
                            while (*disp && skip > 0) { if (*disp == '\n') skip--; disp++; }
                        }
                        int wlen = cz_utf8_to_wide(disp, wbuf, CZ_UI_TEXT_CAP);
                        cz_gdip_text(&g_gdip, gr, wbuf, wlen, x + 8.0f, y + 6.0f, w - (max_sc > 0 ? 22.0f : 16.0f), h - 10.0f, 12.0f * dscale, 0, CZ_UI_ARGB(fg_rgb), 2);
                        if (max_sc > 0) {
                            float track_h = h - 8.0f;
                            float thumb_h = (track_h * (float)vis) / (float)lcnt;
                            if (thumb_h < 14.0f) thumb_h = 14.0f;
                            float thumb_y = y + 4.0f + ((track_h - thumb_h) * (float)g_scroll[i]) / (float)max_sc;
                            cz_gdip_round_rect(&g_gdip, gr, x + w - 7.0f, thumb_y, 4.0f, thumb_h, 2.0f,
                                               CZ_UI_ARGB(border_rgb), 0u, 0.0f);
                        }
                    }
                } else if (n->kind == CZ_UI_TAB) {
                    int32_t cnt = cz_split_count(g_texts[i], '|');
                    int32_t sel = cz_clamp_i32(g_values[i], 0, cnt > 0 ? cnt - 1 : 0);
                    float tw = w / (float)(cnt > 0 ? cnt : 1);
                    for (int32_t ti = 0; ti < cnt; ti++) {
                        float tx = x + (float)ti * tw;
                        float cw_t = (ti == cnt - 1) ? ((x + w) - tx) : tw;
                        uint32_t tf = (ti == sel) ? tabact_rgb : tabidl_rgb;
                        cz_gdip_fill_rect(&g_gdip, gr, tx, y, cw_t, h, CZ_UI_ARGB(tf));
                        if (ti == sel) cz_gdip_fill_rect(&g_gdip, gr, tx, y + h - 2.5f, cw_t, 2.5f, CZ_UI_ARGB(acc_rgb));
                        const char *sp = NULL; int32_t sl = cz_split_slice(g_texts[i], '|', ti, &sp);
                        char tmp[CZ_UI_TEXT_CAP]; cz_copy_text(tmp, sp, (size_t)sl);
                        int wlen = cz_utf8_to_wide(tmp, wbuf, CZ_UI_TEXT_CAP);
                        cz_gdip_text(&g_gdip, gr, wbuf, wlen, tx + 4.0f, y, cw_t - 8.0f, h, 12.0f * dscale, (ti == sel), CZ_UI_ARGB(fg_rgb), 1);
                    }
                }
            }
            g_gdip.delete_graphics(gr);
            if (memdc && membmp) {
                BitBlt(hdc, 0, 0, cw, ch, memdc, 0, 0, SRCCOPY);
                SelectObject(memdc, oldbmp); DeleteObject(membmp); DeleteDC(memdc);
            }
            EndPaint(hwnd, &ps);
            return;
        }
    }

    /* Classic GDI fallback (only if gdiplus.dll unavailable) */
    HBRUSH fb = CreateSolidBrush(CZ_UI_CREF(bg_rgb));
    FillRect(dst, &client, fb);
    DeleteObject(fb);
    if (memdc && membmp) {
        BitBlt(hdc, 0, 0, cw, ch, memdc, 0, 0, SRCCOPY);
        SelectObject(memdc, oldbmp); DeleteObject(membmp); DeleteDC(memdc);
    }
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK cz_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            relayout(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;

        case WM_PAINT:
            paint_ui(hwnd);
            return 0;

        case WM_ERASEBKGND:
            return 1; /* handled in WM_PAINT to avoid flicker */

        case WM_TIMER:
            if (wp == 42u && g_timer_cb) g_timer_cb();
            return 0;

        case WM_MOUSEMOVE: {
            int x = (int)(short)LOWORD(lp);
            int y = (int)(short)HIWORD(lp);
            if (g_drag_slider >= 0 && g_win) {
                RECT r = g_rects[g_drag_slider];
                int32_t tw = (r.right - r.left) - 12;
                int32_t pct = tw > 0 ? cz_clamp_i32(((x - (r.left + 6)) * 100) / tw, 0, 100) : 0;
                g_values[g_drag_slider] = pct;
                InvalidateRect(hwnd, &g_rects[g_drag_slider], FALSE);
                return 0;
            }
            if (!g_tracking_mouse) {
                TRACKMOUSEEVENT tme;
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                tme.dwHoverTime = 0;
                TrackMouseEvent(&tme);
                g_tracking_mouse = 1;
            }
            int32_t hit = hit_test_interactive(x, y);
            if (hit != g_hover_idx) {
                int32_t old = g_hover_idx;
                g_hover_idx = hit;
                if (old >= 0) InvalidateRect(hwnd, &g_rects[old], FALSE);
                if (hit >= 0) InvalidateRect(hwnd, &g_rects[hit], FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g_tracking_mouse = 0;
            if (g_hover_idx >= 0) {
                int32_t old = g_hover_idx;
                g_hover_idx = -1;
                InvalidateRect(hwnd, &g_rects[old], FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            int x = (int)(short)LOWORD(lp);
            int y = (int)(short)HIWORD(lp);
            int32_t hit = hit_test_interactive(x, y);
            int32_t old_focus = g_focus_idx;
            g_focus_idx = (hit >= 0 && (g_win->nodes[hit].kind == CZ_UI_INPUT ||
                                        g_win->nodes[hit].kind == CZ_UI_TEXTAREA ||
                                        g_win->nodes[hit].kind == CZ_UI_LIST ||
                                        g_win->nodes[hit].kind == CZ_UI_TABLE)) ? hit : -1;
            if (old_focus != g_focus_idx) {
                if (old_focus >= 0) InvalidateRect(hwnd, &g_rects[old_focus], FALSE);
                if (g_focus_idx >= 0) InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
            }
            if (hit >= 0) {
                int32_t k = g_win->nodes[hit].kind;
                if (k == CZ_UI_SLIDER) {
                    g_drag_slider = hit; SetCapture(hwnd);
                    RECT r = g_rects[hit];
                    int32_t tw = (r.right - r.left) - 12;
                    g_values[hit] = tw > 0 ? cz_clamp_i32(((x - (r.left + 6)) * 100) / tw, 0, 100) : 0;
                    InvalidateRect(hwnd, &g_rects[hit], FALSE);
                } else if (k == CZ_UI_TAB) {
                    int32_t cnt = cz_split_count(g_texts[hit], '|');
                    int32_t w = g_rects[hit].right - g_rects[hit].left;
                    if (w > 0 && cnt > 0) g_values[hit] = cz_clamp_i32(((x - g_rects[hit].left) * cnt) / w, 0, cnt - 1);
                    InvalidateRect(hwnd, &g_rects[hit], FALSE);
                    if (g_win->nodes[hit].on_click) g_win->nodes[hit].on_click();
                } else if (k == CZ_UI_TABLE) {
                    int32_t rcnt = cz_split_count(g_texts[hit], '\n');
                    int32_t body_cnt = rcnt > 1 ? rcnt - 1 : 0;
                    int32_t ri = g_scroll[hit] + (y - g_rects[hit].top - 2 - CZ_UI_LIST_ROW_H) / CZ_UI_LIST_ROW_H;
                    if (y > g_rects[hit].top + 2 + CZ_UI_LIST_ROW_H && body_cnt > 0) {
                        g_values[hit] = cz_clamp_i32(ri, 0, body_cnt - 1);
                        InvalidateRect(hwnd, &g_rects[hit], FALSE);
                        if (g_win->nodes[hit].on_click) g_win->nodes[hit].on_click();
                    }
                } else if (k == CZ_UI_LIST) {
                    int32_t cnt = cz_split_count(g_texts[hit], '|');
                    int32_t li = g_scroll[hit] + (y - g_rects[hit].top - 3) / CZ_UI_LIST_ROW_H;
                    g_values[hit] = cz_clamp_i32(li, 0, cnt > 0 ? cnt - 1 : 0);
                    InvalidateRect(hwnd, &g_rects[hit], FALSE);
                    if (g_win->nodes[hit].on_click) g_win->nodes[hit].on_click();
                } else if (k == CZ_UI_BUTTON || k == CZ_UI_CHECKBOX) {
                    g_press_idx = hit;
                    SetCapture(hwnd);
                    InvalidateRect(hwnd, &g_rects[hit], FALSE);
                }
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            int x = (int)(short)LOWORD(lp);
            int y = (int)(short)HIWORD(lp);
            if (g_drag_slider >= 0) {
                int32_t sidx = g_drag_slider; g_drag_slider = -1; ReleaseCapture();
                InvalidateRect(hwnd, &g_rects[sidx], FALSE);
                if (g_win && g_win->nodes[sidx].on_click) g_win->nodes[sidx].on_click();
                return 0;
            }
            int32_t pressed = g_press_idx;
            g_press_idx = -1;
            ReleaseCapture();
            if (pressed >= 0) {
                InvalidateRect(hwnd, &g_rects[pressed], FALSE);
                int32_t hit = hit_test_interactive(x, y);
                if (hit == pressed) {
                    if (g_win->nodes[pressed].kind == CZ_UI_CHECKBOX) {
                        g_checked[pressed] = g_checked[pressed] ? 0 : 1;
                        InvalidateRect(hwnd, &g_rects[pressed], FALSE);
                    }
                    if (g_win->nodes[pressed].on_click) {
                        g_win->nodes[pressed].on_click();
                    }
                }
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (!g_win) return 0;
            int32_t target = (g_hover_idx >= 0 && (g_win->nodes[g_hover_idx].kind == CZ_UI_LIST ||
                                                   g_win->nodes[g_hover_idx].kind == CZ_UI_TABLE ||
                                                   g_win->nodes[g_hover_idx].kind == CZ_UI_TEXTAREA))
                ? g_hover_idx : g_focus_idx;
            if (target >= 0 && (g_win->nodes[target].kind == CZ_UI_LIST ||
                                g_win->nodes[target].kind == CZ_UI_TABLE ||
                                g_win->nodes[target].kind == CZ_UI_TEXTAREA)) {
                int delta = (short)HIWORD(wp);
                g_scroll[target] += (delta > 0) ? -1 : 1;
                if (g_scroll[target] < 0) g_scroll[target] = 0;
                InvalidateRect(hwnd, &g_rects[target], FALSE);
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (!g_win) return 0;
            int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wp == VK_TAB) {
                move_focus(hwnd, shift ? -1 : 1);
                return 0;
            }
            if (g_focus_idx < 0) return 0;
            int32_t fk = g_win->nodes[g_focus_idx].kind;
            if ((fk == CZ_UI_INPUT || fk == CZ_UI_TEXTAREA) && ctrl) {
                if (wp == 'C') { clip_copy_utf8(hwnd, g_texts[g_focus_idx]); return 0; }
                if (wp == 'X') {
                    clip_copy_utf8(hwnd, g_texts[g_focus_idx]);
                    g_texts[g_focus_idx][0] = '\0';
                    InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                    return 0;
                }
                if (wp == 'V') {
                    clip_paste_utf8(hwnd, g_texts[g_focus_idx], fk == CZ_UI_TEXTAREA);
                    InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                    return 0;
                }
                if (wp == VK_BACK) {
                    g_texts[g_focus_idx][0] = '\0';
                    InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                    return 0;
                }
            } else if (fk == CZ_UI_BUTTON && (wp == VK_RETURN || wp == VK_SPACE)) {
                if (g_win->nodes[g_focus_idx].on_click) g_win->nodes[g_focus_idx].on_click();
            } else if (fk == CZ_UI_CHECKBOX && (wp == VK_RETURN || wp == VK_SPACE)) {
                g_checked[g_focus_idx] = g_checked[g_focus_idx] ? 0 : 1;
                InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                if (g_win->nodes[g_focus_idx].on_click) g_win->nodes[g_focus_idx].on_click();
            } else if (fk == CZ_UI_SLIDER && (wp == VK_LEFT || wp == VK_RIGHT)) {
                int32_t nv = g_values[g_focus_idx] + (wp == VK_RIGHT ? 5 : -5);
                g_values[g_focus_idx] = cz_clamp_i32(nv, 0, 100);
                InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                if (g_win->nodes[g_focus_idx].on_click) g_win->nodes[g_focus_idx].on_click();
            } else if (fk == CZ_UI_TAB && (wp == VK_LEFT || wp == VK_RIGHT)) {
                int32_t cnt = cz_split_count(g_texts[g_focus_idx], '|');
                int32_t nv = g_values[g_focus_idx] + (wp == VK_RIGHT ? 1 : -1);
                g_values[g_focus_idx] = cz_clamp_i32(nv, 0, cnt > 0 ? cnt - 1 : 0);
                InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                if (g_win->nodes[g_focus_idx].on_click) g_win->nodes[g_focus_idx].on_click();
            } else if (fk == CZ_UI_LIST || fk == CZ_UI_TABLE) {
                int32_t cnt = (fk == CZ_UI_TABLE)
                    ? (cz_split_count(g_texts[g_focus_idx], '\n') > 1 ? cz_split_count(g_texts[g_focus_idx], '\n') - 1 : 0)
                    : cz_split_count(g_texts[g_focus_idx], '|');
                if (wp == VK_UP && g_values[g_focus_idx] > 0) g_values[g_focus_idx]--;
                else if (wp == VK_DOWN && g_values[g_focus_idx] + 1 < cnt) g_values[g_focus_idx]++;
                else return 0;
                if (g_values[g_focus_idx] < g_scroll[g_focus_idx]) g_scroll[g_focus_idx] = g_values[g_focus_idx];
                int32_t hdr_off = (fk == CZ_UI_TABLE) ? CZ_UI_LIST_ROW_H : 0;
                int32_t vis = (g_rects[g_focus_idx].bottom - g_rects[g_focus_idx].top - 6 - hdr_off) / CZ_UI_LIST_ROW_H;
                if (vis < 1) vis = 1;
                if (g_values[g_focus_idx] >= g_scroll[g_focus_idx] + vis) g_scroll[g_focus_idx] = g_values[g_focus_idx] - vis + 1;
                InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                if (g_win->nodes[g_focus_idx].on_click) g_win->nodes[g_focus_idx].on_click();
            }
            return 0;
        }

        case WM_CHAR: {
            if (g_focus_idx >= 0 && g_win &&
                (g_win->nodes[g_focus_idx].kind == CZ_UI_INPUT || g_win->nodes[g_focus_idx].kind == CZ_UI_TEXTAREA)) {
                char *buf = g_texts[g_focus_idx];
                size_t len = cz_cstr_len(buf);
                unsigned int ch = (unsigned int)wp;
                if (ch == 1u || ch == 3u || ch == 22u || ch == 24u || ch == 9u || ch == 127u) return 0;
                if (ch == 8u) {
                    while (len > 0 && (((unsigned char)buf[len - 1u]) & 0xC0u) == 0x80u) len--;
                    if (len > 0) len--;
                    buf[len] = '\0';
                    InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                } else if (ch == 13u && g_win->nodes[g_focus_idx].kind == CZ_UI_TEXTAREA && len + 1u < CZ_UI_TEXT_CAP) {
                    buf[len++] = '\n'; buf[len] = '\0';
                    InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                } else if (ch >= 32u && ch < 127u && len + 1u < CZ_UI_TEXT_CAP) {
                    buf[len++] = (char)ch;
                    buf[len] = '\0';
                    InvalidateRect(hwnd, &g_rects[g_focus_idx], FALSE);
                }
            }
            return 0;
        }

        case WM_CLOSE:
            if (g_win && !(cz_win_effective_flags(g_win->win_flags) & CZ_WF_CLOSE)) return 0;
            break;

        case WM_DESTROY:
            if (g_timer_cb) KillTimer(hwnd, 42u);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static const uint8_t CZ_ICON_C[7] = { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E };
static const uint8_t CZ_ICON_Z[7] = { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F };

static HICON cz_make_default_icon(void) {
    BITMAPINFO bi;
    cz_zero_bytes(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 32;
    bi.bmiHeader.biHeight = -32;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    uint32_t *bits = NULL;
    HBITMAP hcol = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (!hcol || !bits) {
        if (hcol) DeleteObject(hcol);
        return NULL;
    }
    static uint8_t mask_bits[32 * 4];
    for (int y = 0; y < 32; y++) {
        uint32_t m = 0u;
        for (int x = 0; x < 32; x++) {
            int dx = (x < 7) ? (7 - x) : (x > 24 ? x - 24 : 0);
            int dy = (y < 7) ? (7 - y) : (y > 24 ? y - 24 : 0);
            int d2 = dx * dx + dy * dy;
            if (d2 > 49) {
                bits[y * 32 + x] = 0x00000000u;
                m |= (1u << (31 - x));
                continue;
            }
            uint32_t r = (uint32_t)(37 + (15 - 37) * y / 31);
            uint32_t g = (uint32_t)(99 + (23 - 99) * y / 31);
            uint32_t b = (uint32_t)(235 + (42 - 235) * y / 31);
            if (d2 >= 36) { r = 96u; g = 165u; b = 250u; }
            uint32_t px = 0xFF000000u | (r << 16) | (g << 8) | b;
            if (y >= 9 && y < 23) {
                int gy = (y - 9) / 2;
                if (x >= 5 && x < 15 && ((CZ_ICON_C[gy] >> (4 - ((x - 5) / 2))) & 1u)) px = 0xFFFFFFFFu;
                else if (x >= 17 && x < 27 && ((CZ_ICON_Z[gy] >> (4 - ((x - 17) / 2))) & 1u)) px = 0xFFFFFFFFu;
            }
            bits[y * 32 + x] = px;
        }
        mask_bits[y * 4 + 0] = (uint8_t)((m >> 24) & 0xFFu);
        mask_bits[y * 4 + 1] = (uint8_t)((m >> 16) & 0xFFu);
        mask_bits[y * 4 + 2] = (uint8_t)((m >> 8) & 0xFFu);
        mask_bits[y * 4 + 3] = (uint8_t)(m & 0xFFu);
    }
    HBITMAP hmsk = CreateBitmap(32, 32, 1, 1, mask_bits);
    ICONINFO ii;
    ii.fIcon = TRUE; ii.xHotspot = 0; ii.yHotspot = 0;
    ii.hbmMask = hmsk; ii.hbmColor = hcol;
    HICON hi = hmsk ? CreateIconIndirect(&ii) : NULL;
    if (hmsk) DeleteObject(hmsk);
    DeleteObject(hcol);
    return hi;
}

static HICON cz_load_app_icon(HINSTANCE hinst, int sz) {
    HICON hi = (HICON)LoadImageW(hinst, MAKEINTRESOURCEW(1), IMAGE_ICON, sz, sz, LR_DEFAULTCOLOR);
    if (hi) return hi;
    return cz_make_default_icon();
}

int32_t cz_ui_run(const CzUiWindowDesc *desc) {
    if (!desc) return 1;
    g_win = desc;
    g_hover_idx = -1;
    g_press_idx = -1;
    g_focus_idx = -1;
    g_tracking_mouse = 0;
    cz_zero_bytes(g_checked, sizeof(g_checked));
    cz_zero_bytes(g_scroll, sizeof(g_scroll));

    for (int32_t i = 0; i < desc->node_count && i < CZ_UI_MAX_NODES; i++) {
        const char *init = desc->nodes[i].text_utf8;
        cz_copy_text(g_texts[i], init, cz_cstr_len(init));
        int32_t k = desc->nodes[i].kind;
        g_values[i] = (k == CZ_UI_PROGRESS || k == CZ_UI_SLIDER || k == CZ_UI_TAB || k == CZ_UI_LIST)
            ? desc->nodes[i].font_size : 0;
    }

    cz_dpi_enable_win7();
    HINSTANCE hinst = GetModuleHandleW(NULL);
    HICON icon_big = cz_load_app_icon(hinst, 32);
    HICON icon_sm  = cz_load_app_icon(hinst, 16);
    WNDCLASSEXW wc;
    cz_zero_bytes(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    unsigned int win_style = WS_OVERLAPPEDWINDOW, win_exstyle = 0u, win_cls_extra = 0u;
    cz_win_to_win32_styles(desc->win_flags, &win_style, &win_exstyle, &win_cls_extra);
    wc.style = CS_HREDRAW | CS_VREDRAW | win_cls_extra;
    wc.lpfnWndProc = cz_wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = icon_big;
    wc.hIconSm = icon_sm;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"CzLangNativeWindow";
    RegisterClassExW(&wc);

    wchar_t wtitle[CZ_UI_TEXT_CAP];
    cz_utf8_to_wide(desc->title_utf8 ? desc->title_utf8 : "Cz-lang", wtitle, CZ_UI_TEXT_CAP);

    int32_t w = desc->width > 100 ? desc->width : 400;
    int32_t h = desc->height > 80 ? desc->height : 260;

    RECT wr = { 0, 0, w, h };
    AdjustWindowRectEx(&wr, (DWORD)win_style, FALSE, (DWORD)win_exstyle);

    g_hwnd = CreateWindowExW(
        (DWORD)win_exstyle,
        L"CzLangNativeWindow",
        wtitle,
        (DWORD)win_style,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        NULL, NULL, hinst, NULL
    );
    if (!g_hwnd) return 2;
    if (!(cz_win_effective_flags(desc->win_flags) & CZ_WF_CLOSE)) {
        HMENU sm = GetSystemMenu(g_hwnd, FALSE);
        if (sm) EnableMenuItem(sm, SC_CLOSE, MF_BYCOMMAND | MF_GRAYED);
    }
    if (icon_big) SendMessageW(g_hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon_big);
    if (icon_sm)  SendMessageW(g_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon_sm);

    relayout(g_hwnd);
    if (desc->on_load) {
        desc->on_load();
    }
    if (g_timer_cb) {
        SetTimer(g_hwnd, 42u, (UINT)(g_timer_ms > 10 ? g_timer_ms : 250), NULL);
    }

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
