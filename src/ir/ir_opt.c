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

static uint64_t type_all_ones_mask(const Type *t) {
    if (!t) return UINT64_MAX;
    switch (t->kind) {
        case TY_BOOL: return 1u;
        case TY_U8: case TY_I8:   return 0xFFu;
        case TY_U16: case TY_I16: return 0xFFFFu;
        case TY_U32: case TY_I32: return 0xFFFFFFFFu;
        default: return UINT64_MAX;
    }
}

static bool is_cse_pure_op(IrOp op) {
    switch (op) {
        case IR_ADD: case IR_SUB: case IR_MUL:
        case IR_AND: case IR_OR:  case IR_XOR:
        case IR_SHL: case IR_SHR:
        case IR_NEG: case IR_NOT:
        case IR_CMP_EQ: case IR_CMP_NE: case IR_CMP_LT:
        case IR_CMP_LE: case IR_CMP_GT: case IR_CMP_GE:
        case IR_FIELD_PTR: case IR_INDEX_PTR:
        case IR_ITOF: case IR_FCAST:
        case IR_FADD: case IR_FSUB: case IR_FMUL: case IR_FDIV: case IR_FNEG:
            return true;
        default:
            return false;
    }
}

static bool is_licm_safe_op(IrOp op) {
    switch (op) {
        case IR_CONST_INT: case IR_CONST_BOOL: case IR_CONST_FLOAT: case IR_CONST_STR:
        case IR_ADDR_OF:
        case IR_ADD: case IR_SUB: case IR_MUL:
        case IR_AND: case IR_OR:  case IR_XOR:
        case IR_NEG: case IR_NOT:
        case IR_SHL: case IR_SHR:
        case IR_FIELD_PTR: case IR_INDEX_PTR:
        case IR_STR_PTR: case IR_STR_LEN:
        case IR_CAST: case IR_ITOF: case IR_FCAST:
            return true;
        default:
            return false;
    }
}

static bool bb_copy_and_cse(IrFunc *fn, const bool *addr_taken) {
    if (!fn || fn->instr_count < 2u || fn->slot_count == 0u) return false;
    int32_t *copy_of = (int32_t *)malloc((size_t)fn->slot_count * sizeof(int32_t));
    if (!copy_of) return false;
    for (uint32_t s = 0; s < fn->slot_count; s++) copy_of[s] = -1;

    typedef struct CseEntry {
        bool valid;
        IrOp op;
        const Type *type;
        const Type *src_type;
        int32_t a, b;
        uint64_t imm;
        int32_t dst;
    } CseEntry;
    CseEntry tbl[128];
    memset(tbl, 0, sizeof(tbl));
    uint32_t tbl_next = 0;
    bool changed = false;

    for (uint32_t i = 0; i < fn->instr_count; i++) {
        IrInstr *ins = &fn->instrs[i];
        if (ins->op == IR_NOP) continue;
        if (ins->op == IR_LABEL) {
            for (uint32_t s = 0; s < fn->slot_count; s++) copy_of[s] = -1;
            memset(tbl, 0, sizeof(tbl));
            tbl_next = 0;
            continue;
        }
        /* Copy propagation on operand reads (skip dst / addr_of / zero_mem / fmt dst). */
        if (ins->op != IR_ADDR_OF && ins->a >= 0 && (uint32_t)ins->a < fn->slot_count && copy_of[ins->a] >= 0) {
            int32_t r = copy_of[ins->a];
            if (!addr_taken[ins->a] && !addr_taken[r] &&
                fn->slots[r].type == fn->slots[ins->a].type) {
                ins->a = r;
                changed = true;
            }
        }
        if (ins->b >= 0 && (uint32_t)ins->b < fn->slot_count && copy_of[ins->b] >= 0) {
            int32_t r = copy_of[ins->b];
            if (!addr_taken[ins->b] && !addr_taken[r] &&
                fn->slots[r].type == fn->slots[ins->b].type) {
                ins->b = r;
                changed = true;
            }
        }
        if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL || ins->op == IR_CALL_IND || ins->op == IR_ATOMIC_CAS) {
            for (uint32_t k = 0; k < ins->arg_count; k++) {
                int32_t ak = ins->args[k];
                if (ak >= 0 && (uint32_t)ak < fn->slot_count && copy_of[ak] >= 0) {
                    int32_t r = copy_of[ak];
                    if (!addr_taken[ak] && !addr_taken[r] &&
                        fn->slots[r].type == fn->slots[ak].type) {
                        ins->args[k] = r;
                        changed = true;
                    }
                }
            }
        }

        /* Redundant self-copy elimination. */
        if (ins->op == IR_COPY && ins->dst >= 0 && ins->dst == ins->a &&
            ins->type && fn->slots[ins->a].type == ins->type) {
            ins->op = IR_NOP;
            changed = true;
            continue;
        }

        /* Local CSE on pure ops (only if dst won't be addr_taken). */
        if (is_cse_pure_op(ins->op) && ins->dst >= 0 && !addr_taken[ins->dst] &&
            ins->type && !type_is_aggregate(ins->type)) {
            int32_t found_dst = -1;
            for (uint32_t e = 0; e < 128u; e++) {
                if (tbl[e].valid && tbl[e].op == ins->op && tbl[e].type == ins->type &&
                    tbl[e].src_type == ins->src_type && tbl[e].a == ins->a &&
                    tbl[e].b == ins->b && tbl[e].imm == ins->imm_u64) {
                    found_dst = tbl[e].dst;
                    break;
                }
            }
            if (found_dst >= 0 && found_dst != ins->dst) {
                ins->op = IR_COPY;
                ins->a = found_dst;
                ins->b = -1;
                ins->imm_u64 = 0u;
                changed = true;
            }
        }

        /* Invalidate copy_of & CSE entries invalidated by writing dst / taking addr. */
        if (ins->op == IR_ADDR_OF && ins->a >= 0) {
            int32_t kill = ins->a;
            copy_of[kill] = -1;
            for (uint32_t s = 0; s < fn->slot_count; s++) if (copy_of[s] == kill) copy_of[s] = -1;
            for (uint32_t e = 0; e < 128u; e++) {
                if (tbl[e].valid && (tbl[e].dst == kill || tbl[e].a == kill || tbl[e].b == kill)) tbl[e].valid = false;
            }
        }
        if (ins->dst >= 0 && (uint32_t)ins->dst < fn->slot_count) {
            int32_t d = ins->dst;
            copy_of[d] = -1;
            for (uint32_t s = 0; s < fn->slot_count; s++) if (copy_of[s] == d) copy_of[s] = -1;
            for (uint32_t e = 0; e < 128u; e++) {
                if (tbl[e].valid && (tbl[e].dst == d || tbl[e].a == d || tbl[e].b == d)) tbl[e].valid = false;
            }
        }

        /* Record new copy or pure CSE entry. */
        if (ins->op == IR_COPY && ins->dst >= 0 && ins->a >= 0 &&
            ins->type && !type_is_aggregate(ins->type) &&
            !addr_taken[ins->dst] && !addr_taken[ins->a] &&
            fn->slots[ins->a].type == ins->type && ins->dst != ins->a) {
            copy_of[ins->dst] = (copy_of[ins->a] >= 0) ? copy_of[ins->a] : ins->a;
        } else if (is_cse_pure_op(ins->op) && ins->dst >= 0 && !addr_taken[ins->dst] &&
                   ins->type && !type_is_aggregate(ins->type) &&
                   ins->a != ins->dst && ins->b != ins->dst) {
            uint32_t slot = tbl_next++ & 127u;
            tbl[slot].valid = true;
            tbl[slot].op = ins->op;
            tbl[slot].type = ins->type;
            tbl[slot].src_type = ins->src_type;
            tbl[slot].a = ins->a;
            tbl[slot].b = ins->b;
            tbl[slot].imm = ins->imm_u64;
            tbl[slot].dst = ins->dst;
        }
    }

    free(copy_of);
    return changed;
}

