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
#define CZ_UI_COLUMN 1
#define CZ_UI_ROW    2
#define CZ_UI_LABEL  3
#define CZ_UI_BUTTON 4

#define CZ_UI_TEXT_CAP 256
#define CZ_UI_MAX_NODES 128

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
static int32_t g_tracking_mouse;

static uint32_t cz_rgb_to_colorref(uint32_t rgb) {
    uint32_t r = (rgb >> 16) & 0xFFu;
    uint32_t g = (rgb >> 8) & 0xFFu;
    uint32_t b = rgb & 0xFFu;
    return RGB(r, g, b);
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
    if (n->kind == CZ_UI_BUTTON) {
        return 38;
    }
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

static int32_t hit_test_button(int x, int y) {
    if (!g_win) return -1;
    POINT pt = { x, y };
    for (int32_t i = 0; i < g_win->node_count && i < CZ_UI_MAX_NODES; i++) {
        if (g_win->nodes[i].kind == CZ_UI_BUTTON && PtInRect(&g_rects[i], pt)) {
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

            wchar_t wbuf[CZ_UI_TEXT_CAP];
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
            wchar_t wbuf[CZ_UI_TEXT_CAP];
            int wlen = cz_utf8_to_wide(g_texts[i], wbuf, CZ_UI_TEXT_CAP);
            DrawTextW(hdc, wbuf, wlen, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(hdc, oldf);
            DeleteObject(font);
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

        case WM_MOUSEMOVE: {
            int x = (int)(short)LOWORD(lp);
            int y = (int)(short)HIWORD(lp);
            if (!g_tracking_mouse) {
                TRACKMOUSEEVENT tme;
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                tme.dwHoverTime = 0;
                TrackMouseEvent(&tme);
                g_tracking_mouse = 1;
            }
            int32_t hit = hit_test_button(x, y);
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
            int32_t hit = hit_test_button(x, y);
            if (hit >= 0) {
                g_press_idx = hit;
                SetCapture(hwnd);
                InvalidateRect(hwnd, &g_rects[hit], FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            int x = (int)(short)LOWORD(lp);
            int y = (int)(short)HIWORD(lp);
            int32_t pressed = g_press_idx;
            g_press_idx = -1;
            ReleaseCapture();
            if (pressed >= 0) {
                InvalidateRect(hwnd, &g_rects[pressed], FALSE);
                int32_t hit = hit_test_button(x, y);
                if (hit == pressed && g_win->nodes[pressed].on_click) {
                    g_win->nodes[pressed].on_click();
                }
            }
            return 0;
        }

        case WM_DESTROY:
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
    g_tracking_mouse = 0;

    for (int32_t i = 0; i < desc->node_count && i < CZ_UI_MAX_NODES; i++) {
        const char *init = desc->nodes[i].text_utf8;
        cz_copy_text(g_texts[i], init, cz_cstr_len(init));
    }

    HINSTANCE hinst = GetModuleHandleW(NULL);
    WNDCLASSEXW wc;
    unsigned char *wcp = (unsigned char *)&wc;
    for (size_t i = 0; i < sizeof(wc); i++) wcp[i] = 0;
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

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
