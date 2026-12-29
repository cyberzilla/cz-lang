#include "direct_internal.h"

typedef struct DllGroup {
    char name[64];
    uint32_t ext_indices[64];
    uint32_t count;
} DllGroup;

enum SysIatId {
    SIAT_EXIT_PROCESS = 0,
    SIAT_GET_MODULE_HANDLE_A,
    SIAT_LOAD_CURSOR_A,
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
    SIAT_CREATE_SOLID_BRUSH,
    SIAT_DELETE_OBJECT,
    SIAT_SET_BK_MODE,
    SIAT_SET_TEXT_COLOR,
    SIAT_SET_TIMER,
    SIAT_COUNT
};

static const char *const SIAT_DLL[SIAT_COUNT] = {
    "kernel32.dll", "kernel32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll", "user32.dll", "user32.dll", "user32.dll", "user32.dll",
    "user32.dll",
    "gdi32.dll", "gdi32.dll", "gdi32.dll", "gdi32.dll",
    "user32.dll"
};

static const char *const SIAT_SYM[SIAT_COUNT] = {
    "ExitProcess", "GetModuleHandleA",
    "LoadCursorA", "RegisterClassExA", "CreateWindowExA", "ShowWindow", "UpdateWindow",
    "GetMessageA", "TranslateMessage", "DispatchMessageA", "DefWindowProcA", "PostQuitMessage",
    "BeginPaint", "EndPaint", "FillRect", "DrawTextA", "GetClientRect",
    "InvalidateRect",
    "CreateSolidBrush", "DeleteObject", "SetBkMode", "SetTextColor",
    "SetTimer"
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

static void emit_direct_ui_stubs(DirectBin *c, FixList *fixes, const DirectUiLayout *ul, UiStubOffs *out) {
    uint32_t bg_col = ul->dark ? rgb_to_cref(0x0F172Au) : rgb_to_cref(0xF1F5F9u);
    uint32_t btn_col = ul->dark ? rgb_to_cref(0x334155u) : rgb_to_cref(0xCBD5E1u);
    uint32_t inp_col = ul->dark ? rgb_to_cref(0x1E293Bu) : rgb_to_cref(0xFFFFFFu);
    uint32_t acc_col = rgb_to_cref(0x38BDF8u);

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
    db_bytes(c, "\x81\xFA\x0F\x00\x00\x00", 6); /* WM_PAINT */
    size_t wp_not_pnt = db_jcc_rel32(c, 0x85);
    /* prologue: 5 pushes + sub rsp, 200 (16B aligned) */
    db_bytes(c, "\x55\x48\x89\xE5\x53\x41\x54\x41\x55\x41\x56\x41\x57", 13);
    db_bytes(c, "\x48\x81\xEC\xC8\x00\x00\x00", 7);
    db_bytes(c, "\x48\x89\xCB", 3);                         /* mov rbx, rcx (hwnd) */
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-120); /* lea rdx, [rbp-120] (ps) */
    db_call_iat_fix(c, fixes, SIAT_BEGIN_PAINT);
    db_bytes(c, "\x49\x89\xC4", 3);                         /* mov r12, rax (hdc) */
    db_bytes(c, "\x48\x89\xD9", 3);                         /* mov rcx, rbx */
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136); /* lea rdx, [rbp-136] (rc) */
    db_call_iat_fix(c, fixes, SIAT_GET_CLIENT_RECT);
    db_u8(c, 0xB9); db_u32(c, bg_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x49\x89\xC5", 3);                         /* mov r13, rax (hbr) */
    db_bytes(c, "\x4C\x89\xE1", 3);                         /* mov rcx, r12 */
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x4D\x89\xE8", 3);                         /* mov r8, r13 */
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x4C\x89\xE9", 3);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_bytes(c, "\x4C\x89\xE1\xBA\x01\x00\x00\x00", 8);     /* SetBkMode(hdc, TRANSPARENT) */
    db_call_iat_fix(c, fixes, SIAT_SET_BK_MODE);

    db_bytes(c, "\x4C\x8D\x35", 3); fix_push(fixes, FIX_LEA_UI_NODES, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x3D", 3); fix_push(fixes, FIX_LEA_UI_TEXTS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x45\x31\xED", 3);                         /* xor r13d, r13d */
    size_t dr_loop = c->len;
    db_bytes(c, "\x41\x81\xFD", 3); db_u32(c, ul->count);
    size_t dr_done = db_jcc_rel32(c, 0x83);
    /* rc = [x, y, x+w, y+h] */
    db_bytes(c, "\x41\x8B\x46\x08\x89\x85", 6); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x41\x8B\x4E\x0C\x89\x8D", 6); db_u32(c, (uint32_t)-132);
    db_bytes(c, "\x41\x03\x46\x10\x89\x85", 6); db_u32(c, (uint32_t)-128);
    db_bytes(c, "\x41\x03\x4E\x14\x89\x8D", 6); db_u32(c, (uint32_t)-124);
    /* Check kind == 4 (button) or kind == 5 (input) */
    db_bytes(c, "\x41\x8B\x06", 3);                         /* mov eax, [r14] */
    db_bytes(c, "\x83\xF8\x04", 3);
    size_t k_btn = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0A", 3); /* tab uses btn fill */
    size_t k_tab = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x05", 3);
    size_t k_inp = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x09", 3); /* textarea uses inp fill */
    size_t k_ta = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x0B", 3); /* list uses inp fill */
    size_t k_lst = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x06", 3);
    size_t k_chk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x07", 3);
    size_t k_prg = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\xF8\x08", 3);
    size_t k_sld = db_jcc_rel32(c, 0x84);
    size_t after_bg = db_jmp_rel32(c);
    db_patch_here(c, k_btn);
    db_patch_here(c, k_tab);
    db_u8(c, 0xB9); db_u32(c, btn_col);
    size_t do_fill = db_jmp_rel32(c);
    db_patch_here(c, k_inp);
    db_patch_here(c, k_ta);
    db_patch_here(c, k_lst);
    db_u8(c, 0xB9); db_u32(c, inp_col);
    db_patch_here(c, do_fill);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1", 3);
    db_bytes(c, "\x48\x8D\x95", 3); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    /* Active indicator for TAB (10: 3px bottom bar) & LIST (11: 4x18px left bar) with dynamic seg count */
    db_bytes(c, "\x41\x83\x3E\x0A", 4);
    size_t pe_not_tab = db_jcc_rel32(c, 0x85);
    /* Count '|' or '\n' in text (r15) -> ecx = segs (>= 1) */
    db_bytes(c, "\x31\xC0\xB9\x01\x00\x00\x00", 7);
    size_t pt_cnt = c->len;
    db_bytes(c, "\x41\x0F\xB6\x14\x07\x84\xD2", 7);
    size_t pt_ce = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x7C", 3); size_t pt_p1 = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x80\xFA\x0A", 3); size_t pt_p2 = db_jcc_rel32(c, 0x85);
    db_patch_here(c, pt_p1); db_bytes(c, "\xFF\xC1", 2);
    db_patch_here(c, pt_p2); db_bytes(c, "\xFF\xC0\x3D\xFF\x00\x00\x00", 7);
    db_bytes(c, "\x0F\x82", 2);
    db_u32(c, (uint32_t)((int32_t)pt_cnt - (int32_t)(c->len + 4u)));
    db_patch_here(c, pt_ce);
    db_bytes(c, "\x41\x8B\x46\x10\x31\xD2\xF7\xF1\x89\xC2", 10); /* edx=seg=w/segs */
    db_bytes(c, "\x41\x8B\x46\x1C\x85\xC0", 6); size_t pt_g0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, pt_g0); db_bytes(c, "\x39\xC8", 2); size_t pt_lt = db_jcc_rel32(c, 0x8C); db_bytes(c, "\x8D\x41\xFF", 3);
    db_patch_here(c, pt_lt); db_bytes(c, "\x0F\xAF\xC2\x41\x03\x46\x08", 7); /* eax=x+sel*seg */
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x01\xD0\x89\x85", 4); db_u32(c, (uint32_t)-152);
    db_bytes(c, "\x41\x8B\x46\x0C\x41\x03\x46\x14\x89\x85", 10); db_u32(c, (uint32_t)-148);
    db_bytes(c, "\x83\xE8\x03\x89\x85", 5); db_u32(c, (uint32_t)-156);
    db_u8(c, 0xB9); db_u32(c, acc_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_patch_here(c, pe_not_tab);
    db_bytes(c, "\x41\x83\x3E\x0B", 4);
    size_t pe_not_lst = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x41\x8B\x46\x08\x89\x85", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x83\xC0\x04\x89\x85", 5); db_u32(c, (uint32_t)-152);
    /* Clamp sel to [0, (h-4)/20 - 1] */
    db_bytes(c, "\x41\x8B\x46\x1C\x85\xC0", 6); size_t pl_g0 = db_jcc_rel32(c, 0x89); db_bytes(c, "\x31\xC0", 2);
    db_patch_here(c, pl_g0);
    db_bytes(c, "\x6B\xC0\x14\x41\x8B\x4E\x14\x83\xE9\x14\x39\xC8", 12);
    size_t pl_ok = db_jcc_rel32(c, 0x8E); db_bytes(c, "\x89\xC8", 2);
    db_patch_here(c, pl_ok);
    db_bytes(c, "\x41\x03\x46\x0C\x83\xC0\x02", 7);
    db_bytes(c, "\x89\x85", 2); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\x83\xC0\x12\x89\x85", 5); db_u32(c, (uint32_t)-148);
    db_u8(c, 0xB9); db_u32(c, acc_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_patch_here(c, pe_not_lst);
    size_t after_bg2 = db_jmp_rel32(c);

    /* checkbox box at [rbp-160] */
    db_patch_here(c, k_chk);
    db_bytes(c, "\x41\x8B\x46\x08\x89\x85", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x83\xC0\x0E\x89\x85", 5); db_u32(c, (uint32_t)-152);
    db_bytes(c, "\x41\x8B\x4E\x0C\x83\xC1\x04\x89\x8D", 9); db_u32(c, (uint32_t)-156);
    db_bytes(c, "\x83\xC1\x0E\x89\x8D", 5); db_u32(c, (uint32_t)-148);
    db_u8(c, 0xB9); db_u32(c, btn_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_bytes(c, "\x41\xF6\x46\x1C\x01", 5); /* test byte [r14+28], 1 */
    size_t not_chk = db_jcc_rel32(c, 0x84);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-160); db_u8(c, 3);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-156); db_u8(c, 3);
    db_bytes(c, "\x83\xAD", 2); db_u32(c, (uint32_t)-152); db_u8(c, 3);
    db_bytes(c, "\x83\xAD", 2); db_u32(c, (uint32_t)-148); db_u8(c, 3);
    db_u8(c, 0xB9); db_u32(c, acc_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-160);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_patch_here(c, not_chk);
    db_bytes(c, "\x83\x85", 2); db_u32(c, (uint32_t)-136); db_u8(c, 22);

    db_patch_here(c, after_bg);
    db_patch_here(c, after_bg2);
    db_bytes(c, "\x4C\x89\xE1\x41\x8B\x56\x18", 7); /* mov rcx, r12; mov edx, [r14+24] */
    db_call_iat_fix(c, fixes, SIAT_SET_TEXT_COLOR);
    db_bytes(c, "\xB8\x24\x00\x00\x00", 5);         /* DT_SINGLELINE | DT_VCENTER */
    db_bytes(c, "\x41\x83\x3E\x04", 4);             /* cmp dword [r14], 4 */
    size_t not_ctr = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\xB8\x25\x00\x00\x00", 5);         /* | DT_CENTER */
    db_patch_here(c, not_ctr);
    db_bytes(c, "\x89\x44\x24\x20", 4);             /* [rsp+32] = flags */
    db_bytes(c, "\x4C\x89\xE1\x4C\x89\xFA\x41\xB8\xFF\xFF\xFF\xFF", 12);
    db_bytes(c, "\x4C\x8D\x8D", 3); db_u32(c, (uint32_t)-136); /* lea r9, [rbp-136] */
    db_call_iat_fix(c, fixes, SIAT_DRAW_TEXT_A);
    size_t skip_txt = db_jmp_rel32(c);

    /* PROGRESS (7) / SLIDER (8) */
    db_patch_here(c, k_prg); db_patch_here(c, k_sld);
    db_u8(c, 0xB9); db_u32(c, btn_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_bytes(c, "\x41\x8B\x46\x10\x41\x0F\xAF\x46\x1C\x31\xD2\xB9\x64\x00\x00\x00\xF7\xF1", 18);
    db_bytes(c, "\x41\x03\x46\x08\x89\x85", 6); db_u32(c, (uint32_t)-128);
    db_u8(c, 0xB9); db_u32(c, acc_col);
    db_call_iat_fix(c, fixes, SIAT_CREATE_SOLID_BRUSH);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-144);
    db_bytes(c, "\x4C\x89\xE1\x48\x8D\x95", 6); db_u32(c, (uint32_t)-136);
    db_bytes(c, "\x4C\x8B\x85", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_FILL_RECT);
    db_bytes(c, "\x48\x8B\x8D", 3); db_u32(c, (uint32_t)-144);
    db_call_iat_fix(c, fixes, SIAT_DELETE_OBJECT);
    db_patch_here(c, skip_txt);
    db_bytes(c, "\x49\x83\xC6\x20", 4);
    db_bytes(c, "\x49\x81\xC7\x00\x02\x00\x00", 7);
    db_bytes(c, "\x41\xFF\xC5", 3);
    db_jmp_to(c, dr_loop);

    db_patch_here(c, dr_done);
    db_bytes(c, "\x48\x89\xD9\x48\x8D\x95", 6); db_u32(c, (uint32_t)-120);
    db_call_iat_fix(c, fixes, SIAT_END_PAINT);
    db_bytes(c, "\x31\xC0\x48\x81\xC4\xC8\x00\x00\x00", 9);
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

    size_t hit_done_jmps[64];
    size_t hd_cnt = 0;
    for (uint32_t i = 0; i < ul->count; i++) {
        const DirectUiLeaf *lf = &ul->leaves[i];
        if (lf->kind != 4 && lf->kind != 5 && lf->kind != 6 &&
            lf->kind != 8 && lf->kind != 9 && lf->kind != 10 && lf->kind != 11) continue;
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
        } else if (lf->kind == 11) {
            uint32_t segs = 1u;
            for (size_t si = 0; lf->text[si]; si++) if (lf->text[si] == '|' || lf->text[si] == '\n') segs++;
            db_bytes(c, "\x44\x89\xE8\x2D", 4); db_u32(c, (uint32_t)lf->y);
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
        if (hd_cnt < 64u) hit_done_jmps[hd_cnt++] = db_jmp_rel32(c);
        db_patch_here(c, m1); db_patch_here(c, m2); db_patch_here(c, m3); db_patch_here(c, m4);
    }
    for (size_t k = 0; k < hd_cnt; k++) db_patch_here(c, hit_done_jmps[k]);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x30\x41\x5E\x41\x5D\x41\x5C\x5B\x5D\xC3", 15);

    /* WM_CHAR (0x0102): edit focused input/textarea widget text in-place */
    db_patch_here(c, wp_not_lbu);
    db_bytes(c, "\x81\xFA\x02\x01\x00\x00", 6);
    size_t wp_not_char = db_jcc_rel32(c, 0x85);
    db_bytes(c, "\x48\x83\xEC\x28", 4);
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
    db_patch_here(c, ch_cr_done);
    db_bytes(c, "\x31\xD2\x41\xB8\x01\x00\x00\x00", 8);
    db_call_iat_fix(c, fixes, SIAT_INVALIDATE_RECT);
    db_patch_here(c, ch_done1);
    db_patch_here(c, ch_bs_skip);
    db_patch_here(c, ch_cr_full);
    db_patch_here(c, ch_skip2);
    db_patch_here(c, ch_skip3);
    db_patch_here(c, ch_skip4);
    db_bytes(c, "\x31\xC0\x48\x83\xC4\x28\xC3", 7);

    /* WM_TIMER (0x0113) */
    db_patch_here(c, wp_not_char);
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

    /* default -> DefWindowProcA */
    db_patch_here(c, wp_def);
    db_bytes(c, "\xFF\x25", 2);
    fix_push(fixes, FIX_CALL_SYS_IAT, c->len, c->len + 4u, 0, SIAT_DEF_WINDOW_PROC_A);
    db_u32(c, 0);

    /* cz_ui_run() -> eax = 0 */
    out->run_off = c->len;
    db_bytes(c, "\x55\x48\x89\xE5\x48\x81\xEC\xF0\x00\x00\x00", 11); /* sub rsp, 240 */
    db_bytes(c, "\x31\xC0", 2);
    for (int z = 0; z < 10; z++) {
        db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)(-80 + z * 8));
    }
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-80); db_u32(c, 80u); /* cbSize */
    db_bytes(c, "\xC7\x85", 2); db_u32(c, (uint32_t)-76); db_u32(c, 3u);  /* style */
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_WNDPROC, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-72);
    db_bytes(c, "\x31\xC9", 2);
    db_call_iat_fix(c, fixes, SIAT_GET_MODULE_HANDLE_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-56); /* wc.hInstance */
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-136); /* save hInst */
    db_bytes(c, "\x31\xC9\xBA\x00\x7F\x00\x00", 7); /* LoadCursorA(NULL, 32512) */
    db_call_iat_fix(c, fixes, SIAT_LOAD_CURSOR_A);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-40);
    db_bytes(c, "\x48\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_CLS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x48\x89\x85", 3); db_u32(c, (uint32_t)-16);
    db_bytes(c, "\x48\x8D\x8D", 3); db_u32(c, (uint32_t)-80);
    db_call_iat_fix(c, fixes, SIAT_REGISTER_CLASS_EX_A);
    /* CreateWindowExA(0, cls, title, 0x00CF0000, CW_USEDEFAULT, CW_USEDEFAULT, w, h, 0, 0, hInst, 0) */
    db_bytes(c, "\x31\xC9", 2);
    db_bytes(c, "\x48\x8D\x15", 3); fix_push(fixes, FIX_LEA_UI_CLS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x4C\x8D\x05", 3); fix_push(fixes, FIX_LEA_UI_TITLE, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\x41\xB9\x00\x00\xCF\x00", 6);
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
    db_bytes(c, "\x48\x8D\x0D", 3); fix_push(fixes, FIX_LEA_UI_FOCUS, c->len, c->len + 4u, 0, 0); db_u32(c, 0);
    db_bytes(c, "\xC7\x01\xFF\xFF\xFF\xFF", 6); /* focus_idx = -1 initially */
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
    return direct_emit_pe64_map(mod, opt_level, subsystem, out, NULL, diags);
}

