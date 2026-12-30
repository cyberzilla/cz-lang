#ifndef CZ_BACKEND_DIRECT_RSRC_H
#define CZ_BACKEND_DIRECT_RSRC_H

#include "direct_emit.h"
#include "../ir/ir.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Shared PE32/PE32+ .rsrc resource builder (zero external tools / zero rc.exe):
 *   - RT_ICON (3)        : 32x32 32bpp ARGB DIB bitmap (Cz-lang sapphire rounded badge + "CZ" glyph)
 *   - RT_GROUP_ICON (14) : GRPICONDIR referencing icon id 1
 *   - RT_VERSION (16)    : VS_VERSIONINFO (ProductName, FileDescription, FileVersion, CompanyName)
 *   - RT_MANIFEST (24)   : UAC asInvoker + Common Controls v6 + PerMonitorV2 DPI + Win7-11 compatibility
 *
 * Also exposes the same 32x32 ARGB pixel generator for Linux X11 `_NET_WM_ICON`
 * and optional `.desktop` metadata helper.
 */

void cz_icon_fill_argb32(uint32_t out[32 * 32]);

bool cz_ico_validate_file(const char *path);

bool cz_pe_build_rsrc(
    const IrModule *mod,
    bool is_gui,
    uint32_t rsrc_rva,
    DirectBin *out_rsrc
);

#endif /* CZ_BACKEND_DIRECT_RSRC_H */
