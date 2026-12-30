#include "direct_rsrc.h"
#include "direct_internal.h"

#include <stdio.h>
#include <string.h>

/* 5x7 crisp bitmap glyphs for 'C' and 'Z' centered inside the 32x32 Cz-lang badge. */
static const uint8_t GLYPH_C[7] = { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E };
static const uint8_t GLYPH_Z[7] = { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F };

void cz_icon_fill_argb32(uint32_t out[32 * 32]) {
    /* Row 0 = top, ARGB (0xAARRGGBB): sapphire-blue rounded square badge with white "CZ". */
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            int dx = 0, dy = 0;
            if (x < 7) dx = 7 - x;
            else if (x > 24) dx = x - 24;
            if (y < 7) dy = 7 - y;
            else if (y > 24) dy = y - 24;
            int d2 = dx * dx + dy * dy;
            if (d2 > 49) {
                out[y * 32 + x] = 0x00000000u;
                continue;
            }
            /* Vertical gradient from #2563EB (top) to #0F172A (bottom) with subtle cyan top rim. */
            uint32_t r = (uint32_t)(37 + (15 - 37) * y / 31);
            uint32_t g = (uint32_t)(99 + (23 - 99) * y / 31);
            uint32_t b = (uint32_t)(235 + (42 - 235) * y / 31);
            if (d2 >= 36) {
                r = 96u; g = 165u; b = 250u;
            }
            uint32_t px = 0xFF000000u | (r << 16) | (g << 8) | b;
            /* Scale 5x7 glyphs by 2x -> 10x14 each, placed side-by-side at x=5..14 and x=17..26, y=9..22. */
            if (y >= 9 && y < 23) {
                int gy = (y - 9) / 2;
                if (x >= 5 && x < 15) {
                    int gx = (x - 5) / 2;
                    if ((GLYPH_C[gy] >> (4 - gx)) & 1u) px = 0xFFFFFFFFu;
                } else if (x >= 17 && x < 27) {
                    int gx = (x - 17) / 2;
                    if ((GLYPH_Z[gy] >> (4 - gx)) & 1u) px = 0xFFFFFFFFu;
                }
            }
            out[y * 32 + x] = px;
        }
    }
}

static void rsrc_align4(DirectBin *b) {
    while ((b->len & 3u) != 0u) db_u8(b, 0u);
}

static void rsrc_push_wstr(DirectBin *b, const char *ascii) {
    for (size_t i = 0; ascii[i] != '\0'; i++) {
        db_u16(b, (uint16_t)(unsigned char)ascii[i]);
    }
    db_u16(b, 0u);
}

static void rsrc_derive_app_name(const IrModule *mod, char out[96]) {
    const char *src = NULL;
    size_t len = 0;
    if (mod && mod->app_meta.app_name && mod->app_meta.app_name[0] != '\0') {
        src = mod->app_meta.app_name;
        len = strlen(src);
    } else if (mod && mod->ui_doc && mod->ui_doc->decl_count > 0) {
        for (size_t di = 0; di < mod->ui_doc->decl_count; di++) {
            const CziDecl *d = mod->ui_doc->decls[di];
            if (d && !d->is_component) {
                const CziProp *tp = czi_find_prop(d->props, d->prop_count, "title");
                if (tp && tp->kind == CZI_VAL_STRING && tp->str_val.len > 0) {
                    src = tp->str_val.data;
                    len = tp->str_val.len;
                    break;
                }
            }
        }
    }
    if (!src && mod && mod->source_file.len > 0) {
        src = mod->source_file.data;
        len = mod->source_file.len;
        for (size_t i = len; i > 0; i--) {
            if (src[i - 1u] == '/' || src[i - 1u] == '\\') { src += i; len -= i; break; }
        }
        if (len > 3u && memcmp(src + len - 3u, ".cz", 3u) == 0) len -= 3u;
        else if (len > 4u && memcmp(src + len - 4u, ".czi", 4u) == 0) len -= 4u;
    }
    if (!src || len == 0) {
        memcpy(out, "Cz-lang Application", 20u);
        return;
    }
    size_t n = 0;
    for (size_t i = 0; i < len && n + 1u < 96u; i++) {
        unsigned char c = (unsigned char)src[i];
        out[n++] = (c >= 32u && c < 127u) ? (char)c : ' ';
    }
    out[n] = '\0';
}