static bool licm_hoist(IrFunc *fn, const uint32_t *def_count, const bool *addr_taken) {
    if (!fn || fn->instr_count < 4u || fn->slot_count == 0u || fn->label_count == 0u) return false;
    uint32_t *lbl_pos = (uint32_t *)malloc((size_t)fn->label_count * sizeof(uint32_t));
    uint32_t *lbl_end = (uint32_t *)calloc((size_t)fn->label_count, sizeof(uint32_t));
    bool *lbl_ok = (bool *)calloc((size_t)fn->label_count, sizeof(bool));
    bool *def_in_loop = (bool *)calloc((size_t)fn->slot_count, sizeof(bool));
    bool *hoist = (bool *)calloc((size_t)fn->instr_count, sizeof(bool));
    if (!lbl_pos || !lbl_end || !lbl_ok || !def_in_loop || !hoist) {
        free(lbl_pos); free(lbl_end); free(lbl_ok); free(def_in_loop); free(hoist);
        return false;
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_LABEL && fn->instrs[i].label_id < fn->label_count) {
            lbl_pos[fn->instrs[i].label_id] = i;
            lbl_ok[fn->instrs[i].label_id] = true;
        }
    }
    /* Track the furthest back-edge per header label so `continue` jumps do not truncate loop bounds. */
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *br = &fn->instrs[i];
        if (br->op != IR_JMP && br->op != IR_JMP_IF && br->op != IR_JMP_UNLESS) continue;
        if (br->label_id >= fn->label_count || !lbl_ok[br->label_id]) continue;
        if (i > lbl_pos[br->label_id] && i > lbl_end[br->label_id]) {
            lbl_end[br->label_id] = i;
        }
    }
    bool changed_any = false;
    for (uint32_t lid = 0; lid < fn->label_count; lid++) {
        if (!lbl_ok[lid] || lbl_end[lid] <= lbl_pos[lid]) continue;
        uint32_t lstart = lbl_pos[lid];
        uint32_t lend = lbl_end[lid];

        /* Ensure no external jump enters (lstart, lend] and no IR_ASM exists inside loop. */
        bool valid_loop = true;
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *in = &fn->instrs[i];
            if (i >= lstart && i <= lend && in->op == IR_ASM) { valid_loop = false; break; }
            if ((i < lstart || i > lend) &&
                (in->op == IR_JMP || in->op == IR_JMP_IF || in->op == IR_JMP_UNLESS) &&
                in->label_id < fn->label_count && lbl_ok[in->label_id]) {
                uint32_t tgt = lbl_pos[in->label_id];
                if (tgt > lstart && tgt <= lend) { valid_loop = false; break; }
            }
        }
        if (!valid_loop) continue;

        memset(def_in_loop, 0, (size_t)fn->slot_count * sizeof(bool));
        memset(hoist, 0, (size_t)fn->instr_count * sizeof(bool));
        for (uint32_t i = lstart + 1u; i < lend; i++) {
            const IrInstr *in = &fn->instrs[i];
            if (in->dst >= 0 && (uint32_t)in->dst < fn->slot_count) def_in_loop[in->dst] = true;
        }
        uint32_t hcount = 0;
        for (int pass = 0; pass < 3; pass++) {
            bool added = false;
            for (uint32_t i = lstart + 1u; i < lend; i++) {
                if (hoist[i]) continue;
                const IrInstr *in = &fn->instrs[i];
                if (!is_licm_safe_op(in->op) || in->dst < 0 || (uint32_t)in->dst >= fn->slot_count) continue;
                if (def_count[in->dst] != 1u || addr_taken[in->dst] || fn->slots[in->dst].is_param) continue;
                if (in->op == IR_ADDR_OF) {
                    /* Stack address of any local slot is invariant. */
                    if (in->a < 0 || (uint32_t)in->a >= fn->slot_count) continue;
                } else {
                    if (in->a >= 0 && ((uint32_t)in->a >= fn->slot_count || def_in_loop[in->a] || addr_taken[in->a])) continue;
                    if (in->b >= 0 && ((uint32_t)in->b >= fn->slot_count || def_in_loop[in->b] || addr_taken[in->b])) continue;
                }
                hoist[i] = true;
                def_in_loop[in->dst] = false;
                hcount++;
                added = true;
            }
            if (!added) break;
        }
        if (hcount == 0u) continue;

        IrInstr *reord = (IrInstr *)malloc((size_t)fn->instr_count * sizeof(IrInstr));
        if (!reord) break;
        uint32_t w = 0;
        for (uint32_t i = 0; i < lstart; i++) reord[w++] = fn->instrs[i];
        for (uint32_t i = lstart + 1u; i < lend; i++) if (hoist[i]) reord[w++] = fn->instrs[i];
        reord[w++] = fn->instrs[lstart];
        for (uint32_t i = lstart + 1u; i < lend; i++) if (!hoist[i]) reord[w++] = fn->instrs[i];
        for (uint32_t i = lend; i < fn->instr_count; i++) reord[w++] = fn->instrs[i];
        memcpy(fn->instrs, reord, (size_t)fn->instr_count * sizeof(IrInstr));
        free(reord);
        changed_any = true;
        break; /* restart label map cleanly on outer loop iteration */
    }
    free(lbl_pos); free(lbl_end); free(lbl_ok); free(def_in_loop); free(hoist);
    return changed_any;
}

