#include "ir_opt.h"

#include <stdlib.h>
#include <string.h>

static uint64_t mask_int_type(uint64_t val, const Type *t) {
    if (!t) return val;
    switch (t->kind) {
        case TY_BOOL: return val ? 1u : 0u;
        case TY_U8:   return val & 0xFFu;
        case TY_I8:   return (uint64_t)(int64_t)(int8_t)(val & 0xFFu);
        case TY_U16:  return val & 0xFFFFu;
        case TY_I16:  return (uint64_t)(int64_t)(int16_t)(val & 0xFFFFu);
        case TY_U32:  return val & 0xFFFFFFFFu;
        case TY_I32:  return (uint64_t)(int64_t)(int32_t)(val & 0xFFFFFFFFu);
        default:      return val;
    }
}

static bool is_pure_foldable_def(IrOp op) {
    switch (op) {
        case IR_CONST_INT:
        case IR_CONST_BOOL:
        case IR_CONST_NULL:
        case IR_CONST_FLOAT:
        case IR_CONST_STR:
        case IR_COPY:
        case IR_ADD:
        case IR_SUB:
        case IR_MUL:
        case IR_DIV:
        case IR_MOD:
        case IR_NEG:
        case IR_AND:
        case IR_OR:
        case IR_XOR:
        case IR_NOT:
        case IR_SHL:
        case IR_SHR:
        case IR_CMP_EQ:
        case IR_CMP_NE:
        case IR_CMP_LT:
        case IR_CMP_LE:
        case IR_CMP_GT:
        case IR_CMP_GE:
        case IR_CAST:
        case IR_ITOF:
        case IR_FTOI:
        case IR_FCAST:
        case IR_FADD:
        case IR_FSUB:
        case IR_FMUL:
        case IR_FDIV:
        case IR_FNEG:
        case IR_FCMP_EQ:
        case IR_FCMP_NE:
        case IR_FCMP_LT:
        case IR_FCMP_LE:
        case IR_FCMP_GT:
        case IR_FCMP_GE:
        case IR_STR_PTR:
        case IR_STR_LEN:
            return true;
        case IR_LOAD_GLOBAL:
            return false; /* state globals can change across event calls */
        default:
            return false;
    }
}

static bool fold_binary(IrOp op, uint64_t a, uint64_t b, const Type *res_ty, const Type *src_ty, uint64_t *out) {
    bool is_signed = src_ty ? src_ty->is_signed : (res_ty ? res_ty->is_signed : false);
    int64_t sa = (int64_t)a;
    int64_t sb = (int64_t)b;

    switch (op) {
        case IR_ADD: *out = mask_int_type(a + b, res_ty); return true;
        case IR_SUB: *out = mask_int_type(a - b, res_ty); return true;
        case IR_MUL: *out = mask_int_type(a * b, res_ty); return true;
        case IR_AND: *out = mask_int_type(a & b, res_ty); return true;
        case IR_OR:  *out = mask_int_type(a | b, res_ty); return true;
        case IR_XOR: *out = mask_int_type(a ^ b, res_ty); return true;
        case IR_SHL:
            if (b >= 64u) return false;
            *out = mask_int_type(a << b, res_ty);
            return true;
        case IR_SHR:
            if (b >= 64u) return false;
            *out = mask_int_type(is_signed ? (uint64_t)(sa >> b) : (a >> b), res_ty);
            return true;
        case IR_DIV:
            if (b == 0) return false;
            if (is_signed && sa == INT64_MIN && sb == -1) return false;
            *out = mask_int_type(is_signed ? (uint64_t)(sa / sb) : (a / b), res_ty);
            return true;
        case IR_MOD:
            if (b == 0) return false;
            if (is_signed && sa == INT64_MIN && sb == -1) return false;
            *out = mask_int_type(is_signed ? (uint64_t)(sa % sb) : (a % b), res_ty);
            return true;
        case IR_CMP_EQ: *out = (a == b) ? 1u : 0u; return true;
        case IR_CMP_NE: *out = (a != b) ? 1u : 0u; return true;
        case IR_CMP_LT: *out = (is_signed ? (sa < sb)  : (a < b))  ? 1u : 0u; return true;
        case IR_CMP_LE: *out = (is_signed ? (sa <= sb) : (a <= b)) ? 1u : 0u; return true;
        case IR_CMP_GT: *out = (is_signed ? (sa > sb)  : (a > b))  ? 1u : 0u; return true;
        case IR_CMP_GE: *out = (is_signed ? (sa >= sb) : (a >= b)) ? 1u : 0u; return true;
        default:
            return false;
    }
}

