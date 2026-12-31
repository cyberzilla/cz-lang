#include "direct_internal.h"
#include "direct_pdb.h"
#include "direct_rsrc.h"
#include "../common/ui_theme.h"

typedef struct DllGroup {
    char name[64];
    uint32_t ext_indices[64];
    uint32_t count;
} DllGroup;

enum SysIatId {
    SIAT_EXIT_PROCESS = 0,
    SIAT_GET_MODULE_HANDLE_A,
    SIAT_MULTI_BYTE_TO_WIDE_CHAR,
    SIAT_LOAD_CURSOR_A,
    SIAT_LOAD_IMAGE_A,
    SIAT_SEND_MESSAGE_A,
    SIAT_REGISTER_CLASS_EX_A,
    SIAT_CREATE_WINDOW_EX_A,
    SIAT_SHOW_WINDOW,
    SIAT_UPDATE_WINDOW,
    SIAT_GET_MESSAGE_A,
    SIAT_TRANSLATE_MESSAGE,
    SIAT_DISPATCH_MESSAGE_A,
    SIAT_DEF_WINDOW_PROC_A,
    SIAT_POST_QUIT_MESSAGE,
    SIAT_BEGIN_PAINT,
    SIAT_END_PAINT,
    SIAT_FILL_RECT,
    SIAT_DRAW_TEXT_A,
    SIAT_GET_CLIENT_RECT,
    SIAT_INVALIDATE_RECT,
    SIAT_SET_TIMER,
    SIAT_SET_PROCESS_DPI_AWARE,
    SIAT_CREATE_SOLID_BRUSH,
    SIAT_DELETE_OBJECT,
    SIAT_SET_BK_MODE,
    SIAT_SET_TEXT_COLOR,
    SIAT_CREATE_COMPAT_DC,
    SIAT_CREATE_COMPAT_BMP,
    SIAT_SELECT_OBJECT,
    SIAT_BIT_BLT,
    SIAT_DELETE_DC,
    /* GDI+ Flat C API (gdiplus.dll, ships natively on Windows 7-11) */
    SIAT_GDIP_STARTUP,
    SIAT_GDIP_CREATE_FROM_HDC,
    SIAT_GDIP_DELETE_GRAPHICS,
    SIAT_GDIP_SET_SMOOTHING,
    SIAT_GDIP_SET_TEXT_HINT,
    SIAT_GDIP_CLEAR,
    SIAT_GDIP_CREATE_SOLID_FILL,
    SIAT_GDIP_DELETE_BRUSH,
    SIAT_GDIP_CREATE_PEN1,
    SIAT_GDIP_SET_PEN_SCAP,
    SIAT_GDIP_SET_PEN_ECAP,
    SIAT_GDIP_SET_PEN_JOIN,
    SIAT_GDIP_DELETE_PEN,
    SIAT_GDIP_CREATE_PATH,
    SIAT_GDIP_DELETE_PATH,
    SIAT_GDIP_ADD_ARC,
    SIAT_GDIP_CLOSE_FIG,
    SIAT_GDIP_FILL_PATH,
    SIAT_GDIP_DRAW_PATH,
    SIAT_GDIP_FILL_RECT,
    SIAT_GDIP_FILL_ELLIPSE,
    SIAT_GDIP_DRAW_ELLIPSE,
    SIAT_GDIP_DRAW_LINE,
    SIAT_GDIP_CREATE_FAMILY,
    SIAT_GDIP_CREATE_FONT,
    SIAT_GDIP_DELETE_FONT,
    SIAT_GDIP_CREATE_FMT,
    SIAT_GDIP_SET_FMT_ALIGN,
    SIAT_GDIP_SET_FMT_VALIGN,
    SIAT_GDIP_DRAW_STRING,
    SIAT_COUNT
};

static const char *const SIAT_DLL[SIAT_COUNT] = {
    "kernel32.dll", "kernel32.dll", "kernel32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "gdi32.dll", "gdi32.dll", "gdi32.dll", "gdi32.dll",
    "gdi32.dll", "gdi32.dll", "gdi32.dll", "gdi32.dll", "gdi32.dll",
    "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll",
    "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll",
    "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll",
    "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll",
    "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll",
    "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll", "gdiplus.dll"
};

static const char *const SIAT_SYM[SIAT_COUNT] = {
    "ExitProcess", "GetModuleHandleA", "MultiByteToWideChar",
    "LoadCursorA", "LoadImageA", "SendMessageA", "RegisterClassExA", "CreateWindowExA", "ShowWindow", "UpdateWindow",
    "GetMessageA", "TranslateMessage", "DispatchMessageA", "DefWindowProcA", "PostQuitMessage",
    "BeginPaint", "EndPaint", "FillRect", "DrawTextA", "GetClientRect",
    "InvalidateRect", "SetTimer", "SetProcessDPIAware",
    "CreateSolidBrush", "DeleteObject", "SetBkMode", "SetTextColor",
    "CreateCompatibleDC", "CreateCompatibleBitmap", "SelectObject", "BitBlt", "DeleteDC",
    "GdiplusStartup", "GdipCreateFromHDC", "GdipDeleteGraphics", "GdipSetSmoothingMode", "GdipSetTextRenderingHint",
    "GdipGraphicsClear", "GdipCreateSolidFill", "GdipDeleteBrush", "GdipCreatePen1", "GdipSetPenStartCap",
    "GdipSetPenEndCap", "GdipSetPenLineJoin", "GdipDeletePen", "GdipCreatePath", "GdipDeletePath",
    "GdipAddPathArc", "GdipClosePathFigure", "GdipFillPath", "GdipDrawPath", "GdipFillRectangle",
    "GdipFillEllipse", "GdipDrawEllipse", "GdipDrawLine", "GdipCreateFontFamilyFromName", "GdipCreateFont",
    "GdipDeleteFont", "GdipCreateStringFormat", "GdipSetStringFormatAlign", "GdipSetStringFormatLineAlign", "GdipDrawString"
};

static uint32_t sys_iat_tag(uint32_t id) { return UINT32_MAX - 1u - id; }

static void add_dll_sym(DllGroup *groups, uint32_t *group_count, const char *dll, uint32_t tag) {
    uint32_t gi = UINT32_MAX;
    for (uint32_t g = 0; g < *group_count; g++) {
        if (strcmp(groups[g].name, dll) == 0) { gi = g; break; }
    }
    if (gi == UINT32_MAX && *group_count < 16u) {
        gi = (*group_count)++;
        snprintf(groups[gi].name, sizeof(groups[gi].name), "%s", dll);
    }
    if (gi != UINT32_MAX && groups[gi].count < 64u) {
        groups[gi].ext_indices[groups[gi].count++] = tag;
    }
}

