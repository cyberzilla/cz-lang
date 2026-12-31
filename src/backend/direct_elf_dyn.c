#include "direct_internal.h"

bool is_cz_linux_syscall(StrView sn) {
    return str_eq_cstr(sn, "cz_linux_read") || str_eq_cstr(sn, "cz_linux_write") ||
           str_eq_cstr(sn, "cz_linux_open") || str_eq_cstr(sn, "cz_linux_close") ||
           str_eq_cstr(sn, "cz_linux_mmap") || str_eq_cstr(sn, "cz_linux_munmap") ||
           str_eq_cstr(sn, "cz_linux_socket") || str_eq_cstr(sn, "cz_linux_connect") ||
           str_eq_cstr(sn, "cz_linux_bind") || str_eq_cstr(sn, "cz_linux_listen") ||
           str_eq_cstr(sn, "cz_linux_accept") || str_eq_cstr(sn, "cz_linux_setsockopt") ||
           str_eq_cstr(sn, "cz_linux_sendto") || str_eq_cstr(sn, "cz_linux_recvfrom") ||
           str_eq_cstr(sn, "cz_linux_clock_gettime") ||
           str_eq_cstr(sn, "cz_linux_nanosleep") || str_eq_cstr(sn, "cz_linux_poll") ||
           str_eq_cstr(sn, "cz_linux_unlink") || str_eq_cstr(sn, "cz_linux_mkdir") ||
           str_eq_cstr(sn, "cz_linux_lseek") || str_eq_cstr(sn, "cz_linux_ioctl") ||
           str_eq_cstr(sn, "cz_linux_exit");
}


bool *elf_compute_reachable(const IrModule *mod) {
    uint32_t n = mod->func_count;
    bool *reach = (bool *)calloc(n ? n : 1u, sizeof(bool));
    uint32_t *q = (uint32_t *)malloc((n ? n : 1u) * sizeof(uint32_t));
    if (!reach || !q) { free(reach); free(q); return NULL; }
    uint32_t head = 0, tail = 0;
    if (mod->main_func_index >= 0 && (uint32_t)mod->main_func_index < n) {
        reach[mod->main_func_index] = true;
        q[tail++] = (uint32_t)mod->main_func_index;
    }
    for (uint32_t i = 0; i < n; i++) {
        if ((mod->funcs[i].is_event || (mod->is_shared_lib && mod->funcs[i].is_exported)) && !reach[i]) {
            reach[i] = true;
            q[tail++] = i;
        }
    }
    while (head < tail) {
        uint32_t fi = q[head++];
        const IrFunc *fn = &mod->funcs[fi];
        for (uint32_t k = 0; k < fn->instr_count; k++) {
            const IrInstr *ins = &fn->instrs[k];
            if ((ins->op == IR_CALL || ins->op == IR_ADDR_FN) && ins->sym_index < n && !reach[ins->sym_index]) {
                reach[ins->sym_index] = true;
                q[tail++] = ins->sym_index;
            }
        }
    }
    free(q);
    return reach;
}

void elf_dyn_destroy(ElfDynTable *t) {
    free(t->ext_to_dyn);
    free(t->dyn_ext_ids);
    for (uint32_t i = 0; i < t->dyn_cnt; i++) free(t->dyn_raw_names[i]);
    free(t->dyn_raw_names);
    free(t->dyn_stub_offs);
    free(t->dyn_jmp_offs);
    free(t->sym_str_offs);
    for (uint32_t i = 0; i < t->lib_cnt; i++) free(t->libs[i]);
    free(t->libs);
    free(t->lib_str_offs);
    memset(t, 0, sizeof(*t));
}

bool elf_dyn_init(ElfDynTable *t, uint32_t ext_count) {
    memset(t, 0, sizeof(*t));
    t->ext_count = ext_count;
    size_t n = ext_count ? ext_count : 1u;
    t->ext_to_dyn = (int32_t *)malloc(n * sizeof(int32_t));
    if (!t->ext_to_dyn) return false;
    for (size_t i = 0; i < n; i++) t->ext_to_dyn[i] = -1;
    return true;
}

