#ifndef CZ_IR_IR_OPT_H
#define CZ_IR_IR_OPT_H

#include "ir.h"

void ir_optimize(IrModule *mod);
void ir_optimize_ex(IrModule *mod, uint32_t opt_level);
void ir_shake_unused(IrModule *mod);
bool ir_borrow_check(const IrModule *mod, StrView source_text, DiagList *diags);

#endif /* CZ_IR_IR_OPT_H */
