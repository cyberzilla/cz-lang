#include "direct_a64_int.h"
#include "../driver/pkg.h"

/*
 * Direct Mach-O 64-bit ARM64 (Apple Silicon M1-M4) emitter (Fase 4A, CLI zero-CRT).
 * Reuses a64_emit_ir_funcs() & a64_emit_fmt_stubs() from direct_elf_arm64.c.
 * Uses 16 KB page/segment alignment (0x4000, log2=14) and emits an ad-hoc
 * SHA-256 LC_CODE_SIGNATURE (required by the macOS arm64 kernel).
 */

static void a64m_be32(DirectBin *b, uint32_t v) {
    db_u8(b, (uint8_t)(v >> 24));
    db_u8(b, (uint8_t)(v >> 16));
    db_u8(b, (uint8_t)(v >> 8));
    db_u8(b, (uint8_t)(v));
}

static void a64m_be64(DirectBin *b, uint64_t v) {
    a64m_be32(b, (uint32_t)(v >> 32));
    a64m_be32(b, (uint32_t)(v & 0xFFFFFFFFu));
}

static void a64m_str16(DirectBin *b, const char *s) {
    size_t n = strlen(s);
    if (n > 16u) n = 16u;
    db_bytes(b, s, n);
    if (n < 16u) db_zeros(b, 16u - n);
}

static size_t a64m_emit_bsd_stub(DirectBin *c, uint16_t nr, bool is_exit) {
    size_t off = c->len;
    a64_movz(c, 16u, nr, 0u);   /* movz x16, #nr */
    a64_i(c, 0xD4001001u);      /* svc #0x80 (Darwin BSD syscall) */
    if (!is_exit) {
        a64_i(c, 0x54000043u);  /* b.cc +8 (no error) */
        a64_i(c, 0xCB0003E0u);  /* neg x0, x0 (-errno) */
    }
    a64_i(c, 0xD65F03C0u);      /* ret */
    return off;
}

