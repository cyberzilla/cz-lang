#ifndef CZ_IR_IR_GEN_H
#define CZ_IR_IR_GEN_H

#include "../common/diag.h"
#include "../frontend/ast.h"
#include "../frontend/sema.h"
#include "ir.h"

#include <stdbool.h>

bool ir_generate_with_ui_ex(
    const Program *program,
    const SemaResult *sema,
    const CziDoc *ui_doc,
    bool safe_mode,
    StrView source_text,
    DiagList *diags,
    IrModule *out_mod
);

bool ir_generate_with_ui(
    const Program *program,
    const SemaResult *sema,
    const CziDoc *ui_doc,
    StrView source_text,
    DiagList *diags,
    IrModule *out_mod
);

bool ir_generate(
    const Program *program,
    const SemaResult *sema,
    StrView source_text,
    DiagList *diags,
    IrModule *out_mod
);

#endif /* CZ_IR_IR_GEN_H */