static bool optimize_func(IrFunc *fn) {
    if (!fn || fn->instr_count == 0 || fn->slot_count == 0) return false;

    uint32_t *def_count = (uint32_t *)calloc(fn->slot_count, sizeof(uint32_t));
    bool *addr_taken = (bool *)calloc(fn->slot_count, sizeof(bool));
    bool *is_const = (bool *)calloc(fn->slot_count, sizeof(bool));
    uint64_t *const_val = (uint64_t *)calloc(fn->slot_count, sizeof(uint64_t));
    bool *used = (bool *)calloc(fn->slot_count, sizeof(bool));
    if (!def_count || !addr_taken || !is_const || !const_val || !used) {
        free(def_count); free(addr_taken); free(is_const); free(const_val); free(used);
        return false;
    }

    bool changed_any = false;
    for (int iter = 0; iter < 4; iter++) {
        bool changed = false;
        memset(def_count, 0, fn->slot_count * sizeof(uint32_t));
        memset(addr_taken, 0, fn->slot_count * sizeof(bool));
        memset(is_const, 0, fn->slot_count * sizeof(bool));
        memset(used, 0, fn->slot_count * sizeof(bool));

        /* Pass 1: count defs & address-taken slots (single-def invariant). */
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if (ins->op == IR_NOP) continue;
            if (ins->op == IR_ADDR_OF && ins->a >= 0) {
                addr_taken[ins->a] = true;
            }
            if (ins->dst >= 0 && ins->op != IR_FMT_APPEND_STR && ins->op != IR_FMT_APPEND_INT &&
                ins->op != IR_FMT_FINISH) {
                def_count[ins->dst]++;
            }
            if (ins->op == IR_FMT_APPEND_STR || ins->op == IR_FMT_APPEND_INT || ins->op == IR_FMT_FINISH) {
                if (ins->dst >= 0) def_count[ins->dst]++;
            }
        }

        /* Pass 2: collect known integer/bool constants (def_count == 1, !param, !addr_taken). */
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if ((ins->op == IR_CONST_INT || ins->op == IR_CONST_BOOL) && ins->dst >= 0) {
                if (def_count[ins->dst] == 1u && !addr_taken[ins->dst] && !fn->slots[ins->dst].is_param) {
                    is_const[ins->dst] = true;
                    const_val[ins->dst] = ins->imm_u64;
                }
            }
        }

        /* Pass 3: fold copies/unary/binary/branches first, then count live jump targets. */
        bool *label_live = (bool *)calloc(fn->label_count ? fn->label_count : 1u, sizeof(bool));
        if (label_live) {
            for (uint32_t i = 0; i < fn->instr_count; i++) {
                IrInstr *ins = &fn->instrs[i];
                if ((ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) && ins->a >= 0 && is_const[ins->a]) {
                    bool cond = (const_val[ins->a] != 0u);
                    bool take = (ins->op == IR_JMP_IF) ? cond : !cond;
                    if (take) { ins->op = IR_JMP; ins->a = -1; }
                    else      { ins->op = IR_NOP; }
                    changed = true;
                }
                if ((ins->op == IR_JMP || ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) &&
                    ins->label_id < fn->label_count) {
                    label_live[ins->label_id] = true;
                }
            }
        }

        bool dead_tail = false;
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            IrInstr *ins = &fn->instrs[i];
            if (ins->op == IR_LABEL) {
                if (!dead_tail || (label_live && ins->label_id < fn->label_count && label_live[ins->label_id])) {
                    dead_tail = false;
                } else {
                    ins->op = IR_NOP;
                    changed = true;
                }
                continue;
            }
            if (dead_tail) {
                if (ins->op != IR_NOP) { ins->op = IR_NOP; changed = true; }
                continue;
            }

            if (ins->op == IR_COPY && ins->dst >= 0 && ins->a >= 0 && is_const[ins->a] &&
                ins->type && !type_is_aggregate(ins->type) && !type_is_float(ins->type)) {
                ins->op = (ins->type->kind == TY_BOOL) ? IR_CONST_BOOL : IR_CONST_INT;
                ins->imm_u64 = mask_int_type(const_val[ins->a], ins->type);
                ins->a = -1;
                if (def_count[ins->dst] == 1u && !addr_taken[ins->dst] && !fn->slots[ins->dst].is_param) {
                    is_const[ins->dst] = true;
                    const_val[ins->dst] = ins->imm_u64;
                }
                changed = true;
            } else if ((ins->op == IR_NEG || ins->op == IR_NOT) && ins->dst >= 0 &&
                       ins->a >= 0 && is_const[ins->a]) {
                uint64_t v = const_val[ins->a];
                uint64_t r = (ins->op == IR_NEG)
                    ? mask_int_type((uint64_t)0 - v, ins->type)
                    : ((ins->type && ins->type->kind == TY_BOOL) ? (v ^ 1u) : mask_int_type(~v, ins->type));
                ins->op = (ins->type && ins->type->kind == TY_BOOL) ? IR_CONST_BOOL : IR_CONST_INT;
                ins->imm_u64 = r;
                ins->a = -1;
                if (def_count[ins->dst] == 1u && !addr_taken[ins->dst] && !fn->slots[ins->dst].is_param) {
                    is_const[ins->dst] = true;
                    const_val[ins->dst] = r;
                }
                changed = true;
            } else if (ins->dst >= 0 && ins->a >= 0 && ins->b >= 0 &&
                       is_const[ins->a] && is_const[ins->b]) {
                uint64_t folded = 0;
                if (fold_binary(ins->op, const_val[ins->a], const_val[ins->b], ins->type, ins->src_type, &folded)) {
                    ins->op = (ins->type && ins->type->kind == TY_BOOL) ? IR_CONST_BOOL : IR_CONST_INT;
                    ins->imm_u64 = folded;
                    ins->a = -1;
                    ins->b = -1;
                    if (def_count[ins->dst] == 1u && !addr_taken[ins->dst] && !fn->slots[ins->dst].is_param) {
                        is_const[ins->dst] = true;
                        const_val[ins->dst] = folded;
                    }
                    changed = true;
                }
            } else if ((ins->op == IR_JMP_IF || ins->op == IR_JMP_UNLESS) &&
                       ins->a >= 0 && is_const[ins->a]) {
                bool cond = (const_val[ins->a] != 0u);
                bool take = (ins->op == IR_JMP_IF) ? cond : !cond;
                if (take) {
                    ins->op = IR_JMP;
                    ins->a = -1;
                } else {
                    ins->op = IR_NOP;
                }
                changed = true;
            }

            if (ins->op == IR_JMP || ins->op == IR_RET) {
                dead_tail = true;
            }
        }
        free(label_live);

        /* Pass 4: mark live slot reads and eliminate dead pure defs. */
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *ins = &fn->instrs[i];
            if (ins->op == IR_NOP) continue;
            if (ins->a >= 0) used[ins->a] = true;
            if (ins->b >= 0) used[ins->b] = true;
            if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL) {
                for (uint32_t k = 0; k < ins->arg_count; k++) {
                    if (ins->args[k] >= 0) used[ins->args[k]] = true;
                }
            }
            if (ins->op == IR_ZERO_MEM || ins->op == IR_FMT_APPEND_STR ||
                ins->op == IR_FMT_APPEND_INT || ins->op == IR_FMT_FINISH) {
                if (ins->dst >= 0) used[ins->dst] = true;
            }
        }
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            IrInstr *ins = &fn->instrs[i];
            if (ins->dst >= 0 && is_pure_foldable_def(ins->op) &&
                !used[ins->dst] && !addr_taken[ins->dst]) {
                ins->op = IR_NOP;
                changed = true;
            }
        }

        /* Compact IR_NOP instructions. */
        uint32_t w = 0;
        for (uint32_t r = 0; r < fn->instr_count; r++) {
            if (fn->instrs[r].op != IR_NOP) {
                fn->instrs[w++] = fn->instrs[r];
            }
        }
        fn->instr_count = w;

        if (changed) changed_any = true;
        else break;
    }

    free(def_count);
    free(addr_taken);
    free(is_const);
    free(const_val);
    free(used);
    return changed_any;
}

void ir_optimize(IrModule *mod) {
    if (!mod) return;
    for (uint32_t f = 0; f < mod->func_count; f++) {
        (void)optimize_func(&mod->funcs[f]);
    }
}
