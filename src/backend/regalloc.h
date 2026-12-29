#ifndef CZ_BACKEND_REGALLOC_H
#define CZ_BACKEND_REGALLOC_H

#include "../ir/ir.h"

#include <stdbool.h>
#include <stdint.h>

#define CZ_REGALLOC_MAX_REGS 5u /* rbx, r12, r13, r14, r15 (callee-saved on Win64 & SysV) */

typedef struct RegAllocResult {
    int8_t *slot_reg;    /* length = fn->slot_count; -1 = stack spill, 0..4 = physical reg index */
    bool used_reg[CZ_REGALLOC_MAX_REGS];
    uint32_t used_count;
} RegAllocResult;

bool regalloc_linear_scan(const IrFunc *fn, RegAllocResult *out);
void regalloc_destroy(RegAllocResult *res);

const char *regalloc_phys_name64(int8_t reg_idx);
const char *regalloc_phys_name32(int8_t reg_idx);

#endif /* CZ_BACKEND_REGALLOC_H */
