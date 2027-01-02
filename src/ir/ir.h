#ifndef CZ_IR_IR_H
#define CZ_IR_IR_H

#include "../common/arena.h"
#include "../common/str.h"
#include "../frontend/czi_parser.h"
#include "../frontend/sema.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum IrOp {
    IR_NOP = 0,

    /* Constants */
    IR_CONST_INT,
    IR_CONST_FLOAT,   /* IEEE-754 bits in imm_u64 */
    IR_CONST_BOOL,
    IR_CONST_NULL,
    IR_CONST_STR,

    /* Memory & data movement */
    IR_ZERO_MEM,      /* memset(&slot(dst), 0, imm_u64) */
    IR_COPY,          /* dst = a (works for scalar & arbitrary-size aggregate) */
    IR_ADDR_OF,       /* dst = &slot(a) */
    IR_FIELD_PTR,     /* dst = ptr(a) + imm_u64 */
    IR_INDEX_PTR,     /* dst = ptr(a) + int(b) * imm_u64 */
    IR_LOAD,          /* dst = *ptr(a) */
    IR_STORE,         /* *ptr(a) = b */
    IR_STR_PTR,       /* dst = a.ptr (first 8B of str/slice) */
    IR_STR_LEN,       /* dst = a.len (second 8B of str/slice) */
    IR_CAST,          /* int/bool/ptr <-> int/bool/ptr */
    IR_ITOF,          /* int -> f32/f64 */
    IR_FTOI,          /* f32/f64 -> int */
    IR_FCAST,         /* f32 <-> f64 */

    /* Integer arithmetic & bitwise */
    IR_ADD,
    IR_SUB,
    IR_MUL,
    IR_DIV,
    IR_MOD,
    IR_NEG,
    IR_AND,
    IR_OR,
    IR_XOR,
    IR_NOT,
    IR_SHL,
    IR_SHR,

    /* Float arithmetic */
    IR_FADD,
    IR_FSUB,
    IR_FMUL,
    IR_FDIV,
    IR_FNEG,

    /* Comparisons (type = bool, src_type = operand type) */
    IR_CMP_EQ,
    IR_CMP_NE,
    IR_CMP_LT,
    IR_CMP_LE,
    IR_CMP_GT,
    IR_CMP_GE,
    IR_FCMP_EQ,
    IR_FCMP_NE,
    IR_FCMP_LT,
    IR_FCMP_LE,
    IR_FCMP_GT,
    IR_FCMP_GE,

    /* Control flow */
    IR_LABEL,
    IR_JMP,
    IR_JMP_IF,
    IR_JMP_UNLESS,

    /* Calls & return */
    IR_CALL,
    IR_CALL_IND,       /* dst = (*a)(args[0..arg_count-1]) (indirect fn pointer call) */
    IR_EXTERN_CALL,
    IR_RET,

    /* Global state variables (Fase 4) */
    IR_LOAD_GLOBAL,    /* dst = global[sym_index] */
    IR_STORE_GLOBAL,   /* global[sym_index] = a */
    IR_ADDR_GLOBAL,    /* dst = &global[sym_index] */

    /* Declarative UI lowering (Fase 4 + v2.9 interactive widgets/timer) */
    IR_UI_SET_TEXT,    /* cz_ui_set_text(imm_u64 = widget_id, a = str slot) */
    IR_UI_GET_TEXT,    /* dst: str = { ptr = cz_ui_get_text(wid), len = cz_ui_get_text_len(wid) } */
    IR_UI_SET_VALUE,   /* cz_ui_set_value(imm_u64 = widget_id, a = int slot) */
    IR_UI_GET_VALUE,   /* dst = cz_ui_get_value(imm_u64 = widget_id) */
    IR_UI_MARK_DIRTY,  /* cz_ui_mark_dirty(imm_u64 = widget_id) */

    /* Inline assembly (Fase 3) */
    IR_ASM,

    /* Atomic & memory-order primitives (Fase 3A) */
    IR_ATOMIC_LOAD,    /* dst = atomic_load(*a) */
    IR_ATOMIC_STORE,   /* atomic_store(*a, b) */
    IR_ATOMIC_CAS,     /* dst = atomic_cas(*a, expected=b, desired=args[0]) -> old value */
    IR_ATOMIC_FAA,     /* dst = atomic_fetch_add(*a, delta=b) -> old value */
    IR_FENCE,          /* full seq_cst memory fence */
    IR_ADDR_FN,        /* dst = &func[sym_index] (native code pointer) */
    IR_TRAP,           /* deterministic hardware trap (ud2 / brk #1 / unreachable) for --safe */

    /* Hardware SIMD kernels (SSE2 on x86_64, NEON on aarch64) */
    IR_SIMD_DOT_F32,      /* dst: f32 = dot(a: *f32, b: *f32, args[0]: usize) */
    IR_SIMD_DOT_F64,      /* dst: f64 = dot(a: *f64, b: *f64, args[0]: usize) */
    IR_SIMD_BLEND_PREMUL, /* dst_rgba/bgra(a: *u32) = src_over(a, b: *u32, args[0]: usize) */

    /* Minimal string interpolation runtime (emitted only when used) */
    IR_FMT_BEGIN,      /* dst: str */
    IR_FMT_APPEND_STR, /* dst: str (updated), a: str */
    IR_FMT_APPEND_INT, /* dst: str (updated), a: int/bool, src_type */
    IR_FMT_FINISH      /* dst: str (NUL-terminates ring buffer) */
} IrOp;

