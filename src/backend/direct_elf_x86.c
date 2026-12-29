#include "direct_x86_int.h"

/*
 * Direct ELF32 (linux-x86 / EM_386) zero-libc executable emitter.
 * Base VA = 0x08048000, pure int 0x80 syscall stubs for all 22 cz_linux_* APIs,
 * and automatic PT_INTERP (/lib/ld-linux.so.2) + PT_DYNAMIC/DT_REL when
 * referencing dynamic .so symbols (e.g., libssl.so.3, libc.so.6).
 */

static size_t e32_stub_args(DirectBin *c, uint32_t sys_nr, uint32_t nargs, bool is_mmap2, bool is_ioctl64) {
    size_t off = c->len;
    /* Save callee-saved regs used by int 0x80: ebx, esi, edi, ebp */
    db_bytes(c, "\x53\x56\x57\x55", 4);
    /* Entry args at [esp + 20 + k*4] (4 pushes = 16B + ret = 4B = 20B) */
    if (is_mmap2) {
        /* cz_linux_mmap(addr, len, prot, flags, fd, off: i64) -> off_pgoff = off >> 12 */
        db_bytes(c, "\x8B\x5C\x24\x14", 4); /* ebx = addr */
        db_bytes(c, "\x8B\x4C\x24\x18", 4); /* ecx = len */
        db_bytes(c, "\x8B\x54\x24\x1C", 4); /* edx = prot */
        db_bytes(c, "\x8B\x74\x24\x20", 4); /* esi = flags */
        db_bytes(c, "\x8B\x7C\x24\x24", 4); /* edi = fd */
        db_bytes(c, "\x8B\x44\x24\x28", 4); /* eax = off_lo */
        db_bytes(c, "\x8B\x6C\x24\x2C", 4); /* ebp = off_hi */
        db_bytes(c, "\x0F\xAC\xE8\x0C", 4); /* shrd eax, ebp, 12 */
        db_bytes(c, "\x89\xC5", 2);         /* ebp = pgoff */
    } else if (is_ioctl64) {
        /* cz_linux_ioctl(fd, req: u64, arg: ptr) */
        db_bytes(c, "\x8B\x5C\x24\x14", 4); /* ebx = fd */
        db_bytes(c, "\x8B\x4C\x24\x18", 4); /* ecx = req_lo */
        db_bytes(c, "\x8B\x54\x24\x20", 4); /* edx = arg (skipping req_hi at +0x1C) */
        db_bytes(c, "\xB8", 1); db_u32(c, sys_nr);
        db_bytes(c, "\xCD\x80\x99", 3);     /* cdq sign-extends i32 -> i64 return */
        db_bytes(c, "\x5D\x5F\x5E\x5B\xC3", 5);
        return off;
    } else {
        if (nargs >= 1u) db_bytes(c, "\x8B\x5C\x24\x14", 4);
        if (nargs >= 2u) db_bytes(c, "\x8B\x4C\x24\x18", 4);
        if (nargs >= 3u) db_bytes(c, "\x8B\x54\x24\x1C", 4);
        if (nargs >= 4u) db_bytes(c, "\x8B\x74\x24\x20", 4);
        if (nargs >= 5u) db_bytes(c, "\x8B\x7C\x24\x24", 4);
        if (nargs >= 6u) db_bytes(c, "\x8B\x6C\x24\x28", 4);
    }
    db_u8(c, 0xB8u); db_u32(c, sys_nr);
    db_bytes(c, "\xCD\x80", 2);
    if (sys_nr == 3u || sys_nr == 4u || sys_nr == 19u || sys_nr == 369u || sys_nr == 371u) {
        db_u8(c, 0x99u); /* cdq for isize/i64 return */
    }
    db_bytes(c, "\x5D\x5F\x5E\x5B\xC3", 5);
    return off;
}

static size_t e32_stub_accept(DirectBin *c) {
    /* cz_linux_accept(fd, addr, addrlen) -> accept4(364, fd, addr, addrlen, 0) */
    size_t off = c->len;
    db_bytes(c, "\x53\x56\x57\x55", 4);
    db_bytes(c, "\x8B\x5C\x24\x14\x8B\x4C\x24\x18\x8B\x54\x24\x1C\x31\xF6", 14);
    db_u8(c, 0xB8u); db_u32(c, 364u);
    db_bytes(c, "\xCD\x80\x5D\x5F\x5E\x5B\xC3", 7);
    return off;
}