bool direct_emit_pe64_map(const IrModule *mod, uint32_t opt_level, uint32_t subsystem, DirectBin *out, StrBuf *map_out, DiagList *diags) {
    memset(out, 0, sizeof(*out));
    if (!mod || (mod->main_func_index < 0 && mod->ui_doc == NULL)) return false;

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    DirectUiLayout ui_layout;
    bool has_ui = build_direct_ui_layout(mod, &ui_layout);
    FmtStubOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));

    /* _start at offset 0 of .text (RVA 0x1000) */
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

    emit_fmt_stubs(&code, &fixes, &fmt_offs);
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
    if (exit_ext_idx == UINT32_MAX) {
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

    size_t ui_nodes_rva = 0, ui_texts_rva = 0, ui_cls_rva = 0, ui_title_rva = 0;
    if (has_ui) {
        ui_cls_rva = rdata_rva + rdata.len;
        db_bytes(&rdata, "CzDirectWin\0", 12);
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
        ui_texts_rva = rdata_rva + rdata.len;
        for (uint32_t i = 0; i < ui_layout.count; i++) {
            db_bytes(&rdata, ui_layout.leaves[i].text, CZ_UI_TEXT_CAP);
        }
    }

    db_pad_to(&rdata, 8u);
    size_t idt_off = rdata.len;
    size_t idt_rva = rdata_rva + idt_off;
    size_t idt_sz = (size_t)(group_count + 1u) * 20u;
    db_zeros(&rdata, idt_sz);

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

    size_t rdata_vsize = rdata.len;
    size_t rdata_rsize = align_up(rdata_vsize, 0x200u);
    size_t bss_rva = rdata_rva + align_up(rdata_vsize, 0x1000u);
    size_t fmt_pos_rva = bss_rva;
    size_t fmt_buf_rva = bss_rva + 8u;
    size_t ui_hwnd_rva = bss_rva + 8u + 16384u;
    size_t ui_focus_rva = ui_hwnd_rva + 8u;
    size_t bss_vsize = 8u + 16384u + 16u;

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
            case FIX_LEA_UI_NODES:    target_rva = (int64_t)ui_nodes_rva; break;
            case FIX_LEA_UI_TEXTS:    target_rva = (int64_t)ui_texts_rva; break;
            case FIX_LEA_UI_HWND:     target_rva = (int64_t)ui_hwnd_rva; break;
            case FIX_LEA_UI_FOCUS:    target_rva = (int64_t)ui_focus_rva; break;
            case FIX_LEA_UI_CLS:      target_rva = (int64_t)ui_cls_rva; break;
            case FIX_LEA_UI_TITLE:    target_rva = (int64_t)ui_title_rva; break;
            case FIX_LEA_UI_WNDPROC:  target_rva = (int64_t)(text_rva + ui_offs.wndproc_off); break;
            default: continue;
        }
        patch_i32(&code, fx->patch_off, (int32_t)(target_rva - (int64_t)(text_rva + fx->next_ip)));
    }

    size_t size_of_image = bss_rva + align_up(bss_vsize, 0x1000u);
    size_t hdr_size = 0x200u;

    /* DOS header */
    db_u8(out, 'M'); db_u8(out, 'Z'); db_zeros(out, 58); db_u32(out, 0x40u);
    /* PE signature + COFF header */
    db_bytes(out, "PE\0\0", 4);
    db_u16(out, 0x8664u);          /* Machine: AMD64 */
    db_u16(out, 3u);               /* NumberOfSections (.text, .rdata, .bss) */
    db_u32(out, 0u);               /* TimeDateStamp */
    db_u32(out, 0u); db_u32(out, 0u);
    db_u16(out, 240u);             /* SizeOfOptionalHeader */
    db_u16(out, 0x0022u);
    /* OptionalHeader64 */
    db_u16(out, 0x020Bu);          /* PE32+ */
    db_u8(out, 1); db_u8(out, 0);
    db_u32(out, (uint32_t)text_rsize);
    db_u32(out, (uint32_t)rdata_rsize);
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
    db_u16(out, (uint16_t)((subsystem == 2u || subsystem == 3u) ? subsystem : (has_ui ? 2u : 3u))); /* 2 = WINDOWS_GUI, 3 = WINDOWS_CUI */
    db_u16(out, 0x0160u);
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u64(out, 0x100000ULL); db_u64(out, 0x1000ULL);
    db_u32(out, 0); db_u32(out, 16u);
    for (int d = 0; d < 16; d++) {
        if (d == 1)       { db_u32(out, (uint32_t)idt_rva); db_u32(out, (uint32_t)idt_sz); }
        else if (d == 12) { db_u32(out, (uint32_t)(rdata_rva + iat_start_off)); db_u32(out, (uint32_t)(iat_end_off - iat_start_off)); }
        else              { db_u32(out, 0); db_u32(out, 0); }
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
    db_pad_to(out, 0x200u);
    db_bytes(out, code.data, code.len);
    db_pad_to(out, 0x200u);
    db_bytes(out, rdata.data, rdata.len);
    db_pad_to(out, 0x200u);
    if (code.oom || rdata.oom || fixes.oom || out->oom) ok = false;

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