typedef struct IrSlot {
    int32_t id;
    Type *type;
    bool is_param;
    uint32_t param_index;
} IrSlot;

typedef struct IrInstr {
    IrOp op;
    Type *type;         /* result type */
    Type *src_type;     /* operand type for CMP/CAST/DIV/MOD/SHR/LOAD/STORE/ITOF/FTOI */
    int32_t dst;
    int32_t a;
    int32_t b;
    uint64_t imm_u64;
    uint32_t label_id;
    uint32_t str_id;
    uint32_t sym_index;
    StrView raw_asm;    /* IR_ASM */
    int32_t *args;
    uint32_t arg_count;
    uint32_t line;      /* source line for DWARF .debug_line */
} IrInstr;

typedef struct IrGlobal {
    uint32_t id;
    Type *type;
    uint64_t init_u64;
} IrGlobal;

typedef struct IrFunc {
    StrView name;
    Type *ret_type;
    bool is_main;
    bool is_event;
    bool is_exported;
    int32_t event_widget_id; /* -1 for window.load, -2 for window.timer, >= 0 for widget click/change */
    uint32_t param_count;
    IrSlot *slots;
    uint32_t slot_count;
    uint32_t slot_cap;
    IrInstr *instrs;
    uint32_t instr_count;
    uint32_t instr_cap;
    uint32_t label_count;
    uint32_t cur_line;
} IrFunc;

typedef struct IrString {
    uint32_t id;
    StrView data;
} IrString;

typedef struct IrExtern {
    StrView lib_name;
    StrView sym_name;
    Type *ret_type;
    Type **param_types;
    uint32_t param_count;
} IrExtern;

typedef struct CzAppMeta {
    bool no_rsrc;
    bool debug_info;
    bool strip_symbols;
    const char *app_name;
    const char *app_version;
    const char *company;
    const char *icon_path;
    const char *pdb_name;
} CzAppMeta;

typedef struct IrModule {
    Arena *arena;
    IrFunc *funcs;
    uint32_t func_count;
    IrGlobal *globals;
    uint32_t global_count;
    IrExtern *externs;
    uint32_t extern_count;
    uint32_t extern_cap;
    IrString *strings;
    uint32_t string_count;
    uint32_t string_cap;
    int32_t main_func_index;
    const CziDoc *ui_doc;
    StrView source_file;
    bool needs_fmt_rt;
    bool export_roots_only;
    bool is_shared_lib;
    bool is_android;
    const char *shared_lib_name;
    const char *exports_filter;
    CzAppMeta app_meta;
} IrModule;

const char *ir_op_name(IrOp op);
void ir_module_destroy(IrModule *mod);
void ir_dump(const IrModule *mod, StrBuf *out);

#endif /* CZ_IR_IR_H */
