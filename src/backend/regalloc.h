#ifndef CZ_BACKEND_REGALLOC_H
#define CZ_BACKEND_REGALLOC_H

#include "../ir/ir.h"

#include <stdbool.h>
#include <stdint.h>

#define CZ_REGALLOC_MAX_REGS 10u /* up to 8 x64 (rbx,r12-r15,r8,r9,r11) or 10 ARM64 (x19-x28) */
#define CZ_REGALLOC_X64_REGS 5u
#define CZ_REGALLOC_X64_ALL_REGS 8u
#define CZ_REGALLOC_X64_XMM_REGS 8u /* xmm8-xmm15 (non-call-crossing intervals; callee-saved on Win64) */
#define CZ_REGALLOC_ARM64_REGS 10u

typedef struct RegAllocResult {
    int8_t *slot_reg;    /* length = fn->slot_count; -1 = stack spill, 0..max_regs-1 = physical reg index */
    bool used_reg[CZ_REGALLOC_MAX_REGS];
    uint32_t used_count;
} RegAllocResult;

bool regalloc_linear_scan(const IrFunc *fn, RegAllocResult *out);
bool regalloc_linear_scan_n(const IrFunc *fn, uint32_t max_regs, RegAllocResult *out);
bool regalloc_linear_scan_ex(const IrFunc *fn, uint32_t max_regs, bool allow_64bit, RegAllocResult *out);
bool regalloc_linear_scan_x64_full(const IrFunc *fn, RegAllocResult *out);
bool regalloc_linear_scan_xmm(const IrFunc *fn, RegAllocResult *out);
void regalloc_destroy(RegAllocResult *res);

const char *regalloc_phys_name64(int8_t reg_idx);
const char *regalloc_phys_name32(int8_t reg_idx);
const char *regalloc_arm64_name64(int8_t reg_idx);
const char *regalloc_arm64_name32(int8_t reg_idx);

#endif /* CZ_BACKEND_REGALLOC_H */