static void emit_direct_pe_gdip_helpers(DirectBin *c, FixList *fixes, size_t *rr_off_out, size_t *txt_off_out) {
    /*
     * Helper 1: pe_round_rect(rcx=gr, rdx=int[4]{x,y,w,h}, r8d=radius, r9d=fill_argb,
     *                         [rsp+0x28]=border_argb, [rsp+0x30]=border_w_i32)
     * Uses GDI+ path arcs (SmoothingModeAntiAlias=4 set on gr).
     * 6 pushes (48B) + ret (8B) = 56B; sub rsp, 0x98 (152B) -> 208B (16B aligned!).
     * Locals cleanly below saved regs [rbp-40..rbp+7]:
     *   [rbp-56] = path, [rbp-64] = brush/pen
     *   [rbp-72] = x(f32), [rbp-76] = y(f32), [rbp-80] = w(f32), [rbp-84] = h(f32), [rbp-88] = d(f32)
     */
    *rr_off_out = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57", 13);
    db_bytes(c, "\x48\x81\xEC\x98\x00\x00\x00", 7);
    db_bytes(c, "\x49\x89\xCC", 3);     /* r12 = gr */
    db_bytes(c, "\x49\x89\xD5", 3);     /* r13 = rect_i4 */
    db_bytes(c, "\x45\x89\xC6", 3);     /* r14d = radius */
    db_bytes(c, "\x45\x89\xCF", 3);     /* r15d = fill_argb */
    /* Store x, y, w, h floats into stack locals immune to volatile XMM0..XMM5 clobbers */
    db_bytes(c, "\xF3\x41\x0F\x2A\x45\x00\xF3\x0F\x11\x45\xB8", 11); /* [rbp-72] = x */
    db_bytes(c, "\xF3\x41\x0F\x2A\x45\x04\xF3\x0F\x11\x45\xB4", 11); /* [rbp-76] = y */
    db_bytes(c, "\xF3\x41\x0F\x2A\x45\x08\xF3\x0F\x11\x45\xB0", 11); /* [rbp-80] = w */
    db_bytes(c, "\xF3\x41\x0F\x2A\x45\x0C\xF3\x0F\x11\x45\xAC", 11); /* [rbp-84] = h */
    /* r = min(r, w/2, h/2) */
    db_bytes(c, "\x41\x8B\x45\x08\xD1\xF8\x44\x39\xF0", 9); /* eax=w/2; cmp eax, r14d */
    size_t r1 = db_jcc_rel32(c, 0x8D); db_bytes(c, "\x41\x89\xC6", 3); db_patch_here(c, r1);
    db_bytes(c, "\x41\x8B\x45\x0C\xD1\xF8\x44\x39\xF0", 9); /* eax=h/2; cmp eax, r14d */
    size_t r2 = db_jcc_rel32(c, 0x8D); db_bytes(c, "\x41\x89\xC6", 3); db_patch_here(c, r2);
    /* If r <= 0, use plain GdipFillRectangle (GdipAddPathArc rejects d == 0!) */
    db_bytes(c, "\x45\x85\xF6", 3);
    size_t rr_round = db_jcc_rel32(c, 0x8F);
    db_bytes(c, "\x41\xF7\xC7\x00\x00\x00\xFF", 7);
    size_t rr_flat_done = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\xC7\x45\xC0\x00\x00\x00\x00", 8);
    db_bytes(c, "\x44\x89\xF9\x48\x8D\x55\xC0", 7);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_SOLID_FILL);
    db_bytes(c, "\x48\x8B\x55\xC0\x48\x85\xD2", 7);
    size_t rr_flat_nb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x4C\x89\xE1", 3);                                 /* rcx = gr */
    db_bytes(c, "\xF3\x0F\x10\x55\xB8", 5);                         /* xmm2 = x */
    db_bytes(c, "\xF3\x0F\x10\x5D\xB4", 5);                         /* xmm3 = y */
    db_bytes(c, "\x8B\x45\xB0\x89\x44\x24\x20", 7);                 /* [rsp+20] = w */
    db_bytes(c, "\x8B\x45\xAC\x89\x44\x24\x28", 7);                 /* [rsp+28] = h */
    db_call_iat_fix(c, fixes, SIAT_GDIP_FILL_RECT);
    db_bytes(c, "\x48\x8B\x4D\xC0", 4);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_BRUSH);
    db_patch_here(c, rr_flat_nb);
    db_patch_here(c, rr_flat_done);
    size_t rr_flat_exit = db_jmp_rel32(c);

    db_patch_here(c, rr_round);
    /* GdipCreatePath(0, &path at [rbp-56]) */
    db_bytes(c, "\x48\xC7\x45\xC8\x00\x00\x00\x00", 8);
    db_bytes(c, "\x31\xC9\x48\x8D\x55\xC8", 6);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_PATH);
    db_bytes(c, "\x48\x8B\x5D\xC8", 4); /* rbx = path */
    db_bytes(c, "\x48\x85\xDB", 3);
    size_t rr_done = db_jcc_rel32(c, 0x84);
    /* d = r*2 stored at [rbp-88] */
    db_bytes(c, "\x43\x8D\x04\x36\xF3\x0F\x2A\xC0\xF3\x0F\x11\x45\xA8", 13);
    /* Arc 1: (x, y, d, d, 180.0f, 90.0f) */
    db_bytes(c, "\x48\x89\xD9", 3);
    db_bytes(c, "\xF3\x0F\x10\x4D\xB8\xF3\x0F\x10\x55\xB4\xF3\x0F\x10\x5D\xA8", 15);
    db_bytes(c, "\x8B\x45\xA8\x89\x44\x24\x20", 7);
    db_bytes(c, "\xC7\x44\x24\x28\x00\x00\x34\x43\xC7\x44\x24\x30\x00\x00\xB4\x42", 16);
    db_call_iat_fix(c, fixes, SIAT_GDIP_ADD_ARC);
    /* Arc 2: (x+w-d, y, d, d, 270.0f, 90.0f) */
    db_bytes(c, "\x48\x89\xD9", 3);
    db_bytes(c, "\xF3\x0F\x10\x4D\xB8\xF3\x0F\x58\x4D\xB0\xF3\x0F\x5C\x4D\xA8", 15);
    db_bytes(c, "\xF3\x0F\x10\x55\xB4\xF3\x0F\x10\x5D\xA8", 10);
    db_bytes(c, "\x8B\x45\xA8\x89\x44\x24\x20", 7);
    db_bytes(c, "\xC7\x44\x24\x28\x00\x00\x87\x43\xC7\x44\x24\x30\x00\x00\xB4\x42", 16);
    db_call_iat_fix(c, fixes, SIAT_GDIP_ADD_ARC);
    /* Arc 3: (x+w-d, y+h-d, d, d, 0.0f, 90.0f) */
    db_bytes(c, "\x48\x89\xD9", 3);
    db_bytes(c, "\xF3\x0F\x10\x4D\xB8\xF3\x0F\x58\x4D\xB0\xF3\x0F\x5C\x4D\xA8", 15);
    db_bytes(c, "\xF3\x0F\x10\x55\xB4\xF3\x0F\x58\x55\xAC\xF3\x0F\x5C\x55\xA8", 15);
    db_bytes(c, "\xF3\x0F\x10\x5D\xA8", 5);
    db_bytes(c, "\x8B\x45\xA8\x89\x44\x24\x20", 7);
    db_bytes(c, "\xC7\x44\x24\x28\x00\x00\x00\x00\xC7\x44\x24\x30\x00\x00\xB4\x42", 16);
    db_call_iat_fix(c, fixes, SIAT_GDIP_ADD_ARC);
    /* Arc 4: (x, y+h-d, d, d, 90.0f, 90.0f) */
    db_bytes(c, "\x48\x89\xD9", 3);
    db_bytes(c, "\xF3\x0F\x10\x4D\xB8", 5);
    db_bytes(c, "\xF3\x0F\x10\x55\xB4\xF3\x0F\x58\x55\xAC\xF3\x0F\x5C\x55\xA8", 15);
    db_bytes(c, "\xF3\x0F\x10\x5D\xA8", 5);
    db_bytes(c, "\x8B\x45\xA8\x89\x44\x24\x20", 7);
    db_bytes(c, "\xC7\x44\x24\x28\x00\x00\xB4\x42\xC7\x44\x24\x30\x00\x00\xB4\x42", 16);
    db_call_iat_fix(c, fixes, SIAT_GDIP_ADD_ARC);
    /* GdipClosePathFigure(path) */
    db_bytes(c, "\x48\x89\xD9", 3);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CLOSE_FIG);
    /* Fill if (fill_argb >> 24) != 0 */
    db_bytes(c, "\x41\xF7\xC7\x00\x00\x00\xFF", 7);
    size_t rr_nofill = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\xC7\x45\xC0\x00\x00\x00\x00", 8);
    db_bytes(c, "\x44\x89\xF9\x48\x8D\x55\xC0", 7);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_SOLID_FILL);
    db_bytes(c, "\x48\x8B\x55\xC0\x48\x85\xD2", 7);
    size_t rr_nbf = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x4C\x89\xE1\x49\x89\xD8", 6); /* rcx=gr, rdx=br, r8=path */
    db_call_iat_fix(c, fixes, SIAT_GDIP_FILL_PATH);
    db_bytes(c, "\x48\x8B\x4D\xC0", 4);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_BRUSH);
    db_patch_here(c, rr_nbf);
    db_patch_here(c, rr_nofill);
    /* Stroke if border_w ([rbp+0x38]) > 0 && (border_argb ([rbp+0x30]) >> 24) != 0 */
    db_bytes(c, "\x8B\x45\x38\x85\xC0", 5);
    size_t rr_nob1 = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x8B\x4D\x30\xF7\xC1\x00\x00\x00\xFF", 9);
    size_t rr_nob2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\xC7\x45\xC0\x00\x00\x00\x00", 8);
    db_bytes(c, "\xF3\x0F\x2A\xC8\x41\xB8\x02\x00\x00\x00\x4C\x8D\x4D\xC0", 14); /* ecx=argb, xmm1=bw, r8d=2(UnitPixel), r9=&pen */
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_PEN1);
    db_bytes(c, "\x48\x8B\x55\xC0\x48\x85\xD2", 7);
    size_t rr_npn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x4C\x89\xE1\x49\x89\xD8", 6);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DRAW_PATH);
    db_bytes(c, "\x48\x8B\x4D\xC0", 4);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_PEN);
    db_patch_here(c, rr_npn);
    db_patch_here(c, rr_nob1);
    db_patch_here(c, rr_nob2);
    db_bytes(c, "\x48\x89\xD9", 3);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_PATH);
    db_patch_here(c, rr_done);
    db_patch_here(c, rr_flat_exit);
    db_bytes(c, "\x48\x81\xC4\x98\x00\x00\x00\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 18);

    /*
     * Helper 2: pe_draw_text(rcx=gr, rdx=utf8_cstr, r8=int[4]{x,y,w,h}, r9d=argb,
     *                        [rsp+0x28]=font, [rsp+0x30]=fmt)
     * 6 pushes (rbp,rbx,r12,r13,r14,r15 = 48B) + ret (8B) = 56B; sub rsp, 0x4A8 (1192B) -> 1248B (16B aligned!).
     * Saved regs sit at [rbp-40..rbp+7]; locals sit cleanly below [rbp-48]:
     *   [rbp-64..-49]   = RectF rf (16B)
     *   [rbp-72..-65]   = GpSolidFill* brush (8B)
     *   [rbp-1104..-81] = wchar_t wbuf[512] (1024B)
     */
    *txt_off_out = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57", 13);
    db_bytes(c, "\x48\x81\xEC\xA8\x04\x00\x00", 7);
    db_bytes(c, "\x49\x89\xCC", 3); /* r12 = gr */
    db_bytes(c, "\x49\x89\xD5", 3); /* r13 = utf8 */
    db_bytes(c, "\x4D\x89\xC6", 3); /* r14 = rect_i4 */
    db_bytes(c, "\x45\x89\xCF", 3); /* r15d = argb */
    /* MultiByteToWideChar(CP_UTF8=65001, 0, utf8, -1, wbuf=[rbp-1104], 512) -> eax=wlen */
    db_bytes(c, "\xB9\xE9\xFD\x00\x00\x31\xD2\x4D\x89\xE8\x41\xB9\xFF\xFF\xFF\xFF", 16);
    db_bytes(c, "\x48\x8D\x85", 3); db_u32(c, (uint32_t)-1104);
    db_bytes(c, "\x48\x89\x44\x24\x20\xC7\x44\x24\x28\x00\x02\x00\x00", 13);
    db_call_iat_fix(c, fixes, SIAT_MULTI_BYTE_TO_WIDE_CHAR);
    db_bytes(c, "\x83\xF8\x01", 3);
    size_t tx_done = db_jcc_rel32(c, 0x8E); /* <= 1 (empty + NUL) */
    db_bytes(c, "\x8D\x58\xFF", 3); /* ebx = wlen - 1 */
    /* RectF at [rbp-64] */
    db_bytes(c, "\xF3\x41\x0F\x2A\x06\xF3\x0F\x11\x45\xC0", 10);
    db_bytes(c, "\xF3\x41\x0F\x2A\x46\x04\xF3\x0F\x11\x45\xC4", 11);
    db_bytes(c, "\xF3\x41\x0F\x2A\x46\x08\xF3\x0F\x11\x45\xC8", 11);
    db_bytes(c, "\xF3\x41\x0F\x2A\x46\x0C\xF3\x0F\x11\x45\xCC", 11);
    /* brush at [rbp-72] */
    db_bytes(c, "\x48\xC7\x45\xB8\x00\x00\x00\x00", 8);
    db_bytes(c, "\x44\x89\xF9\x48\x8D\x55\xB8", 7);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_SOLID_FILL);
    db_bytes(c, "\x48\x8B\x45\xB8\x48\x85\xC0", 7);
    size_t tx_nb = db_jcc_rel32(c, 0x84);
    /* GdipDrawString(gr, wbuf, wlen, font, &rf, fmt, brush) */
    db_bytes(c, "\x4C\x89\xE1", 3);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-1104);
    db_bytes(c, "\x41\x89\xD8", 3);
    db_bytes(c, "\x4C\x8B\x4D\x30", 4);
    db_bytes(c, "\x4D\x85\xC9", 3); size_t tx_nf = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8D\x45\xC0\x48\x89\x44\x24\x20", 9);     /* [rsp+20] = &rf */
    db_bytes(c, "\x48\x8B\x45\x38\x48\x89\x44\x24\x28", 9);     /* [rsp+28] = fmt ([rbp+0x38]) */
    db_bytes(c, "\x48\x8B\x45\xB8\x48\x89\x44\x24\x30", 9);     /* [rsp+30] = brush */
    db_call_iat_fix(c, fixes, SIAT_GDIP_DRAW_STRING);
    db_patch_here(c, tx_nf);
    db_bytes(c, "\x48\x8B\x4D\xB8", 4);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_BRUSH);
    db_patch_here(c, tx_nb);
    db_patch_here(c, tx_done);
    db_bytes(c, "\x48\x81\xC4\xA8\x04\x00\x00\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 18);
}

/*
 * Helper 3: pe_draw_tabs(rcx=gr, rdx=utf8_cstr, r8=int[4]{x,y,w,h}, r9d=fg_argb,
 *                        [rsp+0x28]=font_bold, [rsp+0x30]=fmt_center)
 * Splits utf8_cstr on '|' / '\n' and calls pe_draw_text per cell.
 * 6 pushes (48B) + ret (8B) = 56B; sub rsp, 0x268 (616B) -> 672B (16B aligned!).
 * Locals below [rbp-48]:
 *   [rbp-52] = cnt, [rbp-56] = seg_w, [rbp-60] = idx, [rbp-64] = fg_argb
 *   [rbp-80..-65] = cell_rc[4], [rbp-592..-81] = char tmp[512]
 */
static void emit_direct_pe_tab_labels(DirectBin *c, size_t tx_off, size_t *tab_off_out) {
    *tab_off_out = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57", 13);
    db_bytes(c, "\x48\x81\xEC\x68\x02\x00\x00", 7);
    db_bytes(c, "\x49\x89\xCC", 3);                         /* r12 = gr */
    db_bytes(c, "\x49\x89\xD5", 3);                         /* r13 = utf8 */
    db_bytes(c, "\x4D\x89\xC6", 3);                         /* r14 = rect_i4 */
    db_bytes(c, "\x44\x89\x4D\xC0", 4);                     /* [rbp-64] = fg_argb */
    /* Count segments separated by '|' or '\n' */
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);         /* eax=i, ecx=cnt=1 */
    size_t tl_cnt = c->len;
    db_bytes(c, "\x41\x0F\xB6\x54\x05\x00\x84\xD2", 8);     /* movzx edx, byte [r13+rax] */
    size_t tl_ce = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t t_s1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t t_s2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, t_s1); db_bytes(c, "\xFF\xC1", 2);
    db_patch_here(c, t_s2); db_bytes(c, "\xFF\xC0\x3D\xFF\x01\x00\x00", 7);
    size_t tl_cmax = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, tl_cnt);
    db_patch_here(c, tl_ce); db_patch_here(c, tl_cmax);
    db_bytes(c, "\x89\x4D\xCC", 3);                         /* [rbp-52] = cnt */
    db_bytes(c, "\x41\x8B\x46\x08\x31\xD2\xF7\xF1\x89\x45\xC8", 11); /* [rbp-56] = w / cnt */
    db_bytes(c, "\x45\x31\xFF", 3);                         /* r15d = idx = 0 */
    db_bytes(c, "\x31\xDB", 2);                             /* ebx = scan pos = 0 */

    size_t tl_seg = c->len;
    db_bytes(c, "\x44\x3B\x7D\xCC", 4);                     /* cmp r15d, cnt */
    size_t tl_done = db_jcc_rel32(c, 0x8D);
    /* Copy segment into tmp[512] at [rbp-592] */
    db_bytes(c, "\x31\xC9", 2);                             /* ecx = out_len = 0 */
    size_t tl_cp = c->len;
    db_bytes(c, "\x41\x0F\xB6\x54\x1D\x00", 6);             /* movzx edx, byte [r13+rbx] */
    db_bytes(c, "\x84\xD2", 2); size_t cp_end0 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t cp_end1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t cp_end2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFE\x01\x00\x00", 6); size_t cp_full = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x48\x8D\x85", 3); db_u32(c, (uint32_t)-592);
    db_bytes(c, "\x88\x14\x08\xFF\xC1", 5);
    db_patch_here(c, cp_full);
    db_bytes(c, "\xFF\xC3", 2);
    db_jmp_to(c, tl_cp);
    db_patch_here(c, cp_end1); db_patch_here(c, cp_end2);
    db_bytes(c, "\xFF\xC3", 2);                             /* skip separator */
    db_patch_here(c, cp_end0);
    db_bytes(c, "\x48\x8D\x85", 3); db_u32(c, (uint32_t)-592);
    db_bytes(c, "\xC6\x04\x08\x00", 4);                     /* NUL terminate */
    /* Build cell_rc[4] at [rbp-80] */
    db_bytes(c, "\x44\x89\xF8\x0F\xAF\x45\xC8", 7);         /* eax = idx * seg_w */
    db_bytes(c, "\x41\x03\x46\x00\x89\x45\xB0", 7);         /* cell_x = orig_x + idx * seg_w */
    db_bytes(c, "\x41\x8B\x56\x04\x89\x55\xB4", 7);         /* cell_y = orig_y */
    db_bytes(c, "\x8B\x55\xC8", 3);                         /* edx = seg_w */
    db_bytes(c, "\x41\x8D\x4F\x01\x3B\x4D\xCC", 7);         /* if idx + 1 == cnt -> w = orig_x + orig_w - cell_x */
    size_t not_last = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x41\x8B\x56\x00\x41\x03\x56\x08\x2B\x55\xB0", 11);
    db_patch_here(c, not_last);
    db_bytes(c, "\x89\x55\xB8", 3);                         /* cell_w */
    db_bytes(c, "\x41\x8B\x56\x0C\x89\x55\xBC", 7);         /* cell_h = orig_h */
    /* pe_draw_text(gr, tmp, &cell_rc, fg_argb, font_bold, fmt_center) */
    db_bytes(c, "\x4C\x89\xE1", 3);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-592);
    db_bytes(c, "\x4C\x8D\x45\xB0", 4);
    db_bytes(c, "\x44\x8B\x4D\xC0", 4);
    db_bytes(c, "\x48\x8B\x45\x30\x48\x89\x44\x24\x20", 9);
    db_bytes(c, "\x48\x8B\x45\x38\x48\x89\x44\x24\x28", 9);
    db_call_to(c, tx_off);
    db_bytes(c, "\x41\xFF\xC7", 3);                         /* idx++ */
    db_jmp_to(c, tl_seg);
    db_patch_here(c, tl_done);
    db_bytes(c, "\x48\x81\xC4\x68\x02\x00\x00\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 18);
}

