#include "direct_internal.h"
#include "../driver/pkg.h"

/*
 * Direct Mach-O 64-bit x86-64 emitter (Fase 4A, CLI zero-CRT).
 * Reuses emit_direct_code() (SysV x86-64 ABI matches macOS x86-64 ABI).
 * Emits __PAGEZERO, __TEXT (__text + __cstring), __DATA (__data), __LINKEDIT,
 * LC_LOAD_DYLIB (/usr/lib/libSystem.B.dylib), LC_MAIN, and an ad-hoc SHA-256
 * LC_CODE_SIGNATURE (SuperBlob + CodeDirectory v0x20400).
 */

static void db_be32(DirectBin *b, uint32_t v) {
    db_u8(b, (uint8_t)(v >> 24));
    db_u8(b, (uint8_t)(v >> 16));
    db_u8(b, (uint8_t)(v >> 8));
    db_u8(b, (uint8_t)(v));
}

static void db_be64(DirectBin *b, uint64_t v) {
    db_be32(b, (uint32_t)(v >> 32));
    db_be32(b, (uint32_t)(v & 0xFFFFFFFFu));
}

static void db_fixed_str16(DirectBin *b, const char *s) {
    size_t n = strlen(s);
    if (n > 16u) n = 16u;
    db_bytes(b, s, n);
    if (n < 16u) db_zeros(b, 16u - n);
}

static size_t emit_bsd_syscall_stub(DirectBin *c, uint32_t nr, bool is_exit) {
    size_t off = c->len;
    if (!is_exit) {
        db_bytes(c, "\x49\x89\xCA", 3); /* mov r10, rcx (BSD syscall convention) */
    }
    db_u8(c, 0xB8u); db_u32(c, nr);     /* mov eax, 0x02000000 | sysnum */
    db_bytes(c, "\x0F\x05", 2);         /* syscall */
    if (!is_exit) {
        db_bytes(c, "\x73\x03\x48\xF7\xD8", 5); /* jnc +3; neg rax (CF=1 -> -errno) */
    }
    db_u8(c, 0xC3u);                    /* ret */
    return off;
}