static bool elf_dyn_add_lib(ElfDynTable *t, const char *lp, size_t llen) {
    for (uint32_t li = 0; li < t->lib_cnt; li++) {
        if (strlen(t->libs[li]) == llen && memcmp(t->libs[li], lp, llen) == 0) return true;
    }
    if (t->lib_cnt == t->lib_cap) {
        uint32_t ncap = t->lib_cap ? t->lib_cap * 2u : 8u;
        char **nl = (char **)realloc(t->libs, (size_t)ncap * sizeof(char *));
        uint32_t *nlo = (uint32_t *)realloc(t->lib_str_offs, (size_t)ncap * sizeof(uint32_t));
        if (nl) t->libs = nl;
        if (nlo) t->lib_str_offs = nlo;
        if (!nl || !nlo) return false;
        t->lib_cap = ncap;
    }
    char *copy = (char *)malloc(llen + 1u);
    if (!copy) return false;
    memcpy(copy, lp, llen);
    copy[llen] = '\0';
    t->libs[t->lib_cnt] = copy;
    t->lib_str_offs[t->lib_cnt] = 0u;
    t->lib_cnt++;
    return true;
}

static bool elf_dyn_grow_syms(ElfDynTable *t) {
    if (t->dyn_cnt < t->dyn_cap) return true;
    uint32_t ncap = t->dyn_cap ? t->dyn_cap * 2u : 32u;
    uint32_t *nid = (uint32_t *)realloc(t->dyn_ext_ids, (size_t)ncap * sizeof(uint32_t));
    char **nraw = (char **)realloc(t->dyn_raw_names, (size_t)ncap * sizeof(char *));
    size_t *nso = (size_t *)realloc(t->dyn_stub_offs, (size_t)ncap * sizeof(size_t));
    size_t *njo = (size_t *)realloc(t->dyn_jmp_offs, (size_t)ncap * sizeof(size_t));
    uint32_t *nstr = (uint32_t *)realloc(t->sym_str_offs, (size_t)ncap * sizeof(uint32_t));
    if (nid) t->dyn_ext_ids = nid;
    if (nraw) t->dyn_raw_names = nraw;
    if (nso) t->dyn_stub_offs = nso;
    if (njo) t->dyn_jmp_offs = njo;
    if (nstr) t->sym_str_offs = nstr;
    if (!nid || !nraw || !nso || !njo || !nstr) return false;
    t->dyn_cap = ncap;
    return true;
}

bool elf_dyn_push(ElfDynTable *t, uint32_t ext_id, StrView lib_name, size_t stub_off, size_t jmp_off) {
    if (!elf_dyn_grow_syms(t)) return false;
    uint32_t k = t->dyn_cnt++;
    t->ext_to_dyn[ext_id] = (int32_t)k;
    t->dyn_ext_ids[k] = ext_id;
    t->dyn_raw_names[k] = NULL;
    t->dyn_stub_offs[k] = stub_off;
    t->dyn_jmp_offs[k] = jmp_off;
    t->sym_str_offs[k] = 0u;
    bool is_libc = (lib_name.len == 0 || str_eq_cstr(lib_name, "linux"));
    const char *def_libc = t->is_android ? "libc.so" : "libc.so.6";
    return elf_dyn_add_lib(t, is_libc ? def_libc : lib_name.data, is_libc ? strlen(def_libc) : lib_name.len);
}

bool elf_dyn_push_raw(ElfDynTable *t, const char *sym_name, const char *lib_name, size_t stub_off, size_t jmp_off) {
    if (!elf_dyn_grow_syms(t)) return false;
    size_t slen = strlen(sym_name);
    char *sc = (char *)malloc(slen + 1u);
    if (!sc) return false;
    memcpy(sc, sym_name, slen + 1u);
    uint32_t k = t->dyn_cnt++;
    t->dyn_ext_ids[k] = UINT32_MAX;
    t->dyn_raw_names[k] = sc;
    t->dyn_stub_offs[k] = stub_off;
    t->dyn_jmp_offs[k] = jmp_off;
    t->sym_str_offs[k] = 0u;
    return elf_dyn_add_lib(t, lib_name, strlen(lib_name));
}

