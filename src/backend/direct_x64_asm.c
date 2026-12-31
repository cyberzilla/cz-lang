#include "direct_internal.h"

static bool parse_asm_imm(const char *s, uint64_t *out) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '\0') return false;
    char *end = NULL;
    size_t sl = strlen(s);
    if (sl > 1u && (s[sl - 1u] == 'h' || s[sl - 1u] == 'H')) {
        *out = strtoull(s, &end, 16);
        return end == s + sl - 1u;
    }
    if (s[0] == '-') {
        int64_t sv = strtoll(s, &end, 0);
        while (*end == ' ' || *end == '\t') end++;
        if (*end != '\0') return false;
        *out = (uint64_t)sv;
        return true;
    }
    *out = strtoull(s, &end, 0);
    while (*end == ' ' || *end == '\t') end++;
    return *end == '\0';
}

static int parse_gpr(const char *tok, bool *out_is64) {
    static const char *const R64[16] = {
        "rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
        "r8","r9","r10","r11","r12","r13","r14","r15"
    };
    static const char *const R32[16] = {
        "eax","ecx","edx","ebx","esp","ebp","esi","edi",
        "r8d","r9d","r10d","r11d","r12d","r13d","r14d","r15d"
    };
    for (int i = 0; i < 16; i++) {
        if (strcmp(tok, R64[i]) == 0) { *out_is64 = true; return i; }
        if (strcmp(tok, R32[i]) == 0) { *out_is64 = false; return i; }
    }
    return -1;
}

static void asm_emit_rex(DirectBin *c, bool w, int reg, int rm) {
    uint8_t rex = 0x40u | (w ? 8u : 0u) | ((reg & 8) ? 4u : 0u) | ((rm & 8) ? 1u : 0u);
    if (rex != 0x40u) db_u8(c, rex);
}

