#include "regalloc.h"

#include <stdlib.h>
#include <string.h>

/*
 * Poletto-Sarkar Linear Scan Register Allocator over 5 x86-64 callee-saved GPRs:
 *   0=rbx, 1=r12, 2=r13, 3=r14, 4=r15
 *
 * Callee-saved regs survive calls cleanly without caller-save spill code, and
 * leave rax/rcx/rdx/r8-r11 free for scratch, div/shift, and ABI argument regs.
 * Live intervals are extended over any enclosing back-edge loop so loop-carried
 * variables are never overwritten by temporaries inside the same loop body.
 */

typedef struct LiveInterval {
    int32_t slot;
    uint32_t start;
    uint32_t end;
    uint32_t weight;
    int8_t reg;
} LiveInterval;

static const char *REG_NAMES_64[CZ_REGALLOC_X64_REGS] = { "rbx", "r12", "r13", "r14", "r15" };
static const char *REG_NAMES_32[CZ_REGALLOC_X64_REGS] = { "ebx", "r12d", "r13d", "r14d", "r15d" };
static const char *ARM64_NAMES_64[CZ_REGALLOC_ARM64_REGS] = {
    "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28"
};
static const char *ARM64_NAMES_32[CZ_REGALLOC_ARM64_REGS] = {
    "w19", "w20", "w21", "w22", "w23", "w24", "w25", "w26", "w27", "w28"
};

const char *regalloc_phys_name64(int8_t reg_idx) {
    if (reg_idx < 0 || (uint32_t)reg_idx >= CZ_REGALLOC_X64_REGS) return NULL;
    return REG_NAMES_64[reg_idx];
}

const char *regalloc_phys_name32(int8_t reg_idx) {
    if (reg_idx < 0 || (uint32_t)reg_idx >= CZ_REGALLOC_X64_REGS) return NULL;
    return REG_NAMES_32[reg_idx];
}

const char *regalloc_arm64_name64(int8_t reg_idx) {
    if (reg_idx < 0 || (uint32_t)reg_idx >= CZ_REGALLOC_ARM64_REGS) return NULL;
    return ARM64_NAMES_64[reg_idx];
}

const char *regalloc_arm64_name32(int8_t reg_idx) {
    if (reg_idx < 0 || (uint32_t)reg_idx >= CZ_REGALLOC_ARM64_REGS) return NULL;
    return ARM64_NAMES_32[reg_idx];
}

static int cmp_interval_start(const void *a, const void *b) {
    const LiveInterval *ia = (const LiveInterval *)a;
    const LiveInterval *ib = (const LiveInterval *)b;
    if (ia->start != ib->start) return (ia->start < ib->start) ? -1 : 1;
    if (ia->end != ib->end)     return (ia->end < ib->end) ? -1 : 1;
    return (ia->slot < ib->slot) ? -1 : (ia->slot > ib->slot ? 1 : 0);
}

static void record_pos(bool *eligible, bool *seen, uint32_t *first, uint32_t *last, int32_t slot, uint32_t pos) {
    if (slot < 0 || !eligible[slot]) return;
    if (!seen[slot]) {
        seen[slot] = true;
        first[slot] = pos;
        last[slot] = pos;
    } else {
        if (pos < first[slot]) first[slot] = pos;
        if (pos > last[slot])  last[slot] = pos;
    }
}

bool regalloc_linear_scan(const IrFunc *fn, RegAllocResult *out) {
    return regalloc_linear_scan_n(fn, CZ_REGALLOC_X64_REGS, out);
}

bool regalloc_linear_scan_n(const IrFunc *fn, uint32_t max_regs, RegAllocResult *out) {
    return regalloc_linear_scan_ex(fn, max_regs, true, out);
}