bool direct_emit_macho_arm64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags) {
    if (!mod || !out) return false;
    memset(out, 0, sizeof(*out));
    bool is_dylib = mod->is_shared_lib;
    if (!is_dylib && mod->ui_doc != NULL) {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        if (diags) diag_error(diags, 55, sp, str_view("", 0),
                              "GUI pada target macos-arm64 belum didukung (CLI tersedia)");
        return false;
    }
    if (!is_dylib && (mod->main_func_index < 0 || (uint32_t)mod->main_func_index >= mod->func_count)) {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        if (diags) diag_error(diags, 34, sp, str_view("", 0),
                              "program macos-arm64 CLI wajib memiliki 'fn main()'");
        return false;
    }

    DirectBin code; memset(&code, 0, sizeof(code));
    A64FixList fl; memset(&fl, 0, sizeof(fl));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    LineList lines; memset(&lines, 0, sizeof(lines));
    A64FmtOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));
    bool ok = (fn_offs && lbl_offs);
    size_t s_exit = 0, s_read = 0, s_write = 0, s_open = 0, s_close = 0;
    size_t s_unlink = 0, s_rename = 0, s_mkdir = 0, s_mmap = 0, s_munm = 0, s_lseek = 0;
    size_t s_gtod = 0, s_gdent = 0;

    if (ok) {
        if (!is_dylib) {
            /* _main entry: stp x29, x30, [sp, #-16]!; mov x29, sp; bl main; SYS_exit */
            a64_i(&code, 0xA9BF7BFDu);
            a64_i(&code, 0x910003FDu);
            a64_fix(&fl, A64F_BL_FN, code.len, 0, (uint32_t)mod->main_func_index, 0);
            a64_i(&code, 0x94000000u);
            a64_movz(&code, 16u, 1u, 0u);
            a64_i(&code, 0xD4001001u);
            a64_i(&code, 0xD4200000u); /* brk #0 */
        }

        s_exit   = a64m_emit_bsd_stub(&code, 1u, true);
        s_read   = a64m_emit_bsd_stub(&code, 3u, false);
        s_write  = a64m_emit_bsd_stub(&code, 4u, false);
        s_open   = a64m_emit_bsd_stub(&code, 5u, false);
        s_close  = a64m_emit_bsd_stub(&code, 6u, false);
        s_unlink = a64m_emit_bsd_stub(&code, 10u, false);
        s_munm   = a64m_emit_bsd_stub(&code, 73u, false);
        s_gtod   = a64m_emit_bsd_stub(&code, 116u, false);
        s_rename = a64m_emit_bsd_stub(&code, 128u, false);
        s_mkdir  = a64m_emit_bsd_stub(&code, 136u, false);
        s_mmap   = a64m_emit_bsd_stub(&code, 197u, false);
        s_lseek  = a64m_emit_bsd_stub(&code, 199u, false);
        s_gdent  = a64m_emit_bsd_stub(&code, 344u, false);

        if (mod->needs_fmt_rt) a64_emit_fmt_stubs(&code, &fl, &fmt_offs);
        ok = a64_emit_ir_funcs(mod, opt_level, &code, &fl, fn_offs, lbl_offs, &fmt_offs, &ui_offs, &lines, diags);
    }

    const uint64_t page_sz = 0x4000ULL; /* 16 KB pages on Apple Silicon ARM64 */
    const uint64_t text_va = is_dylib ? 0ULL : 0x100000000ULL;
    const size_t code_file_off = 0x4000u;

    DirectBin cstr; memset(&cstr, 0, sizeof(cstr));
    uint64_t *str_vas = (uint64_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint64_t));
    size_t cstr_file_off = code_file_off + align_up(code.len, 16u);
    uint64_t cstr_va = text_va + cstr_file_off;
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&cstr, 8u);
        str_vas[i] = cstr_va + cstr.len;
        if (mod->strings[i].data.len > 0) db_bytes(&cstr, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&cstr, 0u);
    }
    uint64_t sym_vas[A64S_COUNT];
    memset(sym_vas, 0, sizeof(sym_vas));
    sym_vas[A64S_RT_TRUE] = cstr_va + cstr.len; db_bytes(&cstr, "true", 5u);
    sym_vas[A64S_RT_FALSE] = cstr_va + cstr.len; db_bytes(&cstr, "false", 6u);

    size_t text_seg_sz = align_up(cstr_file_off + cstr.len, (size_t)page_sz);
    size_t data_file_off = text_seg_sz;
    uint64_t data_va = text_va + data_file_off;

    DirectBin data; memset(&data, 0, sizeof(data));
    uint64_t *glob_vas = (uint64_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = data_va + data.len;
        db_u64(&data, mod->globals[i].init_u64);
    }
    db_pad_to(&data, 8u);
    sym_vas[A64S_FMT_POS] = data_va + data.len; db_u64(&data, 0u);
    sym_vas[A64S_FMT_BUF] = data_va + data.len; db_zeros(&data, mod->needs_fmt_rt ? 16384u : 8u);
    size_t data_seg_sz = align_up(data.len, (size_t)page_sz);

    bool *reach = elf_compute_reachable(mod);
    if (ok) {
        for (size_t i = 0; i < fl.count; i++) {
            const A64Fix *fx = &fl.items[i];
            uint64_t pc_va = text_va + code_file_off + fx->off;
            if (fx->kind == A64F_B) a64_patch_b(&code, fx->off, lbl_offs[fx->fn_idx][fx->target]);
            else if (fx->kind == A64F_CBZ || fx->kind == A64F_CBNZ) a64_patch_cb(&code, fx->off, lbl_offs[fx->fn_idx][fx->target]);
            else if (fx->kind == A64F_BL_FN) a64_patch_b(&code, fx->off, fn_offs[fx->target]);
            else if (fx->kind == A64F_ADR_STR) a64_patch_adrp_add(&code, fx->off, pc_va, str_vas[fx->target], fx->reg);
            else if (fx->kind == A64F_ADR_GLOB) a64_patch_adrp_add(&code, fx->off, pc_va, glob_vas[fx->target], fx->reg);
            else if (fx->kind == A64F_ADR_FN) a64_patch_adrp_add(&code, fx->off, pc_va, text_va + code_file_off + fn_offs[fx->target], fx->reg);
            else if (fx->kind == A64F_ADR_SYM) a64_patch_adrp_add(&code, fx->off, pc_va, sym_vas[fx->target], fx->reg);
            else if (fx->kind == A64F_BL_SYS) {
                StrView sn = mod->externs[fx->target].sym_name;
                size_t t_off = 0;
                bool found = true;
                if (str_eq_cstr(sn, "cz_linux_exit"))        t_off = s_exit;
                else if (str_eq_cstr(sn, "cz_linux_read"))   t_off = s_read;
                else if (str_eq_cstr(sn, "cz_linux_write"))  t_off = s_write;
                else if (str_eq_cstr(sn, "cz_linux_open"))   t_off = s_open;
                else if (str_eq_cstr(sn, "cz_linux_close"))  t_off = s_close;
                else if (str_eq_cstr(sn, "cz_linux_unlink")) t_off = s_unlink;
                else if (str_eq_cstr(sn, "cz_linux_rename")) t_off = s_rename;
                else if (str_eq_cstr(sn, "cz_linux_mkdir"))  t_off = s_mkdir;
                else if (str_eq_cstr(sn, "cz_linux_mmap"))   t_off = s_mmap;
                else if (str_eq_cstr(sn, "cz_linux_munmap")) t_off = s_munm;
                else if (str_eq_cstr(sn, "cz_linux_lseek"))  t_off = s_lseek;
                else if (str_eq_cstr(sn, "cz_linux_gettimeofday"))    t_off = s_gtod;
                else if (str_eq_cstr(sn, "cz_linux_getdirentries64")) t_off = s_gdent;
                else if (reach && fx->fn_idx < mod->func_count && !reach[fx->fn_idx]) t_off = s_exit;
                else found = false;
                if (!found) {
                    SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                    if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                          "--direct macos-arm64 belum mendukung extern '%.*s'", (int)sn.len, sn.data);
                    ok = false;
                    break;
                }
                a64_patch_b(&code, fx->off, t_off);
            }
        }
    }

    if (ok) {
        DirectBin symtab, strtab;
        memset(&symtab, 0, sizeof(symtab));
        memset(&strtab, 0, sizeof(strtab));
        uint32_t *exp_idx = NULL, exp_cnt = 0u;
        StrBuf install_name; strbuf_init(&install_name);
        uint32_t id_cmd_sz = 0u;
        if (is_dylib) {
            (void)cz_collect_exports(mod, &exp_idx, &exp_cnt);
            cz_macho_build_symtab(mod, exp_idx, exp_cnt, text_va + code_file_off, fn_offs, &symtab, &strtab);
            const char *bn = (mod->shared_lib_name && mod->shared_lib_name[0]) ? mod->shared_lib_name : "libcz.dylib";
            strbuf_push_fmt(&install_name, "@rpath/%s", bn);
            id_cmd_sz = (uint32_t)align_up(24u + install_name.len + 1u, 8u);
        }
        size_t linkedit_foff = data_file_off + data_seg_sz;
        size_t symoff = linkedit_foff;
        size_t stroff = symoff + symtab.len;
        size_t sig_off = is_dylib ? align_up(stroff + strtab.len, 16u) : linkedit_foff;
        uint32_t n_slots = (uint32_t)((sig_off + (size_t)page_sz - 1u) / (size_t)page_sz);
        static const char IDENT[] = "cz.app";
        uint32_t ident_padded = 8u;
        uint32_t cd_hdr_sz = 88u;
        uint32_t cd_len = cd_hdr_sz + ident_padded + n_slots * 32u;
        uint32_t sb_len = 12u + 8u + cd_len;
        size_t linkedit_fsz = (sig_off - linkedit_foff) + sb_len;
        size_t linkedit_vmsz = align_up(linkedit_fsz, (size_t)page_sz);

        const uint32_t ncmds = is_dylib ? 8u : 7u;
        const uint32_t sizeofcmds = is_dylib
            ? (232u + 152u + 72u + id_cmd_sz + 56u + 24u + 80u + 16u)
            : (72u + 232u + 152u + 72u + 56u + 24u + 16u);
        db_u32(out, 0xFEEDFACFu);   /* MH_MAGIC_64 */
        db_u32(out, 0x0100000Cu);   /* CPU_TYPE_ARM64 */
        db_u32(out, 0u);            /* CPU_SUBTYPE_ARM64_ALL */
        db_u32(out, is_dylib ? 6u : 2u); /* MH_DYLIB / MH_EXECUTE */
        db_u32(out, ncmds);
        db_u32(out, sizeofcmds);
        db_u32(out, is_dylib ? 0x00100085u : 0x00200085u);
        db_u32(out, 0u);

        if (!is_dylib) {
            /* 1. __PAGEZERO */
            db_u32(out, 0x19u); db_u32(out, 72u); a64m_str16(out, "__PAGEZERO");
            db_u64(out, 0ULL); db_u64(out, 0x100000000ULL);
            db_u64(out, 0ULL); db_u64(out, 0ULL);
            db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
        }

        /* 2. __TEXT (__text + __cstring) */
        db_u32(out, 0x19u); db_u32(out, 232u); a64m_str16(out, "__TEXT");
        db_u64(out, text_va); db_u64(out, (uint64_t)text_seg_sz);
        db_u64(out, 0ULL); db_u64(out, (uint64_t)text_seg_sz);
        db_u32(out, 5u); db_u32(out, 5u); db_u32(out, 2u); db_u32(out, 0u);
        a64m_str16(out, "__text"); a64m_str16(out, "__TEXT");
        db_u64(out, text_va + code_file_off); db_u64(out, (uint64_t)code.len);
        db_u32(out, (uint32_t)code_file_off); db_u32(out, 2u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0x80000400u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
        a64m_str16(out, "__cstring"); a64m_str16(out, "__TEXT");
        db_u64(out, cstr_va); db_u64(out, (uint64_t)cstr.len);
        db_u32(out, (uint32_t)cstr_file_off); db_u32(out, 0u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 2u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);

        /* 3. __DATA (__data) */
        db_u32(out, 0x19u); db_u32(out, 152u); a64m_str16(out, "__DATA");
        db_u64(out, data_va); db_u64(out, (uint64_t)data_seg_sz);
        db_u64(out, (uint64_t)data_file_off); db_u64(out, (uint64_t)data_seg_sz);
        db_u32(out, 3u); db_u32(out, 3u); db_u32(out, 1u); db_u32(out, 0u);
        a64m_str16(out, "__data"); a64m_str16(out, "__DATA");
        db_u64(out, data_va); db_u64(out, (uint64_t)data.len);
        db_u32(out, (uint32_t)data_file_off); db_u32(out, 3u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);

        /* 4. __LINKEDIT */
        db_u32(out, 0x19u); db_u32(out, 72u); a64m_str16(out, "__LINKEDIT");
        db_u64(out, data_va + data_seg_sz); db_u64(out, (uint64_t)linkedit_vmsz);
        db_u64(out, (uint64_t)linkedit_foff); db_u64(out, (uint64_t)linkedit_fsz);
        db_u32(out, 1u); db_u32(out, 1u); db_u32(out, 0u); db_u32(out, 0u);

        if (is_dylib) {
            db_u32(out, 0x0Du); db_u32(out, id_cmd_sz);
            db_u32(out, 24u); db_u32(out, 2u);
            db_u32(out, 0x00010000u); db_u32(out, 0x00010000u);
            db_bytes(out, install_name.data, install_name.len + 1u);
            if (id_cmd_sz > 24u + install_name.len + 1u) db_zeros(out, id_cmd_sz - (24u + install_name.len + 1u));
        }

        /* 5. LC_LOAD_DYLIB /usr/lib/libSystem.B.dylib */
        static const char DYLIB[] = "/usr/lib/libSystem.B.dylib";
        db_u32(out, 0x0Cu); db_u32(out, 56u);
        db_u32(out, 24u); db_u32(out, 2u);
        db_u32(out, 0x05280000u); db_u32(out, 0x00010000u);
        db_bytes(out, DYLIB, sizeof(DYLIB));
        db_zeros(out, 32u - sizeof(DYLIB));

        if (is_dylib) {
            db_u32(out, 0x02u); db_u32(out, 24u);
            db_u32(out, (uint32_t)symoff); db_u32(out, exp_cnt);
            db_u32(out, (uint32_t)stroff); db_u32(out, (uint32_t)strtab.len);
            db_u32(out, 0x0Bu); db_u32(out, 80u);
            db_u32(out, 0u); db_u32(out, 0u);
            db_u32(out, 0u); db_u32(out, exp_cnt);
            db_u32(out, exp_cnt); db_u32(out, 0u);
            db_zeros(out, 48u);
        } else {
            /* 6. LC_MAIN */
            db_u32(out, 0x80000028u); db_u32(out, 24u);
            db_u64(out, (uint64_t)code_file_off);
            db_u64(out, 0ULL);
        }

        /* 7. LC_CODE_SIGNATURE */
        db_u32(out, 0x1Du); db_u32(out, 16u);
        db_u32(out, (uint32_t)sig_off);
        db_u32(out, sb_len);

        if (out->len < code_file_off) db_zeros(out, code_file_off - out->len);
        db_bytes(out, code.data, code.len);
        if (out->len < cstr_file_off) db_zeros(out, cstr_file_off - out->len);
        db_bytes(out, cstr.data, cstr.len);
        if (out->len < text_seg_sz) db_zeros(out, text_seg_sz - out->len);
        db_bytes(out, data.data, data.len);
        if (out->len < linkedit_foff) db_zeros(out, linkedit_foff - out->len);
        if (is_dylib) {
            if (symtab.len > 0) db_bytes(out, symtab.data, symtab.len);
            if (strtab.len > 0) db_bytes(out, strtab.data, strtab.len);
        }
        if (out->len < sig_off) db_zeros(out, sig_off - out->len);

        /* SHA-256 per 16 KB page */
        DirectBin hashes; memset(&hashes, 0, sizeof(hashes));
        for (uint32_t s = 0; s < n_slots; s++) {
            size_t ps = (size_t)s * (size_t)page_sz;
            size_t pe = ps + (size_t)page_sz;
            if (pe > sig_off) pe = sig_off;
            uint8_t digest[32];
            cz_sha256(out->data + ps, pe - ps, digest);
            db_bytes(&hashes, digest, 32u);
        }

        a64m_be32(out, 0xFADE0CC0u); a64m_be32(out, sb_len); a64m_be32(out, 1u);
        a64m_be32(out, 0u); a64m_be32(out, 20u);

        a64m_be32(out, 0xFADE0C02u); a64m_be32(out, cd_len);
        a64m_be32(out, 0x00020400u); a64m_be32(out, 0x00020002u);
        a64m_be32(out, cd_hdr_sz + ident_padded); a64m_be32(out, cd_hdr_sz);
        a64m_be32(out, 0u); a64m_be32(out, n_slots); a64m_be32(out, (uint32_t)sig_off);
        db_u8(out, 32u); db_u8(out, 2u); db_u8(out, 0u); db_u8(out, 14u); /* pageSize = 2^14 = 16 KB */
        a64m_be32(out, 0u); a64m_be32(out, 0u); a64m_be32(out, 0u); a64m_be32(out, 0u);
        a64m_be64(out, 0ULL); a64m_be64(out, 0ULL);
        a64m_be64(out, (uint64_t)text_seg_sz); a64m_be64(out, is_dylib ? 0ULL : 1ULL);
        db_bytes(out, IDENT, sizeof(IDENT));
        db_zeros(out, ident_padded - sizeof(IDENT));
        db_bytes(out, hashes.data, hashes.len);
        direct_bin_destroy(&hashes);
        direct_bin_destroy(&symtab);
        direct_bin_destroy(&strtab);
        strbuf_destroy(&install_name);
        free(exp_idx);
    }

    free(reach);
    free(glob_vas);
    free(str_vas);
    if (lbl_offs) {
        for (uint32_t i = 0; i < mod->func_count; i++) free(lbl_offs[i]);
        free(lbl_offs);
    }
    free(fn_offs);
    free(lines.items);
    free(fl.items);
    direct_bin_destroy(&data);
    direct_bin_destroy(&cstr);
    direct_bin_destroy(&code);
    return ok && !out->oom;
}