static bool emit_asm_line(DirectBin *code, const char *raw, size_t len, DiagList *diags) {
    char buf[256];
    size_t n = 0;
    for (size_t i = 0; i < len && n + 1u < sizeof(buf); i++) {
        char ch = raw[i];
        if (ch == ';') break;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if (ch == '\t' || ch == '\r' || ch == '\n') ch = ' ';
        if (ch == ' ' && (n == 0 || buf[n - 1u] == ' ')) continue;
        buf[n++] = ch;
    }
    while (n > 0 && buf[n - 1u] == ' ') n--;
    buf[n] = '\0';
    if (n == 0) return true;

    /* Zero-operand x86-64 instructions */
    if (strcmp(buf, "nop") == 0)    { db_u8(code, 0x90); return true; }
    if (strcmp(buf, "ret") == 0)    { db_u8(code, 0xC3); return true; }
    if (strcmp(buf, "syscall") == 0){ db_u8(code, 0x0F); db_u8(code, 0x05); return true; }
    if (strcmp(buf, "cpuid") == 0)  { db_u8(code, 0x0F); db_u8(code, 0xA2); return true; }
    if (strcmp(buf, "rdtsc") == 0)  { db_u8(code, 0x0F); db_u8(code, 0x31); return true; }
    if (strcmp(buf, "pause") == 0)  { db_u8(code, 0xF3); db_u8(code, 0x90); return true; }
    if (strcmp(buf, "cli") == 0)    { db_u8(code, 0xFA); return true; }
    if (strcmp(buf, "sti") == 0)    { db_u8(code, 0xFB); return true; }
    if (strcmp(buf, "hlt") == 0)    { db_u8(code, 0xF4); return true; }
    if (strcmp(buf, "lfence") == 0) { db_bytes(code, "\x0F\xAE\xE8", 3); return true; }
    if (strcmp(buf, "sfence") == 0) { db_bytes(code, "\x0F\xAE\xF8", 3); return true; }
    if (strcmp(buf, "mfence") == 0) { db_bytes(code, "\x0F\xAE\xF0", 3); return true; }
    if (strcmp(buf, "int3") == 0 || strcmp(buf, "int 3") == 0) { db_u8(code, 0xCC); return true; }
    if (strcmp(buf, "ud2") == 0)    { db_u8(code, 0x0F); db_u8(code, 0x0B); return true; }
    if (strcmp(buf, "clc") == 0)    { db_u8(code, 0xF8); return true; }
    if (strcmp(buf, "stc") == 0)    { db_u8(code, 0xF9); return true; }
    if (strcmp(buf, "cld") == 0)    { db_u8(code, 0xFC); return true; }
    if (strcmp(buf, "std") == 0)    { db_u8(code, 0xFD); return true; }
    if (strcmp(buf, "cqo") == 0)    { db_u8(code, 0x48); db_u8(code, 0x99); return true; }
    if (strcmp(buf, "cdq") == 0)    { db_u8(code, 0x99); return true; }

    if (strncmp(buf, "db ", 3) == 0) {
        const char *p = buf + 3;
        while (*p) {
            while (*p == ' ' || *p == ',') p++;
            if (!*p) break;
            char tok[32]; size_t tl = 0;
            while (*p && *p != ',' && *p != ' ' && tl + 1u < sizeof(tok)) tok[tl++] = *p++;
            tok[tl] = '\0';
            uint64_t bv = 0;
            if (!parse_asm_imm(tok, &bv) || bv > 255u) goto unsupported;
            db_u8(code, (uint8_t)bv);
        }
        return true;
    }

    /* Split mnemonic + op1 [, op2] */
    char mnem[32], op1[64], op2[64];
    mnem[0] = op1[0] = op2[0] = '\0';
    const char *p = buf;
    size_t ml = 0;
    while (*p && *p != ' ' && ml + 1u < sizeof(mnem)) mnem[ml++] = *p++;
    mnem[ml] = '\0';
    while (*p == ' ') p++;
    const char *comma = strchr(p, ',');
    if (!comma) {
        size_t l1 = strlen(p);
        if (l1 >= sizeof(op1)) l1 = sizeof(op1) - 1u;
        memcpy(op1, p, l1); op1[l1] = '\0';
        while (l1 > 0 && op1[l1 - 1u] == ' ') op1[--l1] = '\0';
    } else {
        size_t l1 = (size_t)(comma - p);
        if (l1 >= sizeof(op1)) l1 = sizeof(op1) - 1u;
        memcpy(op1, p, l1); op1[l1] = '\0';
        while (l1 > 0 && op1[l1 - 1u] == ' ') op1[--l1] = '\0';
        const char *q = comma + 1;
        while (*q == ' ') q++;
        size_t l2 = strlen(q);
        if (l2 >= sizeof(op2)) l2 = sizeof(op2) - 1u;
        memcpy(op2, q, l2); op2[l2] = '\0';
        while (l2 > 0 && op2[l2 - 1u] == ' ') op2[--l2] = '\0';
    }

    bool w1 = false, w2 = false;
    int r1 = op1[0] ? parse_gpr(op1, &w1) : -1;
    int r2 = op2[0] ? parse_gpr(op2, &w2) : -1;
    uint64_t imm = 0;
    bool has_imm2 = op2[0] && r2 < 0 && parse_asm_imm(op2, &imm);

    /* Single-operand GPR instructions */
    if (r1 >= 0 && op2[0] == '\0') {
        if (strcmp(mnem, "push") == 0 && w1) {
            if (r1 & 8) db_u8(code, 0x41);
            db_u8(code, (uint8_t)(0x50 + (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "pop") == 0 && w1) {
            if (r1 & 8) db_u8(code, 0x41);
            db_u8(code, (uint8_t)(0x58 + (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "not") == 0 || strcmp(mnem, "neg") == 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0xF7);
            db_u8(code, (uint8_t)(0xC0 | ((strcmp(mnem, "neg") == 0 ? 3 : 2) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "inc") == 0 || strcmp(mnem, "dec") == 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0xFF);
            db_u8(code, (uint8_t)(0xC0 | ((strcmp(mnem, "dec") == 0 ? 1 : 0) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "bswap") == 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0x0F);
            db_u8(code, (uint8_t)(0xC8 + (r1 & 7)));
            return true;
        }
        goto unsupported;
    }

    /* Two-operand GPR, GPR */
    if (r1 >= 0 && r2 >= 0 && w1 == w2) {
        if (strcmp(mnem, "mov") == 0) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, 0x89); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "xchg") == 0) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, 0x87); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "test") == 0) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, 0x85); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        if (strcmp(mnem, "imul") == 0) {
            asm_emit_rex(code, w1, r1, r2);
            db_u8(code, 0x0F); db_u8(code, 0xAF);
            db_u8(code, (uint8_t)(0xC0 | ((r1 & 7) << 3) | (r2 & 7)));
            return true;
        }
        uint8_t alu_op = 0xFF;
        if (strcmp(mnem, "add") == 0)      alu_op = 0x01;
        else if (strcmp(mnem, "or") == 0)  alu_op = 0x09;
        else if (strcmp(mnem, "and") == 0) alu_op = 0x21;
        else if (strcmp(mnem, "sub") == 0) alu_op = 0x29;
        else if (strcmp(mnem, "xor") == 0) alu_op = 0x31;
        else if (strcmp(mnem, "cmp") == 0) alu_op = 0x39;
        if (alu_op != 0xFF) {
            asm_emit_rex(code, w1, r2, r1);
            db_u8(code, alu_op); db_u8(code, (uint8_t)(0xC0 | ((r2 & 7) << 3) | (r1 & 7)));
            return true;
        }
        goto unsupported;
    }

    /* Shift by cl */
    if (r1 >= 0 && strcmp(op2, "cl") == 0 && (strcmp(mnem, "shl") == 0 || strcmp(mnem, "shr") == 0 || strcmp(mnem, "sar") == 0)) {
        int ext = strcmp(mnem, "shl") == 0 ? 4 : strcmp(mnem, "shr") == 0 ? 5 : 7;
        asm_emit_rex(code, w1, 0, r1);
        db_u8(code, 0xD3); db_u8(code, (uint8_t)(0xC0 | (ext << 3) | (r1 & 7)));
        return true;
    }

    /* Two-operand GPR, imm */
    if (r1 >= 0 && has_imm2) {
        if (strcmp(mnem, "mov") == 0) {
            if (!w1) {
                if (r1 & 8) db_u8(code, 0x41);
                db_u8(code, (uint8_t)(0xB8 + (r1 & 7)));
                db_u32(code, (uint32_t)imm);
            } else if (imm == 0) {
                asm_emit_rex(code, false, r1, r1);
                db_u8(code, 0x31); db_u8(code, (uint8_t)(0xC0 | ((r1 & 7) << 3) | (r1 & 7)));
            } else {
                asm_emit_rex(code, true, 0, r1);
                db_u8(code, (uint8_t)(0xB8 + (r1 & 7)));
                db_u64(code, imm);
            }
            return true;
        }
        if (strcmp(mnem, "shl") == 0 || strcmp(mnem, "shr") == 0 || strcmp(mnem, "sar") == 0) {
            int ext = strcmp(mnem, "shl") == 0 ? 4 : strcmp(mnem, "shr") == 0 ? 5 : 7;
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0xC1); db_u8(code, (uint8_t)(0xC0 | (ext << 3) | (r1 & 7)));
            db_u8(code, (uint8_t)imm);
            return true;
        }
        int ext = -1;
        if (strcmp(mnem, "add") == 0)      ext = 0;
        else if (strcmp(mnem, "or") == 0)  ext = 1;
        else if (strcmp(mnem, "and") == 0) ext = 4;
        else if (strcmp(mnem, "sub") == 0) ext = 5;
        else if (strcmp(mnem, "xor") == 0) ext = 6;
        else if (strcmp(mnem, "cmp") == 0) ext = 7;
        if (ext >= 0) {
            asm_emit_rex(code, w1, 0, r1);
            db_u8(code, 0x81); db_u8(code, (uint8_t)(0xC0 | (ext << 3) | (r1 & 7)));
            db_u32(code, (uint32_t)imm);
            return true;
        }
    }
unsupported:
    {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        if (diags) diag_error(diags, 52, sp, str_view("", 0),
                              "--direct mini-assembler belum mendukung instruksi: %s", buf);
        return false;
    }
}

bool emit_asm_block(DirectBin *code, StrView raw, DiagList *diags) {
    size_t p = 0;
    while (p < raw.len) {
        size_t s = p;
        while (p < raw.len && raw.data[p] != '\n' && raw.data[p] != ';') p++;
        if (!emit_asm_line(code, raw.data + s, p - s, diags)) return false;
        if (p < raw.len) p++;
    }
    return true;
}