static void rsrc_xml_escape(const char *in, char out[256]) {
    size_t j = 0;
    for (size_t i = 0; in[i] != '\0' && j + 6u < 256u; i++) {
        switch (in[i]) {
            case '&':  memcpy(out + j, "&amp;", 5u); j += 5u; break;
            case '<':  memcpy(out + j, "&lt;", 4u); j += 4u; break;
            case '>':  memcpy(out + j, "&gt;", 4u); j += 4u; break;
            case '"':  memcpy(out + j, "&quot;", 6u); j += 6u; break;
            default:   out[j++] = in[i]; break;
        }
    }
    out[j] = '\0';
}

/* Build RT_ICON payload (32x32 32bpp BITMAPINFOHEADER + bottom-up BGRA XOR mask + 1bpp AND mask). */
static void build_icon_dib(DirectBin *b) {
    uint32_t pixels[32 * 32];
    cz_icon_fill_argb32(pixels);
    db_u32(b, 40u);           /* biSize */
    db_u32(b, 32u);           /* biWidth */
    db_u32(b, 64u);           /* biHeight (2 * 32 for XOR + AND masks) */
    db_u16(b, 1u);            /* biPlanes */
    db_u16(b, 32u);           /* biBitCount */
    db_u32(b, 0u);            /* biCompression = BI_RGB */
    db_u32(b, 32u * 32u * 4u + 32u * 4u); /* biSizeImage */
    db_zeros(b, 16u);
    for (int y = 31; y >= 0; y--) {
        for (int x = 0; x < 32; x++) {
            db_u32(b, pixels[y * 32 + x]); /* little-endian B,G,R,A matches ARGB uint32 */
        }
    }
    for (int y = 31; y >= 0; y--) {
        uint32_t mask = 0u;
        for (int x = 0; x < 32; x++) {
            if ((pixels[y * 32 + x] >> 24) == 0u) mask |= (1u << (31 - x));
        }
        db_u8(b, (uint8_t)((mask >> 24) & 0xFFu));
        db_u8(b, (uint8_t)((mask >> 16) & 0xFFu));
        db_u8(b, (uint8_t)((mask >> 8) & 0xFFu));
        db_u8(b, (uint8_t)(mask & 0xFFu));
    }
}

/* Build RT_GROUP_ICON payload (GRPICONDIR + 1 GRPICONDIRENTRY pointing to icon id 1). */
static void build_group_icon(DirectBin *b, uint32_t icon_dib_size) {
    db_u16(b, 0u); db_u16(b, 1u); db_u16(b, 1u);
    db_u8(b, 32u); db_u8(b, 32u); db_u8(b, 0u); db_u8(b, 0u);
    db_u16(b, 1u); db_u16(b, 32u);
    db_u32(b, icon_dib_size);
    db_u16(b, 1u); /* nID = 1 */
}

static size_t vs_begin(DirectBin *b, const char *key, uint16_t type) {
    rsrc_align4(b);
    size_t start = b->len;
    db_u16(b, 0u); db_u16(b, 0u); db_u16(b, type);
    rsrc_push_wstr(b, key);
    rsrc_align4(b);
    return start;
}

static void vs_end(DirectBin *b, size_t start, uint16_t wValueLength) {
    size_t total = b->len - start;
    b->data[start + 0u] = (uint8_t)(total & 0xFFu);
    b->data[start + 1u] = (uint8_t)((total >> 8) & 0xFFu);
    b->data[start + 2u] = (uint8_t)(wValueLength & 0xFFu);
    b->data[start + 3u] = (uint8_t)((wValueLength >> 8) & 0xFFu);
}

static void vs_push_string(DirectBin *b, const char *key, const char *val) {
    size_t st = vs_begin(b, key, 1u);
    size_t vchars = strlen(val) + 1u;
    rsrc_push_wstr(b, val);
    vs_end(b, st, (uint16_t)vchars);
}

