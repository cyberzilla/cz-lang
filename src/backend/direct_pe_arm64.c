#include "direct_a64_int.h"
#include "direct_rsrc.h"

/*
 * Direct PE32+ AArch64 (win-arm64) emitter (Machine = 0xAA64, ImageBase = 0x140000000).
 * Reuses the shared AArch64 IR emitter (a64_emit_ir_funcs) and fmt stubs from direct_elf_arm64.c.
 * Note: x18 is reserved by Windows ARM64 (TEB) and never emitted by the IR code generator.
 * GUI (*.czi) rendering for win-arm64 is rejected cleanly with CZ055 until a live ARM64
 * Windows host is available for GDI+ verification.
 */

typedef struct PeA64Dll {
    char name[64];
    uint32_t syms[64]; /* UINT32_MAX = kernel32!ExitProcess, else mod->externs index */
    uint32_t count;
} PeA64Dll;

static void pe_a64_add_sym(PeA64Dll *groups, uint32_t *gcnt, const char *dll, size_t dll_len, uint32_t id) {
    uint32_t gi = UINT32_MAX;
    for (uint32_t g = 0; g < *gcnt; g++) {
        if (strlen(groups[g].name) == dll_len && memcmp(groups[g].name, dll, dll_len) == 0) { gi = g; break; }
    }
    if (gi == UINT32_MAX && *gcnt < 16u) {
        gi = (*gcnt)++;
        size_t cp = dll_len < 63u ? dll_len : 63u;
        memcpy(groups[gi].name, dll, cp);
        groups[gi].name[cp] = '\0';
        groups[gi].count = 0u;
    }
    if (gi != UINT32_MAX && groups[gi].count < 64u) {
        groups[gi].syms[groups[gi].count++] = id;
    }
}

static void a64_patch_adrp_ldr64(DirectBin *c, size_t off, uint64_t pc_va, uint64_t target_va) {
    int64_t pd = ((int64_t)(target_va & ~0xFFFULL) - (int64_t)(pc_va & ~0xFFFULL)) >> 12;
    uint32_t immlo = (uint32_t)pd & 3u;
    uint32_t immhi = ((uint32_t)pd >> 2) & 0x7FFFFu;
    patch_u32(c, off, 0x90000010u | (immlo << 29) | (immhi << 5));
    patch_u32(c, off + 4u, 0xF9400210u | ((((uint32_t)target_va & 0xFFFu) >> 3) << 10));
}