static bool promote_local_addr_of(IrFunc *fn) {
    if (!fn || fn->instr_count < 2u || fn->slot_count == 0u) return false;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_ASM) return false;
    }
    uint32_t sn = fn->slot_count;
    uint32_t *defs = (uint32_t *)calloc(sn, sizeof(uint32_t));
    uint32_t *addr_cnt = (uint32_t *)calloc(sn, sizeof(uint32_t));
    int32_t *ptr_of = (int32_t *)malloc(sn * sizeof(int32_t));
    bool *ptr_bad = (bool *)calloc(sn, sizeof(bool));
    bool *slot_bad = (bool *)calloc(sn, sizeof(bool));
    if (!defs || !addr_cnt || !ptr_of || !ptr_bad || !slot_bad) {
        free(defs); free(addr_cnt); free(ptr_of); free(ptr_bad); free(slot_bad);
        return false;
    }
    for (uint32_t s = 0; s < sn; s++) ptr_of[s] = -1;

    /* Pass 1: identify pointer slots produced strictly by IR_ADDR_OF(&scalar_slot). */
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *in = &fn->instrs[i];
        if (in->op == IR_NOP) continue;
        if (in->dst >= 0 && (uint32_t)in->dst < sn) defs[in->dst]++;
        if (in->op == IR_ADDR_OF && in->dst >= 0 && in->a >= 0 &&
            (uint32_t)in->dst < sn && (uint32_t)in->a < sn) {
            addr_cnt[in->a]++;
            const Type *st = fn->slots[in->a].type;
            if (!st || type_is_aggregate(st) || st->kind == TY_VOID || fn->slots[in->dst].is_param) {
                slot_bad[in->a] = true;
                ptr_bad[in->dst] = true;
            } else {
                ptr_of[in->dst] = in->a;
            }
        }
    }
    for (uint32_t s = 0; s < sn; s++) {
        if (ptr_of[s] >= 0 && defs[s] != 1u) {
            ptr_bad[s] = true;
            slot_bad[ptr_of[s]] = true;
        }
    }

    /* Pass 2: verify every use of a candidate pointer slot is a matching-type LOAD or STORE target. */
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *in = &fn->instrs[i];
        if (in->op == IR_NOP || in->op == IR_ADDR_OF) {
            if (in->op == IR_ADDR_OF && in->a >= 0 && (uint32_t)in->a < sn && ptr_of[in->a] >= 0) {
                ptr_bad[in->a] = true;
                slot_bad[ptr_of[in->a]] = true;
            }
            continue;
        }
        if (in->a >= 0 && (uint32_t)in->a < sn && ptr_of[in->a] >= 0) {
            int32_t base = ptr_of[in->a];
            const Type *bt = fn->slots[base].type;
            bool ok = false;
            if (in->op == IR_LOAD && in->type && bt && in->type->kind == bt->kind) ok = true;
            else if (in->op == IR_STORE && in->src_type && bt && in->src_type->kind == bt->kind) ok = true;
            if (!ok) { ptr_bad[in->a] = true; slot_bad[base] = true; }
        }
        if (in->b >= 0 && (uint32_t)in->b < sn && ptr_of[in->b] >= 0) {
            ptr_bad[in->b] = true; slot_bad[ptr_of[in->b]] = true;
        }
        if ((in->op == IR_CALL || in->op == IR_EXTERN_CALL) && in->args) {
            for (uint32_t k = 0; k < in->arg_count; k++) {
                int32_t ak = in->args[k];
                if (ak >= 0 && (uint32_t)ak < sn && ptr_of[ak] >= 0) {
                    ptr_bad[ak] = true; slot_bad[ptr_of[ak]] = true;
                }
            }
        }
        if ((in->op == IR_ZERO_MEM || in->op == IR_FMT_APPEND_STR ||
             in->op == IR_FMT_APPEND_INT || in->op == IR_FMT_FINISH) &&
            in->dst >= 0 && (uint32_t)in->dst < sn && ptr_of[in->dst] >= 0) {
            ptr_bad[in->dst] = true; slot_bad[ptr_of[in->dst]] = true;
        }
    }

    /* Pass 3: rewrite non-escaped LOAD/STORE through &s directly into IR_COPY on s. */
    bool changed = false;
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        IrInstr *in = &fn->instrs[i];
        if (in->op == IR_ADDR_OF && in->dst >= 0 && (uint32_t)in->dst < sn &&
            ptr_of[in->dst] >= 0 && !ptr_bad[in->dst] && !slot_bad[ptr_of[in->dst]]) {
            in->op = IR_NOP;
            changed = true;
        } else if (in->op == IR_LOAD && in->a >= 0 && (uint32_t)in->a < sn &&
                   ptr_of[in->a] >= 0 && !ptr_bad[in->a] && !slot_bad[ptr_of[in->a]]) {
            int32_t base = ptr_of[in->a];
            in->op = IR_COPY;
            in->a = base;
            in->b = -1;
            in->type = fn->slots[base].type;
            in->src_type = NULL;
            changed = true;
        } else if (in->op == IR_STORE && in->a >= 0 && (uint32_t)in->a < sn &&
                   ptr_of[in->a] >= 0 && !ptr_bad[in->a] && !slot_bad[ptr_of[in->a]]) {
            int32_t base = ptr_of[in->a];
            in->op = IR_COPY;
            in->dst = base;
            in->a = in->b;
            in->b = -1;
            in->type = fn->slots[base].type;
            in->src_type = NULL;
            changed = true;
        }
    }

    free(defs); free(addr_cnt); free(ptr_of); free(ptr_bad); free(slot_bad);
    return changed;
}

