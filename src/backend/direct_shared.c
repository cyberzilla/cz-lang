#include "direct_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *cz_path_basename(const char *path) {
    if (!path) return "lib.bin";
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base[0] ? base : path;
}

static int cmp_strview(StrView a, StrView b) {
    size_t m = a.len < b.len ? a.len : b.len;
    if (m > 0) {
        int r = memcmp(a.data, b.data, m);
        if (r != 0) return r;
    }
    if (a.len < b.len) return -1;
    if (a.len > b.len) return 1;
    return 0;
}

bool cz_apply_exports_filter(IrModule *mod, const char *filter, SourceSpan sp, StrView src, DiagList *diags) {
    if (!mod || !filter || filter[0] == '\0') return true;
    for (uint32_t i = 0; i < mod->func_count; i++) {
        if (!mod->funcs[i].is_event) mod->funcs[i].is_exported = false;
    }
    const char *p = filter;
    uint32_t matched = 0;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '\0') break;
        const char *start = p;
        while (*p != '\0' && *p != ',') p++;
        const char *end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        size_t len = (size_t)(end - start);
        if (len == 0) continue;
        StrView want = str_view(start, len);
        bool found = false;
        for (uint32_t i = 0; i < mod->func_count; i++) {
            if (mod->funcs[i].is_event) continue;
            if (str_eq(mod->funcs[i].name, want)) {
                mod->funcs[i].is_exported = true;
                found = true;
                matched++;
                break;
            }
        }
        if (!found) {
            if (diags) {
                diag_error(diags, 34, sp, src, "simbol export '--exports' tidak ditemukan: '%.*s'",
                           (int)want.len, want.data);
            }
            return false;
        }
    }
    if (matched == 0) {
        if (diags) diag_error(diags, 34, sp, src, "daftar '--exports' kosong atau tidak valid");
        return false;
    }
    return true;
}

bool cz_collect_exports(const IrModule *mod, uint32_t **out_indices, uint32_t *out_count) {
    *out_indices = NULL;
    *out_count = 0;
    if (!mod || mod->func_count == 0) return true;
    uint32_t *idx = (uint32_t *)malloc((size_t)mod->func_count * sizeof(uint32_t));
    if (!idx) return false;
    uint32_t cnt = 0;
    bool allow_main = (mod->exports_filter != NULL && mod->exports_filter[0] != '\0');
    for (uint32_t i = 0; i < mod->func_count; i++) {
        const IrFunc *fn = &mod->funcs[i];
        if (!fn->is_exported || fn->is_event) continue;
        if (fn->is_main && !allow_main) continue;
        if (fn->name.len == 0) continue;
        idx[cnt++] = i;
    }
    /* Sort lexicographically by ASCII name (required by PE GetProcAddress binary search). */
    for (uint32_t i = 1; i < cnt; i++) {
        uint32_t v = idx[i];
        uint32_t j = i;
        while (j > 0 && cmp_strview(mod->funcs[idx[j - 1u]].name, mod->funcs[v].name) > 0) {
            idx[j] = idx[j - 1u];
            j--;
        }
        idx[j] = v;
    }
    *out_indices = idx;
    *out_count = cnt;
    return true;
}