bool direct_emit_pe_arm64(
    const IrModule *mod, uint32_t opt_level, uint32_t subsystem,
    DirectBin *out, DiagList *diags
) {
    memset(out, 0, sizeof(*out));
    bool is_dll = (mod && mod->is_shared_lib);
    if (!mod || (!is_dll && mod->main_func_index < 0)) {
        if (mod && mod->ui_doc && diags) {
            SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
            diag_error(diags, 55, sp, str_view("", 0),
                       "win-arm64 belum mendukung GUI *.czi (gunakan target win-x64/win-x86 atau aplikasi CLI)");
        }
        return false;
    }
    if (!is_dll && mod->ui_doc && diags) {
        SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
        diag_error(diags, 55, sp, str_view("", 0),
                   "win-arm64 saat ini mendukung CLI/Win32 API; GUI *.czi belum diverifikasi di host Windows ARM64");
        return false;
    }

    DirectBin code; memset(&code, 0, sizeof(code));
    A64FixList fl; memset(&fl, 0, sizeof(fl));
    size_t *fn_offs = (size_t *)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t));
    size_t **lbl_offs = (size_t **)calloc(mod->func_count ? mod->func_count : 1u, sizeof(size_t *));
    LineList lines; memset(&lines, 0, sizeof(lines));
    A64FmtOffs fmt_offs; memset(&fmt_offs, 0, sizeof(fmt_offs));
    UiStubOffs ui_offs; memset(&ui_offs, 0, sizeof(ui_offs));
    bool ok = false;
    bool *reach = NULL;
    bool *ext_used = NULL;
    PeA64Dll *groups = NULL;
    int32_t *ext_stub_idx = NULL;
    size_t *stub_offs = NULL;
    uint64_t *str_vas = NULL;
    uint64_t *glob_vas = NULL;

    /* _start / DllMain at RVA 0x1000 */
    size_t exit_bl_off = 0;
    if (is_dll) {
        a64_i(&code, 0x52800020u); /* mov w0, #1 */
        a64_i(&code, 0xD65F03C0u); /* ret */
    } else {
        a64_i(&code, 0xA9BF7BFDu); /* stp x29, x30, [sp, #-16]! */
        a64_i(&code, 0x910003FDu); /* mov x29, sp */
        a64_fix(&fl, A64F_BL_FN, code.len, 0, (uint32_t)mod->main_func_index, 0);
        a64_i(&code, 0x94000000u);
        exit_bl_off = code.len;
        a64_i(&code, 0x94000000u); /* bl ExitProcess */
        a64_i(&code, 0xD4200000u); /* brk #0 */
    }

    if (mod->needs_fmt_rt) a64_emit_fmt_stubs(&code, &fl, &fmt_offs);

    ok = a64_emit_ir_funcs(mod, opt_level, &code, &fl, fn_offs, lbl_offs, &fmt_offs, &ui_offs, &lines, diags);
    if (!ok) goto cleanup;

    /* Collect reachable Win32 externs via BFS so tree-shaking works on win-arm64 too. */
    reach = elf_compute_reachable(mod);
    ext_used = (bool *)calloc(mod->extern_count ? mod->extern_count : 1u, sizeof(bool));
    groups = (PeA64Dll *)calloc(16u, sizeof(PeA64Dll));
    ext_stub_idx = (int32_t *)malloc((mod->extern_count ? mod->extern_count : 1u) * sizeof(int32_t));
    if (!reach || !ext_used || !groups || !ext_stub_idx) { ok = false; goto cleanup; }
    for (uint32_t i = 0; i < mod->extern_count; i++) ext_stub_idx[i] = -1;

    for (size_t i = 0; i < fl.count; i++) {
        if (fl.items[i].kind == A64F_BL_SYS && fl.items[i].target < mod->extern_count &&
            fl.items[i].fn_idx < mod->func_count && reach[fl.items[i].fn_idx]) {
            ext_used[fl.items[i].target] = true;
        }
    }

    uint32_t gcnt = 0;
    if (!is_dll) pe_a64_add_sym(groups, &gcnt, "kernel32.dll", 12u, UINT32_MAX); /* ExitProcess */
    for (uint32_t i = 0; i < mod->extern_count; i++) {
        if (!ext_used[i]) continue;
        StrView lib = mod->externs[i].lib_name;
        const char *lp = lib.len > 0 ? lib.data : "kernel32.dll";
        size_t ll = lib.len > 0 ? lib.len : 12u;
        pe_a64_add_sym(groups, &gcnt, lp, ll, i);
    }

    uint32_t total_syms = 0;
    for (uint32_t g = 0; g < gcnt; g++) total_syms += groups[g].count;
    stub_offs = (size_t *)calloc(total_syms ? total_syms : 1u, sizeof(size_t));
    if (!stub_offs) { ok = false; goto cleanup; }

    /* Emit 12-byte ARM64 IAT trampolines: adrp x16, slot; ldr x16, [x16, #off]; br x16 */
    size_t exit_stub_off = 0;
    uint32_t sym_seq = 0;
    for (uint32_t g = 0; g < gcnt; g++) {
        for (uint32_t s = 0; s < groups[g].count; s++) {
            uint32_t id = groups[g].syms[s];
            stub_offs[sym_seq] = code.len;
            a64_i(&code, 0x90000010u);
            a64_i(&code, 0xF9400210u);
            a64_i(&code, 0xD61F0200u);
            if (id == UINT32_MAX) exit_stub_off = stub_offs[sym_seq];
            else ext_stub_idx[id] = (int32_t)sym_seq;
            sym_seq++;
        }
    }
    if (!is_dll) a64_patch_b(&code, exit_bl_off, exit_stub_off);

    const uint64_t image_base = 0x140000000ULL;
    const uint32_t text_rva = 0x1000u;
    const uint32_t text_raw_sz = (uint32_t)align_up(code.len ? code.len : 1u, 0x200u);
    const uint32_t rdata_rva = text_rva + (uint32_t)align_up(code.len ? code.len : 1u, 0x1000u);

    DirectBin rdata; memset(&rdata, 0, sizeof(rdata));
    /* Import Directory Table (20B * (gcnt + 1)) */
    uint32_t idt_off = 0u;
    uint32_t idt_sz = (gcnt > 0u) ? ((gcnt + 1u) * 20u) : 0u;
    if (idt_sz > 0u) db_zeros(&rdata, idt_sz);

    /* IAT (8B * (total_syms + gcnt) for per-DLL null terminators) */
    uint32_t iat_off = 0u, iat_sz = 0u, int_off = 0u;
    if (gcnt > 0u) {
        db_pad_to(&rdata, 8u);
        iat_off = (uint32_t)rdata.len;
        uint32_t total_thunks = total_syms + gcnt;
        iat_sz = total_thunks * 8u;
        db_zeros(&rdata, iat_sz);
        int_off = (uint32_t)rdata.len;
        db_zeros(&rdata, iat_sz);
    }

    /* DLL names & IMAGE_IMPORT_BY_NAME entries */
    uint32_t thunk_cur = 0;
    uint32_t slot_cur = 0;
    uint32_t *iat_slot_rvas = (uint32_t *)calloc(total_syms ? total_syms : 1u, sizeof(uint32_t));
    if (!iat_slot_rvas) { direct_bin_destroy(&rdata); ok = false; goto cleanup; }
    for (uint32_t g = 0; g < gcnt; g++) {
        uint32_t dll_name_rva = rdata_rva + (uint32_t)rdata.len;
        db_bytes(&rdata, groups[g].name, strlen(groups[g].name) + 1u);
        uint32_t g_iat_rva = rdata_rva + iat_off + thunk_cur * 8u;
        uint32_t g_int_rva = rdata_rva + int_off + thunk_cur * 8u;
        uint32_t desc = idt_off + g * 20u;
        patch_u32(&rdata, desc + 0u, g_int_rva);
        patch_u32(&rdata, desc + 12u, dll_name_rva);
        patch_u32(&rdata, desc + 16u, g_iat_rva);
        for (uint32_t s = 0; s < groups[g].count; s++) {
            uint32_t id = groups[g].syms[s];
            const char *nm = (id == UINT32_MAX) ? "ExitProcess" : mod->externs[id].sym_name.data;
            size_t nlen = (id == UINT32_MAX) ? 11u : mod->externs[id].sym_name.len;
            db_pad_to(&rdata, 2u);
            uint32_t ibn_rva = rdata_rva + (uint32_t)rdata.len;
            db_u16(&rdata, 0u);
            db_bytes(&rdata, nm, nlen);
            db_u8(&rdata, 0u);
            patch_u64(&rdata, iat_off + thunk_cur * 8u, (uint64_t)ibn_rva);
            patch_u64(&rdata, int_off + thunk_cur * 8u, (uint64_t)ibn_rva);
            iat_slot_rvas[slot_cur++] = rdata_rva + iat_off + thunk_cur * 8u;
            thunk_cur++;
        }
        thunk_cur++; /* null terminator for DLL */
    }

    /* Patch ARM64 IAT trampolines */
    for (uint32_t k = 0; k < total_syms; k++) {
        uint64_t pc_va = image_base + text_rva + stub_offs[k];
        uint64_t slot_va = image_base + iat_slot_rvas[k];
        a64_patch_adrp_ldr64(&code, stub_offs[k], pc_va, slot_va);
    }
    free(iat_slot_rvas);

    /* String literals & bool constants in .rdata */
    str_vas = (uint64_t *)calloc(mod->string_count ? mod->string_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->string_count; i++) {
        if (mod->strings[i].data.len >= 8u) db_pad_to(&rdata, 8u);
        str_vas[i] = image_base + rdata_rva + rdata.len;
        if (mod->strings[i].data.len > 0) db_bytes(&rdata, mod->strings[i].data.data, mod->strings[i].data.len);
        db_u8(&rdata, 0u);
    }
    uint64_t sym_vas[A64S_COUNT]; memset(sym_vas, 0, sizeof(sym_vas));
    sym_vas[A64S_RT_TRUE] = image_base + rdata_rva + rdata.len; db_bytes(&rdata, "true", 4u);
    sym_vas[A64S_RT_FALSE] = image_base + rdata_rva + rdata.len; db_bytes(&rdata, "false", 5u);

    uint32_t exp_rva = 0u, exp_sz = 0u;
    if (is_dll) {
        uint32_t *exp_idx = NULL, exp_cnt = 0u;
        (void)cz_collect_exports(mod, &exp_idx, &exp_cnt);
        cz_pe_append_export_dir(&rdata, rdata_rva, mod, mod->shared_lib_name, exp_idx, exp_cnt, text_rva, fn_offs, &exp_rva, &exp_sz);
        free(exp_idx);
    }

    uint32_t rdata_raw_sz = (uint32_t)align_up(rdata.len ? rdata.len : 1u, 0x200u);
    uint32_t data_rva = rdata_rva + (uint32_t)align_up(rdata.len ? rdata.len : 1u, 0x1000u);

    DirectBin data; memset(&data, 0, sizeof(data));
    glob_vas = (uint64_t *)calloc(mod->global_count ? mod->global_count : 1u, sizeof(uint64_t));
    for (uint32_t i = 0; i < mod->global_count; i++) {
        glob_vas[i] = image_base + data_rva + data.len;
        db_u64(&data, mod->globals[i].init_u64);
    }
    if (data.len == 0) db_u64(&data, 0u);
    uint32_t data_raw_sz = (uint32_t)align_up(data.len, 0x200u);
    sym_vas[A64S_FMT_POS] = image_base + data_rva + align_up(data.len, 8u);
    sym_vas[A64S_FMT_BUF] = sym_vas[A64S_FMT_POS] + 8u;
    uint32_t data_vsz = (uint32_t)(align_up(data.len, 8u) + 8u + 16384u);

    /* Apply all AArch64 fixups */
    for (size_t i = 0; i < fl.count; i++) {
        const A64Fix *fx = &fl.items[i];
        uint64_t pc_va = image_base + text_rva + fx->off;
        if (fx->kind == A64F_B) a64_patch_b(&code, fx->off, lbl_offs[fx->fn_idx][fx->target]);
        else if (fx->kind == A64F_CBZ || fx->kind == A64F_CBNZ) a64_patch_cb(&code, fx->off, lbl_offs[fx->fn_idx][fx->target]);
        else if (fx->kind == A64F_BL_FN) a64_patch_b(&code, fx->off, fn_offs[fx->target]);
        else if (fx->kind == A64F_ADR_STR) a64_patch_adrp_add(&code, fx->off, pc_va, str_vas[fx->target], fx->reg);
        else if (fx->kind == A64F_ADR_GLOB) a64_patch_adrp_add(&code, fx->off, pc_va, glob_vas[fx->target], fx->reg);
        else if (fx->kind == A64F_ADR_FN) a64_patch_adrp_add(&code, fx->off, pc_va, image_base + text_rva + fn_offs[fx->target], fx->reg);
        else if (fx->kind == A64F_ADR_SYM) a64_patch_adrp_add(&code, fx->off, pc_va, sym_vas[fx->target], fx->reg);
        else if (fx->kind == A64F_BL_SYS) {
            if (fx->target < mod->extern_count && ext_stub_idx[fx->target] >= 0) {
                a64_patch_b(&code, fx->off, stub_offs[ext_stub_idx[fx->target]]);
            } else if (fx->fn_idx < mod->func_count && !reach[fx->fn_idx]) {
                a64_patch_b(&code, fx->off, exit_stub_off);
            } else {
                SourceSpan sp = { str_view("", 0), 1, 1, 0, 1 };
                StrView sn = mod->externs[fx->target].sym_name;
                if (diags) diag_error(diags, 52, sp, str_view("", 0),
                                      "--direct win-arm64 gagal resolve extern '%.*s'", (int)sn.len, sn.data);
                ok = false;
                break;
            }
        }
    }

    if (ok) {
        uint32_t text_file_off = 0x200u;
        uint32_t rdata_file_off = text_file_off + text_raw_sz;
        uint32_t data_file_off = rdata_file_off + rdata_raw_sz;
        uint32_t size_of_image = (uint32_t)align_up(data_rva + data_vsz, 0x1000u);

        /* DOS Header (64 B) */
        db_bytes(out, "MZ", 2u);
        uint32_t rsrc_rva = data_rva + (uint32_t)align_up(data_vsz, 0x1000u);
        DirectBin rsrc; memset(&rsrc, 0, sizeof(rsrc));
        bool has_rsrc = !is_dll && cz_pe_build_rsrc(mod, subsystem == 2u, rsrc_rva, &rsrc);
        uint32_t rsrc_vsz = has_rsrc ? (uint32_t)rsrc.len : 0u;
        uint32_t rsrc_raw_sz = has_rsrc ? (uint32_t)align_up(rsrc_vsz, 0x200u) : 0u;
        uint32_t rsrc_file_off = data_file_off + data_raw_sz;
        size_of_image = has_rsrc ? (rsrc_rva + (uint32_t)align_up(rsrc_vsz, 0x1000u)) : rsrc_rva;

        db_zeros(out, 58u);
        db_u32(out, 0x40u); /* e_lfanew */
        /* PE Signature + COFF File Header (24 B) */
        db_bytes(out, "PE\0\0", 4u);
        db_u16(out, 0xAA64u); /* IMAGE_FILE_MACHINE_ARM64 */
        db_u16(out, has_rsrc ? 4u : 3u); /* NumberOfSections */
        db_u32(out, 0u);      /* TimeDateStamp */
        db_u32(out, 0u);      /* PointerToSymbolTable */
        db_u32(out, 0u);      /* NumberOfSymbols */
        db_u16(out, 0xF0u);   /* SizeOfOptionalHeader (PE32+) */
        db_u16(out, is_dll ? 0x2022u : 0x0022u); /* EXECUTABLE_IMAGE | LARGE_ADDRESS_AWARE [| DLL] */
        /* Optional Header PE32+ (240 B) */
        db_u16(out, 0x020Bu); /* Magic PE32+ */
        db_u8(out, 14u); db_u8(out, 0u);
        db_u32(out, text_raw_sz);
        db_u32(out, rdata_raw_sz + data_raw_sz + rsrc_raw_sz);
        db_u32(out, 0u);
        db_u32(out, text_rva); /* AddressOfEntryPoint */
        db_u32(out, text_rva); /* BaseOfCode */
        db_u64(out, image_base);
        db_u32(out, 0x1000u);  /* SectionAlignment */
        db_u32(out, 0x200u);   /* FileAlignment */
        db_u16(out, 10u); db_u16(out, 0u); /* OSVersion 10.0 (Win10/11 ARM64) */
        db_u16(out, 0u);  db_u16(out, 0u);
        db_u16(out, 10u); db_u16(out, 0u); /* SubsystemVersion 10.0 */
        db_u32(out, 0u);
        db_u32(out, size_of_image);
        db_u32(out, 0x200u);   /* SizeOfHeaders */
        db_u32(out, 0u);       /* CheckSum */
        db_u16(out, (uint16_t)(subsystem ? subsystem : 3u));
        db_u16(out, 0x0160u);  /* HIGH_ENTROPY_VA | DYNAMIC_BASE | NX_COMPAT */
        db_u64(out, 0x100000ULL);
        db_u64(out, 0x10000ULL);
        db_u64(out, 0x100000ULL);
        db_u64(out, 0x1000ULL);
        db_u32(out, 0u);
        db_u32(out, 16u);
        /* DataDirectory[0..15] */
        for (int d = 0; d < 16; d++) {
            if (d == 0 && exp_sz > 0u)      { db_u32(out, exp_rva); db_u32(out, exp_sz); }
            else if (d == 1 && idt_sz > 0u) { db_u32(out, rdata_rva + idt_off); db_u32(out, idt_sz); }
            else if (d == 2 && has_rsrc)    { db_u32(out, rsrc_rva); db_u32(out, rsrc_vsz); }
            else if (d == 12 && iat_sz > 0u){ db_u32(out, rdata_rva + iat_off); db_u32(out, iat_sz); }
            else                            { db_u32(out, 0u); db_u32(out, 0u); }
        }
        /* Section Headers (3 or 4 x 40 B) */
        db_bytes(out, ".text\0\0\0", 8u);
        db_u32(out, (uint32_t)code.len); db_u32(out, text_rva);
        db_u32(out, text_raw_sz); db_u32(out, text_file_off);
        db_zeros(out, 12u); db_u32(out, 0x60000020u);

        db_bytes(out, ".rdata\0\0", 8u);
        db_u32(out, (uint32_t)rdata.len); db_u32(out, rdata_rva);
        db_u32(out, rdata_raw_sz); db_u32(out, rdata_file_off);
        db_zeros(out, 12u); db_u32(out, 0x40000040u);

        db_bytes(out, ".data\0\0\0", 8u);
        db_u32(out, data_vsz); db_u32(out, data_rva);
        db_u32(out, data_raw_sz); db_u32(out, data_file_off);
        db_zeros(out, 12u); db_u32(out, 0xC0000040u);

        if (has_rsrc) {
            db_bytes(out, ".rsrc\0\0\0", 8u);
            db_u32(out, rsrc_vsz); db_u32(out, rsrc_rva);
            db_u32(out, rsrc_raw_sz); db_u32(out, rsrc_file_off);
            db_zeros(out, 12u); db_u32(out, 0x40000040u);
        }

        db_pad_to(out, text_file_off);
        db_bytes(out, code.data, code.len);
        db_pad_to(out, rdata_file_off);
        db_bytes(out, rdata.data, rdata.len);
        db_pad_to(out, data_file_off);
        db_bytes(out, data.data, data.len);
        if (has_rsrc) {
            db_pad_to(out, rsrc_file_off);
            db_bytes(out, rsrc.data, rsrc.len);
            db_pad_to(out, rsrc_file_off + rsrc_raw_sz);
        } else {
            db_pad_to(out, data_file_off + data_raw_sz);
        }
        if (code.oom || rdata.oom || data.oom || rsrc.oom || fl.oom || out->oom) ok = false;
        direct_bin_destroy(&rsrc);
    }

    direct_bin_destroy(&data);
    direct_bin_destroy(&rdata);
cleanup:
    free(glob_vas);
    free(str_vas);
    free(stub_offs);
    free(ext_stub_idx);
    free(groups);
    free(ext_used);
    free(reach);
    free(lines.items);
    for (uint32_t fi = 0; fi < mod->func_count; fi++) free(lbl_offs[fi]);
    free(lbl_offs);
    free(fn_offs);
    free(fl.items);
    direct_bin_destroy(&code);
    return ok;
}