bool regalloc_linear_scan_ex(const IrFunc *fn, uint32_t max_regs, bool allow_64bit, RegAllocResult *out) {
    memset(out, 0, sizeof(*out));
    if (!fn || fn->slot_count == 0) return true;
    if (max_regs > CZ_REGALLOC_MAX_REGS) max_regs = CZ_REGALLOC_MAX_REGS;

    out->slot_reg = (int8_t *)malloc(fn->slot_count * sizeof(int8_t));
    if (!out->slot_reg) return false;
    for (uint32_t i = 0; i < fn->slot_count; i++) out->slot_reg[i] = -1;

    if (fn->instr_count == 0) return true;

    bool *eligible = (bool *)calloc(fn->slot_count, sizeof(bool));
    bool *seen     = (bool *)calloc(fn->slot_count, sizeof(bool));
    uint32_t *first = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    uint32_t *last  = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    uint32_t *refs  = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    bool *in_loop   = (bool *)calloc(fn->slot_count, sizeof(bool));
    uint32_t *label_pos = (uint32_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(uint32_t));
    bool *label_known = (bool *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(bool));
    if (!eligible || !seen || !first || !last || !refs || !in_loop || !label_pos || !label_known) {
        free(eligible); free(seen); free(first); free(last); free(refs); free(in_loop); free(label_pos); free(label_known);
        return true; /* safe fallback: spill all to stack */
    }

    /* Step 1: mark scalar integer/bool/ptr non-param slots eligible. */
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        const IrSlot *sl = &fn->slots[s];
        if (sl->is_param || !sl->type) continue;
        if (type_is_aggregate(sl->type) || type_is_float(sl->type) || sl->type->kind == TY_VOID) continue;
        if (sl->type->size == 1u || sl->type->size == 2u || sl->type->size == 4u ||
            (allow_64bit && sl->type->size == 8u)) {
            eligible[s] = true;
        }
    }

    /* Step 2: exclude addr-taken slots and single-def imm32 int/bool constants (folded directly in codegen). */
    uint32_t *defs = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_ADDR_OF && ins->a >= 0 && (uint32_t)ins->a < fn->slot_count) {
            eligible[ins->a] = false;
        }
        if (defs && ins->dst >= 0 && (uint32_t)ins->dst < fn->slot_count) {
            defs[ins->dst]++;
        }
        if (ins->op == IR_LABEL && ins->label_id < fn->label_count) {
            label_pos[ins->label_id] = i;
            label_known[ins->label_id] = true;
        }
    }
    if (defs && allow_64bit) {
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if ((ins->op == IR_CONST_INT || ins->op == IR_CONST_BOOL) &&
                ins->dst >= 0 && (uint32_t)ins->dst < fn->slot_count &&
                defs[ins->dst] == 1u &&
                (uint64_t)(int64_t)(int32_t)ins->imm_u64 == ins->imm_u64) {
                eligible[ins->dst] = false;
            }
        }
    }
    free(defs);

    /* Step 3: compute [first, last] instruction indices and loop-depth weighted ref counts. */
    uint32_t *ins_depth = (uint32_t *)calloc(fn->instr_count, sizeof(uint32_t));
    if (ins_depth) {
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if (ins->op == IR_JMP || ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) {
                if (ins->label_id < fn->label_count && label_known[ins->label_id] && label_pos[ins->label_id] < i) {
                    for (uint32_t k = label_pos[ins->label_id]; k <= i; k++) ins_depth[k]++;
                }
            }
        }
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        uint32_t d = ins_depth ? ins_depth[i] : 0u;
        uint32_t w = (d == 0u) ? 1u : (d == 1u ? 8u : (d == 2u ? 64u : 512u));
        if (ins->dst >= 0) { record_pos(eligible, seen, first, last, ins->dst, i); if (eligible[ins->dst]) refs[ins->dst] += w; }
        if (ins->a >= 0)   { record_pos(eligible, seen, first, last, ins->a, i);   if (eligible[ins->a])   refs[ins->a] += w; }
        if (ins->b >= 0)   { record_pos(eligible, seen, first, last, ins->b, i);   if (eligible[ins->b])   refs[ins->b] += w; }
        if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL || ins->op == IR_CALL_IND || ins->op == IR_ATOMIC_CAS) {
            for (uint32_t k = 0; k < ins->arg_count; k++) {
                int32_t ak = ins->args[k];
                if (ak >= 0) { record_pos(eligible, seen, first, last, ak, i); if (eligible[ak]) refs[ak] += w; }
            }
        }
    }
    free(ins_depth);

    /* Step 4: conservatively extend intervals that cross any back-edge loop. */
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_JMP || ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) {
            if (ins->label_id < fn->label_count && label_known[ins->label_id] && label_pos[ins->label_id] < i) {
                uint32_t lstart = label_pos[ins->label_id];
                uint32_t lend = i;
                for (uint32_t s = 0; s < fn->slot_count; s++) {
                    if (!seen[s]) continue;
                    if (first[s] <= lend && last[s] >= lstart) {
                        in_loop[s] = true;
                    }
                    /* If live entering loop or crossing loop boundary, extend across entire loop. */
                    if (first[s] <= lstart && last[s] >= lstart) {
                        if (last[s] < lend) last[s] = lend;
                    } else if (first[s] >= lstart && first[s] <= lend && last[s] > lend) {
                        first[s] = lstart;
                    }
                }
            }
        }
    }

    /* Step 5: gather profitable live intervals (avoid callee-save push/pop for 1-def/1-use straight-line temps). */
    LiveInterval *ivs = (LiveInterval *)malloc(fn->slot_count * sizeof(LiveInterval));
    uint32_t iv_count = 0;
    if (ivs) {
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (!seen[s]) continue;
            if (!in_loop[s] && refs[s] <= 2u) continue;
            ivs[iv_count].slot = (int32_t)s;
            ivs[iv_count].start = first[s];
            ivs[iv_count].end = last[s];
            ivs[iv_count].weight = refs[s];
            ivs[iv_count].reg = -1;
            iv_count++;
        }
        qsort(ivs, iv_count, sizeof(LiveInterval), cmp_interval_start);

        bool reg_busy[CZ_REGALLOC_MAX_REGS];
        memset(reg_busy, 0, sizeof(reg_busy));
        LiveInterval *active[CZ_REGALLOC_MAX_REGS];
        uint32_t active_count = 0;

        for (uint32_t i = 0; i < iv_count; i++) {
            LiveInterval *cur = &ivs[i];

            /* Expire intervals ending strictly before cur->start. */
            uint32_t w = 0;
            for (uint32_t a = 0; a < active_count; a++) {
                if (active[a]->end < cur->start) {
                    reg_busy[active[a]->reg] = false;
                } else {
                    active[w++] = active[a];
                }
            }
            active_count = w;

            int8_t free_reg = -1;
            for (uint32_t r = 0; r < max_regs; r++) {
                if (!reg_busy[r]) { free_reg = (int8_t)r; break; }
            }

            if (free_reg >= 0) {
                cur->reg = free_reg;
                reg_busy[free_reg] = true;
                active[active_count++] = cur;
            } else if (active_count > 0) {
                /* Cost-aware spill: evict lowest loop-weighted active interval (tie-break farthest end). */
                uint32_t spill_idx = 0;
                for (uint32_t a = 1; a < active_count; a++) {
                    if (active[a]->weight < active[spill_idx]->weight ||
                        (active[a]->weight == active[spill_idx]->weight &&
                         active[a]->end > active[spill_idx]->end)) {
                        spill_idx = a;
                    }
                }
                if (cur->weight > active[spill_idx]->weight ||
                    (cur->weight == active[spill_idx]->weight &&
                     active[spill_idx]->end > cur->end)) {
                    cur->reg = active[spill_idx]->reg;
                    active[spill_idx]->reg = -1;
                    active[spill_idx] = cur;
                }
            }
        }

        for (uint32_t i = 0; i < iv_count; i++) {
            if (ivs[i].reg >= 0) {
                out->slot_reg[ivs[i].slot] = ivs[i].reg;
                if (!out->used_reg[ivs[i].reg]) {
                    out->used_reg[ivs[i].reg] = true;
                    out->used_count++;
                }
            }
        }
        free(ivs);
    }

    free(eligible);
    free(seen);
    free(first);
    free(last);
    free(refs);
    free(in_loop);
    free(label_pos);
    free(label_known);
    return true;
}

