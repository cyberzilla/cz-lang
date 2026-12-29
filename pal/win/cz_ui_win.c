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
    int32_t pad1;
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

static uint32_t cz_rgb_to_colorref(uint32_t rgb) {
    uint32_t r = (rgb >> 16) & 0xFFu;
    uint32_t g = (rgb >> 8) & 0xFFu;
    uint32_t b = rgb & 0xFFu;
    return RGB(r, g, b);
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

static int32_t hit_test_interactive(int x, int y) {
    if (!g_win) return -1;
    POINT pt = { x, y };
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        int32_t k = g_win->nodes[i].kind;
        if ((k == CZ_UI_BUTTON || k == CZ_UI_INPUT || k == CZ_UI_CHECKBOX ||
             k == CZ_UI_SLIDER || k == CZ_UI_TEXTAREA || k == CZ_UI_TAB || k == CZ_UI_LIST) &&
            PtInRect(&g_rects[i], pt)) {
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

    int dark = g_win && g_win->dark_theme;
    COLORREF bg_col     = dark ? RGB(15, 23, 42)    : RGB(248, 250, 252);
    COLORREF fg_col     = dark ? RGB(248, 250, 252) : RGB(15, 23, 42);
    COLORREF btn_bg     = dark ? RGB(30, 41, 59)    : RGB(226, 232, 240);
    COLORREF btn_hover  = dark ? RGB(51, 65, 85)    : RGB(203, 213, 225);
    COLORREF btn_press  = RGB(37, 99, 235);
    COLORREF btn_border = dark ? RGB(71, 85, 105)   : RGB(148, 163, 184);

    HBRUSH bg_brush = CreateSolidBrush(bg_col);
    FillRect(hdc, &client, bg_brush);
    DeleteObject(bg_brush);

    SetBkMode(hdc, TRANSPARENT);
    int dpi_y = GetDeviceCaps(hdc, LOGPIXELSY);
    if (dpi_y <= 0) dpi_y = 96;

    /* Single shared stack buffer keeps frame well below Windows 4 KB __chkstk threshold. */
    wchar_t wbuf[CZ_UI_TEXT_CAP + 2];

    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        const CzUiNodeDesc *n = &g_win->nodes[i];
        RECT r = g_rects[i];
        if (n->kind == CZ_UI_LABEL) {
            int32_t fs = n->font_size > 0 ? n->font_size : 14;
            int fh = -MulDiv(fs, dpi_y, 72);
            int weight = n->font_bold ? FW_SEMIBOLD : FW_NORMAL;
            HFONT font = CreateFontW(fh, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            COLORREF tc = (n->color_rgb != 0xFFFFFFFFu) ? cz_rgb_to_colorref(n->color_rgb) : fg_col;
            SetTextColor(hdc, tc);

            /* Clear label region with background so dirty-rect repaints never smear. */
            HBRUSH lbg = CreateSolidBrush(bg_col);
            FillRect(hdc, &r, lbg);
            DeleteObject(lbg);

            int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
            DrawTextW(hdc, wbuf, wlen, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, oldf);
            DeleteObject(font);
        } else if (n->kind == CZ_UI_BUTTON) {
            COLORREF fill = btn_bg;
            COLORREF text_c = fg_col;
            if (i == g_press_idx) { fill = btn_press; text_c = RGB(255, 255, 255); }
            else if (i == g_hover_idx) { fill = btn_hover; }

            HBRUSH bb = CreateSolidBrush(fill);
            HPEN bp = CreatePen(PS_SOLID, 1, (i == g_press_idx) ? btn_press : btn_border);
            HBRUSH oldb = (HBRUSH)SelectObject(hdc, bb);
            HPEN oldp = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 8, 8);
            SelectObject(hdc, oldb);
            SelectObject(hdc, oldp);
            DeleteObject(bb);
            DeleteObject(bp);

            int fh = -MulDiv(12, dpi_y, 72);
            HFONT font = CreateFontW(fh, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            SetTextColor(hdc, text_c);
            int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
            DrawTextW(hdc, wbuf, wlen, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, oldf);
            DeleteObject(font);
        } else if (n->kind == CZ_UI_INPUT) {
            COLORREF fill = dark ? RGB(15, 23, 42) : RGB(255, 255, 255);
            COLORREF border = (i == g_focus_idx) ? btn_press : btn_border;
            HBRUSH bb = CreateSolidBrush(fill);
            HPEN bp = CreatePen(PS_SOLID, (i == g_focus_idx) ? 2 : 1, border);
            HBRUSH oldb = (HBRUSH)SelectObject(hdc, bb);
            HPEN oldp = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 6, 6);
            SelectObject(hdc, oldb); SelectObject(hdc, oldp);
            DeleteObject(bb); DeleteObject(bp);

            RECT tr = r;
            tr.left += 10; tr.right -= 10;
            HFONT font = CreateFontW(-MulDiv(12, dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            SetTextColor(hdc, fg_col);
            int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
            if (i == g_focus_idx && wlen < CZ_UI_TEXT_CAP) { wbuf[wlen++] = L'|'; wbuf[wlen] = 0; }
            DrawTextW(hdc, wbuf, wlen, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, oldf);
            DeleteObject(font);
        } else if (n->kind == CZ_UI_CHECKBOX) {
            HBRUSH lbg = CreateSolidBrush(bg_col);
            FillRect(hdc, &r, lbg);
            DeleteObject(lbg);

            int cy = (r.top + r.bottom) / 2;
            RECT box = { r.left + 2, cy - 9, r.left + 20, cy + 9 };
            COLORREF fill = g_checked[i] ? btn_press : (dark ? RGB(30, 41, 59) : RGB(255, 255, 255));
            HBRUSH cb = CreateSolidBrush(fill);
            HPEN cp = CreatePen(PS_SOLID, 1, g_checked[i] ? btn_press : btn_border);
            HBRUSH oldb = (HBRUSH)SelectObject(hdc, cb);
            HPEN oldp = (HPEN)SelectObject(hdc, cp);
            RoundRect(hdc, box.left, box.top, box.right, box.bottom, 4, 4);
            SelectObject(hdc, oldb); SelectObject(hdc, oldp);
            DeleteObject(cb); DeleteObject(cp);

            if (g_checked[i]) {
                HPEN kp = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
                HPEN okp = (HPEN)SelectObject(hdc, kp);
                MoveToEx(hdc, box.left + 4, box.top + 9, NULL);
                LineTo(hdc, box.left + 8, box.top + 13);
                LineTo(hdc, box.left + 14, box.top + 5);
                SelectObject(hdc, okp);
                DeleteObject(kp);
            }

            RECT tr = r;
            tr.left += 28;
            HFONT font = CreateFontW(-MulDiv(12, dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            SetTextColor(hdc, fg_col);
            int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
            DrawTextW(hdc, wbuf, wlen, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(hdc, oldf);
            DeleteObject(font);
        } else if (n->kind == CZ_UI_PROGRESS) {
            int32_t pct = cz_clamp_i32(g_values[i], 0, 100);
            HBRUSH tb = CreateSolidBrush(dark ? RGB(30, 41, 59) : RGB(226, 232, 240));
            HBRUSH fb = CreateSolidBrush(btn_press);
            HPEN bp = CreatePen(PS_SOLID, 1, btn_border);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, tb);
            HPEN op = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top + 3, r.right, r.bottom - 3, 6, 6);
            int32_t fw = ((r.right - r.left - 4) * pct) / 100;
            if (fw > 0) {
                RECT fr = { r.left + 2, r.top + 5, r.left + 2 + fw, r.bottom - 5 };
                FillRect(hdc, &fr, fb);
            }
            SelectObject(hdc, ob); SelectObject(hdc, op);
            DeleteObject(tb); DeleteObject(fb); DeleteObject(bp);
        } else if (n->kind == CZ_UI_SLIDER) {
            int32_t pct = cz_clamp_i32(g_values[i], 0, 100);
            int32_t cy = (r.top + r.bottom) / 2;
            RECT tr = { r.left + 6, cy - 3, r.right - 6, cy + 3 };
            HBRUSH tb = CreateSolidBrush(dark ? RGB(51, 65, 85) : RGB(203, 213, 225));
            HBRUSH ab = CreateSolidBrush(btn_press);
            FillRect(hdc, &tr, tb);
            int32_t tw = tr.right - tr.left;
            int32_t kx = tr.left + (tw * pct) / 100;
            RECT ar = { tr.left, tr.top, kx, tr.bottom };
            FillRect(hdc, &ar, ab);
            Ellipse(hdc, kx - 7, cy - 7, kx + 7, cy + 7);
            DeleteObject(tb); DeleteObject(ab);
        } else if (n->kind == CZ_UI_TEXTAREA || n->kind == CZ_UI_LIST) {
            HBRUSH bgb = CreateSolidBrush(dark ? RGB(15, 23, 42) : RGB(255, 255, 255));
            HPEN bp = CreatePen(PS_SOLID, 1, (i == g_focus_idx) ? btn_press : btn_border);
            HBRUSH ob = (HBRUSH)SelectObject(hdc, bgb);
            HPEN op = (HPEN)SelectObject(hdc, bp);
            RoundRect(hdc, r.left, r.top, r.right, r.bottom, 4, 4);
            SelectObject(hdc, ob); SelectObject(hdc, op);
            HFONT font = CreateFontW(-MulDiv(11, dpi_y, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            if (n->kind == CZ_UI_LIST) {
                int32_t cnt = cz_split_count(g_texts[i], '|');
                int32_t sel = cz_clamp_i32(g_values[i], 0, cnt > 0 ? cnt - 1 : 0);
                int32_t rh = 20;
                for (int32_t li = 0; li < cnt && r.top + 3 + li * rh < r.bottom - 3; li++) {
                    RECT lr = { r.left + 3, r.top + 3 + li * rh, r.right - 3, r.top + 3 + (li + 1) * rh };
                    if (lr.bottom > r.bottom - 2) lr.bottom = r.bottom - 2;
                    if (li == sel) {
                        HBRUSH sb = CreateSolidBrush(btn_press);
                        FillRect(hdc, &lr, sb); DeleteObject(sb);
                        SetTextColor(hdc, RGB(255, 255, 255));
                    } else {
                        SetTextColor(hdc, fg_col);
                    }
                    const char *sp = NULL; int32_t sl = cz_split_slice(g_texts[i], '|', li, &sp);
                    char tmp[CZ_UI_TEXT_CAP]; cz_copy_text(tmp, sp, (size_t)sl);
                    RECT tr = { lr.left + 6, lr.top, lr.right - 4, lr.bottom };
                    int wlen = cz_utf8_to_wide(tmp, wbuf, CZ_UI_TEXT_CAP);
                    DrawTextW(hdc, wbuf, wlen, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
                }
            } else {
                RECT tr = { r.left + 8, r.top + 5, r.right - 8, r.bottom - 4 };
                SetTextColor(hdc, fg_col);
                int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
                DrawTextW(hdc, wbuf, wlen, &tr, DT_LEFT | DT_TOP | DT_WORDBREAK);
            }
            SelectObject(hdc, oldf); DeleteObject(font);
            DeleteObject(bgb); DeleteObject(bp);
        } else if (n->kind == CZ_UI_TAB) {
            int32_t cnt = cz_split_count(g_texts[i], '|');
            int32_t sel = cz_clamp_i32(g_values[i], 0, cnt > 0 ? cnt - 1 : 0);
            int32_t tw = (r.right - r.left) / (cnt > 0 ? cnt : 1);
            HFONT font = CreateFontW(-MulDiv(11, dpi_y, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT oldf = (HFONT)SelectObject(hdc, font);
            for (int32_t ti = 0; ti < cnt; ti++) {
                RECT tr = { r.left + ti * tw, r.top, (ti == cnt - 1) ? r.right : (r.left + (ti + 1) * tw), r.bottom };
                HBRUSH tb = CreateSolidBrush((ti == sel) ? (dark ? RGB(30, 58, 138) : RGB(219, 234, 254)) : (dark ? RGB(30, 41, 59) : RGB(241, 245, 249)));
                FillRect(hdc, &tr, tb); DeleteObject(tb);
                if (ti == sel) {
                    HBRUSH ab = CreateSolidBrush(btn_press);
                    RECT ul = { tr.left, tr.bottom - 2, tr.right, tr.bottom };
                    FillRect(hdc, &ul, ab); DeleteObject(ab);
                }
                const char *sp = NULL; int32_t sl = cz_split_slice(g_texts[i], '|', ti, &sp);
                char tmp[CZ_UI_TEXT_CAP]; cz_copy_text(tmp, sp, (size_t)sl);
                SetTextColor(hdc, fg_col);
                int wlen = cz_utf8_to_wide(tmp, wbuf, CZ_UI_TEXT_CAP);
                DrawTextW(hdc, wbuf, wlen, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            }
            SelectObject(hdc, oldf); DeleteObject(font);
        }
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
                                        g_win->nodes[hit].kind == CZ_UI_LIST)) ? hit : -1;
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
                } else if (k == CZ_UI_LIST) {
                    int32_t cnt = cz_split_count(g_texts[hit], '|');
                    int32_t li = (y - g_rects[hit].top - 3) / 20;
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

        case WM_KEYDOWN: {
            if (g_focus_idx >= 0 && g_win && g_win->nodes[g_focus_idx].kind == CZ_UI_LIST) {
                int32_t cnt = cz_split_count(g_texts[g_focus_idx], '|');
                if (wp == VK_UP && g_values[g_focus_idx] > 0) g_values[g_focus_idx]--;
                else if (wp == VK_DOWN && g_values[g_focus_idx] + 1 < cnt) g_values[g_focus_idx]++;
                else return 0;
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

        case WM_DESTROY:
            if (g_timer_cb) KillTimer(hwnd, 42u);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int32_t cz_ui_run(const CzUiWindowDesc *desc) {
    if (!desc) return 1;
    g_win = desc;
    g_hover_idx = -1;
    g_press_idx = -1;
    g_focus_idx = -1;
    g_tracking_mouse = 0;
    cz_zero_bytes(g_checked, sizeof(g_checked));

    for (int32_t i = 0; i < desc->node_count && i < CZ_UI_MAX_NODES; i++) {
        const char *init = desc->nodes[i].text_utf8;
        cz_copy_text(g_texts[i], init, cz_cstr_len(init));
        int32_t k = desc->nodes[i].kind;
        g_values[i] = (k == CZ_UI_PROGRESS || k == CZ_UI_SLIDER || k == CZ_UI_TAB || k == CZ_UI_LIST)
            ? desc->nodes[i].font_size : 0;
    }

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    cz_zero_bytes(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = cz_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"CzLangNativeWindow";
    RegisterClassExW(&wc);

    wchar_t wtitle[CZ_UI_TEXT_CAP];
    cz_utf8_to_wide(desc->title_utf8 ? desc->title_utf8 : "Cz-lang", wtitle, CZ_UI_TEXT_CAP);

    int32_t w = desc->width > 100 ? desc->width : 400;
    int32_t h = desc->height > 80 ? desc->height : 260;

    RECT wr = { 0, 0, w, h };
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);

    g_hwnd = CreateWindowExW(
        0,
        L"CzLangNativeWindow",
        wtitle,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT,
        wr.right - wr.left, wr.bottom - wr.top,
        NULL, NULL, hinst, NULL
    );
    if (!g_hwnd) return 2;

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