static bool optimize_func(IrFunc *fn) {
    if (!fn || fn->instr_count == 0 || fn->slot_count == 0) return false;

    bool changed_any = promote_local_addr_of(fn);

    uint32_t slot_cap_alloc = fn->slot_count + 64u;
    uint32_t *def_count = (uint32_t *)calloc(slot_cap_alloc, sizeof(uint32_t));
    bool *addr_taken = (bool *)calloc(slot_cap_alloc, sizeof(bool));
    bool *is_const = (bool *)calloc(slot_cap_alloc, sizeof(bool));
    uint64_t *const_val = (uint64_t *)calloc(slot_cap_alloc, sizeof(uint64_t));
    bool *used = (bool *)calloc(slot_cap_alloc, sizeof(bool));
    if (!def_count || !addr_taken || !is_const || !const_val || !used) {
        free(def_count); free(addr_taken); free(is_const); free(const_val); free(used);
        return changed_any;
    }

    for (int iter = 0; iter < 6; iter++) {
        if (fn->slot_count > slot_cap_alloc) break;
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
            } else if (ins->op == IR_CAST && ins->dst >= 0 && ins->a >= 0 && ins->type &&
                       !type_is_aggregate(ins->type) && !type_is_float(ins->type)) {
                if (is_const[ins->a]) {
                    ins->op = (ins->type->kind == TY_BOOL) ? IR_CONST_BOOL : IR_CONST_INT;
                    ins->imm_u64 = mask_int_type(const_val[ins->a], ins->type);
                    ins->a = -1;
                    if (def_count[ins->dst] == 1u && !addr_taken[ins->dst] && !fn->slots[ins->dst].is_param) {
                        is_const[ins->dst] = true;
                        const_val[ins->dst] = ins->imm_u64;
                    }
                    changed = true;
                } else if (fn->slots[ins->a].type && fn->slots[ins->a].type->kind == ins->type->kind) {
                    ins->op = IR_COPY;
                    changed = true;
                }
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
            } else if (ins->dst >= 0 && ins->a >= 0 && ins->b >= 0 && ins->type &&
                       !type_is_aggregate(ins->type) && !type_is_float(ins->type)) {
                bool ca = is_const[ins->a], cb = is_const[ins->b];
                uint64_t va = ca ? const_val[ins->a] : 0u;
                uint64_t vb = cb ? const_val[ins->b] : 0u;
                bool is_s = ins->src_type ? ins->src_type->is_signed : ins->type->is_signed;
                uint64_t all1 = type_all_ones_mask(ins->type);
                if (ins->op == IR_ADD && cb && vb == 0u)      { ins->op = IR_COPY; ins->b = -1; changed = true; }
                else if (ins->op == IR_ADD && ca && va == 0u) { ins->op = IR_COPY; ins->a = ins->b; ins->b = -1; changed = true; }
                else if (ins->op == IR_SUB && cb && vb == 0u) { ins->op = IR_COPY; ins->b = -1; changed = true; }
                else if (ins->op == IR_MUL && ((cb && vb == 0u) || (ca && va == 0u))) {
                    ins->op = IR_CONST_INT; ins->imm_u64 = 0u; ins->a = -1; ins->b = -1; changed = true;
                } else if (ins->op == IR_MUL && cb && vb == 1u) { ins->op = IR_COPY; ins->b = -1; changed = true; }
                else if (ins->op == IR_MUL && ca && va == 1u)   { ins->op = IR_COPY; ins->a = ins->b; ins->b = -1; changed = true; }
                else if (ins->op == IR_DIV && !is_s && cb && vb == 1u) { ins->op = IR_COPY; ins->b = -1; changed = true; }
                else if (ins->op == IR_MOD && !is_s && cb && vb == 1u) {
                    ins->op = IR_CONST_INT; ins->imm_u64 = 0u; ins->a = -1; ins->b = -1; changed = true;
                } else if (ins->op == IR_AND && ((cb && vb == 0u) || (ca && va == 0u))) {
                    ins->op = IR_CONST_INT; ins->imm_u64 = 0u; ins->a = -1; ins->b = -1; changed = true;
                } else if (ins->op == IR_AND && cb && (vb & all1) == all1) { ins->op = IR_COPY; ins->b = -1; changed = true; }
                else if (ins->op == IR_AND && ca && (va & all1) == all1)   { ins->op = IR_COPY; ins->a = ins->b; ins->b = -1; changed = true; }
                else if ((ins->op == IR_OR || ins->op == IR_XOR) && cb && vb == 0u) { ins->op = IR_COPY; ins->b = -1; changed = true; }
                else if ((ins->op == IR_OR || ins->op == IR_XOR) && ca && va == 0u) { ins->op = IR_COPY; ins->a = ins->b; ins->b = -1; changed = true; }
                else if ((ins->op == IR_SHL || ins->op == IR_SHR) && cb && vb == 0u) { ins->op = IR_COPY; ins->b = -1; changed = true; }
                else if (ins->a == ins->b && !addr_taken[ins->a]) {
                    if (ins->op == IR_SUB || ins->op == IR_XOR) {
                        ins->op = IR_CONST_INT; ins->imm_u64 = 0u; ins->a = -1; ins->b = -1; changed = true;
                    } else if (ins->op == IR_AND || ins->op == IR_OR) {
                        ins->op = IR_COPY; ins->b = -1; changed = true;
                    } else if (ins->op == IR_CMP_EQ) {
                        ins->op = IR_CONST_BOOL; ins->imm_u64 = 1u; ins->a = -1; ins->b = -1; changed = true;
                    } else if (ins->op == IR_CMP_NE) {
                        ins->op = IR_CONST_BOOL; ins->imm_u64 = 0u; ins->a = -1; ins->b = -1; changed = true;
                    }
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
            if (ins->op == IR_CALL || ins->op == IR_EXTERN_CALL || ins->op == IR_CALL_IND || ins->op == IR_ATOMIC_CAS) {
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

        /* Local basic-block copy propagation & pure CSE + LICM. */
        if (bb_copy_and_cse(fn, addr_taken)) changed = true;
        if (iter == 0 || !changed) {
            if (licm_hoist(fn, def_count, addr_taken)) changed = true;
        }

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

static bool can_inline_leaf(const IrFunc *cal, uint32_t max_instrs) {
    if (!cal || cal->is_main || cal->is_event || cal->is_exported) return false;
    if (cal->instr_count == 0u || cal->instr_count > max_instrs || cal->slot_count > 64u) return false;
    if (type_needs_indirect_abi(cal->ret_type)) return false;
    for (uint32_t s = 0; s < cal->slot_count; s++) {
        if (cal->slots[s].is_param && type_needs_indirect_abi(cal->slots[s].type)) return false;
    }
    for (uint32_t i = 0; i < cal->instr_count; i++) {
        IrOp op = cal->instrs[i].op;
        if (op == IR_LABEL || op == IR_JMP || op == IR_JMP_IF || op == IR_JMP_UNLESS ||
            op == IR_CALL || op == IR_EXTERN_CALL || op == IR_CALL_IND || op == IR_ASM || op == IR_ADDR_OF ||
            op == IR_ZERO_MEM || op == IR_FMT_BEGIN || op == IR_FMT_APPEND_STR ||
            op == IR_FMT_APPEND_INT || op == IR_FMT_FINISH ||
            op == IR_UI_SET_TEXT || op == IR_UI_GET_TEXT || op == IR_UI_SET_VALUE ||
            op == IR_UI_GET_VALUE || op == IR_UI_MARK_DIRTY ||
            op == IR_ATOMIC_LOAD || op == IR_ATOMIC_STORE ||
            op == IR_ATOMIC_CAS || op == IR_ATOMIC_FAA || op == IR_FENCE || op == IR_ADDR_FN || op == IR_TRAP ||
            op == IR_SIMD_DOT_F32 || op == IR_SIMD_DOT_F64 || op == IR_SIMD_BLEND_PREMUL) {
            return false;
        }
        if (op == IR_RET && i + 1u != cal->instr_count) return false;
    }
    return cal->instrs[cal->instr_count - 1u].op == IR_RET;
}

static bool inline_small_leaves(IrModule *mod, uint32_t opt_level) {
    uint32_t max_instrs = (opt_level >= 2u) ? 40u : 20u;
    bool any = false;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        IrFunc *caller = &mod->funcs[fi];
        if (caller->instr_count > 4000u || caller->slot_count > 2000u) continue;
        bool has_candidate = false;
        for (uint32_t i = 0; i < caller->instr_count; i++) {
            const IrInstr *in = &caller->instrs[i];
            if (in->op == IR_CALL && in->sym_index < mod->func_count && in->sym_index != fi &&
                can_inline_leaf(&mod->funcs[in->sym_index], max_instrs)) {
                has_candidate = true;
                break;
            }
        }
        if (!has_candidate) continue;

        IrInstr *out_ins = NULL;
        uint32_t out_n = 0, out_cap = 0;
        for (uint32_t i = 0; i < caller->instr_count; i++) {
            IrInstr in = caller->instrs[i];
            if (in.op == IR_CALL && in.sym_index < mod->func_count && in.sym_index != fi &&
                caller->slot_count < 2000u && out_n < 4000u &&
                can_inline_leaf(&mod->funcs[in.sym_index], max_instrs)) {
                const IrFunc *cal = &mod->funcs[in.sym_index];
                if (in.arg_count != cal->param_count) goto emit_orig;
                int32_t smap[64];
                bool ok = true;
                for (uint32_t s = 0; s < cal->slot_count; s++) {
                    if (caller->slot_count == caller->slot_cap) {
                        uint32_t nc = caller->slot_cap ? caller->slot_cap * 2u : 32u;
                        IrSlot *g = (IrSlot *)realloc(caller->slots, (size_t)nc * sizeof(IrSlot));
                        if (!g) { ok = false; break; }
                        caller->slots = g; caller->slot_cap = nc;
                    }
                    int32_t nid = (int32_t)caller->slot_count;
                    caller->slots[caller->slot_count] = cal->slots[s];
                    caller->slots[caller->slot_count].id = nid;
                    caller->slots[caller->slot_count].is_param = false;
                    caller->slots[caller->slot_count].param_index = 0u;
                    caller->slot_count++;
                    smap[s] = nid;
                }
                if (!ok) goto emit_orig;

                uint32_t need = cal->param_count + cal->instr_count + 2u;
                while (out_n + need > out_cap) {
                    uint32_t nc = out_cap ? out_cap * 2u : (caller->instr_count * 2u + 32u);
                    IrInstr *g = (IrInstr *)realloc(out_ins, (size_t)nc * sizeof(IrInstr));
                    if (!g) { ok = false; break; }
                    out_ins = g; out_cap = nc;
                }
                if (!ok) goto emit_orig;

                for (uint32_t s = 0; s < cal->slot_count; s++) {
                    if (!cal->slots[s].is_param) continue;
                    uint32_t pi = cal->slots[s].param_index;
                    if (pi >= in.arg_count) continue;
                    IrInstr cp; memset(&cp, 0, sizeof(cp));
                    cp.op = IR_COPY; cp.dst = smap[s]; cp.a = in.args[pi]; cp.b = -1;
                    cp.type = cal->slots[s].type; cp.line = in.line;
                    out_ins[out_n++] = cp;
                }
                for (uint32_t k = 0; k + 1u < cal->instr_count; k++) {
                    IrInstr ci = cal->instrs[k];
                    if (ci.dst >= 0) ci.dst = smap[ci.dst];
                    if (ci.a >= 0)   ci.a   = smap[ci.a];
                    if (ci.b >= 0)   ci.b   = smap[ci.b];
                    ci.line = in.line;
                    out_ins[out_n++] = ci;
                }
                const IrInstr *ret = &cal->instrs[cal->instr_count - 1u];
                if (in.dst >= 0 && ret->a >= 0) {
                    IrInstr cp; memset(&cp, 0, sizeof(cp));
                    cp.op = IR_COPY; cp.dst = in.dst; cp.a = smap[ret->a]; cp.b = -1;
                    cp.type = in.type; cp.line = in.line;
                    out_ins[out_n++] = cp;
                }
                any = true;
                continue;
            }
emit_orig:
            if (out_n == out_cap) {
                uint32_t nc = out_cap ? out_cap * 2u : (caller->instr_count + 32u);
                IrInstr *g = (IrInstr *)realloc(out_ins, (size_t)nc * sizeof(IrInstr));
                if (!g) { free(out_ins); return any; }
                out_ins = g; out_cap = nc;
            }
            out_ins[out_n++] = in;
        }
        if (out_ins) {
            free(caller->instrs);
            caller->instrs = out_ins;
            caller->instr_count = out_n;
            caller->instr_cap = out_cap;
        }
    }
    return any;
}

static void tco_func(IrFunc *fn, uint32_t fn_idx) {
    if (!fn || fn->is_main || fn->is_event || fn->instr_count < 2u || fn->slot_count == 0u) return;
    if (type_needs_indirect_abi(fn->ret_type)) return;
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        if (fn->slots[s].is_param && type_needs_indirect_abi(fn->slots[s].type)) return;
    }
    for (uint32_t i = 0; i < fn->instr_count; i++) {
        if (fn->instrs[i].op == IR_ASM) return;
        if (fn->instrs[i].op == IR_ADDR_OF && fn->instrs[i].a >= 0 &&
            (uint32_t)fn->instrs[i].a < fn->slot_count && fn->slots[fn->instrs[i].a].is_param) return;
    }
    bool has_tco = false;
    for (uint32_t i = 0; i + 1u < fn->instr_count; i++) {
        const IrInstr *c = &fn->instrs[i];
        const IrInstr *r = &fn->instrs[i + 1u];
        if (c->op == IR_CALL && c->sym_index == fn_idx && r->op == IR_RET &&
            ((c->dst < 0 && r->a < 0) || (c->dst >= 0 && r->a == c->dst))) {
            has_tco = true;
            break;
        }
    }
    if (!has_tco) return;

    int32_t param_slots[32];
    int32_t tmp_slots[32];
    if (fn->param_count > 32u) return;
    for (uint32_t p = 0; p < fn->param_count; p++) param_slots[p] = -1;
    for (uint32_t s = 0; s < fn->slot_count; s++) {
        if (fn->slots[s].is_param && fn->slots[s].param_index < fn->param_count) {
            param_slots[fn->slots[s].param_index] = (int32_t)s;
        }
    }
    for (uint32_t p = 0; p < fn->param_count; p++) {
        if (param_slots[p] < 0) return;
        if (fn->slot_count == fn->slot_cap) {
            uint32_t nc = fn->slot_cap ? fn->slot_cap * 2u : 32u;
            IrSlot *g = (IrSlot *)realloc(fn->slots, (size_t)nc * sizeof(IrSlot));
            if (!g) return;
            fn->slots = g; fn->slot_cap = nc;
        }
        int32_t nid = (int32_t)fn->slot_count;
        fn->slots[fn->slot_count].id = nid;
        fn->slots[fn->slot_count].type = fn->slots[param_slots[p]].type;
        fn->slots[fn->slot_count].is_param = false;
        fn->slots[fn->slot_count].param_index = 0u;
        fn->slot_count++;
        tmp_slots[p] = nid;
    }

    uint32_t entry_lbl = fn->label_count++;
    uint32_t out_cap = fn->instr_count + fn->param_count * 4u + 8u;
    IrInstr *out = (IrInstr *)malloc((size_t)out_cap * sizeof(IrInstr));
    if (!out) return;
    uint32_t out_n = 0;
    IrInstr lbl; memset(&lbl, 0, sizeof(lbl));
    lbl.op = IR_LABEL; lbl.dst = -1; lbl.a = -1; lbl.b = -1; lbl.label_id = entry_lbl;
    out[out_n++] = lbl;

    for (uint32_t i = 0; i < fn->instr_count; i++) {
        const IrInstr *c = &fn->instrs[i];
        if (i + 1u < fn->instr_count && c->op == IR_CALL && c->sym_index == fn_idx &&
            c->arg_count == fn->param_count && fn->instrs[i + 1u].op == IR_RET &&
            ((c->dst < 0 && fn->instrs[i + 1u].a < 0) || (c->dst >= 0 && fn->instrs[i + 1u].a == c->dst))) {
            uint32_t need = fn->param_count * 2u + 2u;
            while (out_n + need > out_cap) {
                uint32_t nc = out_cap * 2u;
                IrInstr *g = (IrInstr *)realloc(out, (size_t)nc * sizeof(IrInstr));
                if (!g) { free(out); return; }
                out = g; out_cap = nc;
            }
            for (uint32_t p = 0; p < fn->param_count; p++) {
                IrInstr cp; memset(&cp, 0, sizeof(cp));
                cp.op = IR_COPY; cp.dst = tmp_slots[p]; cp.a = c->args[p]; cp.b = -1;
                cp.type = fn->slots[param_slots[p]].type; cp.line = c->line;
                out[out_n++] = cp;
            }
            for (uint32_t p = 0; p < fn->param_count; p++) {
                IrInstr cp; memset(&cp, 0, sizeof(cp));
                cp.op = IR_COPY; cp.dst = param_slots[p]; cp.a = tmp_slots[p]; cp.b = -1;
                cp.type = fn->slots[param_slots[p]].type; cp.line = c->line;
                out[out_n++] = cp;
            }
            IrInstr jp; memset(&jp, 0, sizeof(jp));
            jp.op = IR_JMP; jp.dst = -1; jp.a = -1; jp.b = -1; jp.label_id = entry_lbl; jp.line = c->line;
            out[out_n++] = jp;
            i++; /* consume paired IR_RET */
            continue;
        }
        if (out_n == out_cap) {
            uint32_t nc = out_cap * 2u;
            IrInstr *g = (IrInstr *)realloc(out, (size_t)nc * sizeof(IrInstr));
            if (!g) { free(out); return; }
            out = g; out_cap = nc;
        }
        out[out_n++] = *c;
    }
    free(fn->instrs);
    fn->instrs = out;
    fn->instr_count = out_n;
    fn->instr_cap = out_cap;
}

void ir_optimize_ex(IrModule *mod, uint32_t opt_level) {
    if (!mod || opt_level == 0u) return;
    for (int round = 0; round < 2; round++) {
        if (!inline_small_leaves(mod, opt_level)) break;
    }
    for (uint32_t f = 0; f < mod->func_count; f++) {
        tco_func(&mod->funcs[f], f);
        (void)optimize_func(&mod->funcs[f]);
    }
}

void ir_optimize(IrModule *mod) {
    ir_optimize_ex(mod, 1u);
}

/* Lightweight static escape check (`--borrow-check`): flags returning a pointer to a local stack slot. */
bool ir_borrow_check(const IrModule *mod, StrView source_text, DiagList *diags) {
    if (!mod) return true;
    bool ok = true;
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        if (!fn->slots || fn->slot_count == 0u || fn->instr_count == 0u) continue;
        bool *is_local_ptr = (bool *)calloc(fn->slot_count, sizeof(bool));
        if (!is_local_ptr) continue;
        for (int pass = 0; pass < 3; pass++) {
            for (uint32_t i = 0; i < fn->instr_count; i++) {
                const IrInstr *in = &fn->instrs[i];
                if (in->op == IR_ADDR_OF && in->dst >= 0 && in->a >= 0 &&
                    (uint32_t)in->dst < fn->slot_count && (uint32_t)in->a < fn->slot_count &&
                    !fn->slots[in->a].is_param) {
                    is_local_ptr[in->dst] = true;
                } else if ((in->op == IR_COPY || in->op == IR_FIELD_PTR || in->op == IR_INDEX_PTR || in->op == IR_CAST) &&
                           in->dst >= 0 && in->a >= 0 &&
                           (uint32_t)in->dst < fn->slot_count && (uint32_t)in->a < fn->slot_count &&
                           is_local_ptr[in->a]) {
                    is_local_ptr[in->dst] = true;
                }
            }
        }
        for (uint32_t i = 0; i < fn->instr_count; i++) {
            const IrInstr *in = &fn->instrs[i];
            if (in->op == IR_RET && in->a >= 0 && (uint32_t)in->a < fn->slot_count &&
                is_local_ptr[in->a] && fn->ret_type && type_is_ptr(fn->ret_type)) {
                SourceSpan sp = { mod->source_file, in->line ? in->line : 1u, 1u, 0u, 1u };
                if (diags) {
                    diag_error(diags, 37, sp, source_text,
                               "borrow-check: fungsi '%.*s' mengembalikan pointer ke slot stack lokal (dangling pointer)",
                               (int)fn->name.len, fn->name.data);
                }
                ok = false;
            }
        }
        bool *freed = (bool *)calloc(fn->slot_count, sizeof(bool));
        int32_t *orig = (int32_t *)malloc(fn->slot_count * sizeof(int32_t));
        if (freed && orig) {
            for (uint32_t s = 0; s < fn->slot_count; s++) orig[s] = (int32_t)s;
            for (uint32_t i = 0; i < fn->instr_count; i++) {
                const IrInstr *in = &fn->instrs[i];
                if (in->op == IR_LABEL || in->op == IR_JMP || in->op == IR_JMP_IF || in->op == IR_JMP_UNLESS) {
                    memset(freed, 0, fn->slot_count * sizeof(bool));
                    continue;
                }
                if ((in->op == IR_COPY || in->op == IR_CAST) &&
                    in->dst >= 0 && in->a >= 0 &&
                    (uint32_t)in->dst < fn->slot_count && (uint32_t)in->a < fn->slot_count) {
                    orig[in->dst] = orig[in->a];
                    continue;
                }
                bool is_free_call = false;
                if (in->op == IR_CALL && in->sym_index < mod->func_count) {
                    StrView nm = mod->funcs[in->sym_index].name;
                    is_free_call = str_eq_cstr(nm, "sys_free") || str_eq_cstr(nm, "sys_free_sized");
                } else if (in->op == IR_EXTERN_CALL && in->sym_index < mod->extern_count) {
                    is_free_call = str_eq_cstr(mod->externs[in->sym_index].sym_name, "free");
                }
                if (is_free_call && in->arg_count >= 1u && in->args && in->args[0] >= 0 &&
                    (uint32_t)in->args[0] < fn->slot_count) {
                    int32_t p = orig[in->args[0]];
                    if (freed[p]) {
                        SourceSpan sp = { mod->source_file, in->line ? in->line : 1u, 1u, 0u, 1u };
                        if (diags) {
                            diag_error(diags, 38, sp, source_text,
                                       "borrow-check: double-free terdeteksi pada pointer di fungsi '%.*s'",
                                       (int)fn->name.len, fn->name.data);
                        }
                        ok = false;
                    } else {
                        freed[p] = true;
                    }
                } else {
                    if ((in->op == IR_LOAD || in->op == IR_STORE || in->op == IR_ATOMIC_LOAD ||
                         in->op == IR_ATOMIC_STORE || in->op == IR_ATOMIC_FAA || in->op == IR_ATOMIC_CAS) &&
                        in->a >= 0 && (uint32_t)in->a < fn->slot_count && freed[orig[in->a]]) {
                        SourceSpan sp = { mod->source_file, in->line ? in->line : 1u, 1u, 0u, 1u };
                        if (diags) {
                            diag_error(diags, 39, sp, source_text,
                                       "borrow-check: use-after-free terdeteksi pada pointer di fungsi '%.*s'",
                                       (int)fn->name.len, fn->name.data);
                        }
                        ok = false;
                    }
                    if (in->dst >= 0 && (uint32_t)in->dst < fn->slot_count && in->op != IR_STORE) {
                        orig[in->dst] = in->dst;
                        freed[in->dst] = false;
                    }
                }
            }
        }
        free(orig);
        free(freed);
        free(is_local_ptr);
    }
    return ok;
}

static uint64_t str_fnv1a(StrView s) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < s.len; i++) {
        h ^= (uint64_t)(unsigned char)s.data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

/*
 * Inter-procedural tree-shaking (call-graph reachability from main + UI events)
 * plus compaction of unused globals, unused externs (preserving ExitProcess),
 * and deduplication/pruning of string literals.
 */
void ir_shake_unused(IrModule *mod) {
    if (!mod || (mod->main_func_index < 0 && !mod->ui_doc)) return;

    uint32_t fn_n = mod->func_count;
    bool *fn_live = (bool *)calloc(fn_n ? fn_n : 1u, sizeof(bool));
    uint32_t *q = (uint32_t *)malloc((fn_n ? fn_n : 1u) * sizeof(uint32_t));
    int32_t *fn_map = (int32_t *)malloc((fn_n ? fn_n : 1u) * sizeof(int32_t));
    if (!fn_live || !q || !fn_map) {
        free(fn_live); free(q); free(fn_map);
        return;
    }
    for (uint32_t i = 0; i < fn_n; i++) fn_map[i] = -1;

    uint32_t head = 0, tail = 0;
    if (mod->main_func_index >= 0 && (uint32_t)mod->main_func_index < fn_n) {
        fn_live[mod->main_func_index] = true;
        q[tail++] = (uint32_t)mod->main_func_index;
    }
    for (uint32_t i = 0; i < fn_n; i++) {
        if ((mod->funcs[i].is_event || (mod->export_roots_only && mod->funcs[i].is_exported)) && !fn_live[i]) {
            fn_live[i] = true;
            q[tail++] = i;
        }
    }
    while (head < tail) {
        uint32_t fi = q[head++];
        const IrFunc *fn = &mod->funcs[fi];
        for (uint32_t k = 0; k < fn->instr_count; k++) {
            const IrInstr *ins = &fn->instrs[k];
            if ((ins->op == IR_CALL || ins->op == IR_ADDR_FN) && ins->sym_index < fn_n && !fn_live[ins->sym_index]) {
                fn_live[ins->sym_index] = true;
                q[tail++] = ins->sym_index;
            }
        }
    }

    uint32_t new_fn_n = 0;
    for (uint32_t i = 0; i < fn_n; i++) {
        if (fn_live[i]) {
            fn_map[i] = (int32_t)new_fn_n;
            if (new_fn_n != i) mod->funcs[new_fn_n] = mod->funcs[i];
            new_fn_n++;
        } else {
            free(mod->funcs[i].slots);
            free(mod->funcs[i].instrs);
        }
    }
    mod->func_count = new_fn_n;
    if (mod->main_func_index >= 0) {
        mod->main_func_index = fn_map[mod->main_func_index];
    }

    uint32_t gl_n = mod->global_count;
    uint32_t ex_n = mod->extern_count;
    uint32_t st_n = mod->string_count;
    bool *gl_live = (bool *)calloc(gl_n ? gl_n : 1u, sizeof(bool));
    bool *ex_live = (bool *)calloc(ex_n ? ex_n : 1u, sizeof(bool));
    int32_t *gl_map = (int32_t *)malloc((gl_n ? gl_n : 1u) * sizeof(int32_t));
    int32_t *ex_map = (int32_t *)malloc((ex_n ? ex_n : 1u) * sizeof(int32_t));
    int32_t *st_map = (int32_t *)malloc((st_n ? st_n : 1u) * sizeof(int32_t));
    size_t hcap = 64u;
    while (hcap < (size_t)st_n * 2u) hcap *= 2u;
    int32_t *ht = (int32_t *)malloc(hcap * sizeof(int32_t));
    IrString *new_strs = st_n ? (IrString *)malloc((size_t)st_n * sizeof(IrString)) : NULL;
    if (!gl_live || !ex_live || !gl_map || !ex_map || !st_map || !ht || (st_n && !new_strs)) {
        free(fn_live); free(q); free(fn_map);
        free(gl_live); free(ex_live); free(gl_map); free(ex_map);
        free(st_map); free(ht); free(new_strs);
        return;
    }
    for (uint32_t i = 0; i < gl_n; i++) gl_map[i] = -1;
    for (uint32_t i = 0; i < ex_n; i++) {
        ex_map[i] = -1;
        if (str_eq_cstr(mod->externs[i].sym_name, "ExitProcess")) ex_live[i] = true;
    }
    for (uint32_t i = 0; i < st_n; i++) st_map[i] = -1;
    for (size_t i = 0; i < hcap; i++) ht[i] = -1;

    bool uses_fmt = false;
    uint32_t new_st_n = 0;
    for (uint32_t fi = 0; fi < new_fn_n; fi++) {
        IrFunc *fn = &mod->funcs[fi];
        for (uint32_t k = 0; k < fn->instr_count; k++) {
            IrInstr *ins = &fn->instrs[k];
            if ((ins->op == IR_CALL || ins->op == IR_ADDR_FN) && ins->sym_index < fn_n) {
                ins->sym_index = (uint32_t)fn_map[ins->sym_index];
            } else if ((ins->op == IR_LOAD_GLOBAL || ins->op == IR_STORE_GLOBAL || ins->op == IR_ADDR_GLOBAL) &&
                       ins->sym_index < gl_n) {
                gl_live[ins->sym_index] = true;
            } else if (ins->op == IR_EXTERN_CALL && ins->sym_index < ex_n) {
                ex_live[ins->sym_index] = true;
            } else if (ins->op == IR_CONST_STR && ins->str_id < st_n) {
                uint32_t old_id = ins->str_id;
                if (st_map[old_id] < 0) {
                    StrView sv = mod->strings[old_id].data;
                    size_t slot = (size_t)(str_fnv1a(sv) & (uint64_t)(hcap - 1u));
                    int32_t found = -1;
                    while (ht[slot] >= 0) {
                        int32_t cand = ht[slot];
                        if (str_eq(new_strs[cand].data, sv)) { found = cand; break; }
                        slot = (slot + 1u) & (hcap - 1u);
                    }
                    if (found < 0) {
                        found = (int32_t)new_st_n;
                        new_strs[new_st_n].id = new_st_n;
                        new_strs[new_st_n].data = sv;
                        ht[slot] = found;
                        new_st_n++;
                    }
                    st_map[old_id] = found;
                }
                ins->str_id = (uint32_t)st_map[old_id];
            } else if (ins->op == IR_FMT_BEGIN) {
                uses_fmt = true;
            }
        }
    }

    uint32_t new_gl_n = 0;
    for (uint32_t i = 0; i < gl_n; i++) {
        if (gl_live[i]) {
            gl_map[i] = (int32_t)new_gl_n;
            if (new_gl_n != i) mod->globals[new_gl_n] = mod->globals[i];
            mod->globals[new_gl_n].id = new_gl_n;
            new_gl_n++;
        }
    }
    uint32_t new_ex_n = 0;
    for (uint32_t i = 0; i < ex_n; i++) {
        if (ex_live[i]) {
            ex_map[i] = (int32_t)new_ex_n;
            if (new_ex_n != i) mod->externs[new_ex_n] = mod->externs[i];
            new_ex_n++;
        }
    }
    for (uint32_t fi = 0; fi < new_fn_n; fi++) {
        IrFunc *fn = &mod->funcs[fi];
        for (uint32_t k = 0; k < fn->instr_count; k++) {
            IrInstr *ins = &fn->instrs[k];
            if ((ins->op == IR_LOAD_GLOBAL || ins->op == IR_STORE_GLOBAL || ins->op == IR_ADDR_GLOBAL) &&
                ins->sym_index < gl_n) {
                ins->sym_index = (uint32_t)gl_map[ins->sym_index];
            } else if (ins->op == IR_EXTERN_CALL && ins->sym_index < ex_n) {
                ins->sym_index = (uint32_t)ex_map[ins->sym_index];
            }
        }
    }

    mod->global_count = new_gl_n;
    mod->extern_count = new_ex_n;
    if (st_n) {
        free(mod->strings);
        mod->strings = new_strs;
        mod->string_count = new_st_n;
        mod->string_cap = st_n;
    }
    mod->needs_fmt_rt = uses_fmt;

    free(fn_live); free(q); free(fn_map);
    free(gl_live); free(ex_live); free(gl_map); free(ex_map);
    free(st_map); free(ht);
}