/* Parse "a.b.c.d" version string into MS/LS DWORDs and normalized string. */
static void rsrc_parse_version(const char *ver, char norm[32], uint32_t *out_ms, uint32_t *out_ls) {
    unsigned parts[4] = { 7u, 3u, 0u, 0u };
    if (ver && ver[0] != '\0') {
        parts[0] = parts[1] = parts[2] = parts[3] = 0u;
        const char *p = ver;
        for (int i = 0; i < 4 && *p; i++) {
            unsigned v = 0u;
            while (*p >= '0' && *p <= '9') {
                v = v * 10u + (unsigned)(*p - '0');
                if (v > 65535u) v = 65535u;
                p++;
            }
            parts[i] = v;
            if (*p == '.') p++;
            else break;
        }
    }
    *out_ms = ((parts[0] & 0xFFFFu) << 16) | (parts[1] & 0xFFFFu);
    *out_ls = ((parts[2] & 0xFFFFu) << 16) | (parts[3] & 0xFFFFu);
    (void)snprintf(norm, 32u, "%u.%u.%u.%u", parts[0], parts[1], parts[2], parts[3]);
}

/* Load custom single- or multi-image .ico file; picks largest entry (or first). */
static bool rsrc_load_custom_ico(const char *path, DirectBin *out_img, DirectBin *out_grp) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return false; }
    long sz = ftell(fp);
    if (sz < 22 || sz > 2 * 1024 * 1024) { fclose(fp); return false; }
    if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return false; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return false; }
    size_t nr = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (nr != (size_t)sz) { free(buf); return false; }
    uint16_t res = (uint16_t)(buf[0] | (buf[1] << 8));
    uint16_t typ = (uint16_t)(buf[2] | (buf[3] << 8));
    uint16_t cnt = (uint16_t)(buf[4] | (buf[5] << 8));
    if (res != 0u || typ != 1u || cnt == 0u || (size_t)6u + (size_t)cnt * 16u > nr) {
        free(buf);
        return false;
    }
    /* Pick the entry with the largest bytes-in-res inside valid file bounds. */
    size_t best_off = 0, best_sz = 0;
    uint8_t best_hdr[12];
    memset(best_hdr, 0, sizeof(best_hdr));
    for (uint16_t i = 0; i < cnt; i++) {
        const uint8_t *e = buf + 6u + (size_t)i * 16u;
        uint32_t bytes_in_res = (uint32_t)e[8] | ((uint32_t)e[9] << 8) | ((uint32_t)e[10] << 16) | ((uint32_t)e[11] << 24);
        uint32_t img_off = (uint32_t)e[12] | ((uint32_t)e[13] << 8) | ((uint32_t)e[14] << 16) | ((uint32_t)e[15] << 24);
        if (bytes_in_res == 0u || (size_t)img_off + (size_t)bytes_in_res > nr) continue;
        if (bytes_in_res >= best_sz) {
            best_sz = bytes_in_res;
            best_off = img_off;
            memcpy(best_hdr, e, 12u);
        }
    }
    if (best_sz == 0u) { free(buf); return false; }
    db_bytes(out_img, buf + best_off, best_sz);
    db_u16(out_grp, 0u); db_u16(out_grp, 1u); db_u16(out_grp, 1u);
    db_bytes(out_grp, best_hdr, 12u);
    db_u16(out_grp, 1u); /* nID = 1 */
    free(buf);
    return !out_img->oom && !out_grp->oom;
}

bool cz_ico_validate_file(const char *path) {
    if (!path || path[0] == '\0') return false;
    DirectBin img, grp;
    memset(&img, 0, sizeof(img));
    memset(&grp, 0, sizeof(grp));
    bool ok = rsrc_load_custom_ico(path, &img, &grp);
    direct_bin_destroy(&img);
    direct_bin_destroy(&grp);
    return ok;
}