bool direct_emit_macho_x64(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags) {
    if (!mod || !out) return false;
    memset(out, 0, sizeof(*out));
    bool is_dylib = mod->is_shared_lib;
    if (!is_dylib && mod->ui_doc != NULL) {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        if (diags) diag_error(diags, 55, sp, str_view("", 0),
                              "GUI pada target macos-x64 belum didukung (CLI tersedia)");
        return false;
    }
    if (!is_dylib && (mod->main_func_index < 0 || (uint32_t)mod->main_func_index >= mod->func_count)) {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        if (diags) diag_error(diags, 34, sp, str_view("", 0),
                              "program macos-x64 CLI wajib memiliki 'fn main()'");
        return false;
    }

    DirectBin code; memset(&code, 0, sizeof(code));
    FixList fixes; memset(&fixes, 0, sizeof(fixes));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    LineList lines; memset(&lines, 0, sizeof(lines));
    FmtStubOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    bool ok = (fn_offs && lbl_offs);

    size_t entry_off = 0;
    size_t stub_exit = 0, stub_read = 0, stub_write = 0, stub_open = 0;
    size_t stub_close = 0, stub_unlink = 0, stub_rename = 0, stub_mkdir = 0;
    size_t stub_gettimeofday = 0, stub_mmap = 0, stub_munmap = 0, stub_lseek = 0;
    size_t stub_getdirentries64 = 0;

    if (ok) {
        if (!is_dylib) {
            /* _main entry stub: push rbp; mov rbp, rsp (16B aligned for dyld); call main; mov edi, eax; exit */
            entry_off = code.len;
            db_bytes(&code, "\x55\x48\x89\xE5\xE8", 5);
            fix_push(&fixes, FIX_CALL_FN, code.len, code.len + 4u, 0, (uint32_t)mod->main_func_index);
            db_u32(&code, 0u);
            db_bytes(&code, "\x89\xC7\xB8\x01\x00\x00\x02\x0F\x05\xF4", 10); /* mov edi,eax; SYS_exit; hlt */
        }

        stub_exit   = emit_bsd_syscall_stub(&code, 0x02000001u, true);
        stub_read   = emit_bsd_syscall_stub(&code, 0x02000003u, false);
        stub_write  = emit_bsd_syscall_stub(&code, 0x02000004u, false);
        stub_open   = emit_bsd_syscall_stub(&code, 0x02000005u, false);
        stub_close  = emit_bsd_syscall_stub(&code, 0x02000006u, false);
        stub_unlink = emit_bsd_syscall_stub(&code, 0x0200000Au, false);
        stub_munmap = emit_bsd_syscall_stub(&code, 0x02000049u, false);
        stub_gettimeofday = emit_bsd_syscall_stub(&code, 0x02000074u, false);
        stub_rename = emit_bsd_syscall_stub(&code, 0x02000080u, false);
        stub_mkdir  = emit_bsd_syscall_stub(&code, 0x02000088u, false);
        stub_mmap   = emit_bsd_syscall_stub(&code, 0x020000C5u, false);
        stub_lseek  = emit_bsd_syscall_stub(&code, 0x020000C7u, false);
        stub_getdirentries64 = emit_bsd_syscall_stub(&code, 0x02000158u, false);

        if (mod->needs_fmt_rt) emit_fmt_stubs(&code, &fixes, &fmt_offs);
        ok = emit_direct_code(mod, false, opt_level, &code, &fixes, fn_offs, lbl_offs, &lines, diags);
    }

    const uint64_t text_va = is_dylib ? 0ULL : 0x100000000ULL;
    const size_t code_file_off = 0x1000u; /* leaves page 0 for Mach-O header + load commands */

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
    uint64_t rt_true_va = cstr_va + cstr.len;
    db_bytes(&cstr, "true", 5u);
    uint64_t rt_false_va = cstr_va + cstr.len;
    db_bytes(&cstr, "false", 6u);

    size_t text_seg_sz = align_up(cstr_file_off + cstr.len, 0x1000u);
    size_t data_file_off = text_seg_sz;
    uint64_t data_va = text_va + data_file_off;

    DirectBin data; memset(&data, 0, sizeof(data));
    uint64_t *glob_vas = (uint64_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = data_va + data.len;
        db_u64(&data, mod->globals[i].init_u64);
    }
    db_pad_to(&data, 8u);
    uint64_t fmt_pos_va = data_va + data.len;
    db_u64(&data, 0u);
    uint64_t fmt_buf_va = data_va + data.len;
    db_zeros(&data, mod->needs_fmt_rt ? 16384u : 8u);
    size_t data_seg_sz = align_up(data.len, 0x1000u);

    bool *reach = elf_compute_reachable(mod);
    if (ok) {
        for (size_t i = 0; i < fixes.count; i++) {
            const Fixup *fx = &fixes.items[i];
            int64_t target_va = 0;
            if (fx->kind == FIX_JMP_LABEL)           target_va = (int64_t)(text_va + code_file_off + lbl_offs[fx->fn_idx][fx->target_id]);
            else if (fx->kind == FIX_CALL_FN)        target_va = (int64_t)(text_va + code_file_off + fn_offs[fx->target_id]);
            else if (fx->kind == FIX_LEA_STR)        target_va = (int64_t)str_vas[fx->target_id];
            else if (fx->kind == FIX_LEA_GLOBAL)     target_va = (int64_t)glob_vas[fx->target_id];
            else if (fx->kind == FIX_LEA_FN)         target_va = (int64_t)(text_va + code_file_off + fn_offs[fx->target_id]);
            else if (fx->kind == FIX_LEA_FMT_POS)    target_va = (int64_t)fmt_pos_va;
            else if (fx->kind == FIX_LEA_FMT_BUF)    target_va = (int64_t)fmt_buf_va;
            else if (fx->kind == FIX_LEA_RT_TRUE)    target_va = (int64_t)rt_true_va;
            else if (fx->kind == FIX_LEA_RT_FALSE)   target_va = (int64_t)rt_false_va;
            else if (fx->kind == FIX_CALL_FMT_BEGIN) target_va = (int64_t)(text_va + code_file_off + fmt_offs.begin_off);
            else if (fx->kind == FIX_CALL_FMT_STR)   target_va = (int64_t)(text_va + code_file_off + fmt_offs.str_off);
            else if (fx->kind == FIX_CALL_FMT_INT)   target_va = (int64_t)(text_va + code_file_off + fmt_offs.int_off);
            else if (fx->kind == FIX_CALL_FMT_FINISH) target_va = (int64_t)(text_va + code_file_off + fmt_offs.fin_off);
            else if (fx->kind == FIX_CALL_SYSCALL) {
                StrView sn = mod->externs[fx->target_id].sym_name;
                if (str_eq_cstr(sn, "cz_linux_exit"))        target_va = (int64_t)(text_va + code_file_off + stub_exit);
                else if (str_eq_cstr(sn, "cz_linux_read"))   target_va = (int64_t)(text_va + code_file_off + stub_read);
                else if (str_eq_cstr(sn, "cz_linux_write"))  target_va = (int64_t)(text_va + code_file_off + stub_write);
                else if (str_eq_cstr(sn, "cz_linux_open"))   target_va = (int64_t)(text_va + code_file_off + stub_open);
                else if (str_eq_cstr(sn, "cz_linux_close"))  target_va = (int64_t)(text_va + code_file_off + stub_close);
                else if (str_eq_cstr(sn, "cz_linux_unlink")) target_va = (int64_t)(text_va + code_file_off + stub_unlink);
                else if (str_eq_cstr(sn, "cz_linux_rename")) target_va = (int64_t)(text_va + code_file_off + stub_rename);
                else if (str_eq_cstr(sn, "cz_linux_mkdir"))  target_va = (int64_t)(text_va + code_file_off + stub_mkdir);
                else if (str_eq_cstr(sn, "cz_linux_mmap"))   target_va = (int64_t)(text_va + code_file_off + stub_mmap);
                else if (str_eq_cstr(sn, "cz_linux_munmap")) target_va = (int64_t)(text_va + code_file_off + stub_munmap);
                else if (str_eq_cstr(sn, "cz_linux_lseek"))  target_va = (int64_t)(text_va + code_file_off + stub_lseek);
                else if (str_eq_cstr(sn, "cz_linux_gettimeofday"))   target_va = (int64_t)(text_va + code_file_off + stub_gettimeofday);
                else if (str_eq_cstr(sn, "cz_linux_getdirentries64")) target_va = (int64_t)(text_va + code_file_off + stub_getdirentries64);
                else if (reach && fx->fn_idx < mod->func_count && !reach[fx->fn_idx]) {
                    target_va = (int64_t)(text_va + code_file_off + stub_exit);
                } else {
                    SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                    if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                          "--direct macos-x64 belum mendukung extern '%.*s'", (int)sn.len, sn.data);
                    ok = false;
                    break;
                }
            }
            patch_i32(&code, fx->patch_off, (int32_t)(target_va - (int64_t)(text_va + code_file_off + fx->next_ip)));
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
        uint32_t n_slots = (uint32_t)((sig_off + 4095u) / 4096u);
        static const char IDENT[] = "cz.app";
        uint32_t ident_padded = 8u; /* "cz.app\0\0" */
        uint32_t cd_hdr_sz = 88u;
        uint32_t cd_len = cd_hdr_sz + ident_padded + n_slots * 32u;
        uint32_t sb_len = 12u + 8u + cd_len;
        size_t linkedit_fsz = (sig_off - linkedit_foff) + sb_len;
        size_t linkedit_vmsz = align_up(linkedit_fsz, 0x1000u);

        /* mach_header_64 (32 B) */
        const uint32_t ncmds = is_dylib ? 8u : 7u;
        const uint32_t sizeofcmds = is_dylib
            ? (232u + 152u + 72u + id_cmd_sz + 56u + 24u + 80u + 16u)
            : (72u + 232u + 152u + 72u + 56u + 24u + 16u);
        db_u32(out, 0xFEEDFACFu);   /* MH_MAGIC_64 */
        db_u32(out, 0x01000007u);   /* CPU_TYPE_X86_64 */
        db_u32(out, 3u);            /* CPU_SUBTYPE_X86_64_ALL */
        db_u32(out, is_dylib ? 6u : 2u); /* MH_DYLIB / MH_EXECUTE */
        db_u32(out, ncmds);
        db_u32(out, sizeofcmds);
        db_u32(out, is_dylib ? 0x00100085u : 0x00200085u);
        db_u32(out, 0u);

        if (!is_dylib) {
            /* 1. LC_SEGMENT_64 __PAGEZERO (72 B) */
            db_u32(out, 0x19u); db_u32(out, 72u);
            db_fixed_str16(out, "__PAGEZERO");
            db_u64(out, 0ULL); db_u64(out, 0x100000000ULL);
            db_u64(out, 0ULL); db_u64(out, 0ULL);
            db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
        }

        /* 2. LC_SEGMENT_64 __TEXT (72 + 2*80 = 232 B) */
        db_u32(out, 0x19u); db_u32(out, 232u);
        db_fixed_str16(out, "__TEXT");
        db_u64(out, text_va); db_u64(out, (uint64_t)text_seg_sz);
        db_u64(out, 0ULL); db_u64(out, (uint64_t)text_seg_sz);
        db_u32(out, 5u); db_u32(out, 5u); db_u32(out, 2u); db_u32(out, 0u);
        /* __text section (80 B) */
        db_fixed_str16(out, "__text"); db_fixed_str16(out, "__TEXT");
        db_u64(out, text_va + code_file_off); db_u64(out, (uint64_t)code.len);
        db_u32(out, (uint32_t)code_file_off); db_u32(out, 4u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0x80000400u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
        /* __cstring section (80 B) */
        db_fixed_str16(out, "__cstring"); db_fixed_str16(out, "__TEXT");
        db_u64(out, cstr_va); db_u64(out, (uint64_t)cstr.len);
        db_u32(out, (uint32_t)cstr_file_off); db_u32(out, 0u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 2u); /* S_CSTRING_LITERALS */
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);

        /* 3. LC_SEGMENT_64 __DATA (72 + 80 = 152 B) */
        db_u32(out, 0x19u); db_u32(out, 152u);
        db_fixed_str16(out, "__DATA");
        db_u64(out, data_va); db_u64(out, (uint64_t)data_seg_sz);
        db_u64(out, (uint64_t)data_file_off); db_u64(out, (uint64_t)data_seg_sz);
        db_u32(out, 3u); db_u32(out, 3u); db_u32(out, 1u); db_u32(out, 0u);
        /* __data section (80 B) */
        db_fixed_str16(out, "__data"); db_fixed_str16(out, "__DATA");
        db_u64(out, data_va); db_u64(out, (uint64_t)data.len);
        db_u32(out, (uint32_t)data_file_off); db_u32(out, 3u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);
        db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 0u);

        /* 4. LC_SEGMENT_64 __LINKEDIT (72 B) */
        db_u32(out, 0x19u); db_u32(out, 72u);
        db_fixed_str16(out, "__LINKEDIT");
        db_u64(out, data_va + data_seg_sz); db_u64(out, (uint64_t)linkedit_vmsz);
        db_u64(out, (uint64_t)linkedit_foff); db_u64(out, (uint64_t)linkedit_fsz);
        db_u32(out, 1u); db_u32(out, 1u); db_u32(out, 0u); db_u32(out, 0u);

        if (is_dylib) {
            /* LC_ID_DYLIB (0x0D) */
            db_u32(out, 0x0Du); db_u32(out, id_cmd_sz);
            db_u32(out, 24u); db_u32(out, 2u);
            db_u32(out, 0x00010000u); db_u32(out, 0x00010000u);
            db_bytes(out, install_name.data, install_name.len + 1u);
            if (id_cmd_sz > 24u + install_name.len + 1u) db_zeros(out, id_cmd_sz - (24u + install_name.len + 1u));
        }

        /* 5. LC_LOAD_DYLIB /usr/lib/libSystem.B.dylib (56 B) */
        static const char DYLIB[] = "/usr/lib/libSystem.B.dylib";
        db_u32(out, 0x0Cu); db_u32(out, 56u);
        db_u32(out, 24u); db_u32(out, 2u);
        db_u32(out, 0x05280000u); db_u32(out, 0x00010000u);
        db_bytes(out, DYLIB, sizeof(DYLIB));
        db_zeros(out, 32u - sizeof(DYLIB));

        if (is_dylib) {
            /* LC_SYMTAB (24 B) + LC_DYSYMTAB (80 B) */
            db_u32(out, 0x02u); db_u32(out, 24u);
            db_u32(out, (uint32_t)symoff); db_u32(out, exp_cnt);
            db_u32(out, (uint32_t)stroff); db_u32(out, (uint32_t)strtab.len);
            db_u32(out, 0x0Bu); db_u32(out, 80u);
            db_u32(out, 0u); db_u32(out, 0u);
            db_u32(out, 0u); db_u32(out, exp_cnt);
            db_u32(out, exp_cnt); db_u32(out, 0u);
            db_zeros(out, 48u);
        } else {
            /* 6. LC_MAIN (24 B) */
            db_u32(out, 0x80000028u); db_u32(out, 24u);
            db_u64(out, (uint64_t)(code_file_off + entry_off));
            db_u64(out, 0ULL);
        }

        /* 7. LC_CODE_SIGNATURE (16 B) */
        db_u32(out, 0x1Du); db_u32(out, 16u);
        db_u32(out, (uint32_t)sig_off);
        db_u32(out, sb_len);

        /* Pad to code_file_off, emit __text + __cstring, pad to text_seg_sz */
        if (out->len < code_file_off) db_zeros(out, code_file_off - out->len);
        db_bytes(out, code.data, code.len);
        if (out->len < cstr_file_off) db_zeros(out, cstr_file_off - out->len);
        db_bytes(out, cstr.data, cstr.len);
        if (out->len < text_seg_sz) db_zeros(out, text_seg_sz - out->len);

        /* Emit __DATA padded to data_seg_sz */
        db_bytes(out, data.data, data.len);
        if (out->len < linkedit_foff) db_zeros(out, linkedit_foff - out->len);
        if (is_dylib) {
            if (symtab.len > 0) db_bytes(out, symtab.data, symtab.len);
            if (strtab.len > 0) db_bytes(out, strtab.data, strtab.len);
        }
        if (out->len < sig_off) db_zeros(out, sig_off - out->len);

        /* Compute SHA-256 page hashes over out->data[0..sig_off) and emit big-endian SuperBlob + CodeDirectory */
        DirectBin hashes; memset(&hashes, 0, sizeof(hashes));
        for (uint32_t s = 0; s < n_slots; s++) {
            size_t ps = (size_t)s * 4096u;
            size_t pe = ps + 4096u;
            if (pe > sig_off) pe = sig_off;
            uint8_t digest[32];
            cz_sha256(out->data + ps, pe - ps, digest);
            db_bytes(&hashes, digest, 32u);
        }

        /* SuperBlob (12 B) + BlobIndex (8 B) */
        db_be32(out, 0xFADE0CC0u);  /* CSMAGIC_EMBEDDED_SIGNATURE */
        db_be32(out, sb_len);
        db_be32(out, 1u);
        db_be32(out, 0u);           /* CSSLOT_CODEDIRECTORY */
        db_be32(out, 20u);

        /* CodeDirectory v0x20400 (88 B header + ident + hashes) */
        db_be32(out, 0xFADE0C02u);  /* CSMAGIC_CODEDIRECTORY */
        db_be32(out, cd_len);
        db_be32(out, 0x00020400u);  /* version */
        db_be32(out, 0x00020002u);  /* CS_ADHOC | CS_LINKER_SIGNED */
        db_be32(out, cd_hdr_sz + ident_padded); /* hashOffset */
        db_be32(out, cd_hdr_sz);    /* identOffset */
        db_be32(out, 0u);           /* nSpecialSlots */
        db_be32(out, n_slots);      /* nCodeSlots */
        db_be32(out, (uint32_t)sig_off); /* codeLimit */
        db_u8(out, 32u);            /* hashSize */
        db_u8(out, 2u);             /* hashType = SHA-256 */
        db_u8(out, 0u);             /* platform */
        db_u8(out, 12u);            /* pageSize = log2(4096) */
        db_be32(out, 0u);           /* spare2 */
        db_be32(out, 0u);           /* scatterOffset */
        db_be32(out, 0u);           /* teamOffset */
        db_be32(out, 0u);           /* spare3 */
        db_be64(out, 0ULL);         /* codeLimit64 */
        db_be64(out, 0ULL);         /* execSegBase */
        db_be64(out, (uint64_t)text_seg_sz); /* execSegLimit */
        db_be64(out, is_dylib ? 0ULL : 1ULL); /* CS_EXECSEG_MAIN_BINARY */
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
    free(fixes.items);
    direct_bin_destroy(&data);
    direct_bin_destroy(&cstr);
    direct_bin_destroy(&code);
    return ok && !out->oom;
}
