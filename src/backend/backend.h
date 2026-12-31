#ifndef CZ_BACKEND_BACKEND_H
#define CZ_BACKEND_BACKEND_H

#include "../common/diag.h"
#include "../common/str.h"
#include "../ir/ir.h"

#include <stdbool.h>

typedef enum AsmDialect {
    ASM_DIALECT_NASM = 0, /* Blueprint default: Intel syntax for NASM */
    ASM_DIALECT_MASM = 1, /* Local Windows ml64.exe dialect */
    ASM_DIALECT_GAS  = 2  /* GAS .intel_syntax noprefix (zig cc / clang / as cross-compile) */
} AsmDialect;

typedef enum SubsystemKind {
    SUBSYSTEM_CONSOLE = 0,
    SUBSYSTEM_WINDOWS = 1,
    SUBSYSTEM_SHARED  = 2
} SubsystemKind;

typedef struct BackendOpts {
    AsmDialect dialect;
    SubsystemKind subsystem;
    int opt_level; /* 0 = stack-only slots, 1 = callee-saved linear scan regalloc */
} BackendOpts;

typedef struct BackendTarget {
    const char *name;
    bool (*emit)(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags);
} BackendTarget;

const BackendTarget *backend_find(const char *target_name);
bool emit_x64_win(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags);
bool emit_x64_linux(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags);
bool emit_arm64(const IrModule *mod, const BackendOpts *opts, StrBuf *out_asm, DiagList *diags);

#endif /* CZ_BACKEND_BACKEND_H */