/* Build RT_VERSION payload (VS_VERSIONINFO). */
static void build_version_info(DirectBin *b, const char *app_name, const char *company, const char *ver_str, uint32_t vms, uint32_t vls, bool is_gui) {
    size_t root = vs_begin(b, "VS_VERSION_INFO", 0u);
    size_t ffi_start = b->len;
    db_u32(b, 0xFEEF04BDu); /* dwSignature */
    db_u32(b, 0x00010000u); /* dwStrucVersion */
    db_u32(b, vms);         /* dwFileVersionMS */
    db_u32(b, vls);         /* dwFileVersionLS */
    db_u32(b, vms);         /* dwProductVersionMS */
    db_u32(b, vls);         /* dwProductVersionLS */
    db_u32(b, 0x0000003Fu); /* dwFileFlagsMask */
    db_u32(b, 0u);          /* dwFileFlags */
    db_u32(b, 0x00040004u); /* VOS_NT_WINDOWS32 */
    db_u32(b, 1u);          /* VFT_APP */
    db_u32(b, 0u); db_u32(b, 0u); db_u32(b, 0u);
    uint16_t ffi_len = (uint16_t)(b->len - ffi_start);

    size_t sfi = vs_begin(b, "StringFileInfo", 1u);
    size_t stbl = vs_begin(b, "040904B0", 1u);
    vs_push_string(b, "CompanyName", company);
    vs_push_string(b, "FileDescription", app_name);
    vs_push_string(b, "FileVersion", ver_str);
    vs_push_string(b, "InternalName", app_name);
    vs_push_string(b, "OriginalFilename", is_gui ? "app.exe" : "cli.exe");
    vs_push_string(b, "ProductName", app_name);
    vs_push_string(b, "ProductVersion", ver_str);
    vs_push_string(b, "Comments", "Built with Cz-lang zero-CRT native compiler");
    vs_end(b, stbl, 0u);
    vs_end(b, sfi, 0u);

    size_t vfi = vs_begin(b, "VarFileInfo", 1u);
    size_t tr = vs_begin(b, "Translation", 0u);
    db_u16(b, 0x0409u); db_u16(b, 0x04B0u);
    vs_end(b, tr, 4u);
    vs_end(b, vfi, 0u);

    vs_end(b, root, ffi_len);
}

static void build_manifest(DirectBin *b, const char *app_name, const char *ver_str) {
    char xml_name[256];
    rsrc_xml_escape(app_name, xml_name);
    char xml[2048];
    int n = snprintf(
        xml, sizeof(xml),
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
        "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
        "  <assemblyIdentity version=\"%s\" processorArchitecture=\"*\" name=\"CzLang.%s\" type=\"win32\"/>\r\n"
        "  <description>%s</description>\r\n"
        "  <dependency><dependentAssembly><assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" "
        "version=\"6.0.0.0\" processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/></dependentAssembly></dependency>\r\n"
        "  <trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\"><security><requestedPrivileges>"
        "<requestedExecutionLevel level=\"asInvoker\" uiAccess=\"false\"/></requestedPrivileges></security></trustInfo>\r\n"
        "  <application xmlns=\"urn:schemas-microsoft-com:asm.v3\"><windowsSettings>"
        "<dpiAware xmlns=\"http://schemas.microsoft.com/SMI/2005/WindowsSettings\">true/PM</dpiAware>"
        "<dpiAwareness xmlns=\"http://schemas.microsoft.com/SMI/2016/WindowsSettings\">PerMonitorV2</dpiAwareness>"
        "</windowsSettings></application>\r\n"
        "  <compatibility xmlns=\"urn:schemas-microsoft-com:compatibility.v1\"><application>"
        "<supportedOS Id=\"{35138b9a-5d96-4fbd-8e2d-a2440225f93a}\"/>"
        "<supportedOS Id=\"{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}\"/>"
        "<supportedOS Id=\"{1f676c76-80e1-4239-95bb-83d0f6d0da78}\"/>"
        "<supportedOS Id=\"{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}\"/>"
        "</application></compatibility>\r\n"
        "</assembly>\r\n",
        ver_str, "App", xml_name
    );
    if (n > 0) db_bytes(b, xml, (size_t)n);
}

static void rsrc_dir_hdr(DirectBin *b, uint16_t id_entries) {
    db_u32(b, 0u); db_u32(b, 0u); db_u16(b, 0u); db_u16(b, 0u);
    db_u16(b, 0u); db_u16(b, id_entries);
}

