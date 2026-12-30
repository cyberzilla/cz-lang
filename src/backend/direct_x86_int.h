#ifndef CZ_BACKEND_DIRECT_X86_INT_H
#define CZ_BACKEND_DIRECT_X86_INT_H

#include "direct_internal.h"

/*
 * Shared IA-32 (x86 32-bit) IR-to-machine-code emitter used by:
 *   - direct_pe32.c     (win-x86, PE32 zero-CRT, stdcall Win32 DLLs + GDI+ UI)
 *   - direct_elf_x86.c  (linux-x86, ELF32 zero-libc, int 0x80 syscalls + cdecl .so)
 */

typedef enum X32FixKind {
    X32F_JMP_LABEL = 1,
    X32F_CALL_FN,
    X32F_CALL_HELPER,
    X32F_CALL_EXT,
    X32F_ABS_STR,
    X32F_ABS_GLOBAL,
    X32F_ABS_FN,
    X32F_ABS_SYM,
    X32F_ABS_CA_RO,
    X32F_CALL_DLOPEN,
    X32F_CALL_DLSYM
} X32FixKind;

typedef enum X32HelperId {
    X32H_DIV_U64 = 0,
    X32H_MOD_U64,
    X32H_DIV_I64,
    X32H_MOD_I64,
    X32H_SHL64,
    X32H_SHR64,
    X32H_SAR64,
    X32H_FMT_BEGIN,
    X32H_FMT_STR,
    X32H_FMT_INT,
    X32H_FMT_FIN,
    X32H_UI_SET_TEXT,
    X32H_UI_GET_TEXT,
    X32H_UI_SET_VALUE,
    X32H_UI_GET_VALUE,
    X32H_UI_MARK_DIRTY,
    X32H_UI_RUN,
    X32H_COUNT
} X32HelperId;

typedef enum X32SymId {
    X32S_FMT_POS = 0,
    X32S_FMT_BUF,
    X32S_RT_TRUE,
    X32S_RT_FALSE,
    X32S_UI_NODES,
    X32S_UI_TEXTS,
    X32S_UI_INIT_STRS,
    X32S_UI_HWND,
    X32S_UI_FOCUS,
    X32S_UI_CLS,
    X32S_UI_TITLE,
    X32S_UI_WNDPROC,
    X32S_UI_STATE,
    X32S_UI_SETUP,
    X32S_UI_SOCK,
    X32S_UI_XAUTH,
    X32S_UI_KEYMAP_N,
    X32S_UI_KEYMAP_S,
    X32S_CA_STATE,
    X32S_CA_PTRS,
    X32S_CA_RO,
    X32S_COUNT
} X32SymId;

typedef struct X32Fix {
    X32FixKind kind;
    size_t off;
    uint32_t fn_idx;
    uint32_t target;
} X32Fix;

typedef struct X32FixList {
    X32Fix *items;
    size_t count;
    size_t cap;
    bool oom;
} X32FixList;

void x32_fix_push(X32FixList *fl, X32FixKind kind, size_t off, uint32_t fn_idx, uint32_t target);
void x32_emit_helpers(DirectBin *c, X32FixList *fl, size_t h_offs[X32H_COUNT], bool needs_fmt_rt);
void e32_emit_lx_cairo_ui_stubs(
    DirectBin *c, X32FixList *fl, const DirectUiLayout *ul,
    const CairoRoLayout *lay, uint32_t ui_mode,
    size_t wire_run_off, size_t wire_mark_dirty_off,
    size_t *cairo_run_off_out, size_t *cairo_mark_dirty_off_out
);
bool x32_emit_module(
    const IrModule *mod,
    bool is_win_stdcall,
    uint32_t opt_level,
    DirectBin *code,
    X32FixList *fl,
    size_t *fn_offs,
    size_t **lbl_offs,
    LineList *lines,
    DiagList *diags
);

#endif /* CZ_BACKEND_DIRECT_X86_INT_H */