void cz_pe_append_export_dir(
    DirectBin *rdata, uint32_t rdata_rva, const IrModule *mod, const char *dll_name,
    const uint32_t *exp_idx, uint32_t exp_cnt, uint32_t text_rva, const size_t *fn_offs,
    uint32_t *out_dir_rva, uint32_t *out_dir_sz
) {
    *out_dir_rva = 0u;
    *out_dir_sz = 0u;
    if (!rdata || !mod || exp_cnt == 0u) return;

    const char *dn = (dll_name && dll_name[0]) ? dll_name : "module.dll";
    db_pad_to(rdata, 4u);
    size_t dir_off = rdata->len;
    *out_dir_rva = rdata_rva + (uint32_t)dir_off;

    /* IMAGE_EXPORT_DIRECTORY (40 bytes) */
    db_zeros(rdata, 40u);

    uint32_t eat_off = (uint32_t)rdata->len;
    uint32_t eat_rva = rdata_rva + eat_off;
    db_zeros(rdata, (size_t)exp_cnt * 4u);

    uint32_t npt_off = (uint32_t)rdata->len;
    uint32_t npt_rva = rdata_rva + npt_off;
    db_zeros(rdata, (size_t)exp_cnt * 4u);

    uint32_t ord_off = (uint32_t)rdata->len;
    uint32_t ord_rva = rdata_rva + ord_off;
    db_zeros(rdata, (size_t)exp_cnt * 2u);

    uint32_t name_rva = rdata_rva + (uint32_t)rdata->len;
    db_bytes(rdata, dn, strlen(dn) + 1u);

    for (uint32_t i = 0; i < exp_cnt; i++) {
        uint32_t fi = exp_idx[i];
        StrView fn_name = mod->funcs[fi].name;
        uint32_t sym_rva = rdata_rva + (uint32_t)rdata->len;
        db_bytes(rdata, fn_name.data, fn_name.len);
        db_u8(rdata, 0u);
        patch_u32(rdata, eat_off + (size_t)i * 4u, text_rva + (uint32_t)fn_offs[fi]);
        patch_u32(rdata, npt_off + (size_t)i * 4u, sym_rva);
        size_t op = ord_off + (size_t)i * 2u;
        if (op + 2u <= rdata->len) {
            rdata->data[op + 0u] = (uint8_t)(i & 0xFFu);
            rdata->data[op + 1u] = (uint8_t)((i >> 8) & 0xFFu);
        }
    }

    patch_u32(rdata, dir_off + 12u, name_rva);
    patch_u32(rdata, dir_off + 16u, 1u); /* Ordinal Base = 1 */
    patch_u32(rdata, dir_off + 20u, exp_cnt);
    patch_u32(rdata, dir_off + 24u, exp_cnt);
    patch_u32(rdata, dir_off + 28u, eat_rva);
    patch_u32(rdata, dir_off + 32u, npt_rva);
    patch_u32(rdata, dir_off + 36u, ord_rva);

    *out_dir_sz = (uint32_t)(rdata->len - dir_off);
}

bool cz_write_def_file(const char *out_path, const IrModule *mod, const char *dll_name) {
    if (!out_path || !mod) return false;
    uint32_t *exp_idx = NULL;
    uint32_t exp_cnt = 0;
    if (!cz_collect_exports(mod, &exp_idx, &exp_cnt)) return false;
    if (exp_cnt == 0u) { free(exp_idx); return true; }

    StrBuf def_path, content;
    strbuf_init(&def_path);
    strbuf_init(&content);
    size_t ol = strlen(out_path);
    if (ol > 4u && (strcmp(out_path + ol - 4u, ".dll") == 0 || strcmp(out_path + ol - 4u, ".DLL") == 0)) {
        strbuf_push_bytes(&def_path, out_path, ol - 4u);
        strbuf_push_cstr(&def_path, ".def");
    } else {
        strbuf_push_fmt(&def_path, "%s.def", out_path);
    }

    const char *dn = (dll_name && dll_name[0]) ? dll_name : cz_path_basename(out_path);
    strbuf_push_fmt(&content, "LIBRARY %s\nEXPORTS\n", dn);
    for (uint32_t i = 0; i < exp_cnt; i++) {
        StrView nm = mod->funcs[exp_idx[i]].name;
        strbuf_push_fmt(&content, "    %.*s @%u\n", (int)nm.len, nm.data, i + 1u);
    }
    free(exp_idx);

    FILE *f = fopen(def_path.data, "wb");
    bool ok = false;
    if (f) {
        ok = (fwrite(content.data, 1u, content.len, f) == content.len);
        fclose(f);
    }
    strbuf_destroy(&def_path);
    strbuf_destroy(&content);
    return ok;
}