static void emit_direct_ui_stubs(DirectBin *c, FixList *fixes, const DirectUiLayout *ul, UiStubOffs *out) {
    uint32_t bg_rgb    = ul->dark ? CZ_UI_BG_DARK      : CZ_UI_BG_LIGHT;
    uint32_t fg_rgb    = ul->dark ? CZ_UI_FG_DARK      : CZ_UI_FG_LIGHT;
    uint32_t btn_rgb   = ul->dark ? CZ_UI_BTN_BG_DARK  : CZ_UI_BTN_BG_LIGHT;
    uint32_t inp_rgb   = ul->dark ? CZ_UI_INP_BG_DARK  : CZ_UI_INP_BG_LIGHT;
    uint32_t brd_rgb   = ul->dark ? CZ_UI_BORDER_DARK  : CZ_UI_BORDER_LIGHT;
    uint32_t tab_act   = ul->dark ? CZ_UI_TAB_ACT_DARK : CZ_UI_TAB_ACT_LIGHT;
    uint32_t tab_idl   = ul->dark ? CZ_UI_BAR_DARK     : CZ_UI_TAB_IDLE_LIGHT;
    uint32_t acc_rgb   = CZ_UI_ACCENT;
    uint32_t bg_col    = rgb_to_cref(bg_rgb);
    uint32_t acc_argb  = CZ_UI_ARGB(acc_rgb);
    uint32_t wht_argb  = CZ_UI_ARGB(CZ_UI_ACCENT_TEXT);
    size_t rr_off = 0, tx_off = 0, tab_off = 0;
    emit_direct_pe_gdip_helpers(c, fixes, &rr_off, &tx_off);
    emit_direct_pe_tab_labels(c, tx_off, &tab_off);

    /* cz_ui_set_text(ecx=wid, rdx=ptr, r8=len) */
    out->set_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_loop = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t st_done = db_jcc_rel32(c, 0x83); /* jae done */
    db_bytes(c, "\x41\x39\x49\x04", 4);     /* cmp [r9+4], ecx */
    size_t st_found = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20", 4);     /* add r9, 32 */
    db_bytes(c, "\x49\x81\xC2\x00\x02\x00\x00", 7); /* add r10, 512 */
    db_bytes(c, "\xFF\xC0", 2);             /* inc eax */
    db_jmp_to(c, st_loop);
    db_patch_here(c, st_found);
    db_bytes(c, "\x49\x81\xF8\xFF\x01\x00\x00", 7); /* cmp r8, 511 */
    size_t st_lok = db_jcc_rel32(c, 0x86);
    db_bytes(c, "\x41\xB8\xFF\x01\x00\x00", 6);     /* mov r8d, 511 */
    db_patch_here(c, st_lok);
    db_bytes(c, "\x31\xC0", 2);
    size_t st_cp = c->len;
    db_bytes(c, "\x4C\x39\xC0", 3);         /* cmp rax, r8 */
    size_t st_cp_end = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x8A\x0C\x02", 3);         /* mov cl, [rdx+rax] */
    db_bytes(c, "\x41\x88\x0C\x02", 4);     /* mov [r10+rax], cl */
    db_bytes(c, "\x48\xFF\xC0", 3);
    db_jmp_to(c, st_cp);
    db_patch_here(c, st_cp_end);
    db_bytes(c, "\x41\xC6\x04\x02\x00", 5); /* mov byte [r10+rax], 0 */
    db_patch_here(c, st_done);
    db_u8(c, 0xC3);

    /* cz_ui_get_text(ecx=wid) -> rax=ptr, rdx=len */
    out->get_text_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t gt_l = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t gt_miss = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t gt_hit = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20", 4);
    db_bytes(c, "\x49\x81\xC2\x00\x02\x00\x00", 7);
    db_bytes(c, "\xFF\xC0", 2);
    db_jmp_to(c, gt_l);
    db_patch_here(c, gt_hit);
    db_bytes(c, "\x4C\x89\xD0\x31\xD2", 5);
    size_t gt_ll = c->len;
    db_bytes(c, "\x80\x3C\x10\x00", 4);
    size_t gt_le = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\xFF\xC2\x48\x81\xFA\xFF\x01\x00\x00", 10);
    size_t gt_lc = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, gt_ll);
    db_patch_here(c, gt_le); db_patch_here(c, gt_lc);
    db_u8(c, 0xC3);
    db_patch_here(c, gt_miss);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_RT_FALSE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xD2\xC3", 3);

    /* cz_ui_set_value(ecx=wid, rdx=val) */
    out->set_value_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x31\xC0", 2);
    size_t sv_l = c->len;
    db_u8(c, 0x3D); db_u32(c, ul->count);
    size_t sv_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t sv_f = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\xFF\xC0", 6);
    db_jmp_to(c, sv_l);
    db_patch_here(c, sv_f);
    db_bytes(c, "\x41\x89\x51\x1C", 4);
    db_patch_here(c, sv_d);
    db_u8(c, 0xC3);

    /* cz_ui_get_value(ecx=wid) -> rax */
    out->get_value_off = c->len;
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xD2", 3);
    size_t gv_l = c->len;
    db_bytes(c, "\x41\x81\xFA", 3); db_u32(c, ul->count);
    size_t gv_d = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x39\x49\x04", 4);
    size_t gv_f = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x49\x83\xC1\x20\x41\xFF\xC2", 7);
    db_jmp_to(c, gv_l);
    db_patch_here(c, gv_f);
    db_bytes(c, "\x49\x63\x41\x1C\xC3", 5);
    db_patch_here(c, gv_d);
    db_bytes(c, "\x31\xC0\xC3", 3);

    /* cz_ui_mark_dirty(ecx=wid) */
    out->mark_dirty_off = c->len;
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x08", 3);         /* mov rcx, [rax] */
    db_bytes(c, "\x48\x85\xC9", 3);
    size_t md_skip = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x31\xD2", 2);
    db_bytes(c, "\x41\xB8\x01\x00\x00\x00", 6);
    db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
    db_patch_here(c, md_skip);
    db_bytes(c, "\x48\x83\xC4\x28\xC3", 5);

    /* cz_wnd_proc(rcx=hwnd, edx=msg, r8=wparam, r9=lparam) */
    out->wndproc_off = c->len;
    db_bytes(c, "\x81\xFA\x02\x00\x00\x00", 6); /* WM_DESTROY */
    size_t wp_not_des = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x83\xEC\x28\x31\xC9", 6);
    db_call_iat_fix(c, fixes, SIAT_POST_QUIT_MESSAGE);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);

    db_patch_here(c, wp_not_des);
    db_bytes(c, "\x81\xFA\x14\x00\x00\x00", 6); /* WM_ERASEBKGND -> return 1 (avoid flicker) */
    size_t wp_not_ebg = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB8\x01\x00\x00\x00\xC3", 6);

    db_patch_here(c, wp_not_ebg);
    db_bytes(c, "\x81\xFA\x0F\x00\x00\x00", 6); /* WM_PAINT */
    size_t wp_not_pnt = db_jcc_rel32(c, 0x85);
    /* prologue: 6 pushes (48B) + ret (8B) = 56B; sub rsp, 0x158 (344B) -> 400B total = 16B aligned! */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57", 13);
    db_bytes(c, "\x48\x81\xEC\x58\x01\x00\x00", 7);
    db_bytes(c, "\x48\x89\xCB", 3);                                 /* mov rbx, rcx (hwnd) */
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-120);      /* ps [rbp-120] */
    db_call_iat_fix(c, fixes, SIAT_BEGIN_PAINT);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-176);      /* [rbp-176] = screen hdc */
    db_bytes(c, "\x49\x89\xC4", 3);                                 /* r12 = dst hdc */
    db_bytes(c, "\x48\x89\xD9", 3);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);      /* client rc [rbp-136] */
    db_call_iat_fix(c, fixes, SIAT_GET_CLIENT_RECT);
    /* Double-buffer offscreen DC/bitmap if cw>0 && ch>0 */
    db_bytes(c, "\x48\xC7\x85", 3); db_u32(c, (uint32_t)-184); db_u32(c, 0); /* memdc */
    db_bytes(c, "\x48\xC7\x85", 3); db_u32(c, (uint32_t)-192); db_u32(c, 0); /* membmp */
    db_bytes(c, "\x48\xC7\x85", 3); db_u32(c, (uint32_t)-200); db_u32(c, 0); /* oldbmp */
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x2B\x85", 2); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-204);          /* cw */
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-124);
    db_bytes(c, "\x2B\x85", 2); db_u32(c, (uint32_t)-132);
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-208);          /* ch */
    db_bytes(c, "\x83\xBD", 2); db_u32(c, (uint32_t)-204); db_u8(c, 0); size_t db_s1 = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x83\xBD", 2); db_u32(c, (uint32_t)-208); db_u8(c, 0); size_t db_s2 = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x4C\x89\xE1", 3);
    db_call_iat_fix(c, fixes, SIAT_CREATE_COMPAT_DC);
    db_bytes(c, "\x48\x85\xC0", 3); size_t db_s3 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-184);
    db_bytes(c, "\x4C\x89\xE1\x8B\x95", 5); db_u32(c, (uint32_t)-204);
    db_bytes(c, "\x44\x8B\x85", 3); db_u32(c, (uint32_t)-208);
    db_call_iat_fix(c, fixes, SIAT_CREATE_COMPAT_BMP);
    db_bytes(c, "\x48\x85\xC0", 3); size_t db_s4 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-192);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-184);
    db_bytes(c, "\x48\x89\xC2", 3);
    db_call_iat_fix(c, fixes, SIAT_SELECT_OBJECT);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-200);
    db_bytes(c, "\x4C\x8B\xA5", 3); db_u32(c, (uint32_t)-184);      /* r12 = memdc */
    db_patch_here(c, db_s1); db_patch_here(c, db_s2); db_patch_here(c, db_s3); db_patch_here(c, db_s4);

    /* GDI+ Graphics from dst HDC ([rbp-216] = gr) */
    db_bytes(c, "\x48\xC7\x85", 3); db_u32(c, (uint32_t)-216); db_u32(c, 0);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-216);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_FROM_HDC);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x85\xC9", 3);
    size_t gp_ok = db_jcc_rel32(c, 0x85);
    /* Fallback clear if GDI+ unavailable */
    db_u8(c, 0xB9); db_u32(c, bg_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x49\x89\xC5\x4C\x89\xE1\x48\x8D\x95", 9); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x4D\x89\xE8", 3);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x4C\x89\xE9", 3);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    size_t gp_end_fb = db_jmp_rel32(c);

    db_patch_here(c, gp_ok);
    /* SmoothingModeAntiAlias = 4, TextRenderingHintClearTypeGridFit = 5 */
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216); db_bytes(c, "\xBA\x04\x00\x00\x00", 5);
    db_call_iat_fix(c, fixes, SIAT_GDIP_SET_SMOOTHING);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216); db_bytes(c, "\xBA\x05\x00\x00\x00", 5);
    db_call_iat_fix(c, fixes, SIAT_GDIP_SET_TEXT_HINT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216); db_u8(c, 0xBA); db_u32(c, CZ_UI_ARGB(bg_rgb));
    db_call_iat_fix(c, fixes, SIAT_GDIP_CLEAR);

    /* Load GDI+ cached handles from ui_hwnd_rva + 16..48 */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x48\x18\x48\x89\x8D", 7); db_u32(c, (uint32_t)-224); /* fmt_left */
    db_bytes(c, "\x48\x8B\x48\x20\x48\x89\x8D", 7); db_u32(c, (uint32_t)-232); /* fmt_center */
    db_bytes(c, "\x48\x8B\x48\x28\x48\x89\x8D", 7); db_u32(c, (uint32_t)-240); /* font_reg */
    db_bytes(c, "\x48\x8B\x48\x30\x48\x89\x8D", 7); db_u32(c, (uint32_t)-248); /* font_bold */

    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x3D", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xED", 3); /* r13d = i */
    size_t dr_loop = c->len;
    db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, ul->count);
    size_t dr_done = db_jcc_rel32(c, 0x83);
    /* Copy {x, y, w, h} -> [rbp-136] */
    db_bytes(c, "\x41\x8B\x46\x08\x89\x85", 6); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\x8B\x4E\x0C\x89\x8D", 6); db_u32(c, (uint32_t)-132);
    db_bytes(c, "\x41\x8B\x46\x10\x89\x85", 6); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x41\x8B\x4E\x14\x89\x8D", 6); db_u32(c, (uint32_t)-124);

    /* Check kind */
    db_bytes(c, "\x41\x8B\x06", 3);
    db_bytes(c, "\x83\xF8\x04", 3); size_t k_btn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0A", 3); size_t k_tab = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3); size_t k_inp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x09", 3); size_t k_ta  = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0B", 3); size_t k_lst = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0C", 3); size_t k_tbl = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3); size_t k_chk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x07", 3); size_t k_prg = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x08", 3); size_t k_sld = db_jcc_rel32(c, 0x84);
    size_t go_lbl = db_jmp_rel32(c);

    /* BUTTON (4) / TAB (10) */
    db_patch_here(c, k_btn); db_patch_here(c, k_tab);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, (uint32_t)CZ_UI_RADIUS_BTN);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, CZ_UI_ARGB(btn_rgb));
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, CZ_UI_ARGB(brd_rgb));
    db_bytes(c, "\xC7\x44\x24\x28\x01\x00\x00\x00", 8);
    db_call_to(c, rr_off);
    /* Active bottom bar for TAB (10) */
    db_bytes(c, "\x41\x83\x3E\x0A", 4); size_t not_t = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);
    size_t tc_l = c->len;
    db_bytes(c, "\x41\x0F\xB6\x14\x07\x84\xD2", 7); size_t tc_e = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t tc1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t tc2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, tc1); db_bytes(c, "\xFF\xC1", 2);
    db_patch_here(c, tc2); db_bytes(c, "\xFF\xC0\x3D\xFF\x00\x00\x00", 7);
    db_bytes(c, "\x0F\x82", 2); db_u32(c, (uint32_t)((int32_t)tc_l - (int32_t)(c->len + 4u)));
    db_patch_here(c, tc_e);
    db_bytes(c, "\x41\x8B\x46\x10\x31\xD2\xF7\xF1\x89\xC2", 10); /* edx=seg */
    db_bytes(c, "\x41\x8B\x46\x1C\x85\xC0", 6); size_t tg0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, tg0); db_bytes(c, "\x39\xC8", 2); size_t tlt = db_jcc_rel32(c, 0x8C); db_bytes(c, "\x8D\x41\xFF", 3);
    db_patch_here(c, tlt); db_bytes(c, "\x0F\xAF\xC2\x41\x03\x46\x08", 7);
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x41\x8B\x4E\x0C\x41\x03\x4E\x14\x83\xE9\x03\x89\x8D", 13); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\x89\x95", 2); db_u32(c, (uint32_t)-152);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-148); db_u32(c, 3u);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x45\x31\xC0", 3); db_bytes(c, "\x41\xB9", 2); db_u32(c, acc_argb);
    db_bytes(c, "\xC7\x44\x24\x20\x00\x00\x00\x00\xC7\x44\x24\x28\x00\x00\x00\x00", 16);
    db_call_to(c, rr_off);
    /* Suppress unused locals if needed */
    (void)tab_act; (void)tab_idl;
    db_patch_here(c, not_t);
    /* Centered bold text (split by '|' for TAB=10, single text for BUTTON=4) */
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x4C\x89\xFA", 3);
    db_bytes(c, "\x4C\x8D\x85", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, CZ_UI_ARGB(fg_rgb));
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-248); db_bytes(c, "\x48\x89\x44\x24\x20", 5);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-232); db_bytes(c, "\x48\x89\x44\x24\x28", 5);
    db_bytes(c, "\x41\x83\x3E\x0A", 4);
    size_t bt_is_tab = db_jcc_rel32(c, 0x84);
    db_call_to(c, tx_off);
    size_t bt_tx_done = db_jmp_rel32(c);
    db_patch_here(c, bt_is_tab);
    db_call_to(c, tab_off);
    db_patch_here(c, bt_tx_done);
    size_t skip_bt = db_jmp_rel32(c);

    /* INPUT (5) / TEXTAREA (9) / LIST (11) / TABLE (12) */
    db_patch_here(c, k_inp); db_patch_here(c, k_ta); db_patch_here(c, k_lst); db_patch_here(c, k_tbl);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, (uint32_t)CZ_UI_RADIUS_INPUT);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, CZ_UI_ARGB(inp_rgb));
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, CZ_UI_ARGB(brd_rgb));
    db_bytes(c, "\xC7\x44\x24\x28\x01\x00\x00\x00", 8);
    db_call_to(c, rr_off);
    /* Active left accent bar for LIST (11) / TABLE (12) */
    db_bytes(c, "\x41\x83\x3E\x0B", 4); size_t is_l11 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\x83\x3E\x0C", 4); size_t not_l = db_jcc_rel32(c, 0x85);
    db_patch_here(c, is_l11);
    db_bytes(c, "\x41\x8B\x46\x1C\x85\xC0", 6); size_t lg0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, lg0);
    db_bytes(c, "\x6B\xC0", 2); db_u8(c, (uint8_t)CZ_UI_LIST_ROW_H);
    db_bytes(c, "\x41\x8B\x4E\x14\x83\xE9", 6); db_u8(c, (uint8_t)CZ_UI_LIST_ROW_H);
    db_bytes(c, "\x39\xC8", 2); size_t lok = db_jcc_rel32(c, 0x8E); db_bytes(c, "\x89\xC8", 2);
    db_patch_here(c, lok);
    db_bytes(c, "\x41\x8B\x56\x08\x83\xC2\x03\x89\x95", 9); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x41\x03\x46\x0C\x83\xC0\x03\x89\x85", 9); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-152); db_u32(c, 4u);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-148); db_u32(c, 18u);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x41\xB8\x02\x00\x00\x00\x41\xB9", 8); db_u32(c, acc_argb);
    db_bytes(c, "\xC7\x44\x24\x20\x00\x00\x00\x00\xC7\x44\x24\x28\x00\x00\x00\x00", 16);
    db_call_to(c, rr_off);
    db_patch_here(c, not_l);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-136); db_u8(c, 10);
    db_bytes(c, "\x83\xAD", 2); db_u32(c, (uint32_t)-128); db_u8(c, 20);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x4C\x89\xFA", 3);
    db_bytes(c, "\x4C\x8D\x85", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, CZ_UI_ARGB(fg_rgb));
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-240); db_bytes(c, "\x48\x89\x44\x24\x20", 5);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-224); db_bytes(c, "\x48\x89\x44\x24\x28", 5);
    db_call_to(c, tx_off);
    size_t skip_in = db_jmp_rel32(c);

    /* CHECKBOX (6) */
    db_patch_here(c, k_chk);
    db_bytes(c, "\x41\x8B\x46\x08\x83\xC0\x02\x89\x85", 9); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x41\x8B\x4E\x0C\x41\x8B\x56\x14\xD1\xFA\x01\xD1\x83\xE9\x09\x89\x8D", 17); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-152); db_u32(c, 18u);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-148); db_u32(c, 18u);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, CZ_UI_ARGB(ul->dark ? btn_rgb : CZ_UI_INP_BG_LIGHT));
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, CZ_UI_ARGB(brd_rgb));
    db_bytes(c, "\x41\xF6\x46\x1C\x01", 5); size_t ck_u = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, acc_argb);
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, acc_argb);
    db_patch_here(c, ck_u);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x41\xB8", 2); db_u32(c, (uint32_t)CZ_UI_RADIUS_CHECK);
    db_bytes(c, "\xC7\x44\x24\x28\x01\x00\x00\x00", 8);
    db_call_to(c, rr_off);
    /* Crisp anti-aliased checkmark lines when checked */
    db_bytes(c, "\x41\xF6\x46\x1C\x01", 5); size_t ck_no = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\xC7\x45\xC0\x00\x00\x00\x00", 8);
    db_u8(c, 0xB9); db_u32(c, wht_argb);
    db_bytes(c, "\xB8\x00\x00\x00\x40\x66\x0F\x6E\xC8", 9); /* xmm1 = 2.0f */
    db_bytes(c, "\x41\xB8\x02\x00\x00\x00\x4C\x8D\x4D\xC0", 10);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_PEN1);
    db_bytes(c, "\x48\x8B\x4D\xC0\x48\x85\xC9", 7); size_t ck_np = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xBA\x02\x00\x00\x00", 5); db_call_iat_fix(c, fixes, SIAT_GDIP_SET_PEN_SCAP);
    db_bytes(c, "\x48\x8B\x4D\xC0\xBA\x02\x00\x00\x00", 9); db_call_iat_fix(c, fixes, SIAT_GDIP_SET_PEN_ECAP);
    db_bytes(c, "\x48\x8B\x4D\xC0\xBA\x02\x00\x00\x00", 9); db_call_iat_fix(c, fixes, SIAT_GDIP_SET_PEN_JOIN);
    /* Line 1: (bx+4, by+9) -> (bx+8, by+13) */
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8B\x55\xC0", 4);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-160); db_bytes(c, "\x83\xC0\x04\xF3\x0F\x2A\xD0", 7);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-156); db_bytes(c, "\x83\xC0\x09\xF3\x0F\x2A\xD8", 7);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-160); db_bytes(c, "\x83\xC0\x08\xF3\x0F\x2A\xC0\xF3\x0F\x11\x44\x24\x20", 13);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-156); db_bytes(c, "\x83\xC0\x0D\xF3\x0F\x2A\xC0\xF3\x0F\x11\x44\x24\x28", 13);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DRAW_LINE);
    /* Line 2: (bx+8, by+13) -> (bx+14, by+5) */
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8B\x55\xC0", 4);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-160); db_bytes(c, "\x83\xC0\x08\xF3\x0F\x2A\xD0", 7);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-156); db_bytes(c, "\x83\xC0\x0D\xF3\x0F\x2A\xD8", 7);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-160); db_bytes(c, "\x83\xC0\x0E\xF3\x0F\x2A\xC0\xF3\x0F\x11\x44\x24\x20", 13);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-156); db_bytes(c, "\x83\xC0\x05\xF3\x0F\x2A\xC0\xF3\x0F\x11\x44\x24\x28", 13);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DRAW_LINE);
    db_bytes(c, "\x48\x8B\x4D\xC0", 4); db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_PEN);
    db_patch_here(c, ck_np); db_patch_here(c, ck_no);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-136); db_u8(c, 28);
    db_bytes(c, "\x83\xAD", 2); db_u32(c, (uint32_t)-128); db_u8(c, 28);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x4C\x89\xFA", 3);
    db_bytes(c, "\x4C\x8D\x85", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, CZ_UI_ARGB(fg_rgb));
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-240); db_bytes(c, "\x48\x89\x44\x24\x20", 5);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-224); db_bytes(c, "\x48\x89\x44\x24\x28", 5);
    db_call_to(c, tx_off);
    size_t skip_ck = db_jmp_rel32(c);

    /* LABEL (3) */
    db_patch_here(c, go_lbl);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x4C\x89\xFA", 3);
    db_bytes(c, "\x4C\x8D\x85", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x45\x8B\x4E\x18", 4); /* r9d = COLORREF -> convert BGR->ARGB! */
    db_bytes(c, "\x44\x89\xC8\x0F\xC8\xC1\xE8\x08\x0D\x00\x00\x00\xFF\x41\x89\xC1", 16); /* bswap eax; shr eax, 8; or FF000000 */
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-240); db_bytes(c, "\x48\x89\x44\x24\x20", 5);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-224); db_bytes(c, "\x48\x89\x44\x24\x28", 5);
    db_call_to(c, tx_off);
    size_t skip_lb = db_jmp_rel32(c);

    /* PROGRESS (7) / SLIDER (8) */
    db_patch_here(c, k_prg); db_patch_here(c, k_sld);
    db_bytes(c, "\x41\x8B\x46\x0C\x41\x8B\x4E\x14\xD1\xF9\x01\xC8\x83\xE8\x03\x89\x85", 17); db_u32(c, (uint32_t)-132);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-124); db_u32(c, 6u);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\xB8\x03\x00\x00\x00\x41\xB9", 8); db_u32(c, CZ_UI_ARGB(btn_rgb));
    db_bytes(c, "\xC7\x44\x24\x20\x00\x00\x00\x00\xC7\x44\x24\x28\x00\x00\x00\x00", 16);
    db_call_to(c, rr_off);
    /* Filled segment fw = (w * pct) / 100 */
    db_bytes(c, "\x41\x8B\x46\x10\x41\x0F\xAF\x46\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1", 18);
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x83\xF8\x02", 3); size_t pf_s = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\xB8\x03\x00\x00\x00\x41\xB9", 8); db_u32(c, acc_argb);
    db_bytes(c, "\xC7\x44\x24\x20\x00\x00\x00\x00\xC7\x44\x24\x28\x00\x00\x00\x00", 16);
    db_call_to(c, rr_off);
    db_patch_here(c, pf_s);
    /* Anti-aliased circular knob for SLIDER (8) */
    db_bytes(c, "\x41\x83\x3E\x08", 4); size_t not_sl = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\xC7\x45\xC0\x00\x00\x00\x00", 8);
    db_u8(c, 0xB9); db_u32(c, wht_argb); db_bytes(c, "\x48\x8D\x55\xC0", 4);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_SOLID_FILL);
    db_bytes(c, "\x48\x8B\x55\xC0\x48\x85\xD2", 7); size_t sl_nb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-136); db_bytes(c, "\x03\x85", 2); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x83\xE8\x07\xF3\x0F\x2A\xD0", 7); /* xmm2 = kx - 7 */
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-132); db_bytes(c, "\x83\xE8\x04\xF3\x0F\x2A\xD8", 7); /* xmm3 = cy - 7 */
    db_bytes(c, "\xC7\x44\x24\x20\x00\x00\x60\x41\xC7\x44\x24\x28\x00\x00\x60\x41", 16); /* 14.0f, 14.0f */
    db_call_iat_fix(c, fixes, SIAT_GDIP_FILL_ELLIPSE);
    db_bytes(c, "\x48\x8B\x4D\xC0", 4); db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_BRUSH);
    db_patch_here(c, sl_nb);
    db_bytes(c, "\x48\xC7\x45\xC0\x00\x00\x00\x00", 8);
    db_u8(c, 0xB9); db_u32(c, acc_argb);
    db_bytes(c, "\xB8\x00\x00\x00\x40\x66\x0F\x6E\xC8\x41\xB8\x02\x00\x00\x00\x4C\x8D\x4D\xC0", 19);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_PEN1);
    db_bytes(c, "\x48\x8B\x55\xC0\x48\x85\xD2", 7); size_t sl_np = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-136); db_bytes(c, "\x03\x85", 2); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x83\xE8\x07\xF3\x0F\x2A\xD0", 7);
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-132); db_bytes(c, "\x83\xE8\x04\xF3\x0F\x2A\xD8", 7);
    db_bytes(c, "\xC7\x44\x24\x20\x00\x00\x60\x41\xC7\x44\x24\x28\x00\x00\x60\x41", 16);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DRAW_ELLIPSE);
    db_bytes(c, "\x48\x8B\x4D\xC0", 4); db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_PEN);
    db_patch_here(c, sl_np); db_patch_here(c, not_sl);

    db_patch_here(c, skip_bt); db_patch_here(c, skip_in); db_patch_here(c, skip_ck); db_patch_here(c, skip_lb);
    db_bytes(c, "\x49\x83\xC6\x20", 4);
    db_bytes(c, "\x49\x81\xC7\x00\x02\x00\x00", 7);
    db_bytes(c, "\x41\xFF\xC5", 3);
    db_jmp_to(c, dr_loop);

    db_patch_here(c, dr_done);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-216);
    db_call_iat_fix(c, fixes, SIAT_GDIP_DELETE_GRAPHICS);
    db_patch_here(c, gp_end_fb);
    /* BitBlt back-buffer to screen HDC if created */
    db_bytes(c, "\x48\x83\xBD", 3); db_u32(c, (uint32_t)-184); db_u8(c, 0); size_t no_bb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x83\xBD", 3); db_u32(c, (uint32_t)-192); db_u8(c, 0); size_t no_bb2 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-176);
    db_bytes(c, "\x31\xD2\x45\x31\xC0", 5);
    db_bytes(c, "\x44\x8B\x8D", 3); db_u32(c, (uint32_t)-204); /* r9d = cw */
    db_bytes(c, "\x8B\x85", 2); db_u32(c, (uint32_t)-208); db_bytes(c, "\x89\x44\x24\x20", 4);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-184); db_bytes(c, "\x48\x89\x44\x24\x28", 5);
    db_bytes(c, "\xC7\x44\x24\x30\x00\x00\x00\x00\xC7\x44\x24\x38\x00\x00\x00\x00", 16);
    db_bytes(c, "\xC7\x44\x24\x40\x20\x00\xCC\x00", 8); /* SRCCOPY */
    db_call_iat_fix(c, fixes, SIAT_BIT_BLT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-184);
    db_bytes(c, "\x48\x8B\x95", 3); db_u32(c, (uint32_t)-200);
    db_call_iat_fix(c, fixes, SIAT_SELECT_OBJECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-192);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-184);
    db_call_iat_fix(c, fixes, SIAT_DELETE_DC);
    db_patch_here(c, no_bb); db_patch_here(c, no_bb2);
    db_bytes(c, "\x48\x89\xD9\x48\x8D\x95", 6); db_u32(c, (uint32_t)-120);
    db_call_iat_fix(c, fixes, SIAT_END_PAINT);
    db_bytes(c, "\x31\xC0\x48\x81\xC4\x58\x01\x00\x00", 9);
    db_bytes(c, "\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 11);

    /* WM_LBUTTONUP */
    db_patch_here(c, wp_not_pnt);
    db_bytes(c, "\x81\xFA\x02\x02\x00\x00", 6);
    size_t wp_not_lbu = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x48\x83\xEC\x30", 15);
    db_bytes(c, "\x48\x89\xCB", 3);                 /* mov rbx, rcx (hwnd) */
    db_bytes(c, "\x45\x0F\xBF\xE1", 4);             /* movsx r12d, r9w */
    db_bytes(c, "\x45\x89\xCD\x41\xC1\xFD\x10", 7); /* mov r13d, r9d; sar r13d, 16 */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC7\x00\xFF\xFF\xFF\xFF", 6);     /* focus_idx = -1 */
    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);

    size_t hit_done_jmps[256];
    size_t hd_cnt = 0;
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 &&
            lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11 && lf->kind != 12) continue;
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)lf->x);
        size_t m1 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFC", 3); db_u32(c, (uint32_t)(lf->x + lf->w));
        size_t m2 = db_jcc_rel32(c, 0x8D);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)lf->y);
        size_t m3 = db_jcc_rel32(c, 0x8C);
        db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, (uint32_t)(lf->y + lf->h));
        size_t m4 = db_jcc_rel32(c, 0x8D);
        if (lf->kind == 5 || lf->kind == 9) {
            db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
            db_bytes(c, "\xC7\x00", 2); db_u32(c, i); /* focus_idx = i */
        } else if (lf->kind == 6) {
            db_bytes(c, "\x41\x83\xB6", 3); db_u32(c, i * 32u + 28u); db_u8(c, 1);
        } else if (lf->kind == 8 && lf->w > 0) {
            /* slider: flags = ((mx - x) * 100) / w */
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
            db_bytes(c, "\x31\xD2\xB9\x14\x00\x00\x00\xF7\xF1", 9); /* (my - y) / 20 */
            db_u8(c, 0x3D); db_u32(c, segs);
            size_t lo_ok = db_jcc_rel32(c, 0x82);
            db_u8(c, 0xB8); db_u32(c, segs - 1u);
            db_patch_here(c, lo_ok);
            db_bytes(c, "\x41\x89\x86", 3); db_u32(c, i * 32u + 28u);
        }
        if (lf->event_fn_idx >= 0) {
            db_u8(c, 0xE8);
            fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)lf->event_fn_idx);
            db_u32(c, 0);
        }
        db_bytes(c, "\x48\x89\xD9\x31\xD2\x41\xB8\x01\x00\x00\x00", 11);
        db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
        if (hd_cnt < 256u) hit_done_jmps[hd_cnt++] = db_jmp_rel32(c);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    for (size_t k = 0; k < hd_cnt; k++) db_patch_here(c, hit_done_jmps[k]);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x30\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 15);

    /* WM_CHAR (0x0102): edit focused input/textarea widget text in-place */
    db_patch_here(c, wp_not_lbu);
    db_bytes(c, "\x81\xFA\x02\x01\x00\x00", 6);
    size_t wp_not_char = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x41\x83\xF8\x09", 4); /* Ignore Tab control char */
    size_t ch_ign_tab = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x8B\x10", 2);                     /* mov edx, [rax] (focus_idx) */
    db_bytes(c, "\x85\xD2", 2);
    size_t ch_done1 = db_jcc_rel32(c, 0x88);        /* js done */
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC1\xE2\x09\x4C\x01\xD2", 6);     /* rdx = texts + focus*512 */
    db_bytes(c, "\x31\xC0", 2);
    size_t ch_len = c->len;
    db_bytes(c, "\x80\x3C\x02\x00", 4);             /* cmp byte [rdx+rax], 0 */
    size_t ch_gotlen = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xFF\xC0", 2);
    db_bytes(c, "\x3D\xFF\x01\x00\x00", 5);
    size_t ch_lenend = db_jcc_rel32(c, 0x83);
    db_jmp_to(c, ch_len);
    db_patch_here(c, ch_gotlen);
    db_patch_here(c, ch_lenend);
    /* Also handle Shift+Backspace/Ctrl+Backspace (0x7F) clearing in WM_CHAR */
    db_bytes(c, "\x41\x83\xF8\x7F", 4);
    size_t ch_not_del = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xC6\x02\x00", 3);
    size_t ch_del_redraw = db_jmp_rel32(c);
    db_patch_here(c, ch_not_del);
    db_bytes(c, "\x41\x83\xF8\x08", 4);             /* Backspace? */
    size_t ch_not_bs = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x85\xC0", 2);
    size_t ch_bs_skip = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\xC6\x44\x02\xFF\x00", 5);         /* [rdx+rax-1] = 0 */
    size_t ch_redraw = db_jmp_rel32(c);
    db_patch_here(c, ch_not_bs);
    db_bytes(c, "\x41\x83\xF8\x0D", 4);             /* Enter -> '\n' */
    size_t ch_not_cr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x3D\xFF\x01\x00\x00", 5);
    size_t ch_cr_full = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\xC6\x04\x02\x0A\xC6\x44\x02\x01\x00", 9);
    size_t ch_cr_done = db_jmp_rel32(c);
    db_patch_here(c, ch_not_cr);
    db_bytes(c, "\x41\x83\xF8\x20", 4);
    size_t ch_skip2 = db_jcc_rel32(c, 0x82);        /* < 0x20 */
    db_bytes(c, "\x41\x83\xF8\x7E", 4);
    size_t ch_skip3 = db_jcc_rel32(c, 0x87);        /* > 0x7E */
    db_bytes(c, "\x3D\xFF\x01\x00\x00", 5);
    size_t ch_skip4 = db_jcc_rel32(c, 0x83);        /* >= 511 */
    db_bytes(c, "\x44\x88\x04\x02", 4);             /* [rdx+rax] = r8b */
    db_bytes(c, "\xC6\x44\x02\x01\x00", 5);         /* [rdx+rax+1] = 0 */
    db_patch_here(c, ch_redraw);
    db_patch_here(c, ch_del_redraw);
    db_patch_here(c, ch_cr_done);
    db_bytes(c, "\x31\xD2\x41\xB8\x01\x00\x00\x00", 8);
    db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
    db_patch_here(c, ch_done1);
    db_patch_here(c, ch_ign_tab);
    db_patch_here(c, ch_bs_skip);
    db_patch_here(c, ch_cr_full);
    db_patch_here(c, ch_skip2);
    db_patch_here(c, ch_skip3);
    db_patch_here(c, ch_skip4);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);

    /* WM_KEYDOWN (0x0100): VK_TAB focus cycling, VK_UP/VK_DOWN list/table nav, Ctrl+Back clear */
    db_patch_here(c, wp_not_char);
    db_bytes(c, "\x81\xFA\x00\x01\x00\x00", 6);
    size_t wp_not_kd = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x41\x83\xF8\x09", 4); /* r8d == VK_TAB */
    size_t kd_not_tab = db_jcc_rel32(c, 0x85);
    {
        uint32_t f_ids[64], nf = 0;
        for (uint32_t i = 0; i < ul->count && nf < 64u; i++) {
            int k = ul->leaves[i].kind;
            if (k == 5 || k == 9 || k == 11 || k == 12) f_ids[nf++] = i;
        }
        if (nf > 0) {
            db_bytes(c, "\x48\x83\xEC\x28", 4);
            db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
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
            db_bytes(c, "\x31\xD2\x41\xB8\x01\x00\x00\x00", 8);
            db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
            db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);
        } else {
            db_bytes(c, "\x31\xC0\xC3", 3);
        }
    }
    db_patch_here(c, kd_not_tab);
    /* VK_UP (0x26) / VK_DOWN (0x28): step active row of focused LIST/TABLE */
    db_bytes(c, "\x41\x83\xF8\x26", 4); size_t kd_is_up = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x41\x83\xF8\x28", 4); size_t kd_not_dn = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x8B\x10\x85\xD2", 4); size_t kd_nf = db_jcc_rel32(c, 0x88);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC1\xE2\x05\x48\x01\xD0", 6); /* rax = nodes + focus*32 */
    db_bytes(c, "\x83\x38\x0B", 3); size_t kd_okl = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\x38\x0C", 3); size_t kd_notl = db_jcc_rel32(c, 0x85);
    db_patch_here(c, kd_okl);
    db_bytes(c, "\xFF\x40\x1C", 3); /* flags++ (down) */
    size_t kd_rd = db_jmp_rel32(c);
    db_patch_here(c, kd_is_up);
    db_bytes(c, "\x48\x83\xEC\x28", 4);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x8B\x10\x85\xD2", 4); size_t kd_nf2 = db_jcc_rel32(c, 0x88);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC1\xE2\x05\x48\x01\xD0", 6);
    db_bytes(c, "\x83\x38\x0B", 3); size_t kd_oku = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\x38\x0C", 3); size_t kd_notl2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, kd_oku);
    db_bytes(c, "\x83\x78\x1C\x00", 4); size_t kd_z = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\xFF\x48\x1C", 3); /* flags-- (up) */
    db_patch_here(c, kd_rd);
    db_bytes(c, "\x31\xD2\x41\xB8\x01\x00\x00\x00", 8);
    db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
    db_patch_here(c, kd_nf); db_patch_here(c, kd_notl); db_patch_here(c, kd_nf2); db_patch_here(c, kd_notl2); db_patch_here(c, kd_z);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);
    db_patch_here(c, kd_not_dn);
    db_bytes(c, "\x31\xC0\xC3", 3);

    /* WM_TIMER (0x0113) */
    db_patch_here(c, wp_not_kd);
    db_bytes(c, "\x81\xFA\x13\x01\x00\x00", 6);
    size_t wp_def = db_jcc_rel32(c, 0x85);
    if (ul->timer_fn_idx >= 0) {
        db_bytes(c, "\x48\x83\xEC\x28", 4);
        db_u8(c, 0xE8);
        fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->timer_fn_idx);
        db_u32(c, 0);
        db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);
    } else {
        db_bytes(c, "\x31\xC0\xC3", 3);
    }

    /* default -> DefWindowProcA (block WM_CLOSE when close: false) */
    db_patch_here(c, wp_def);
    if (!(cz_win_effective_flags(ul->win_flags) & CZ_WF_CLOSE)) {
        db_bytes(c, "\x83\xFA\x10", 3); /* cmp edx, WM_CLOSE */
        size_t not_cl = db_jcc_rel32(c, 0x85);
        db_bytes(c, "\x31\xC0\xC3", 3);
        db_patch_here(c, not_cl);
    }
    db_bytes(c, "\xFF\x25", 2);
    fix_push(fixes, FIX_CALL_SYS_IAT, c->len, c->len + 4u, 0, SIAT_DEF_WINDOW_PROC_A);
    db_u32(c, 0);

    /* cz_ui_run() -> eax = 0 */
    out->run_off = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x48\x81\xEC\xF0\x00\x00\x00", 11); /* push rbp(8)+ret(8)=16; +240 = 256 (16B aligned) */
    /* Enable DPI awareness (Windows 7-11 compatible) */
    db_call_iat_fix(c, fixes, SIAT_SET_PROCESS_DPI_AWARE);
    /* Zero GdiplusStartupInput (24B at [rbp-96]) and initialize GDI+ */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\xC7\x45\xA0\x01\x00\x00\x00", 8);
    db_bytes(c, "\x48\xC7\x45\xA8\x00\x00\x00\x00", 8);
    db_bytes(c, "\x48\xC7\x45\xB0\x00\x00\x00\x00", 8);
    db_bytes(c, "\x48\x8D\x48\x10\x48\x8D\x55\xA0\x45\x31\xC0", 11);     /* token=[ui_hwnd+16], &in, NULL */
    db_call_iat_fix(c, fixes, SIAT_GDIP_STARTUP);
    /* Wait: GdiplusStartup(rcx=&token, rdx=&in, r8=NULL) — note: GdiplusStartup uses rbp-96! */
    /* StringFormat left ([ui_hwnd+24]) & center ([ui_hwnd+32]) with NoWrap=0x1000 */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xB9\x00\x10\x00\x00\x31\xD2\x4C\x8D\x40\x18", 11);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_FMT);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x48\x18\xBA\x01\x00\x00\x00", 9);
    db_call_iat_fix(c, fixes, SIAT_GDIP_SET_FMT_VALIGN);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xB9\x00\x10\x00\x00\x31\xD2\x4C\x8D\x40\x20", 11);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_FMT);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x48\x20\xBA\x01\x00\x00\x00", 9);
    db_call_iat_fix(c, fixes, SIAT_GDIP_SET_FMT_ALIGN);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x48\x20\xBA\x01\x00\x00\x00", 9);
    db_call_iat_fix(c, fixes, SIAT_GDIP_SET_FMT_VALIGN);
    /* FontFamily L"Segoe UI" via MultiByteToWideChar into [rbp-64], then Regular+Bold 13px fonts */
    db_bytes(c, "\xB9\xE9\xFD\x00\x00\x31\xD2\x4C\x8D\x05", 10);
    fix_push(fixes, FIX_LEA_UI_CLS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x49\x83\xC0\x0C", 4); /* offset +12 in ui_cls string = "Segoe UI\0" */
    db_bytes(c, "\x41\xB9\xFF\xFF\xFF\xFF\x48\x8D\x45\xC0\x48\x89\x44\x24\x20\xC7\x44\x24\x28\x10\x00\x00\x00", 23);
    db_call_iat_fix(c, fixes, SIAT_MULTI_BYTE_TO_WIDE_CHAR);
    db_bytes(c, "\x48\xC7\x45\x98\x00\x00\x00\x00", 8);
    db_bytes(c, "\x48\x8D\x4D\xC0\x31\xD2\x4C\x8D\x45\x98", 10);
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_FAMILY);
    db_bytes(c, "\x48\x8B\x4D\x98\x48\x85\xC9", 7); size_t ff_skip = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x44\x24\x20\x48\x83\x44\x24\x20\x28", 11); /* [rsp+20] = &font_reg ([ui_hwnd+40]) */
    db_bytes(c, "\xB8\x00\x00\x50\x41\x66\x0F\x6E\xC8", 9); /* xmm1 = 13.0f */
    db_bytes(c, "\x48\x8B\x4D\x98", 4);
    db_bytes(c, "\x45\x31\xC0\x41\xB9\x02\x00\x00\x00", 9); /* style=0 (Regular), unit=2 (UnitPixel) */
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_FONT);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x44\x24\x20\x48\x83\x44\x24\x20\x30", 11); /* [rsp+20] = &font_bold ([ui_hwnd+48]) */
    db_bytes(c, "\x48\x8B\x4D\x98", 4);
    db_bytes(c, "\xB8\x00\x00\x50\x41\x66\x0F\x6E\xC8", 9); /* xmm1 = 13.0f */
    db_bytes(c, "\x41\xB8\x01\x00\x00\x00\x41\xB9\x02\x00\x00\x00", 12); /* style=1 (Bold), unit=2 */
    db_call_iat_fix(c, fixes, SIAT_GDIP_CREATE_FONT);
    db_patch_here(c, ff_skip);
    db_bytes(c, "\x31\xC0", 2);
    for (int z = 0; z < 10; z++) {
        db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)(-80 + z * 8));
    }
    unsigned int win_style = 0x00CF0000u, win_exstyle = 0u, win_cls_extra = 0u;
    cz_win_to_win32_styles(ul->win_flags, &win_style, &win_exstyle, &win_cls_extra);
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-80); db_u32(c, 80u); /* cbSize */
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-76); db_u32(c, 3u | win_cls_extra); /* style (+CS_NOCLOSE) */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_WNDPROC, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-72);
    db_bytes(c, "\x31\xC9", 2);
    db_call_iat_fix(c, fixes, SIAT_GET_MODULE_HANDLE_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-56); /* wc.hInstance */
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-136); /* save hInst */
    db_bytes(c, "\x31\xC9\xBA\x00\x7F\x00\x00", 7); /* LoadCursorA(NULL, 32512) */
    db_call_iat_fix(c, fixes, SIAT_LOAD_CURSOR_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-40);
    /* LoadImageA(hInst, 1, IMAGE_ICON=1, 32, 32, 0) -> wc.hIcon ([rbp-48]) & [rbp-144] */
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\xBA\x01\x00\x00\x00\x41\xB8\x01\x00\x00\x00\x41\xB9\x20\x00\x00\x00", 17);
    db_bytes(c, "\xC7\x44\x24\x20\x20\x00\x00\x00\xC7\x44\x24\x28\x00\x00\x00\x00", 16);
    db_call_iat_fix(c, fixes, SIAT_LOAD_IMAGE_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-48);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    /* LoadImageA(hInst, 1, IMAGE_ICON=1, 16, 16, 0) -> wc.hIconSm ([rbp-8]) & [rbp-152] */
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\xBA\x01\x00\x00\x00\x41\xB8\x01\x00\x00\x00\x41\xB9\x10\x00\x00\x00", 17);
    db_bytes(c, "\xC7\x44\x24\x20\x10\x00\x00\x00\xC7\x44\x24\x28\x00\x00\x00\x00", 16);
    db_call_iat_fix(c, fixes, SIAT_LOAD_IMAGE_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-8);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-152);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_CLS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-16);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-80);
    db_call_iat_fix(c, fixes, SIAT_REGISTER_CLASS_EX_A);
    /* CreateWindowExA(exstyle, cls, title, style, CW_USEDEFAULT, CW_USEDEFAULT, w, h, 0, 0, hInst, 0) */
    db_u8(c, 0xB9); db_u32(c, win_exstyle);
    db_bytes(c, "\x48\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_CLS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_TITLE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\xB9", 2); db_u32(c, win_style);
    db_bytes(c, "\xC7\x44\x24\x20", 4); db_u32(c, 0x80000000u);
    db_bytes(c, "\xC7\x44\x24\x28", 4); db_u32(c, 0x80000000u);
    db_bytes(c, "\xC7\x44\x24\x30", 4); db_u32(c, (uint32_t)ul->width);
    db_bytes(c, "\xC7\x44\x24\x38", 4); db_u32(c, (uint32_t)ul->height);
    db_bytes(c, "\x48\xC7\x44\x24\x40\x00\x00\x00\x00", 9);
    db_bytes(c, "\x48\xC7\x44\x24\x48\x00\x00\x00\x00", 9);
    db_bytes(c, "\x48\x8B\x85", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x48\x89\x44\x24\x50", 5);
    db_bytes(c, "\x48\xC7\x44\x24\x58\x00\x00\x00\x00", 9);
    db_call_iat_fix(c, fixes, SIAT_CREATE_WINDOW_EX_A);
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x01", 3);
    /* Explicitly push title-bar (ICON_SMALL=0) and taskbar/Alt+Tab (ICON_BIG=1) icons via WM_SETICON */
    db_bytes(c, "\x4C\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4D\x85\xC9", 3); size_t ic_sb = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8B\x09\xBA\x80\x00\x00\x00\x41\xB8\x01\x00\x00\x00", 14);
    db_call_iat_fix(c, fixes, SIAT_SEND_MESSAGE_A);
    db_patch_here(c, ic_sb);
    db_bytes(c, "\x4C\x8B\x8D", 3); db_u32(c, (uint32_t)-152);
    db_bytes(c, "\x4D\x85\xC9", 3); size_t ic_ss = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x09\xBA\x80\x00\x00\x00\x45\x31\xC0", 11);
    db_call_iat_fix(c, fixes, SIAT_SEND_MESSAGE_A);
    db_patch_here(c, ic_ss);
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC7\x01\xFF\xFF\xFF\xFF", 6); /* focus_idx = -1 initially */
    /* Unpack compact NUL-terminated initial widget texts from .rdata -> .bss ui_texts[i * 512] */
    db_bytes(c, "\x4C\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_INIT_STRS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xC0", 3); /* r8d = 0 */
    size_t unp_outer = c->len;
    db_bytes(c, "\x41\x81\xF8", 3); db_u32(c, ul->count);
    size_t unp_done = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x31\xC9", 2); /* ecx = 0 */
    size_t unp_inner = c->len;
    db_bytes(c, "\x41\x8A\x01\x49\xFF\xC1\x84\xC0", 8); /* mov al,[r9]; inc r9; test al,al */
    size_t unp_nul = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x81\xF9\xFF\x01\x00\x00", 6); /* cmp ecx, 511 */
    size_t unp_skip = db_jcc_rel32(c, 0x83);
    db_bytes(c, "\x41\x88\x04\x0A\xFF\xC1", 6); /* mov [r10+rcx], al; inc ecx */
    db_patch_here(c, unp_skip);
    db_jmp_to(c, unp_inner);
    db_patch_here(c, unp_nul);
    db_bytes(c, "\x41\xC6\x04\x0A\x00", 5); /* mov byte [r10+rcx], 0 */
    db_bytes(c, "\x49\x81\xC2\x00\x02\x00\x00", 7); /* add r10, 512 */
    db_bytes(c, "\x41\xFF\xC0", 3); /* inc r8d */
    db_jmp_to(c, unp_outer);
    db_patch_here(c, unp_done);
    if (ul->load_fn_idx >= 0) {
        db_u8(c, 0xE8);
        fix_push(fixes, FIX_CALL_FN, c->len, c->len + 4u, 0, (uint32_t)ul->load_fn_idx);
        db_u32(c, 0);
    }
    if (ul->timer_fn_idx >= 0) {
        db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
        db_bytes(c, "\x48\x8B\x08", 3); /* rcx = hwnd */
        db_u8(c, 0xBA); db_u32(c, 42u); /* rdx = 42 */
        db_bytes(c, "\x41\xB8", 2); db_u32(c, (uint32_t)ul->tick_ms); /* r8d = tick_ms */
        db_bytes(c, "\x45\x31\xC9", 3); /* r9 = NULL */
        db_call_iat_fix(c, fixes, SIAT_SET_TIMER);
    }
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x08\xBA\x05\x00\x00\x00", 8);
    db_call_iat_fix(c, fixes, SIAT_SHOW_WINDOW);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_HWND, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x8B\x08", 3);
    db_call_iat_fix(c, fixes, SIAT_UPDATE_WINDOW);
    size_t msg_loop = c->len;
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x31\xD2\x45\x31\xC0\x45\x31\xC9", 8);
    db_call_iat_fix(c, fixes, SIAT_GET_MESSAGE_A);
    db_bytes(c, "\x85\xC0", 2);
    size_t msg_done = db_jcc_rel32(c, 0x8E);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-128);
    db_call_iat_fix(c, fixes, SIAT_TRANSLATE_MESSAGE);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-128);
    db_call_iat_fix(c, fixes, SIAT_DISPATCH_MESSAGE_A);
    db_jmp_to(c, msg_loop);
    db_patch_here(c, msg_done);
    db_bytes(c, "\x31\xC0\x48\x81\xC4\xF0\x00\x00\x00\x5D\xC3", 11);
}