bool direct_emit_elf32_x86(const IrModule *mod, uint32_t opt_level, DirectBin *out, DiagList *diags) {
    (void)opt_level;
    memset(out, 0, sizeof(*out));
    if (!mod || mod->main_func_index < 0) {
        if (diags && mod && mod->ui_doc) {
            SourceSpan sp = { mod->source_file, 1, 1, 0, 1 };
            diag_error(diags, 55, sp, str_view("", 0),
                       "UI X11 langsung untuk linux-x86 belum tersedia; gunakan linux-x64, linux-arm64, win-x86, atau win-x64");
        }
        return false;
    }

    const uint32_t base_va = 0x08048000u;
    DirectBin code; memset(&code, 0, sizeof(code));
    X32FixList fl; memset(&fl, 0, sizeof(fl));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    size_t h_offs[X32H_COUNT]; memset(h_offs, 0, sizeof(h_offs));

    /* _start */
    db_u8(&code, 0xE8u); x32_fix_push(&fl, X32F_CALL_FN, code.len, 0, (uint32_t)mod->main_func_index); db_u32(&code, 0);
    db_bytes(&code, "\x89\xC3\xB8\x01\x00\x00\x00\xCD\x80\x0F\x0B", 11); /* exit(eax) */

    x32_emit_helpers(&code, &fl, h_offs, mod->needs_fmt_rt);

    /* Linux i386 int 0x80 syscall stubs */
    size_t s_read  = e32_stub_args(&code, 3u,   3u, false, false);
    size_t s_write = e32_stub_args(&code, 4u,   3u, false, false);
    size_t s_open  = e32_stub_args(&code, 5u,   3u, false, false);
    size_t s_close = e32_stub_args(&code, 6u,   1u, false, false);
    size_t s_mmap  = e32_stub_args(&code, 192u, 6u, true,  false);
    size_t s_munm  = e32_stub_args(&code, 91u,  2u, false, false);
    size_t s_sock  = e32_stub_args(&code, 359u, 3u, false, false);
    size_t s_bind  = e32_stub_args(&code, 361u, 3u, false, false);
    size_t s_conn  = e32_stub_args(&code, 362u, 3u, false, false);
    size_t s_lstn  = e32_stub_args(&code, 363u, 2u, false, false);
    size_t s_acpt  = e32_stub_accept(&code);
    size_t s_ssopt = e32_stub_args(&code, 366u, 5u, false, false);
    size_t s_snto  = e32_stub_args(&code, 369u, 6u, false, false);
    size_t s_rcvf  = e32_stub_args(&code, 371u, 6u, false, false);
    size_t s_clk   = e32_stub_args(&code, 265u, 2u, false, false);
    size_t s_nslp  = e32_stub_args(&code, 162u, 2u, false, false);
    size_t s_poll  = e32_stub_args(&code, 168u, 3u, false, false);
    size_t s_unlk  = e32_stub_args(&code, 10u,  1u, false, false);
    size_t s_mkdr  = e32_stub_args(&code, 39u,  2u, false, false);
    size_t s_lsek  = e32_stub_args(&code, 19u,  3u, false, false);
    size_t s_ioct  = e32_stub_args(&code, 54u,  3u, false, true);
    size_t s_exit  = e32_stub_args(&code, 1u,   1u, false, false);

    ElfDynTable dt;
    bool ok = elf_dyn_init(&dt, mod->extern_count);
    if (!ok) goto cleanup;

    /* Identify referenced dynamic .so externs and emit jmp dword ptr [got_va] stubs */
    bool *used_ext = (bool *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(bool));
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        const IrFunc *fn = &mod->funcs[fi];
        for (uint32_t k = 0; k < fn->instr_count; k++) {
            if (fn->instrs[k].op == IR_EXTERN_CALL && fn->instrs[k].sym_index < mod->extern_count) {
                used_ext[fn->instrs[k].sym_index] = true;
            }
        }
    }
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        if (!used_ext[i] || is_cz_linux_syscall(mod->externs[i].sym_name)) continue;
        size_t stub_off = code.len;
        db_bytes(&code, "\xFF\x25", 2);
        size_t jmp_off = code.len;
        db_u32(&code, 0);
        if (!elf_dyn_push(&dt, i, mod->externs[i].lib_name, stub_off, jmp_off)) { ok = false; break; }
    }
    free(used_ext);
    if (!ok) goto cleanup;

    ok = x32_emit_module(mod, false, &code, &fl, fn_offs, lbl_offs, diags);
    if (!ok) goto cleanup;

    bool has_dyn = (dt.dyn_cnt > 0);
    uint32_t ph_count = has_dyn ? 5u : 3u;
    size_t hdr_sz = 52u + (size_t)ph_count * 32u;
    size_t text_file_off = align_up(hdr_sz, 0x1000u);
    uint32_t text_va = base_va + (uint32_t)text_file_off;

    size_t ro_file_off = text_file_off + align_up(code.len, 0x1000u);
    uint32_t ro_va = text_va + (uint32_t)align_up(code.len, 0x1000u);
    DirectBin ro; memset(&ro, 0, sizeof(ro));
    uint32_t *str_vas = (uint32_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        str_vas[i] = ro_va + (uint32_t)ro.len;
        if (mod->strings[i].data.len > 0) db_bytes(&ro, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&ro, 0);
    }
    uint32_t sym_vas[X32S_COUNT]; memset(sym_vas, 0, sizeof(sym_vas));
    sym_vas[X32S_RT_TRUE] = ro_va + (uint32_t)ro.len; db_bytes(&ro, "true", 4);
    sym_vas[X32S_RT_FALSE] = ro_va + (uint32_t)ro.len; db_bytes(&ro, "false", 5);

    size_t interp_off = 0, dynstr_off = 0, dynstr_sz = 0, dynsym_off = 0, hash_off = 0, rel_off = 0;
    if (has_dyn) {
        interp_off = ro.len;
        db_bytes(&ro, "/lib/ld-linux.so.2\0", 19);
        dynstr_off = ro.len;
        db_u8(&ro, 0);
        for (uint32_t li = 0; li < dt.lib_cnt; li++) {
            dt.lib_str_offs[li] = (uint32_t)(ro.len - dynstr_off);
            db_bytes(&ro, dt.libs[li], strlen(dt.libs[li]) + 1u);
        }
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            StrView sn = mod->externs[dt.dyn_ext_ids[k]].sym_name;
            dt.sym_str_offs[k] = (uint32_t)(ro.len - dynstr_off);
            db_bytes(&ro, sn.data, sn.len); db_u8(&ro, 0);
        }
        dynstr_sz = ro.len - dynstr_off;
        db_pad_to(&ro, 4u);
        dynsym_off = ro.len;
        db_zeros(&ro, 16u); /* STN_UNDEF (Elf32_Sym = 16B) */
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            db_u32(&ro, dt.sym_str_offs[k]);
            db_u32(&ro, 0u); db_u32(&ro, 0u);
            db_u8(&ro, 0x12u); db_u8(&ro, 0u); db_u16(&ro, 0u); /* STB_GLOBAL | STT_FUNC */
        }
        db_pad_to(&ro, 4u);
        hash_off = ro.len;
        uint32_t nsym = dt.dyn_cnt + 1u;
        db_u32(&ro, 1u); db_u32(&ro, nsym);
        db_u32(&ro, dt.dyn_cnt ? 1u : 0u);
        db_u32(&ro, 0u);
        for (uint32_t k = 1; k < nsym; k++) db_u32(&ro, (k + 1u < nsym) ? (k + 1u) : 0u);
        db_pad_to(&ro, 4u);
        rel_off = ro.len;
        db_zeros(&ro, (size_t)dt.dyn_cnt * 8u); /* Elf32_Rel = 8B */
    }

    size_t rw_file_off = ro_file_off + align_up(ro.len, 0x1000u);
    uint32_t rw_va = ro_va + (uint32_t)align_up(ro.len, 0x1000u);
    DirectBin rw; memset(&rw, 0, sizeof(rw));
    uint32_t *glob_vas = (uint32_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint32_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = rw_va + (uint32_t)rw.len;
        db_u64(&rw, mod->globals[i].init_u64);
    }
    size_t got_off = 0, dyn_off = 0, dyn_sz = 0;
    if (has_dyn) {
        db_pad_to(&rw, 4u);
        got_off = rw.len;
        db_zeros(&rw, (size_t)dt.dyn_cnt * 4u);
        dyn_off = rw.len;
        for (uint32_t li = 0; li < dt.lib_cnt; li++) { db_u32(&rw, 1u); db_u32(&rw, dt.lib_str_offs[li]); }
        db_u32(&rw, 4u);  db_u32(&rw, ro_va + (uint32_t)hash_off);
        db_u32(&rw, 5u);  db_u32(&rw, ro_va + (uint32_t)dynstr_off);
        db_u32(&rw, 6u);  db_u32(&rw, ro_va + (uint32_t)dynsym_off);
        db_u32(&rw, 17u); db_u32(&rw, ro_va + (uint32_t)rel_off);          /* DT_REL */
        db_u32(&rw, 18u); db_u32(&rw, dt.dyn_cnt * 8u);                    /* DT_RELSZ */
        db_u32(&rw, 19u); db_u32(&rw, 8u);                                 /* DT_RELENT */
        db_u32(&rw, 10u); db_u32(&rw, (uint32_t)dynstr_sz);                /* DT_STRSZ */
        db_u32(&rw, 11u); db_u32(&rw, 16u);                                /* DT_SYMENT */
        db_u32(&rw, 0x6ffffffbu); db_u32(&rw, 1u);                         /* DF_1_NOW */
        db_u32(&rw, 0u);  db_u32(&rw, 0u);
        dyn_sz = rw.len - dyn_off;
        for (uint32_t k = 0; k < dt.dyn_cnt; k++) {
            uint32_t gva = rw_va + (uint32_t)got_off + k * 4u;
            patch_u32(&ro, rel_off + (size_t)k * 8u + 0u, gva);
            patch_u32(&ro, rel_off + (size_t)k * 8u + 4u, ((k + 1u) << 8) | 6u); /* R_386_GLOB_DAT */
            patch_u32(&code, dt.dyn_jmp_offs[k], gva);
        }
    }
    size_t rw_filesz = rw.len;
    sym_vas[X32S_FMT_POS] = rw_va + (uint32_t)align_up(rw.len, 8u);
    sym_vas[X32S_FMT_BUF] = sym_vas[X32S_FMT_POS] + 8u;
    size_t rw_memsz = align_up(rw.len, 8u) + 8u + 16384u;

    for (size_t i = 0; i < fl.count; i++) {
        const X32Fix *fx = &fl.items[i];
        if (fx->kind == X32F_JMP_LABEL) patch_i32(&code, fx->off, (int32_t)((int64_t)lbl_offs[fx->fn_idx][fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_FN) patch_i32(&code, fx->off, (int32_t)((int64_t)fn_offs[fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_HELPER) patch_i32(&code, fx->off, (int32_t)((int64_t)h_offs[fx->target] - (int64_t)(fx->off + 4u)));
        else if (fx->kind == X32F_CALL_EXT) {
            StrView sn = mod->externs[fx->target].sym_name;
            size_t t = 0;
            if (str_eq_cstr(sn, "cz_linux_read")) t = s_read;
            else if (str_eq_cstr(sn, "cz_linux_write")) t = s_write;
            else if (str_eq_cstr(sn, "cz_linux_open")) t = s_open;
            else if (str_eq_cstr(sn, "cz_linux_close")) t = s_close;
            else if (str_eq_cstr(sn, "cz_linux_mmap")) t = s_mmap;
            else if (str_eq_cstr(sn, "cz_linux_munmap")) t = s_munm;
            else if (str_eq_cstr(sn, "cz_linux_socket")) t = s_sock;
            else if (str_eq_cstr(sn, "cz_linux_bind")) t = s_bind;
            else if (str_eq_cstr(sn, "cz_linux_connect")) t = s_conn;
            else if (str_eq_cstr(sn, "cz_linux_listen")) t = s_lstn;
            else if (str_eq_cstr(sn, "cz_linux_accept")) t = s_acpt;
            else if (str_eq_cstr(sn, "cz_linux_setsockopt")) t = s_ssopt;
            else if (str_eq_cstr(sn, "cz_linux_sendto")) t = s_snto;
            else if (str_eq_cstr(sn, "cz_linux_recvfrom")) t = s_rcvf;
            else if (str_eq_cstr(sn, "cz_linux_clock_gettime")) t = s_clk;
            else if (str_eq_cstr(sn, "cz_linux_nanosleep")) t = s_nslp;
            else if (str_eq_cstr(sn, "cz_linux_poll")) t = s_poll;
            else if (str_eq_cstr(sn, "cz_linux_unlink")) t = s_unlk;
            else if (str_eq_cstr(sn, "cz_linux_mkdir")) t = s_mkdr;
            else if (str_eq_cstr(sn, "cz_linux_lseek")) t = s_lsek;
            else if (str_eq_cstr(sn, "cz_linux_ioctl")) t = s_ioct;
            else if (str_eq_cstr(sn, "cz_linux_exit")) t = s_exit;
            else if (dt.ext_to_dyn[fx->target] >= 0) t = dt.dyn_stub_offs[dt.ext_to_dyn[fx->target]];
            patch_i32(&code, fx->off, (int32_t)((int64_t)t - (int64_t)(fx->off + 4u)));
        } else if (fx->kind == X32F_ABS_STR) patch_u32(&code, fx->off, str_vas[fx->target]);
        else if (fx->kind == X32F_ABS_GLOBAL) patch_u32(&code, fx->off, glob_vas[fx->target]);
        else if (fx->kind == X32F_ABS_SYM) patch_u32(&code, fx->off, sym_vas[fx->target]);
    }

    /* ELF32 header (52B) */
    db_bytes(out, "\x7F" "ELF\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00", 16);
    db_u16(out, 2u); db_u16(out, 3u); /* ET_EXEC, EM_386 */
    db_u32(out, 1u);
    db_u32(out, text_va);
    db_u32(out, 52u); db_u32(out, 0u); db_u32(out, 0u);
    db_u16(out, 52u); db_u16(out, 32u); db_u16(out, (uint16_t)ph_count);
    db_u16(out, 40u); db_u16(out, 0u); db_u16(out, 0u);

    if (has_dyn) {
        /* PT_INTERP */
        db_u32(out, 3u); db_u32(out, (uint32_t)(ro_file_off + interp_off));
        db_u32(out, ro_va + (uint32_t)interp_off); db_u32(out, ro_va + (uint32_t)interp_off);
        db_u32(out, 19u); db_u32(out, 19u); db_u32(out, 4u); db_u32(out, 1u);
    }
    /* PT_LOAD RX */
    db_u32(out, 1u); db_u32(out, (uint32_t)text_file_off); db_u32(out, text_va); db_u32(out, text_va);
    db_u32(out, (uint32_t)code.len); db_u32(out, (uint32_t)code.len); db_u32(out, 5u); db_u32(out, 0x1000u);
    /* PT_LOAD RO */
    db_u32(out, 1u); db_u32(out, (uint32_t)ro_file_off); db_u32(out, ro_va); db_u32(out, ro_va);
    db_u32(out, (uint32_t)ro.len); db_u32(out, (uint32_t)ro.len); db_u32(out, 4u); db_u32(out, 0x1000u);
    /* PT_LOAD RW */
    db_u32(out, 1u); db_u32(out, (uint32_t)rw_file_off); db_u32(out, rw_va); db_u32(out, rw_va);
    db_u32(out, (uint32_t)rw_filesz); db_u32(out, (uint32_t)rw_memsz); db_u32(out, 6u); db_u32(out, 0x1000u);
    if (has_dyn) {
        /* PT_DYNAMIC */
        db_u32(out, 2u); db_u32(out, (uint32_t)(rw_file_off + dyn_off));
        db_u32(out, rw_va + (uint32_t)dyn_off); db_u32(out, rw_va + (uint32_t)dyn_off);
        db_u32(out, (uint32_t)dyn_sz); db_u32(out, (uint32_t)dyn_sz); db_u32(out, 6u); db_u32(out, 4u);
    }

    db_pad_to(out, 0x1000u); db_bytes(out, code.data, code.len);
    db_pad_to(out, 0x1000u); if (ro.len > 0) db_bytes(out, ro.data, ro.len);
    db_pad_to(out, 0x1000u); if (rw.len > 0) db_bytes(out, rw.data, rw.len);
    if (code.oom || ro.oom || rw.oom || fl.oom || out->oom) ok = false;
    free(str_vas); free(glob_vas); direct_bin_destroy(&ro); direct_bin_destroy(&rw);
cleanup:
    elf_dyn_destroy(&dt);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs); free(fn_offs); free(fl.items); direct_bin_destroy(&code);
    return ok;
}