uint32_t cz_elf_sysv_hash(const char *name, size_t len) {
    uint32_t h = 0u;
    for (size_t i = 0; i < len; i++) {
        h = (h << 4) + (uint32_t)(unsigned char)name[i];
        uint32_t g = h & 0xF0000000u;
        if (g != 0u) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

void cz_elf_emit_hash_table(DirectBin *ro, size_t dynstr_off, uint32_t total_syms, const uint32_t *sym_name_offs) {
    uint32_t nchain = total_syms + 1u;
    uint32_t nbucket = (total_syms > 0u) ? (total_syms | 1u) : 1u;
    uint32_t *buckets = (uint32_t *)calloc(nbucket, sizeof(uint32_t));
    uint32_t *chains = (uint32_t *)calloc(nchain, sizeof(uint32_t));
    if (!buckets || !chains) {
        free(buckets); free(chains);
        db_u32(ro, 1u); db_u32(ro, nchain);
        db_u32(ro, total_syms ? 1u : 0u);
        db_zeros(ro, (size_t)nchain * 4u);
        return;
    }
    /* Compute buckets & chains before writing to `ro` so reallocation cannot dangle strtab. */
    const char *strtab = (const char *)(ro->data + dynstr_off);
    for (uint32_t s = 1u; s < nchain; s++) {
        const char *nm = sym_name_offs ? (strtab + sym_name_offs[s - 1u]) : "";
        uint32_t b = cz_elf_sysv_hash(nm, strlen(nm)) % nbucket;
        chains[s] = buckets[b];
        buckets[b] = s;
    }
    db_u32(ro, nbucket);
    db_u32(ro, nchain);
    for (uint32_t b = 0u; b < nbucket; b++) db_u32(ro, buckets[b]);
    for (uint32_t s = 0u; s < nchain; s++) db_u32(ro, chains[s]);
    free(buckets);
    free(chains);
}

void cz_elf64_write_so_shdrs(
    DirectBin *out, size_t text_file_off, uint64_t text_va, size_t text_sz,
    size_t ro_file_off, uint64_t ro_va, size_t dynsym_off, size_t dynsym_sz,
    size_t dynstr_off, size_t dynstr_sz, size_t hash_off, size_t hash_sz,
    size_t rw_file_off, uint64_t rw_va, size_t dyn_off, size_t dyn_sz
) {
    static const char shstr[] = "\0.text\0.dynsym\0.dynstr\0.hash\0.dynamic\0.shstrtab";
    db_pad_to(out, 8u);
    uint64_t shstr_foff = (uint64_t)out->len;
    db_bytes(out, shstr, sizeof(shstr));
    db_pad_to(out, 8u);
    uint64_t shoff = (uint64_t)out->len;

    /* 0: SHT_NULL */
    db_zeros(out, 64u);
    /* 1: .text */
    db_u32(out, 1u); db_u32(out, 1u); db_u64(out, 6ULL); db_u64(out, text_va);
    db_u64(out, (uint64_t)text_file_off); db_u64(out, (uint64_t)text_sz);
    db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 16ULL); db_u64(out, 0ULL);
    /* 2: .dynsym (link=3 .dynstr, info=1) */
    db_u32(out, 7u); db_u32(out, 11u); db_u64(out, 2ULL); db_u64(out, ro_va + dynsym_off);
    db_u64(out, (uint64_t)(ro_file_off + dynsym_off)); db_u64(out, (uint64_t)dynsym_sz);
    db_u32(out, 3u); db_u32(out, 1u); db_u64(out, 8ULL); db_u64(out, 24ULL);
    /* 3: .dynstr */
    db_u32(out, 15u); db_u32(out, 3u); db_u64(out, 2ULL); db_u64(out, ro_va + dynstr_off);
    db_u64(out, (uint64_t)(ro_file_off + dynstr_off)); db_u64(out, (uint64_t)dynstr_sz);
    db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1ULL); db_u64(out, 0ULL);
    /* 4: .hash (link=2 .dynsym) */
    db_u32(out, 23u); db_u32(out, 5u); db_u64(out, 2ULL); db_u64(out, ro_va + hash_off);
    db_u64(out, (uint64_t)(ro_file_off + hash_off)); db_u64(out, (uint64_t)hash_sz);
    db_u32(out, 2u); db_u32(out, 0u); db_u64(out, 4ULL); db_u64(out, 4ULL);
    /* 5: .dynamic (link=3 .dynstr) */
    db_u32(out, 29u); db_u32(out, 6u); db_u64(out, 3ULL); db_u64(out, rw_va + dyn_off);
    db_u64(out, (uint64_t)(rw_file_off + dyn_off)); db_u64(out, (uint64_t)dyn_sz);
    db_u32(out, 3u); db_u32(out, 0u); db_u64(out, 8ULL); db_u64(out, 16ULL);
    /* 6: .shstrtab */
    db_u32(out, 38u); db_u32(out, 3u); db_u64(out, 0ULL); db_u64(out, 0ULL);
    db_u64(out, shstr_foff); db_u64(out, (uint64_t)sizeof(shstr));
    db_u32(out, 0u); db_u32(out, 0u); db_u64(out, 1ULL); db_u64(out, 0ULL);

    patch_u64(out, 40u, shoff);
    out->data[58] = 64u; out->data[59] = 0u;
    out->data[60] = 7u;  out->data[61] = 0u;
    out->data[62] = 6u;  out->data[63] = 0u;
}