bool direct_emit_pe64(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, DiagList *diags) {
    return direct_emit_pe64_pdb(mod, opt_level, subsystem, out, NULL, NULL, diags);
}

bool direct_emit_pe64_map(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, StrBuf *map_out, DiagList *diags) {
    return direct_emit_pe64_pdb(mod, opt_level, subsystem, out, map_out, NULL, diags);
}

bool direct_emit_pe64_pdb(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, StrBuf *map_out, DirectBin *pdb_out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    bool is_dll = (mod && mod->is_shared_lib);
    if (!mod || (!is_dll && mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ui_layout;
    memset(&ui_layout, 0, sizeof(ui_layout));
    bool has_ui = !is_dll && build_direct_ui_layout(mod, &ui_layout);
    FmtStubOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));

    /* _start / DllMain at offset 0 of .text (RVA 0x1000) */
    if (is_dll) {
        db_bytes(&code, "\xB8\x01\x00\x00\x00\xC3", 6); /* mov eax, 1; ret */
    } else {
        db_u8(&code, 0x48); db_u8(&code, 0x83); db_u8(&code, 0xEC); db_u8(&code, 0x28); /* sub rsp, 40 */
        if (mod->main_func_index >= 0) {
            db_u8(&code, 0xE8);
            fix_push(&fixes, FIX_CALL_FN, code.len, code.len + 4u, 0, (uint32_t)mod->main_func_index);
            db_u32(&code, 0);
        } else {
            db_u8(&code, 0xE8);
            fix_push(&fixes, FIX_CALL_UI_RUN, code.len, code.len + 4u, 0, 0);
            db_u32(&code, 0);
        }
        db_u8(&code, 0x89); db_u8(&code, 0xC1); /* mov ecx, eax */
        db_call_iat_fix(&code, &fixes, SIAT_EXIT_PROCESS);
        db_u8(&code, 0x0F); db_u8(&code, 0x0B); /* ud2 */
    }

    if (mod->needs_fmt_rt) emit_fmt_stubs(&code, &fixes, &fmt_offs);
    if (has_ui) emit_direct_ui_stubs(&code, &fixes, &ui_layout, &ui_offs);

    LineList lines; memset(&lines, 0, sizeof(lines));
    bool ok = emit_direct_code(mod, true, opt_level, &code, &fixes, fn_offs, lbl_offs, map_out ? &lines : NULL, diags);
    if (!ok) goto cleanup;

    /* Group externs + synthetic Win32 imports by DLL name. */
    DllGroup groups[16];
    uint32_t group_count = 0;
    memset(groups, 0, sizeof(groups));
    uint32_t exit_ext_idx = UINT32_MAX;
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        const IrExtern *ex = &mod->externs[i];
        char dname[64];
        size_t dl = ex->lib_name.len < 63u ? ex->lib_name.len : 63u;
        memcpy(dname, ex->lib_name.data, dl); dname[dl] = '\0';
        if (dl == 0) memcpy(dname, "kernel32.dll", 13u);
        if (str_eq_cstr(ex->sym_name, "ExitProcess")) exit_ext_idx = i;
        add_dll_sym(groups, &group_count, dname, i);
    }
    if (!is_dll && exit_ext_idx == UINT32_MAX) {
        add_dll_sym(groups, &group_count, SIAT_DLL[SIAT_EXIT_PROCESS], sys_iat_tag(SIAT_EXIT_PROCESS));
    }
    if (has_ui) {
        for (uint32_t s = 1; s < SIAT_COUNT; s++) {
            add_dll_sym(groups, &group_count, SIAT_DLL[s], sys_iat_tag(s));
        }
    }

    size_t text_vsize = code.len;
    size_t text_rsize = align_up(text_vsize, 0x200u);
    size_t text_rva = 0x1000u;
    size_t rdata_rva = text_rva + align_up(text_vsize, 0x1000u);

    /* Build .rdata (RW): strings + globals + rt_true/false + UI tables + IDT/ILT/IAT */
    DirectBin rdata; memset(&rdata, 0, sizeof(rdata));
    size_t *str_rvas = (size_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(size_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&rdata, 8u);
        str_rvas[i] = rdata_rva + rdata.len;
        if (mod->strings[i].data.len > 0) db_bytes(&rdata, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&rdata, 0);
    }
    size_t rt_true_rva = rdata_rva + rdata.len;
    db_bytes(&rdata, "true", 4);
    size_t rt_false_rva = rdata_rva + rdata.len;
    db_bytes(&rdata, "false", 5);

    db_pad_to(&rdata, 8u);
    size_t *glob_rvas = (size_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(size_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_rvas[i] = rdata_rva + rdata.len;
        db_u64(&rdata, mod->globals[i].init_u64);
    }

    size_t ui_nodes_rva = 0, ui_init_strs_rva = 0, ui_cls_rva = 0, ui_title_rva = 0;
    if (has_ui) {
        ui_cls_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, "CzDirectWin\0Segoe UI\0", 21);
        ui_title_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, ui_layout.title, strlen(ui_layout.title) + 1u);
        db_pad_to(&rdata, 8u);
        ui_nodes_rva = rdata_rva + rdata.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const DirectUiLeaf *lf = &ui_layout.leaves[i];
            db_u32(&rdata, (uint32_t)lf->kind);
            db_u32(&rdata, (uint32_t)lf->widget_id);
            db_u32(&rdata, (uint32_t)lf->x);
            db_u32(&rdata, (uint32_t)lf->y);
            db_u32(&rdata, (uint32_t)lf->w);
            db_u32(&rdata, (uint32_t)lf->h);
            db_u32(&rdata, lf->colorref);
            db_u32(&rdata, (uint32_t)lf->flags);
        }
        ui_init_strs_rva = rdata_rva + rdata.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            const char *tx = ui_layout.leaves[i].text;
            size_t tlen = 0;
            while (tlen < CZ_UI_TEXT_CAP - 1u && tx[tlen] != '\0') tlen++;
            if (tlen > 0) db_bytes(&rdata, tx, tlen);
            db_u8(&rdata, 0);
        }
    }

    db_pad_to(&rdata, 8u);
    size_t idt_off = rdata.len;
    size_t idt_rva = rdata_rva + idt_off;
    size_t idt_sz = (group_count > 0u) ? ((size_t)(group_count + 1u) * 20u) : 0u;
    if (idt_sz > 0u) db_zeros(&rdata, idt_sz);

    size_t *ext_iat_rva = (size_t *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(size_t));
    size_t sys_iat_rva[SIAT_COUNT];
    memset(sys_iat_rva, 0, sizeof(sys_iat_rva));
    size_t iat_start_off = 0, iat_end_off = 0;

    for (uint32_t g = 0; g < group_count; g++) {
        db_pad_to(&rdata, 8u);
        size_t ilt_off = rdata.len;
        size_t ilt_rva = rdata_rva + ilt_off;
        db_zeros(&rdata, (size_t)(groups[g].count + 1u) * 8u);

        size_t iat_off = rdata.len;
        size_t iat_rva = rdata_rva + iat_off;
        if (g == 0) iat_start_off = iat_off;
        db_zeros(&rdata, (size_t)(groups[g].count + 1u) * 8u);
        iat_end_off = rdata.len;

        size_t dll_name_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, groups[g].name, strlen(groups[g].name) + 1u);

        for (uint32_t k = 0; k < groups[g].count; k++) {
            uint32_t ei = groups[g].ext_indices[k];
            bool is_sys = (ei >= UINT32_MAX - SIAT_COUNT);
            uint32_t sid = is_sys ? (UINT32_MAX - 1u - ei) : 0u;
            const char *sname = is_sys ? SIAT_SYM[sid] : NULL;
            size_t slen = is_sys ? strlen(sname) : mod->externs[ei].sym_name.len;
            db_pad_to(&rdata, 2u);
            size_t hn_rva = rdata_rva + rdata.len;
            db_u16(&rdata, 0);
            if (is_sys) db_bytes(&rdata, sname, slen + 1u);
            else { db_bytes(&rdata, mod->externs[ei].sym_name.data, slen); db_u8(&rdata, 0); }
            patch_u64(&rdata, ilt_off + (size_t)k * 8u, hn_rva);
            patch_u64(&rdata, iat_off + (size_t)k * 8u, hn_rva);
            if (is_sys) sys_iat_rva[sid] = iat_rva + (size_t)k * 8u;
            else        ext_iat_rva[ei] = iat_rva + (size_t)k * 8u;
        }
        size_t desc = idt_off + (size_t)g * 20u;
        patch_u32(&rdata, desc + 0, (uint32_t)ilt_rva);
        patch_u32(&rdata, desc + 12, (uint32_t)dll_name_rva);
        patch_u32(&rdata, desc + 16, (uint32_t)iat_rva);
    }
    if (exit_ext_idx != UINT32_MAX) sys_iat_rva[SIAT_EXIT_PROCESS] = ext_iat_rva[exit_ext_idx];

    uint32_t exp_rva = 0u, exp_sz = 0u;
    if (is_dll) {
        uint32_t *exp_idx = NULL, exp_cnt = 0u;
        (void)cz_collect_exports(mod, &exp_idx, &exp_cnt);
        cz_pe_append_export_dir(&rdata, (uint32_t)rdata_rva, mod, mod->shared_lib_name, exp_idx, exp_cnt, (uint32_t)text_rva, fn_offs, &exp_rva, &exp_sz);
        free(exp_idx);
    }

    /* Optional CodeView RSDS debug directory (only when -g / --debug is passed) */
    uint8_t pdb_guid[16];
    memset(pdb_guid, 0, sizeof(pdb_guid));
    size_t dbg_dir_off = 0, cv_off = 0, cv_len = 0;
    bool has_pdb = (pdb_out != NULL);
    if (has_pdb) {
        const char *sf = (mod->source_file.len > 0 && mod->source_file.data) ? mod->source_file.data : "main.cz";
        char sf_buf[260];
        size_t sfl = (mod->source_file.len > 0 && mod->source_file.data) ? mod->source_file.len : 7u;
        if (sfl > 259u) sfl = 259u;
        memcpy(sf_buf, sf, sfl);
        sf_buf[sfl] = '\0';
        cz_pdb_compute_guid(sf_buf, code.data, code.len, pdb_guid);
        const char *pname = (mod->app_meta.pdb_name && mod->app_meta.pdb_name[0] != '\0') ? mod->app_meta.pdb_name : "app.pdb";
        db_pad_to(&rdata, 4u);
        cv_off = rdata.len;
        db_bytes(&rdata, "RSDS", 4u);
        db_bytes(&rdata, pdb_guid, 16u);
        db_u32(&rdata, 1u); /* Age = 1 */
        db_bytes(&rdata, pname, strlen(pname) + 1u);
        cv_len = rdata.len - cv_off;
        db_pad_to(&rdata, 4u);
        dbg_dir_off = rdata.len;
        db_u32(&rdata, 0u); /* Characteristics */
        db_u32(&rdata, 0u); /* TimeDateStamp */
        db_u16(&rdata, 0u); db_u16(&rdata, 0u); /* Major/MinorVersion */
        db_u32(&rdata, 2u); /* IMAGE_DEBUG_TYPE_CODEVIEW */
        db_u32(&rdata, (uint32_t)cv_len);
        db_u32(&rdata, (uint32_t)(rdata_rva + cv_off));
        db_u32(&rdata, (uint32_t)(0x200u + text_rsize + cv_off)); /* patched cleanly below if text_rsize unchanged */
    }

    size_t rdata_vsize = rdata.len;
    size_t rdata_rsize = align_up(rdata_vsize, 0x200u);
    size_t bss_rva = rdata_rva + align_up(rdata_vsize, 0x1000u);
    size_t fmt_pos_rva = bss_rva;
    size_t fmt_buf_rva = bss_rva + 8u;
    size_t ui_hwnd_rva = bss_rva + 8u + 16384u;
    size_t ui_focus_rva = ui_hwnd_rva + 8u;
    size_t ui_texts_rva = ui_hwnd_rva + 64u;
    size_t ui_texts_sz = has_ui ? ((size_t)ui_layout.count * CZ_UI_TEXT_CAP) : 0u;
    size_t bss_vsize = 8u + 16384u + 64u + ui_texts_sz;

    /* Resolve all fixups in .text */
    for (size_t i = 0; i < fixes.count; i++) {
        const Fixup *fx = &fixes.items[i];
        int64_t target_rva = 0;
        switch (fx->kind) {
            case FIX_JMP_LABEL:       target_rva = (int64_t)(text_rva + lbl_offs[fx->fn_idx][fx->target_id]); break;
            case FIX_CALL_FN:         target_rva = (int64_t)(text_rva + fn_offs[fx->target_id]); break;
            case FIX_CALL_EXTERN_IAT: target_rva = (int64_t)ext_iat_rva[fx->target_id]; break;
            case FIX_CALL_SYS_IAT:    target_rva = (int64_t)sys_iat_rva[fx->target_id]; break;
            case FIX_LEA_STR:         target_rva = (int64_t)str_rvas[fx->target_id]; break;
            case FIX_LEA_GLOBAL:      target_rva = (int64_t)glob_rvas[fx->target_id]; break;
            case FIX_LEA_FN:          target_rva = (int64_t)(text_rva + fn_offs[fx->target_id]); break;
            case FIX_LEA_FMT_POS:     target_rva = (int64_t)fmt_pos_rva; break;
            case FIX_LEA_FMT_BUF:     target_rva = (int64_t)fmt_buf_rva; break;
            case FIX_LEA_RT_TRUE:     target_rva = (int64_t)rt_true_rva; break;
            case FIX_LEA_RT_FALSE:    target_rva = (int64_t)rt_false_rva; break;
            case FIX_CALL_FMT_BEGIN:  target_rva = (int64_t)(text_rva + fmt_offs.begin_off); break;
            case FIX_CALL_FMT_STR:    target_rva = (int64_t)(text_rva + fmt_offs.str_off); break;
            case FIX_CALL_FMT_INT:    target_rva = (int64_t)(text_rva + fmt_offs.int_off); break;
            case FIX_CALL_FMT_FINISH: target_rva = (int64_t)(text_rva + fmt_offs.fin_off); break;
            case FIX_CALL_UI_SET_TEXT:   target_rva = (int64_t)(text_rva + ui_offs.set_text_off); break;
            case FIX_CALL_UI_GET_TEXT:   target_rva = (int64_t)(text_rva + ui_offs.get_text_off); break;
            case FIX_CALL_UI_SET_VALUE:  target_rva = (int64_t)(text_rva + ui_offs.set_value_off); break;
            case FIX_CALL_UI_GET_VALUE:  target_rva = (int64_t)(text_rva + ui_offs.get_value_off); break;
            case FIX_CALL_UI_MARK_DIRTY: target_rva = (int64_t)(text_rva + ui_offs.mark_dirty_off); break;
            case FIX_CALL_UI_RUN:     target_rva = (int64_t)(text_rva + ui_offs.run_off); break;
            case FIX_LEA_UI_NODES:     target_rva = (int64_t)ui_nodes_rva; break;
            case FIX_LEA_UI_TEXTS:     target_rva = (int64_t)ui_texts_rva; break;
            case FIX_LEA_UI_INIT_STRS: target_rva = (int64_t)ui_init_strs_rva; break;
            case FIX_LEA_UI_HWND:     target_rva = (int64_t)ui_hwnd_rva; break;
            case FIX_LEA_UI_FOCUS:    target_rva = (int64_t)ui_focus_rva; break;
            case FIX_LEA_UI_CLS:      target_rva = (int64_t)ui_cls_rva; break;
            case FIX_LEA_UI_TITLE:    target_rva = (int64_t)ui_title_rva; break;
            case FIX_LEA_UI_WNDPROC:  target_rva = (int64_t)(text_rva + ui_offs.wndproc_off); break;
            default: continue;
        }
        patch_i32(&code, fx->patch_off, (int32_t)(target_rva - (int64_t)(text_rva + fx->next_ip)));
    }

    uint16_t eff_sub = (uint16_t)((subsystem == 2u || subsystem == 3u) ? subsystem : (has_ui ? 2u : 3u));
    bool is_gui = !is_dll && (eff_sub == 2u);
    uint32_t rsrc_rva = (uint32_t)(bss_rva + align_up(bss_vsize, 0x1000u));
    DirectBin rsrc; memset(&rsrc, 0, sizeof(rsrc));
    bool has_rsrc = !is_dll && cz_pe_build_rsrc(mod, is_gui, rsrc_rva, &rsrc);
    size_t rsrc_vsize = has_rsrc ? rsrc.len : 0u;
    size_t rsrc_rsize = has_rsrc ? align_up(rsrc_vsize, 0x200u) : 0u;
    size_t size_of_image = has_rsrc ? (size_t)rsrc_rva + align_up(rsrc_vsize, 0x1000u) : (size_t)rsrc_rva;
    size_t hdr_size = 0x200u;

    /* DOS header */
    db_u8(out, 'M'); db_u8(out, 'Z'); db_zeros(out, 58); db_u32(out, 0x40u);
    /* PE signature + COFF header */
    db_bytes(out, "PE\0\0", 4);
    db_u16(out, 0x8664u);          /* Machine: AMD64 */
    db_u16(out, has_rsrc ? 4u : 3u); /* NumberOfSections (.text, .rdata, .bss[, .rsrc]) */
    db_u32(out, 0u);               /* TimeDateStamp */
    db_u32(out, 0u); db_u32(out, 0u);
    db_u16(out, 240u);             /* SizeOfOptionalHeader */
    db_u16(out, is_dll ? 0x2022u : 0x0022u);
    /* OptionalHeader64 */
    db_u16(out, 0x020Bu);          /* PE32+ */
    db_u8(out, 1); db_u8(out, 0);
    db_u32(out, (uint32_t)text_rsize);
    db_u32(out, (uint32_t)(rdata_rsize + rsrc_rsize));
    db_u32(out, (uint32_t)align_up(bss_vsize, 0x200u));
    db_u32(out, (uint32_t)text_rva);
    db_u32(out, (uint32_t)text_rva);
    db_u64(out, 0x140000000ULL);
    db_u32(out, 0x1000u);
    db_u32(out, 0x200u);
    db_u16(out, 6); db_u16(out, 0);
    db_u16(out, 0); db_u16(out, 0);
    db_u16(out, 6); db_u16(out, 0);
    db_u32(out, 0);
    db_u32(out, (uint32_t)size_of_image);
    db_u32(out, (uint32_t)hdr_size);
    db_u32(out, 0);
    db_u16(out, eff_sub);          /* 2 = WINDOWS_GUI, 3 = WINDOWS_CUI */
    db_u16(out, 0x0160u);          /* HIGH_ENTROPY_VA | DYNAMIC_BASE | NX_COMPAT (RIP-relative, 0 relocs needed) */
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u32(out, 0); db_u32(out, 16u);
    for (int d = 0; d < 16; d++) {
        if (d == 0 && exp_sz > 0u)        { db_u32(out, exp_rva); db_u32(out, exp_sz); }
        else if (d == 1 && idt_sz > 0u)   { db_u32(out, (uint32_t)idt_rva); db_u32(out, (uint32_t)idt_sz); }
        else if (d == 2 && has_rsrc)      { db_u32(out, rsrc_rva); db_u32(out, (uint32_t)rsrc_vsize); }
        else if (d == 6 && has_pdb)       { db_u32(out, (uint32_t)(rdata_rva + dbg_dir_off)); db_u32(out, 28u); }
        else if (d == 12 && iat_end_off > iat_start_off) { db_u32(out, (uint32_t)(rdata_rva + iat_start_off)); db_u32(out, (uint32_t)(iat_end_off - iat_start_off)); }
        else                              { db_u32(out, 0); db_u32(out, 0); }
    }
    /* Section 1: .text */
    db_bytes(out, ".text\0\0\0", 8);
    db_u32(out, (uint32_t)text_vsize); db_u32(out, (uint32_t)text_rva);
    db_u32(out, (uint32_t)text_rsize); db_u32(out, (uint32_t)hdr_size);
    db_zeros(out, 12); db_u32(out, 0x60000020u);
    /* Section 2: .rdata (RW) */
    db_bytes(out, ".rdata\0\0", 8);
    db_u32(out, (uint32_t)rdata_vsize); db_u32(out, (uint32_t)rdata_rva);
    db_u32(out, (uint32_t)rdata_rsize); db_u32(out, (uint32_t)(hdr_size + text_rsize));
    db_zeros(out, 12); db_u32(out, 0xC0000040u);
    /* Section 3: .bss (zero bytes on disk!) */
    db_bytes(out, ".bss\0\0\0\0", 8);
    db_u32(out, (uint32_t)bss_vsize); db_u32(out, (uint32_t)bss_rva);
    db_u32(out, 0u); db_u32(out, 0u);
    db_zeros(out, 12); db_u32(out, 0xC0000080u);
    if (has_rsrc) {
        /* Section 4: .rsrc (RO: icon, version info, UAC/DPI/Win7-11 manifest) */
        db_bytes(out, ".rsrc\0\0\0", 8);
        db_u32(out, (uint32_t)rsrc_vsize); db_u32(out, rsrc_rva);
        db_u32(out, (uint32_t)rsrc_rsize); db_u32(out, (uint32_t)(hdr_size + text_rsize + rdata_rsize));
        db_zeros(out, 12); db_u32(out, 0x40000040u);
    }
    db_pad_to(out, 0x200u);
    db_bytes(out, code.data, code.len);
    db_pad_to(out, 0x200u);
    db_bytes(out, rdata.data, rdata.len);
    if (has_rsrc) {
        db_pad_to(out, 0x200u);
        db_bytes(out, rsrc.data, rsrc.len);
    }
    db_pad_to(out, 0x200u);
    if (code.oom || rdata.oom || rsrc.oom || fixes.oom || out->oom) ok = false;
    direct_bin_destroy(&rsrc);

    if (ok && has_pdb) {
        uint32_t *fn_u32 = (uint32_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(uint32_t));
        CzPdbLine *plines = lines.count ? (CzPdbLine *)calloc(lines.count, sizeof(CzPdbLine)) : NULL;
        for (uint32_t fi = 0; fi < mod->func_count; fi++) fn_u32[fi] = (uint32_t)fn_offs[fi];
        for (size_t li = 0; li < lines.count; li++) {
            plines[li].text_off = (uint32_t)lines.items[li].off;
            plines[li].line = lines.items[li].line;
        }
        CzPdbSectionHdr secs[4];
        memset(secs, 0, sizeof(secs));
        memcpy(secs[0].name, ".text", 5u);
        secs[0].virtual_size = (uint32_t)text_vsize; secs[0].virtual_address = (uint32_t)text_rva;
        secs[0].raw_size = (uint32_t)text_rsize; secs[0].raw_ptr = (uint32_t)hdr_size;
        secs[0].characteristics = 0x60000020u;
        memcpy(secs[1].name, ".rdata", 6u);
        secs[1].virtual_size = (uint32_t)rdata_vsize; secs[1].virtual_address = (uint32_t)rdata_rva;
        secs[1].raw_size = (uint32_t)rdata_rsize; secs[1].raw_ptr = (uint32_t)(hdr_size + text_rsize);
        secs[1].characteristics = 0xC0000040u;
        memcpy(secs[2].name, ".bss", 4u);
        secs[2].virtual_size = (uint32_t)bss_vsize; secs[2].virtual_address = (uint32_t)bss_rva;
        secs[2].characteristics = 0xC0000080u;
        uint32_t scnt = 3u;
        if (has_rsrc) {
            memcpy(secs[3].name, ".rsrc", 5u);
            secs[3].virtual_size = (uint32_t)rsrc_vsize; secs[3].virtual_address = rsrc_rva;
            secs[3].raw_size = (uint32_t)rsrc_rsize; secs[3].raw_ptr = (uint32_t)(hdr_size + text_rsize + rdata_rsize);
            secs[3].characteristics = 0x40000040u;
            scnt = 4u;
        }
        if (!cz_pdb_build_msf70(mod, pdb_guid, 1u, fn_u32, plines, lines.count, secs, scnt, (uint32_t)text_vsize, pdb_out)) {
            ok = false;
        }
        free(fn_u32);
        free(plines);
    }

    if (ok && map_out) {
        strbuf_clear(map_out);
        const char *sf = (mod->source_file.len > 0 && mod->source_file.data) ? mod->source_file.data : "<unknown>";
        int sfl = (mod->source_file.len > 0 && mod->source_file.data) ? (int)mod->source_file.len : 9;
        strbuf_push_fmt(map_out, "# Cz-lang PE64 Debug Map (imageBase=0x140000000 textRVA=0x%zx)\nSOURCE %.*s\n", text_rva, sfl, sf);
        for (uint32_t fi = 0; fi < mod->func_count; fi++) {
            uint64_t rva = (uint64_t)(text_rva + fn_offs[fi]);
            uint64_t va = 0x140000000ULL + rva;
            strbuf_push_fmt(map_out, "FN 0x%llx 0x%llx %.*s\n",
                            (unsigned long long)rva, (unsigned long long)va,
                            (int)mod->funcs[fi].name.len, mod->funcs[fi].name.data);
        }
        for (size_t li = 0; li < lines.count; li++) {
            uint64_t rva = (uint64_t)(text_rva + lines.items[li].off);
            uint64_t va = 0x140000000ULL + rva;
            strbuf_push_fmt(map_out, "LINE 0x%llx 0x%llx %u\n",
                            (unsigned long long)rva, (unsigned long long)va,
                            lines.items[li].line);
        }
    }

    free(str_rvas);
    free(glob_rvas);
    free(ext_iat_rva);
    direct_bin_destroy(&rdata);
cleanup:
    free(lines.items);
    free(ui_layout.leaves);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fixes.items);
    direct_bin_destroy(&code);
    return ok;
}