bool cz_pe_build_rsrc(const IrModule *mod, bool is_gui, uint32_t rsrc_rva, DirectBin *out_rsrc) {
    memset(out_rsrc, 0, sizeof(*out_rsrc));
    if (mod && mod->app_meta.no_rsrc) return false;
    char app_name[96];
    char ver_str[32];
    uint32_t vms = 0, vls = 0;
    rsrc_derive_app_name(mod, app_name);
    rsrc_parse_version(mod ? mod->app_meta.app_version : NULL, ver_str, &vms, &vls);
    const char *company = (mod && mod->app_meta.company && mod->app_meta.company[0] != '\0')
        ? mod->app_meta.company : "Cz-lang";

    DirectBin p_icon, p_grp, p_ver, p_man;
    memset(&p_icon, 0, sizeof(p_icon)); memset(&p_grp, 0, sizeof(p_grp));
    memset(&p_ver, 0, sizeof(p_ver));   memset(&p_man, 0, sizeof(p_man));
    if (mod && mod->app_meta.icon_path && mod->app_meta.icon_path[0] != '\0') {
        if (!rsrc_load_custom_ico(mod->app_meta.icon_path, &p_icon, &p_grp)) {
            direct_bin_destroy(&p_icon); direct_bin_destroy(&p_grp);
            build_icon_dib(&p_icon);
            build_group_icon(&p_grp, (uint32_t)p_icon.len);
        }
    } else {
        build_icon_dib(&p_icon);
        build_group_icon(&p_grp, (uint32_t)p_icon.len);
    }
    build_version_info(&p_ver, app_name, company, ver_str, vms, vls, is_gui);
    build_manifest(&p_man, app_name, ver_str);

    /*
     * 3-level resource directory tree (4 types, strictly sorted by ID: 3, 14, 16, 24):
     *   Root: 16B hdr + 4*8B entries = 48B
     *   Level-2 (4 dirs x (16+8=24B)) = 96B
     *   Level-3 (4 lang dirs x (16+8=24B)) = 96B
     *   Data entries (4 x 16B) = 64B
     *   Header total = 304B (aligned 4B), followed by raw payloads.
     */
    static const uint32_t TYPES[4] = { 3u, 14u, 16u, 24u };
    static const uint32_t RES_IDS[4] = { 1u, 1u, 1u, 1u };
    const DirectBin *payloads[4] = { &p_icon, &p_grp, &p_ver, &p_man };

    rsrc_dir_hdr(out_rsrc, 4u);
    for (uint32_t i = 0; i < 4u; i++) {
        uint32_t l2_off = 48u + i * 24u;
        db_u32(out_rsrc, TYPES[i]);
        db_u32(out_rsrc, 0x80000000u | l2_off);
    }
    for (uint32_t i = 0; i < 4u; i++) {
        uint32_t l3_off = 144u + i * 24u;
        rsrc_dir_hdr(out_rsrc, 1u);
        db_u32(out_rsrc, RES_IDS[i]);
        db_u32(out_rsrc, 0x80000000u | l3_off);
    }
    for (uint32_t i = 0; i < 4u; i++) {
        uint32_t de_off = 240u + i * 16u;
        rsrc_dir_hdr(out_rsrc, 1u);
        db_u32(out_rsrc, 0x0409u); /* en-US */
        db_u32(out_rsrc, de_off);
    }
    size_t de_pos[4];
    for (uint32_t i = 0; i < 4u; i++) {
        de_pos[i] = out_rsrc->len;
        db_zeros(out_rsrc, 16u);
    }
    for (uint32_t i = 0; i < 4u; i++) {
        rsrc_align4(out_rsrc);
        uint32_t data_rva = rsrc_rva + (uint32_t)out_rsrc->len;
        uint32_t data_sz = (uint32_t)payloads[i]->len;
        db_bytes(out_rsrc, payloads[i]->data, payloads[i]->len);
        patch_u32(out_rsrc, de_pos[i] + 0u, data_rva);
        patch_u32(out_rsrc, de_pos[i] + 4u, data_sz);
        patch_u32(out_rsrc, de_pos[i] + 8u, 0u);
        patch_u32(out_rsrc, de_pos[i] + 12u, 0u);
    }
    bool ok = !p_icon.oom && !p_grp.oom && !p_ver.oom && !p_man.oom && !out_rsrc->oom;
    direct_bin_destroy(&p_icon); direct_bin_destroy(&p_grp);
    direct_bin_destroy(&p_ver);  direct_bin_destroy(&p_man);
    return ok;
}