void cz_elf32_write_so_shdrs(
    DirectBin *out, size_t text_file_off, uint32_t text_va, size_t text_sz,
    size_t ro_file_off, uint32_t ro_va, size_t dynsym_off, size_t dynsym_sz,
    size_t dynstr_off, size_t dynstr_sz, size_t hash_off, size_t hash_sz,
    size_t rw_file_off, uint32_t rw_va, size_t dyn_off, size_t dyn_sz
) {
    static const char shstr[] = "\0.text\0.dynsym\0.dynstr\0.hash\0.dynamic\0.shstrtab";
    db_pad_to(out, 4u);
    uint32_t shstr_foff = (uint32_t)out->len;
    db_bytes(out, shstr, sizeof(shstr));
    db_pad_to(out, 4u);
    uint32_t shoff = (uint32_t)out->len;

    db_zeros(out, 40u);
    db_u32(out, 1u); db_u32(out, 1u); db_u32(out, 6u); db_u32(out, text_va);
    db_u32(out, (uint32_t)text_file_off); db_u32(out, (uint32_t)text_sz);
    db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 16u); db_u32(out, 0u);
    db_u32(out, 7u); db_u32(out, 11u); db_u32(out, 2u); db_u32(out, ro_va + (uint32_t)dynsym_off);
    db_u32(out, (uint32_t)(ro_file_off + dynsym_off)); db_u32(out, (uint32_t)dynsym_sz);
    db_u32(out, 3u); db_u32(out, 1u); db_u32(out, 4u); db_u32(out, 16u);
    db_u32(out, 15u); db_u32(out, 3u); db_u32(out, 2u); db_u32(out, ro_va + (uint32_t)dynstr_off);
    db_u32(out, (uint32_t)(ro_file_off + dynstr_off)); db_u32(out, (uint32_t)dynstr_sz);
    db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 1u); db_u32(out, 0u);
    db_u32(out, 23u); db_u32(out, 5u); db_u32(out, 2u); db_u32(out, ro_va + (uint32_t)hash_off);
    db_u32(out, (uint32_t)(ro_file_off + hash_off)); db_u32(out, (uint32_t)hash_sz);
    db_u32(out, 2u); db_u32(out, 0u); db_u32(out, 4u); db_u32(out, 4u);
    db_u32(out, 29u); db_u32(out, 6u); db_u32(out, 3u); db_u32(out, rw_va + (uint32_t)dyn_off);
    db_u32(out, (uint32_t)(rw_file_off + dyn_off)); db_u32(out, (uint32_t)dyn_sz);
    db_u32(out, 3u); db_u32(out, 0u); db_u32(out, 4u); db_u32(out, 8u);
    db_u32(out, 38u); db_u32(out, 3u); db_u32(out, 0u); db_u32(out, 0u);
    db_u32(out, shstr_foff); db_u32(out, (uint32_t)sizeof(shstr));
    db_u32(out, 0u); db_u32(out, 0u); db_u32(out, 1u); db_u32(out, 0u);

    patch_u32(out, 32u, shoff);
    out->data[46] = 40u; out->data[47] = 0u;
    out->data[48] = 7u;  out->data[49] = 0u;
    out->data[50] = 6u;  out->data[51] = 0u;
}

void cz_macho_build_symtab(
    const IrModule *mod, const uint32_t *exp_idx, uint32_t exp_cnt,
    uint64_t text_base_va, const size_t *fn_offs,
    DirectBin *symtab_out, DirectBin *strtab_out
) {
    memset(symtab_out, 0, sizeof(*symtab_out));
    memset(strtab_out, 0, sizeof(*strtab_out));
    db_u8(strtab_out, 0u); /* index 0 is empty string */
    for (uint32_t i = 0; i < exp_cnt; i++) {
        uint32_t fi = exp_idx[i];
        StrView nm = mod->funcs[fi].name;
        uint32_t strx = (uint32_t)strtab_out->len;
        db_u8(strtab_out, '_'); /* Mach-O C symbol prefix */
        db_bytes(strtab_out, nm.data, nm.len);
        db_u8(strtab_out, 0u);
        /* nlist_64 (16 bytes): n_strx, n_type=N_SECT|N_EXT (0x0F), n_sect=1 (__text), n_desc=0, n_value */
        db_u32(symtab_out, strx);
        db_u8(symtab_out, 0x0Fu);
        db_u8(symtab_out, 1u);
        db_u16(symtab_out, 0u);
        db_u64(symtab_out, text_base_va + (uint64_t)fn_offs[fi]);
    }
    db_pad_to(strtab_out, 8u);
}