void regalloc_destroy(RegAllocResult *res) {
    if (!res) return;
    free(res->slot_reg);
    memset(res, 0, sizeof(*res));
}

static bool is_x64_call_clobber(IrOp op) {
    return op == IR_CALL || op == IR_EXTERN_CALL || op == IR_CALL_IND || op == IR_ATOMIC_CAS ||
           op == IR_FMT_BEGIN || op == IR_FMT_APPEND_STR || op == IR_FMT_APPEND_INT || op == IR_FMT_FINISH ||
           op == IR_UI_SET_TEXT || op == IR_UI_GET_TEXT || op == IR_UI_SET_VALUE || op == IR_UI_GET_VALUE ||
           op == IR_UI_MARK_DIRTY;
}

bool regalloc_linear_scan_x64_full(const IrFunc *fn, RegAllocResult *out) {
    if (!regalloc_linear_scan_n(fn, CZ_REGALLOC_X64_REGS, out)) return false;
    if (!fn || fn->slot_count == 0 || fn->instr_count == 0 || !out->slot_reg) return true;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_ASM) return true;
    }

    uint32_t sn = fn->slot_count;
    bool *eligible = (bool *)calloc(sn, sizeof(bool));
    bool *seen = (bool *)calloc(sn, sizeof(bool));
    uint32_t *first = (uint32_t *)calloc(sn, sizeof(uint32_t));
    uint32_t *last = (uint32_t *)calloc(sn, sizeof(uint32_t));
    uint32_t *refs = (uint32_t *)calloc(sn, sizeof(uint32_t));
    bool *in_loop = (bool *)calloc(sn, sizeof(bool));
    uint32_t *defs = (uint32_t *)calloc(sn, sizeof(uint32_t));
    uint32_t *label_pos = (uint32_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(uint32_t));
    bool *label_known = (bool *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(bool));
    if (!eligible || !seen || !first || !last || !refs || !in_loop || !defs || !label_pos || !label_known) {
        free(eligible); free(seen); free(first); free(last); free(refs); free(in_loop); free(defs);
        free(label_pos); free(label_known);
        return true;
    }

    for (uint32_t s = 0; s < sn; s++) {
        const IrSlot *sl = &fn->slots[s];
        if (out->slot_reg[s] >= 0 || sl->is_param || !sl->type) continue;
        if (type_is_aggregate(sl->type) || type_is_float(sl->type) || sl->type->kind == TY_VOID) continue;
        if (sl->type->size == 1u || sl->type->size == 2u || sl->type->size == 4u || sl->type->size == 8u) {
            eligible[s] = true;
        }
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_ADDR_OF && ins->a >= 0 && (uint32_t)ins->a < sn) eligible[ins->a] = false;
        if (ins->dst >= 0 && (uint32_t)ins->dst < sn) defs[ins->dst]++;
        if (ins->op == IR_LABEL && ins->label_id < fn->label_count) {
            label_pos[ins->label_id] = i;
            label_known[ins->label_id] = true;
        }
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if ((ins->op == IR_CONST_INT || ins->op == IR_CONST_BOOL) && ins->dst >= 0 &&
            (uint32_t)ins->dst < sn && defs[ins->dst] == 1u &&
            (uint64_t)(int64_t)(int32_t)ins->imm_u64 == ins->imm_u64) {
            eligible[ins->dst] = false;
        }
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->dst >= 0) { record_pos(eligible, seen, first, last, ins->dst, i); if (eligible[ins->dst]) refs[ins->dst]++; }
        if (ins->a >= 0)   { record_pos(eligible, seen, first, last, ins->a, i);   if (eligible[ins->a])   refs[ins->a]++; }
        if (ins->b >= 0)   { record_pos(eligible, seen, first, last, ins->b, i);   if (eligible[ins->b])   refs[ins->b]++; }
        if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL || ins->op == IR_CALL_IND || ins->op == IR_ATOMIC_CAS) {
            for (uint32_t k = 0; k < ins->arg_count; k++) {
                int32_t ak = ins->args[k];
                if (ak >= 0 && (uint32_t)ak < sn) eligible[ak] = false;
            }
            if (ins->dst >= 0 && (uint32_t)ins->dst < sn) eligible[ins->dst] = false;
        }
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_JMP || ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) {
            if (ins->label_id < fn->label_count && label_known[ins->label_id] && label_pos[ins->label_id] < i) {
                uint32_t lstart = label_pos[ins->label_id], lend = i;
                for (uint32_t s = 0; s < sn; s++) {
                    if (!seen[s] || !eligible[s]) continue;
                    if (first[s] <= lend && last[s] >= lstart) in_loop[s] = true;
                    if (first[s] <= lstart && last[s] >= lstart && last[s] < lend) last[s] = lend;
                    else if (first[s] >= lstart && first[s] <= lend && last[s] > lend) first[s] = lstart;
                }
            }
        }
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (is_x64_call_clobber(fn->instrs[i].op)) {
            for (uint32_t s = 0; s < sn; s++) {
                if (seen[s] && eligible[s] && first[s] <= i && last[s] >= i) eligible[s] = false;
            }
        }
    }

    /* Assign non-call-crossing spilled intervals to caller-saved r8(5), r9(6), r11(7). */
    LiveInterval *ivs = (LiveInterval *)malloc(sn * sizeof(LiveInterval));
    uint32_t iv_count = 0;
    if (ivs) {
        for (uint32_t s = 0; s < sn; s++) {
            if (!seen[s] || !eligible[s]) continue;
            if (!in_loop[s] && refs[s] <= 2u) continue;
            ivs[iv_count].slot = (int32_t)s;
            ivs[iv_count].start = first[s];
            ivs[iv_count].end = last[s];
            ivs[iv_count].weight = refs[s] * (in_loop[s] ? 16u : 1u);
            ivs[iv_count].reg = -1;
            iv_count++;
        }
        qsort(ivs, iv_count, sizeof(LiveInterval), cmp_interval_start);
        bool reg_busy[3] = { false, false, false };
        LiveInterval *active[3];
        uint32_t ac = 0;
        for (uint32_t i = 0; i < iv_count; i++) {
            LiveInterval *cur = &ivs[i];
            uint32_t w = 0;
            for (uint32_t a = 0; a < ac; a++) {
                if (active[a]->end < cur->start) reg_busy[active[a]->reg - 5] = false;
                else active[w++] = active[a];
            }
            ac = w;
            int8_t fr = -1;
            for (int r = 0; r < 3; r++) {
                if (!reg_busy[r]) { fr = (int8_t)(5 + r); break; }
            }
            if (fr >= 0) {
                cur->reg = fr;
                reg_busy[fr - 5] = true;
                active[ac++] = cur;
            }
        }
        for (uint32_t i = 0; i < iv_count; i++) {
            if (ivs[i].reg >= 0) {
                out->slot_reg[ivs[i].slot] = ivs[i].reg;
                if (!out->used_reg[ivs[i].reg]) {
                    out->used_reg[ivs[i].reg] = true;
                    out->used_count++;
                }
            }
        }
        free(ivs);
    }

    free(eligible); free(seen); free(first); free(last); free(refs); free(in_loop); free(defs);
    free(label_pos); free(label_known);
    return true;
}