static void db_uleb128(DirectBin *b, uint64_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7u;
        if (v != 0) byte |= 0x80u;
        db_u8(b, byte);
    } while (v != 0);
}

static void db_sleb128(DirectBin *b, int64_t v) {
    bool more = true;
    while (more) {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        bool sign = (byte & 0x40u) != 0;
        if ((v == 0 && !sign) || (v == -1 && sign)) more = false;
        else byte |= 0x80u;
        db_u8(b, byte);
    }
}

void append_elf64_symtab(
    DirectBin *out,
    const IrModule *mod,
    const size_t *fn_offs,
    const LineList *lines,
    uint64_t text_file_off,
    uint64_t text_va,
    size_t text_len
) {
    if (!out || !mod || !fn_offs || out->len < 64u) return;
    DirectBin strtab; memset(&strtab, 0, sizeof(strtab));
    DirectBin symtab; memset(&symtab, 0, sizeof(symtab));
    DirectBin dbg_ab; memset(&dbg_ab, 0, sizeof(dbg_ab));
    DirectBin dbg_in; memset(&dbg_in, 0, sizeof(dbg_in));
    DirectBin dbg_ln; memset(&dbg_ln, 0, sizeof(dbg_ln));
    bool has_dbg = (lines && lines->count > 0);
    static const char shstr_no_dbg[] = "\0.text\0.symtab\0.strtab\0.shstrtab\0";
    static const char shstr_dbg[] = "\0.text\0.symtab\0.strtab\0.debug_abbrev\0.debug_info\0.debug_line\0.shstrtab\0";
    db_u8(&strtab, 0u);
    for (int i = 0; i < 24; i++) db_u8(&symtab, 0u);
    uint32_t st_name = (uint32_t)strtab.len;
    db_bytes(&strtab, "_start", 7u);
    db_u32(&symtab, st_name); db_u8(&symtab, 0x12u); db_u8(&symtab, 0u);
    db_u16(&symtab, 1u); db_u64(&symtab, text_va); db_u64(&symtab, 0u);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        if (fn->name.len == 0) continue;
        uint32_t nm = (uint32_t)strtab.len;
        db_bytes(&strtab, fn->name.data, fn->name.len);
        db_u8(&strtab, 0u);
        db_u32(&symtab, nm); db_u8(&symtab, 0x12u); db_u8(&symtab, 0u);
        db_u16(&symtab, 1u); db_u64(&symtab, text_va + fn_offs[fi]); db_u64(&symtab, 0u);
    }
    if (has_dbg) {
        const char *fname = "main.cz";
        size_t flen = 7u;
        if (mod->source_file.len > 0) {
            fname = mod->source_file.data;
            flen = mod->source_file.len;
            for (size_t k = flen; k > 0; k--) {
                if (fname[k - 1u] == '/' || fname[k - 1u] == '\\') { fname += k; flen -= k; break; }
            }
            if (flen == 0) { fname = "main.cz"; flen = 7u; }
        }
        /* .debug_abbrev: abbrev 1 = DW_TAG_compile_unit (0x11), no children */
        db_uleb128(&dbg_ab, 1u); db_uleb128(&dbg_ab, 0x11u); db_u8(&dbg_ab, 0u);
        db_uleb128(&dbg_ab, 0x10u); db_uleb128(&dbg_ab, 0x17u); /* DW_AT_stmt_list, DW_FORM_sec_offset */
        db_uleb128(&dbg_ab, 0x11u); db_uleb128(&dbg_ab, 0x01u); /* DW_AT_low_pc, DW_FORM_addr */
        db_uleb128(&dbg_ab, 0x12u); db_uleb128(&dbg_ab, 0x01u); /* DW_AT_high_pc, DW_FORM_addr */
        db_uleb128(&dbg_ab, 0x03u); db_uleb128(&dbg_ab, 0x08u); /* DW_AT_name, DW_FORM_string */
        db_u8(&dbg_ab, 0u); db_u8(&dbg_ab, 0u); db_u8(&dbg_ab, 0u);
        /* .debug_info: DWARF v4 CU referencing stmt_list=0 */
        size_t cu_body_len = 2u + 4u + 1u + 1u + 4u + 8u + 8u + flen + 1u;
        db_u32(&dbg_in, (uint32_t)cu_body_len);
        db_u16(&dbg_in, 4u); db_u32(&dbg_in, 0u); db_u8(&dbg_in, 8u);
        db_uleb128(&dbg_in, 1u);
        db_u32(&dbg_in, 0u);
        db_u64(&dbg_in, text_va);
        db_u64(&dbg_in, text_va + text_len);
        db_bytes(&dbg_in, fname, flen); db_u8(&dbg_in, 0u);
        /* .debug_line: DWARF v4 line number program */
        DirectBin hdr; memset(&hdr, 0, sizeof(hdr));
        db_u8(&hdr, 1u); db_u8(&hdr, 1u); db_u8(&hdr, 1u);
        db_u8(&hdr, (uint8_t)-5); db_u8(&hdr, 14u); db_u8(&hdr, 13u);
        static const uint8_t std_op_len[12] = {0,1,1,1,1,0,0,0,1,0,0,1};
        db_bytes(&hdr, std_op_len, 12u);
        db_u8(&hdr, 0u); /* include_directories end */
        db_bytes(&hdr, fname, flen); db_u8(&hdr, 0u);
        db_uleb128(&hdr, 0u); db_uleb128(&hdr, 0u); db_uleb128(&hdr, 0u);
        db_u8(&hdr, 0u); /* file_names end */
        DirectBin prog; memset(&prog, 0, sizeof(prog));
        uint64_t cur_addr = text_va + lines->items[0].off;
        int64_t cur_line = 1;
        /* DW_LNE_set_address (extended opcode 2, len 9) */
        db_u8(&prog, 0u); db_uleb128(&prog, 9u); db_u8(&prog, 2u); db_u64(&prog, cur_addr);
        for (size_t i = 0; i < lines->count; i++) {
            uint64_t addr = text_va + lines->items[i].off;
            int64_t dl = (int64_t)lines->items[i].line - cur_line;
            uint64_t da = addr - cur_addr;
            if (da > 0) { db_u8(&prog, 2u); db_uleb128(&prog, da); } /* DW_LNS_advance_pc */
            if (dl != 0) { db_u8(&prog, 3u); db_sleb128(&prog, dl); } /* DW_LNS_advance_line */
            db_u8(&prog, 1u); /* DW_LNS_copy */
            cur_addr = addr; cur_line = (int64_t)lines->items[i].line;
        }
        uint64_t end_addr = text_va + text_len;
        if (end_addr > cur_addr) { db_u8(&prog, 2u); db_uleb128(&prog, end_addr - cur_addr); }
        db_u8(&prog, 0u); db_uleb128(&prog, 1u); db_u8(&prog, 1u); /* DW_LNE_end_sequence */
        uint32_t unit_len = (uint32_t)(2u + 4u + hdr.len + prog.len);
        db_u32(&dbg_ln, unit_len);
        db_u16(&dbg_ln, 4u);
        db_u32(&dbg_ln, (uint32_t)hdr.len);
        db_bytes(&dbg_ln, hdr.data, hdr.len);
        db_bytes(&dbg_ln, prog.data, prog.len);
        direct_bin_destroy(&hdr);
        direct_bin_destroy(&prog);
    }
    db_pad_to(out, align_up(out->len, 8u));
    uint64_t sym_off = out->len; db_bytes(out, symtab.data, symtab.len);
    uint64_t str_off = out->len; db_bytes(out, strtab.data, strtab.len);
    uint64_t da_off = 0, di_off = 0, dl_off = 0;
    if (has_dbg) {
        da_off = out->len; db_bytes(out, dbg_ab.data, dbg_ab.len);
        di_off = out->len; db_bytes(out, dbg_in.data, dbg_in.len);
        dl_off = out->len; db_bytes(out, dbg_ln.data, dbg_ln.len);
    }
    const char *shstr = has_dbg ? shstr_dbg : shstr_no_dbg;
    size_t shstr_sz = has_dbg ? sizeof(shstr_dbg) : sizeof(shstr_no_dbg);
    uint64_t shs_off = out->len; db_bytes(out, shstr, shstr_sz);
    db_pad_to(out, align_up(out->len, 8u));
    uint64_t shoff = out->len;
    /* [0] SHT_NULL */
    for (int i = 0; i < 64; i++) db_u8(out, 0u);
    /* [1] .text */
    db_u32(out, 1u); db_u32(out, 1u); db_u64(out, 6u);
    db_u64(out, text_va); db_u64(out, text_file_off); db_u64(out, text_len);
    db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 16u); db_u64(out, 0u);
    /* [2] .symtab */
    db_u32(out, 7u); db_u32(out, 2u); db_u64(out, 0u);
    db_u64(out, 0u); db_u64(out, sym_off); db_u64(out, symtab.len);
    db_u32(out, 3u); db_u32(out, 1u); db_u64(out, 8u); db_u64(out, 24u);
    /* [3] .strtab */
    db_u32(out, 15u); db_u32(out, 3u); db_u64(out, 0u);
    db_u64(out, 0u); db_u64(out, str_off); db_u64(out, strtab.len);
    db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1u); db_u64(out, 0u);
    uint16_t shnum = 5u, shstrndx = 4u;
    if (has_dbg) {
        /* [4] .debug_abbrev (offset 23) */
        db_u32(out, 23u); db_u32(out, 1u); db_u64(out, 0u);
        db_u64(out, 0u); db_u64(out, da_off); db_u64(out, dbg_ab.len);
        db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1u); db_u64(out, 0u);
        /* [5] .debug_info (offset 37) */
        db_u32(out, 37u); db_u32(out, 1u); db_u64(out, 0u);
        db_u64(out, 0u); db_u64(out, di_off); db_u64(out, dbg_in.len);
        db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1u); db_u64(out, 0u);
        /* [6] .debug_line (offset 49) */
        db_u32(out, 49u); db_u32(out, 1u); db_u64(out, 0u);
        db_u64(out, 0u); db_u64(out, dl_off); db_u64(out, dbg_ln.len);
        db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1u); db_u64(out, 0u);
        /* [7] .shstrtab (offset 61) */
        db_u32(out, 61u); db_u32(out, 3u); db_u64(out, 0u);
        db_u64(out, 0u); db_u64(out, shs_off); db_u64(out, shstr_sz);
        db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1u); db_u64(out, 0u);
        shnum = 8u; shstrndx = 7u;
    } else {
        db_u32(out, 23u); db_u32(out, 3u); db_u64(out, 0u);
        db_u64(out, 0u); db_u64(out, shs_off); db_u64(out, shstr_sz);
        db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1u); db_u64(out, 0u);
    }
    for (int i = 0; i < 8; i++) out->data[40 + i] = (uint8_t)((shoff >> (i * 8)) & 0xFFu);
    out->data[58] = 64u; out->data[59] = 0u;
    out->data[60] = (uint8_t)(shnum & 0xFFu); out->data[61] = (uint8_t)(shnum >> 8);
    out->data[62] = (uint8_t)(shstrndx & 0xFFu); out->data[63] = (uint8_t)(shstrndx >> 8);
    direct_bin_destroy(&symtab); direct_bin_destroy(&strtab);
    direct_bin_destroy(&dbg_ab); direct_bin_destroy(&dbg_in); direct_bin_destroy(&dbg_ln);
}