bool regalloc_linear_scan_xmm(const IrFunc *fn, RegAllocResult *out) {
    memset(out, 0, sizeof(*out));
    if (!fn || fn->slot_count == 0 || fn->instr_count == 0) return true;

    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_ASM) return true;
    }

    out->slot_reg = (int8_t *)malloc(fn->slot_count * sizeof(int8_t));
    if (!out->slot_reg) return false;
    for (uint32_t i = 0; i < fn->slot_count; i++) out->slot_reg[i] = -1;

    bool *eligible = (bool *)calloc(fn->slot_count, sizeof(bool));
    bool *seen     = (bool *)calloc(fn->slot_count, sizeof(bool));
    uint32_t *first = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    uint32_t *last  = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    uint32_t *refs  = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    bool *in_loop   = (bool *)calloc(fn->slot_count, sizeof(bool));
    uint32_t *label_pos = (uint32_t *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(uint32_t));
    bool *label_known = (bool *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(bool));
    if (!eligible || !seen || !first || !last || !refs || !in_loop || !label_pos || !label_known) {
        free(eligible); free(seen); free(first); free(last); free(refs); free(in_loop); free(label_pos); free(label_known);
        return true;
    }

    for (uint32_t s = 0; s < fn->slot_count; s++) {
        const IrSlot *sl = &fn->slots[s];
        if (!sl->is_param && sl->type && type_is_float(sl->type)) eligible[s] = true;
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_ADDR_OF && ins->a >= 0 && (uint32_t)ins->a < fn->slot_count) eligible[ins->a] = false;
        if (ins->op == IR_LOAD_GLOBAL && ins->dst >= 0 && (uint32_t)ins->dst < fn->slot_count) eligible[ins->dst] = false;
        if (ins->op == IR_STORE_GLOBAL && ins->a >= 0 && (uint32_t)ins->a < fn->slot_count) eligible[ins->a] = false;
        if (ins->op == IR_LABEL && ins->label_id < fn->label_count) {
            label_pos[ins->label_id] = i;
            label_known[ins->label_id] = true;
        }
    }
    uint32_t *ins_depth = (uint32_t *)calloc(fn->instr_count, sizeof(uint32_t));
    if (ins_depth) {
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if (ins->op == IR_JMP || ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) {
                if (ins->label_id < fn->label_count && label_known[ins->label_id] && label_pos[ins->label_id] < i) {
                    for (uint32_t k = label_pos[ins->label_id]; k <= i; k++) ins_depth[k]++;
                }
            }
        }
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        uint32_t d = ins_depth ? ins_depth[i] : 0u;
        uint32_t w = (d == 0u) ? 1u : (d == 1u ? 8u : (d == 2u ? 64u : 512u));
        if (ins->dst >= 0) { record_pos(eligible, seen, first, last, ins->dst, i); if (eligible[ins->dst]) refs[ins->dst] += w; }
        if (ins->a >= 0)   { record_pos(eligible, seen, first, last, ins->a, i);   if (eligible[ins->a])   refs[ins->a] += w; }
        if (ins->b >= 0)   { record_pos(eligible, seen, first, last, ins->b, i);   if (eligible[ins->b])   refs[ins->b] += w; }
        if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL || ins->op == IR_CALL_IND || ins->op == IR_ATOMIC_CAS) {
            for (uint32_t k = 0; k < ins->arg_count; k++) {
                int32_t ak = ins->args[k];
                if (ak >= 0 && (uint32_t)ak < fn->slot_count) eligible[ak] = false;
            }
            if (ins->dst >= 0 && (uint32_t)ins->dst < fn->slot_count) eligible[ins->dst] = false;
        }
    }
    free(ins_depth);
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_JMP || ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) {
            if (ins->label_id < fn->label_count && label_known[ins->label_id] && label_pos[ins->label_id] < i) {
                uint32_t lstart = label_pos[ins->label_id];
                uint32_t lend = i;
                for (uint32_t s = 0; s < fn->slot_count; s++) {
                    if (!seen[s] || !eligible[s]) continue;
                    if (first[s] <= lend && last[s] >= lstart) in_loop[s] = true;
                    if (first[s] <= lstart && last[s] >= lstart) {
                        if (last[s] < lend) last[s] = lend;
                    } else if (first[s] >= lstart && first[s] <= lend && last[s] > lend) {
                        first[s] = lstart;
                    }
                }
            }
        }
    }
    /* Exclude any interval that spans a call (xmm8-xmm15 are caller-saved on SysV x64). */
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL || ins->op == IR_CALL_IND || ins->op == IR_ATOMIC_CAS) {
            for (uint32_t s = 0; s < fn->slot_count; s++) {
                if (seen[s] && eligible[s] && first[s] <= i && last[s] >= i) {
                    eligible[s] = false;
                }
            }
        }
    }

    LiveInterval *ivs = (LiveInterval *)malloc(fn->slot_count * sizeof(LiveInterval));
    uint32_t iv_count = 0;
    if (ivs) {
        for (uint32_t s = 0; s < fn->slot_count; s++) {
            if (!seen[s] || !eligible[s]) continue;
            if (!in_loop[s] && refs[s] <= 2u) continue;
            ivs[iv_count].slot = (int32_t)s;
            ivs[iv_count].start = first[s];
            ivs[iv_count].end = last[s];
            ivs[iv_count].weight = refs[s];
            ivs[iv_count].reg = -1;
            iv_count++;
        }
        qsort(ivs, iv_count, sizeof(LiveInterval), cmp_interval_start);
        bool reg_busy[CZ_REGALLOC_X64_XMM_REGS];
        memset(reg_busy, 0, sizeof(reg_busy));
        LiveInterval *active[CZ_REGALLOC_X64_XMM_REGS];
        uint32_t active_count = 0;
        for (uint32_t i = 0; i < iv_count; i++) {
            LiveInterval *cur = &ivs[i];
            uint32_t w = 0;
            for (uint32_t a = 0; a < active_count; a++) {
                if (active[a]->end < cur->start) reg_busy[active[a]->reg] = false;
                else active[w++] = active[a];
            }
            active_count = w;
            int8_t free_reg = -1;
            for (uint32_t r = 0; r < CZ_REGALLOC_X64_XMM_REGS; r++) {
                if (!reg_busy[r]) { free_reg = (int8_t)r; break; }
            }
            if (free_reg >= 0) {
                cur->reg = free_reg;
                reg_busy[free_reg] = true;
                active[active_count++] = cur;
            } else if (active_count > 0) {
                uint32_t spill_idx = 0;
                for (uint32_t a = 1; a < active_count; a++) {
                    if (active[a]->weight < active[spill_idx]->weight ||
                        (active[a]->weight == active[spill_idx]->weight &&
                         active[a]->end > active[spill_idx]->end)) {
                        spill_idx = a;
                    }
                }
                if (cur->weight > active[spill_idx]->weight ||
                    (cur->weight == active[spill_idx]->weight &&
                     active[spill_idx]->end > cur->end)) {
                    cur->reg = active[spill_idx]->reg;
                    active[spill_idx]->reg = -1;
                    active[spill_idx] = cur;
                }
            }
        }
        for (uint32_t i = 0; i < iv_count; i++) {
            if (ivs[i].reg >= 0) {
                out->slot_reg[ivs[i].slot] = ivs[i].reg;
                if (!out->used_reg[ivs[i].reg]) {
                    out->used_reg[ivs[i].reg] = true;
                    out->used_count++;
                }
            }
        }
        free(ivs);
    }

    free(eligible); free(seen); free(first); free(last); free(refs); free(in_loop); free(label_pos); free(label_known);
    return true;
}
