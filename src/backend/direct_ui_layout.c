#include "direct_internal.h"
#include "../common/ui_theme.h"

uint32_t rgb_to_cref(uint32_t rgb) {
    return ((rgb & 0xFFu) << 16) | (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu);
}

static void ui_push_leaf(DirectUiLayout *ul, const DirectUiLeaf *leaf) {
    if (ul->count == ul->cap) {
        uint32_t nc = ul->cap ? ul->cap * 2u : 16u;
        DirectUiLeaf *g = (DirectUiLeaf *)realloc(ul->leaves, (size_t)nc * sizeof(DirectUiLeaf));
        if (!g) return;
        ul->leaves = g; ul->cap = nc;
    }
    ul->leaves[ul->count++] = *leaf;
}

static int32_t find_ui_event_fn(const IrModule *mod, int32_t wid) {
    for (uint32_t fi = 0; fi < mod->func_count; fi++) {
        if (mod->funcs[fi].is_event && mod->funcs[fi].event_widget_id == wid) return (int32_t)fi;
    }
    return -1;
}

static int32_t ui_layout_node(
    const IrModule *mod,
    DirectUiLayout *ul,
    const CziNode *n,
    int32_t x,
    int32_t y,
    int32_t avail_w
) {
    const CziProp *p;
    int32_t pad = 0, gap = 8, fsize = 14;
    if ((p = czi_find_prop(n->props, n->prop_count, "padding")) && p->kind == CZI_VAL_INT) pad = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "gap")) && p->kind == CZI_VAL_INT) gap = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "size")) && p->kind == CZI_VAL_INT) fsize = (int32_t)p->int_val;

    if (str_eq_cstr(n->kind, "column") || str_eq_cstr(n->kind, "scroll") || str_eq_cstr(n->kind, "card")) {
        if ((p = czi_find_prop(n->props, n->prop_count, "visible")) && p->kind == CZI_VAL_BOOL && !p->bool_val) return 0;
        int32_t cy = y + pad;
        int32_t inner_w = avail_w - pad * 2;
        if (inner_w < 40) inner_w = 40;
        for (size_t i = 0; i < n->child_count; i++) {
            cy += ui_layout_node(mod, ul, n->children[i], x + pad, cy, inner_w);
            if (i + 1u < n->child_count) cy += gap;
        }
        return (cy - y) + pad;
    }
    if (str_eq_cstr(n->kind, "stack") || str_eq_cstr(n->kind, "frame") || str_eq_cstr(n->kind, "drawer")) {
        if ((p = czi_find_prop(n->props, n->prop_count, "visible")) && p->kind == CZI_VAL_BOOL && !p->bool_val) return 0;
        if (str_eq_cstr(n->kind, "drawer")) return 0;
        int32_t inner_w = avail_w - pad * 2;
        if (inner_w < 40) inner_w = 40;
        int32_t max_h = 0;
        for (size_t i = 0; i < n->child_count; i++) {
            int32_t ch = ui_layout_node(mod, ul, n->children[i], x + pad, y + pad, inner_w);
            if (ch > max_h) max_h = ch;
        }
        return max_h + pad * 2;
    }
    if (str_eq_cstr(n->kind, "row") || str_eq_cstr(n->kind, "hscroll")) {
        if ((p = czi_find_prop(n->props, n->prop_count, "visible")) && p->kind == CZI_VAL_BOOL && !p->bool_val) return 0;
        int32_t nch = (int32_t)n->child_count;
        if (nch == 0) return 0;
        int32_t inner_w = avail_w - pad * 2 - gap * (nch - 1);
        int32_t cw = inner_w / nch;
        if (cw < 40) cw = 40;
        int32_t cx = x + pad;
        int32_t max_h = 0;
        for (size_t i = 0; i < n->child_count; i++) {
            int32_t ch = ui_layout_node(mod, ul, n->children[i], cx, y + pad, cw);
            if (ch > max_h) max_h = ch;
            cx += cw + gap;
        }
        return max_h + pad * 2;
    }

    DirectUiLeaf lf;
    memset(&lf, 0, sizeof(lf));
    if (str_eq_cstr(n->kind, "button"))        lf.kind = 4;
    else if (str_eq_cstr(n->kind, "input"))    lf.kind = 5;
    else if (str_eq_cstr(n->kind, "checkbox")) lf.kind = 6;
    else if (str_eq_cstr(n->kind, "progress")) lf.kind = 7;
    else if (str_eq_cstr(n->kind, "slider"))   lf.kind = 8;
    else if (str_eq_cstr(n->kind, "textarea")) lf.kind = 9;
    else if (str_eq_cstr(n->kind, "tab"))      lf.kind = 10;
    else if (str_eq_cstr(n->kind, "list"))     lf.kind = 11;
    else if (str_eq_cstr(n->kind, "table"))    lf.kind = 12;
    else if (str_eq_cstr(n->kind, "spacer"))   lf.kind = 13;
    else if (str_eq_cstr(n->kind, "divider"))  lf.kind = 14;
    else if (str_eq_cstr(n->kind, "spinner"))  lf.kind = 15;
    else if (str_eq_cstr(n->kind, "surface"))  lf.kind = 16;
    else if (str_eq_cstr(n->kind, "canvas"))   lf.kind = 17;
    else if (str_eq_cstr(n->kind, "touch"))    lf.kind = 18;
    else if (str_eq_cstr(n->kind, "webview"))  lf.kind = 19;
    else if (str_eq_cstr(n->kind, "view"))     lf.kind = 20;
    else                                       lf.kind = 3;

    lf.widget_id = n->widget_id;
    lf.x = x; lf.y = y; lf.w = avail_w;
    if (lf.kind == 13) lf.h = 8;
    else if (lf.kind == 14) lf.h = 2;
    else if (lf.kind == 17) lf.h = 10;
    else if (lf.kind == 16 || lf.kind == 19) lf.h = 180;
    else if (lf.kind == 18 || lf.kind == 20) lf.h = 24;
    else if (lf.kind == 15) lf.h = 34;
    else lf.h = (lf.kind == 3) ? (fsize + 10) : (lf.kind == 4 || lf.kind == 5) ? 32 : (lf.kind == 7) ? 22 : (lf.kind == 8 || lf.kind == 10) ? 28 : (lf.kind == 9) ? 68 : (lf.kind == 11) ? 64 : (lf.kind == 12) ? 108 : 24;
    if ((p = czi_find_prop(n->props, n->prop_count, "h")) && p->kind == CZI_VAL_INT && p->int_val > 0) lf.h = (int32_t)p->int_val;
    if (lf.kind != 14 && lf.kind != 13 && lf.kind != 17 && lf.h < 22) lf.h = 22;
    if ((p = czi_find_prop(n->props, n->prop_count, "visible")) && p->kind == CZI_VAL_BOOL && !p->bool_val) return 0;
    lf.rgb = ul->dark ? 0xF8FAFCu : 0x0F172Au;
    lf.colorref = rgb_to_cref(lf.rgb);
    if ((p = czi_find_prop(n->props, n->prop_count, "color")) && p->kind == CZI_VAL_COLOR) {
        lf.rgb = p->color_rgba & 0xFFFFFFu;
        lf.colorref = rgb_to_cref(lf.rgb);
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "checked")) && p->kind == CZI_VAL_BOOL && p->bool_val) {
        lf.flags = 1;
    } else if ((lf.kind == 7 || lf.kind == 8 || lf.kind == 10 || lf.kind == 11 || lf.kind == 12) && (p = czi_find_prop(n->props, n->prop_count, "value")) && p->kind == CZI_VAL_INT) {
        int32_t v = (int32_t)p->int_val;
        lf.flags = (lf.kind == 7 || lf.kind == 8) ? (v < 0 ? 0 : (v > 100 ? 100 : v)) : (v < 0 ? 0 : v);
    } else if (lf.kind == 7 || lf.kind == 8) {
        lf.flags = 50;
    }
    if ((p = czi_find_prop(n->props, n->prop_count, "text")) && p->kind == CZI_VAL_STRING) {
        size_t tl = p->str_val.len < (CZ_UI_TEXT_CAP - 1u) ? p->str_val.len : (CZ_UI_TEXT_CAP - 1u);
        memcpy(lf.text, p->str_val.data, tl);
        lf.text[tl] = '\0';
    }
    if (lf.widget_id >= 0) lf.event_fn_idx = find_ui_event_fn(mod, lf.widget_id);
    else                   lf.event_fn_idx = -1;
    ui_push_leaf(ul, &lf);
    return lf.h;
}

bool build_direct_ui_layout(const IrModule *mod, DirectUiLayout *ul) {
    memset(ul, 0, sizeof(*ul));
    ul->width = 400; ul->height = 260; ul->dark = 1; ul->load_fn_idx = -1; ul->timer_fn_idx = -1; ul->tick_ms = 250;
    if (!mod->ui_doc) return false;
    const CziDecl *win = NULL;
    for (size_t i = 0; i < mod->ui_doc->decl_count; i++) {
        if (!mod->ui_doc->decls[i]->is_component) { win = mod->ui_doc->decls[i]; break; }
    }
    if (!win) return false;
    const CziProp *p;
    StrView title = ((p = czi_find_prop(win->props, win->prop_count, "title")) && p->kind == CZI_VAL_STRING)
        ? p->str_val : win->name;
    size_t tl = title.len < sizeof(ul->title) - 1u ? title.len : sizeof(ul->title) - 1u;
    memcpy(ul->title, title.data, tl); ul->title[tl] = '\0';
    if ((p = czi_find_prop(win->props, win->prop_count, "width")) && p->kind == CZI_VAL_INT) ul->width = (int32_t)p->int_val;
    if ((p = czi_find_prop(win->props, win->prop_count, "height")) && p->kind == CZI_VAL_INT) ul->height = (int32_t)p->int_val;
    if ((p = czi_find_prop(win->props, win->prop_count, "theme")) && str_eq_cstr(p->str_val, "light")) ul->dark = 0;
    if ((p = czi_find_prop(win->props, win->prop_count, "tick")) && p->kind == CZI_VAL_INT && p->int_val >= 16) ul->tick_ms = (int32_t)p->int_val;
    {
        unsigned int wf = CZ_WF_DEFAULT;
        if ((p = czi_find_prop(win->props, win->prop_count, "style")) && (p->kind == CZI_VAL_STRING || p->kind == CZI_VAL_IDENT)) {
            wf = cz_win_flags_from_style(cz_win_style_from_str(p->str_val.data, p->str_val.len));
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "resize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_RESIZE; else wf &= ~CZ_WF_RESIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "minimize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_MINIMIZE; else wf &= ~CZ_WF_MINIMIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "maximize")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_MAXIMIZE; else wf &= ~CZ_WF_MAXIMIZE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "close")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_CLOSE; else wf &= ~CZ_WF_CLOSE;
        }
        if ((p = czi_find_prop(win->props, win->prop_count, "topmost")) && p->kind == CZI_VAL_BOOL) {
            if (p->bool_val) wf |= CZ_WF_TOPMOST; else wf &= ~CZ_WF_TOPMOST;
        }
        ul->win_flags = wf;
    }
    ul->load_fn_idx = find_ui_event_fn(mod, -1);
    ul->timer_fn_idx = find_ui_event_fn(mod, -2);

    int32_t cy = 0;
    int32_t client_w = ul->width - 16;
    if (client_w < 120) client_w = 120;
    for (size_t c = 0; c < win->child_count; c++) {
        cy += ui_layout_node(mod, ul, win->children[c], 0, cy, client_w);
    }
    return true;
}

static void czi_spec_push_escaped(StrBuf *out, const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '\\') strbuf_push_cstr(out, "\\\\");
        else if (ch == '|') strbuf_push_cstr(out, "\\p");
        else if (ch == '\n') strbuf_push_cstr(out, "\\n");
        else if (ch == '\r') strbuf_push_cstr(out, "\\r");
        else strbuf_push_char(out, ch);
    }
}

static bool czi_is_v2_attr(StrView name) {
    static const char *const ATTRS[] = {
        "eid", "bg", "border", "bw", "radius",
        "pad_l", "pad_t", "pad_r", "pad_b", "pad_h", "pad_v",
        "margin", "m_l", "m_t", "m_r", "m_b",
        "w", "h", "min_w", "min_h", "flex", "gravity",
        "visible", "alpha", "scrim", "single_line", "ellipsize",
        "hint", "placeholder", "input_type", "max", "min",
        "scrollbar", "text_align", "items", "url",
        "clickable", "all_caps", "immersive", "keep_screen",
        "orientation", "bg_sel", "stroke"
    };
    for (size_t i = 0; i < sizeof(ATTRS) / sizeof(ATTRS[0]); i++) {
        if (str_eq_cstr(name, ATTRS[i])) return true;
    }
    return false;
}

static void czi_emit_attrs(const CziProp *props, size_t prop_count, int32_t wid, StrView id, StrBuf *out) {
    bool any = (wid >= 0 && id.len > 0);
    if (!any) {
        for (size_t i = 0; i < prop_count; i++) {
            if (czi_is_v2_attr(props[i].name)) { any = true; break; }
        }
    }
    if (!any) return;
    strbuf_push_cstr(out, "A");
    if (wid >= 0) strbuf_push_fmt(out, "|wid=%d", (int)wid);
    if (id.len > 0) {
        strbuf_push_cstr(out, "|id=");
        czi_spec_push_escaped(out, id.data, id.len);
    }
    for (size_t i = 0; i < prop_count; i++) {
        const CziProp *pr = &props[i];
        if (!czi_is_v2_attr(pr->name)) continue;
        const char *k = pr->name.data;
        size_t kl = pr->name.len;
        if (str_eq_cstr(pr->name, "placeholder")) { k = "hint"; kl = 4; }
        if (str_eq_cstr(pr->name, "stroke")) { k = "border"; kl = 6; }
        strbuf_push_char(out, '|');
        strbuf_push_bytes(out, k, kl);
        strbuf_push_char(out, '=');
        switch (pr->kind) {
            case CZI_VAL_STRING:
            case CZI_VAL_IDENT:
                czi_spec_push_escaped(out, pr->str_val.data, pr->str_val.len);
                break;
            case CZI_VAL_INT:
                strbuf_push_fmt(out, "%lld", (long long)pr->int_val);
                break;
            case CZI_VAL_FLOAT:
                strbuf_push_fmt(out, "%g", pr->float_val);
                break;
            case CZI_VAL_BOOL:
                strbuf_push_char(out, pr->bool_val ? '1' : '0');
                break;
            case CZI_VAL_COLOR:
                strbuf_push_fmt(out, "%08X", (unsigned)pr->color_rgba);
                break;
        }
    }
    strbuf_push_char(out, '\n');
}

static void czi_spec_walk_node(const CziNode *n, const DirectUiLayout *ul, StrBuf *out) {
    const CziProp *p;
    int32_t pad = 0, gap = 8, fsize = 14, bold = 0;
    if ((p = czi_find_prop(n->props, n->prop_count, "padding")) && p->kind == CZI_VAL_INT) pad = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "gap")) && p->kind == CZI_VAL_INT) gap = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "size")) && p->kind == CZI_VAL_INT) fsize = (int32_t)p->int_val;
    if ((p = czi_find_prop(n->props, n->prop_count, "bold")) && p->kind == CZI_VAL_BOOL && p->bool_val) bold = 1;
    if ((p = czi_find_prop(n->props, n->prop_count, "weight")) &&
        (p->kind == CZI_VAL_IDENT || p->kind == CZI_VAL_STRING) &&
        str_eq_cstr(p->str_val, "bold")) bold = 1;

    char ctag = 0;
    if (str_eq_cstr(n->kind, "column"))       ctag = 'C';
    else if (str_eq_cstr(n->kind, "row"))     ctag = 'R';
    else if (str_eq_cstr(n->kind, "stack") || str_eq_cstr(n->kind, "frame")) ctag = 'S';
    else if (str_eq_cstr(n->kind, "scroll"))  ctag = 'V';
    else if (str_eq_cstr(n->kind, "hscroll")) ctag = 'H';
    else if (str_eq_cstr(n->kind, "card"))    ctag = 'K';
    else if (str_eq_cstr(n->kind, "drawer"))  ctag = 'D';
    if (ctag != 0) {
        strbuf_push_fmt(out, "%c|%d|%d\n", ctag, (int)pad, (int)gap);
        czi_emit_attrs(n->props, n->prop_count, n->widget_id, n->id, out);
        for (size_t i = 0; i < n->child_count; i++) czi_spec_walk_node(n->children[i], ul, out);
        strbuf_push_cstr(out, "E\n");
        return;
    }

    int32_t kind = 3;
    if (str_eq_cstr(n->kind, "button"))        kind = 4;
    else if (str_eq_cstr(n->kind, "input"))    kind = 5;
    else if (str_eq_cstr(n->kind, "checkbox")) kind = 6;
    else if (str_eq_cstr(n->kind, "progress")) kind = 7;
    else if (str_eq_cstr(n->kind, "slider"))   kind = 8;
    else if (str_eq_cstr(n->kind, "textarea")) kind = 9;
    else if (str_eq_cstr(n->kind, "tab"))      kind = 10;
    else if (str_eq_cstr(n->kind, "list"))     kind = 11;
    else if (str_eq_cstr(n->kind, "table"))    kind = 12;
    else if (str_eq_cstr(n->kind, "spacer"))   kind = 13;
    else if (str_eq_cstr(n->kind, "divider"))  kind = 14;
    else if (str_eq_cstr(n->kind, "spinner"))  kind = 15;
    else if (str_eq_cstr(n->kind, "surface"))  kind = 16;
    else if (str_eq_cstr(n->kind, "canvas"))   kind = 17;
    else if (str_eq_cstr(n->kind, "touch"))    kind = 18;
    else if (str_eq_cstr(n->kind, "webview"))  kind = 19;
    else if (str_eq_cstr(n->kind, "view"))     kind = 20;

    uint32_t rgb = ul->dark ? CZ_UI_FG_DARK : CZ_UI_FG_LIGHT;
    if ((p = czi_find_prop(n->props, n->prop_count, "color")) && p->kind == CZI_VAL_COLOR) {
        rgb = p->color_rgba & 0xFFFFFFu;
    }
    int32_t flags = 0;
    if ((p = czi_find_prop(n->props, n->prop_count, "checked")) && p->kind == CZI_VAL_BOOL && p->bool_val) {
        flags = 1;
    } else if ((kind == 7 || kind == 8 || kind == 10 || kind == 11 || kind == 12 || kind == 15) &&
               (p = czi_find_prop(n->props, n->prop_count, "value")) && p->kind == CZI_VAL_INT) {
        int32_t v = (int32_t)p->int_val;
        int32_t mx = 100;
        const CziProp *mp = czi_find_prop(n->props, n->prop_count, "max");
        if (mp && mp->kind == CZI_VAL_INT && mp->int_val > 0) mx = (int32_t)mp->int_val;
        flags = (kind == 7 || kind == 8) ? (v < 0 ? 0 : (v > mx ? mx : v)) : (v < 0 ? 0 : v);
    } else if (kind == 7 || kind == 8) {
        flags = 0;
    }
    const char *text = "";
    size_t tlen = 0;
    if ((p = czi_find_prop(n->props, n->prop_count, "text")) && p->kind == CZI_VAL_STRING) {
        text = p->str_val.data;
        tlen = p->str_val.len < (CZ_UI_TEXT_CAP - 1u) ? p->str_val.len : (CZ_UI_TEXT_CAP - 1u);
    } else if (kind == 15 && (p = czi_find_prop(n->props, n->prop_count, "items")) && p->kind == CZI_VAL_STRING) {
        text = p->str_val.data;
        tlen = p->str_val.len < (CZ_UI_TEXT_CAP - 1u) ? p->str_val.len : (CZ_UI_TEXT_CAP - 1u);
    }
    strbuf_push_fmt(out, "L|%d|%d|%d|%06X|%d|%d|", (int)kind, (int)n->widget_id, (int)flags, (unsigned)rgb, (int)fsize, (int)bold);
    czi_spec_push_escaped(out, text, tlen);
    strbuf_push_char(out, '\n');
    czi_emit_attrs(n->props, n->prop_count, n->widget_id, n->id, out);
}

bool build_czi_tree_spec(const IrModule *mod, const DirectUiLayout *ul, StrBuf *out) {
    strbuf_init(out);
    if (!mod || !mod->ui_doc || !ul) return false;
    const CziDecl *win = NULL;
    for (size_t i = 0; i < mod->ui_doc->decl_count; i++) {
        if (!mod->ui_doc->decls[i]->is_component) { win = mod->ui_doc->decls[i]; break; }
    }
    if (!win) return false;
    strbuf_push_cstr(out, "W|");
    czi_spec_push_escaped(out, ul->title, strlen(ul->title));
    strbuf_push_fmt(out, "|%d|%d|%d|%d\n", (int)ul->dark, (int)ul->tick_ms, (int)ul->width, (int)ul->height);
    czi_emit_attrs(win->props, win->prop_count, -1, str_view("", 0), out);
    for (size_t c = 0; c < win->child_count; c++) {
        czi_spec_walk_node(win->children[c], ul, out);
    }
    return true;
}

static void html_push_escaped(StrBuf *out, const char *s) {
    for (const char *p = s; p && *p; p++) {
        if (*p == '&') strbuf_push_cstr(out, "&amp;");
        else if (*p == '<') strbuf_push_cstr(out, "&lt;");
        else if (*p == '>') strbuf_push_cstr(out, "&gt;");
        else if (*p == '"') strbuf_push_cstr(out, "&quot;");
        else strbuf_push_char(out, *p);
    }
}

static void js_push_quoted(StrBuf *out, const char *s, size_t len) {
    strbuf_push_char(out, '"');
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\\') strbuf_push_cstr(out, "\\\\");
        else if (c == '"') strbuf_push_cstr(out, "\\\"");
        else if (c == '\n') strbuf_push_cstr(out, "\\n");
        else if (c == '\r') strbuf_push_cstr(out, "\\r");
        else if (c == '\t') strbuf_push_cstr(out, "\\t");
        else if (c == '/' && i > 0 && s[i - 1u] == '<') strbuf_push_cstr(out, "\\/");
        else if (c < 0x20u) strbuf_push_fmt(out, "\\u%04x", (unsigned)c);
        else strbuf_push_char(out, (char)c);
    }
    strbuf_push_char(out, '"');
}

bool build_czi_html_app(const IrModule *mod, const DirectUiLayout *ul, const char *wasm_basename, StrBuf *html_out) {
    strbuf_init(html_out);
    if (!mod || !ul) return false;
    StrBuf spec;
    if (!build_czi_tree_spec(mod, ul, &spec)) { strbuf_destroy(&spec); return false; }
    const char *wname = (wasm_basename && wasm_basename[0]) ? wasm_basename : "app.wasm";
    uint32_t bg = ul->dark ? CZ_UI_BG_DARK : CZ_UI_BG_LIGHT;
    uint32_t fg = ul->dark ? CZ_UI_FG_DARK : CZ_UI_FG_LIGHT;
    uint32_t card = ul->dark ? CZ_UI_BTN_BG_DARK : CZ_UI_BTN_BG_LIGHT;
    uint32_t hv = ul->dark ? CZ_UI_BTN_HV_DARK : CZ_UI_BTN_HV_LIGHT;
    uint32_t inp = ul->dark ? CZ_UI_INP_BG_DARK : CZ_UI_INP_BG_LIGHT;
    uint32_t brd = ul->dark ? CZ_UI_BORDER_DARK : CZ_UI_BORDER_LIGHT;
    uint32_t acc = CZ_UI_ACCENT;
    uint32_t muted = ul->dark ? 0x94A3B8u : 0x475569u;

    strbuf_push_cstr(html_out, "<!doctype html><html lang=\"id\"><head><meta charset=\"utf-8\">"
                               "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                               "<title>");
    html_push_escaped(html_out, ul->title[0] ? ul->title : "Cz App");
    strbuf_push_fmt(html_out,
        "</title><style>"
        ":root{--bg:#%06X;--fg:#%06X;--card:#%06X;--hv:#%06X;--inp:#%06X;--brd:#%06X;--acc:#%06X;--mut:#%06X;}"
        "*{box-sizing:border-box}html,body{margin:0;padding:0;min-height:100%%;background:var(--bg);color:var(--fg);"
        "font-family:system-ui,-apple-system,Segoe UI,Roboto,sans-serif;}"
        "body{display:flex;justify-content:center;align-items:flex-start;padding:16px;}"
        "#app{width:100%%;max-width:%dpx;display:flex;flex-direction:column;}"
        ".cz-col{display:flex;flex-direction:column;width:100%%;}"
        ".cz-row{display:flex;flex-direction:row;width:100%%;align-items:center;flex-wrap:wrap;}"
        ".cz-row>*{flex:1 1 0;min-width:40px;}"
        ".cz-stack{position:relative;width:100%%;min-height:120px;overflow:hidden;}"
        ".cz-stack>*{position:absolute;inset:0;}"
        ".cz-scroll{display:flex;flex-direction:column;width:100%%;overflow-y:auto;}"
        ".cz-hscroll{display:flex;flex-direction:row;width:100%%;overflow-x:auto;align-items:center;flex-wrap:nowrap;}"
        ".cz-hscroll>*{flex:0 0 auto;}"
        ".cz-card{display:flex;flex-direction:column;width:100%%;background:var(--card);border:1px solid var(--brd);border-radius:10px;padding:10px;}"
        ".cz-drawer{position:absolute;top:0;right:0;bottom:0;width:280px;max-width:85%%;display:flex;flex-direction:column;background:rgba(16,19,24,.94);padding:12px;overflow-y:auto;z-index:20;}"
        ".cz-div{width:100%%;height:1px;background:var(--brd);flex:0 0 auto;}"
        ".cz-surf{width:100%%;min-height:160px;background:#000;border-radius:6px;display:flex;align-items:center;justify-content:center;color:var(--mut);font-size:12px;}"
        ".cz-web{width:100%%;min-height:220px;border:1px solid var(--brd);border-radius:6px;background:#fff;}"
        ".cz-sel{width:100%%;background:var(--inp);color:var(--fg);border:1px solid var(--brd);border-radius:%dpx;padding:7px 10px;font:inherit;font-size:14px;}"
        ".cz-lbl{line-height:1.35;white-space:pre-wrap;word-break:break-word;}"
        ".cz-btn{background:var(--card);color:var(--fg);border:1px solid var(--brd);border-radius:%dpx;"
        "padding:8px 12px;font-size:14px;cursor:pointer;min-height:36px;transition:background .12s;}"
        ".cz-btn:hover{background:var(--hv);}.cz-btn:active{transform:translateY(1px);}"
        ".cz-inp,.cz-ta{width:100%%;background:var(--inp);color:var(--fg);border:1px solid var(--brd);"
        "border-radius:%dpx;padding:7px 10px;font:inherit;font-size:14px;outline:none;}"
        ".cz-inp:focus,.cz-ta:focus{border-color:var(--acc);}"
        ".cz-ta{min-height:84px;resize:vertical;}"
        ".cz-chk{display:flex;align-items:center;gap:8px;cursor:pointer;user-select:none;font-size:14px;}"
        ".cz-chk input{width:18px;height:18px;accent-color:var(--acc);}"
        ".cz-prog{width:100%%;height:16px;background:var(--inp);border:1px solid var(--brd);border-radius:%dpx;overflow:hidden;}"
        ".cz-prog-fill{height:100%%;background:var(--acc);width:0%%;transition:width .12s;}"
        ".cz-sld{width:100%%;accent-color:var(--acc);}"
        ".cz-tabs{display:flex;gap:4px;background:var(--inp);padding:4px;border-radius:%dpx;border:1px solid var(--brd);}"
        ".cz-tab{flex:1;background:transparent;color:var(--fg);border:none;border-radius:%dpx;padding:6px 10px;cursor:pointer;font-size:13px;}"
        ".cz-tab.active{background:var(--acc);color:#fff;font-weight:600;}"
        ".cz-list{display:flex;flex-direction:column;border:1px solid var(--brd);border-radius:%dpx;background:var(--inp);overflow:hidden;}"
        ".cz-list-row{padding:8px 10px;cursor:pointer;border-bottom:1px solid rgba(148,163,184,.2);font-size:14px;}"
        ".cz-list-row:last-child{border-bottom:none;}.cz-list-row.active{background:var(--acc);color:#fff;}"
        ".cz-tbl-wrap{overflow:auto;border:1px solid var(--brd);border-radius:%dpx;background:var(--inp);}"
        ".cz-tbl{width:100%%;border-collapse:collapse;font-size:13px;}"
        ".cz-tbl th,.cz-tbl td{padding:6px 8px;border-bottom:1px solid rgba(148,163,184,.25);text-align:left;}"
        ".cz-tbl th{background:var(--card);font-weight:600;}"
        "#status{margin-top:8px;font-size:12px;color:var(--mut);}"
        "</style></head><body><div id=\"app\"></div><script>\n",
        (unsigned)bg, (unsigned)fg, (unsigned)card, (unsigned)hv, (unsigned)inp, (unsigned)brd, (unsigned)acc, (unsigned)muted,
        (int)(ul->width > 200 ? ul->width : 480),
        CZ_UI_RADIUS_INPUT, CZ_UI_RADIUS_BTN, CZ_UI_RADIUS_INPUT, CZ_UI_RADIUS_PROG, CZ_UI_RADIUS_BTN,
        CZ_UI_RADIUS_CHECK, CZ_UI_RADIUS_AREA, CZ_UI_RADIUS_AREA);

    strbuf_push_cstr(html_out, "const CZ_SPEC = ");
    js_push_quoted(html_out, spec.data ? spec.data : "", spec.len);
    strbuf_push_cstr(html_out, ";\nconst CZ_WASM = ");
    js_push_quoted(html_out, wname, strlen(wname));
    strbuf_push_fmt(html_out, ";\nconst CZ_HAS_TIMER = %s;\n", (ul->timer_fn_idx >= 0) ? "true" : "false");
    strbuf_destroy(&spec);

    strbuf_push_cstr(html_out,
        "const dec=new TextDecoder(),enc=new TextEncoder();\n"
        "const unesc=s=>s.replace(/\\\\([\\\\pnr])/g,(_,c)=>c==='p'?'|':c==='n'?'\\n':c==='r'?'\\r':'\\\\');\n"
        "const state=new Map(),views=new Map(),dirty=new Set();\n"
        "let meta={title:'Cz App',dark:1,tick:250,w:400,h:260},exp=null,mem=null,updating=false;\n"
        "const app=document.getElementById('app');\n"
        "function hexToCss(h){if(!h||h.length!==8)return'#'+(h||'000000');const a=parseInt(h.slice(0,2),16)/255,r=parseInt(h.slice(2,4),16),g=parseInt(h.slice(4,6),16),b=parseInt(h.slice(6,8),16);return a>=0.999?'#'+h.slice(2):`rgba(${r},${g},${b},${a.toFixed(3)})`;}\n"
        "function applyAttrs(el,a,isStackChild){\n"
        "  if(!el||!a)return;\n"
        "  if(a.bg)el.style.background=hexToCss(a.bg);\n"
        "  if(a.border)el.style.border=`${a.bw||1}px solid ${hexToCss(a.border)}`;\n"
        "  if(a.radius!==undefined)el.style.borderRadius=a.radius+'px';\n"
        "  if(a.pad_l!==undefined)el.style.paddingLeft=a.pad_l+'px';\n"
        "  if(a.pad_t!==undefined)el.style.paddingTop=a.pad_t+'px';\n"
        "  if(a.pad_r!==undefined)el.style.paddingRight=a.pad_r+'px';\n"
        "  if(a.pad_b!==undefined)el.style.paddingBottom=a.pad_b+'px';\n"
        "  if(a.pad_h!==undefined){el.style.paddingLeft=a.pad_h+'px';el.style.paddingRight=a.pad_h+'px';}\n"
        "  if(a.pad_v!==undefined){el.style.paddingTop=a.pad_v+'px';el.style.paddingBottom=a.pad_v+'px';}\n"
        "  if(a.margin!==undefined)el.style.margin=a.margin+'px';\n"
        "  if(a.m_l!==undefined)el.style.marginLeft=a.m_l+'px';\n"
        "  if(a.m_t!==undefined)el.style.marginTop=a.m_t+'px';\n"
        "  if(a.m_r!==undefined)el.style.marginRight=a.m_r+'px';\n"
        "  if(a.m_b!==undefined)el.style.marginBottom=a.m_b+'px';\n"
        "  if(a.w==='match')el.style.width='100%';else if(a.w==='wrap')el.style.width='auto';else if(+a.w>0)el.style.width=a.w+'px';\n"
        "  if(a.h==='match')el.style.height='100%';else if(a.h==='wrap')el.style.height='auto';else if(+a.h>0)el.style.height=a.h+'px';\n"
        "  if(a.flex!==undefined)el.style.flex=`${+a.flex} 1 0`;\n"
        "  if(a.alpha!==undefined)el.style.opacity=a.alpha;\n"
        "  if(a.visible==='0')el.style.display='none';\n"
        "  if(a.scrim==='top')el.style.background='linear-gradient(to bottom,rgba(0,0,0,.78),rgba(0,0,0,0))';\n"
        "  if(a.scrim==='bottom')el.style.background='linear-gradient(to top,rgba(0,0,0,.85),rgba(0,0,0,0))';\n"
        "  if(a.single_line==='1'){el.style.whiteSpace='nowrap';el.style.overflow='hidden';}\n"
        "  if(a.ellipsize)el.style.textOverflow='ellipsis';\n"
        "  if(a.hint&&'placeholder'in el)el.placeholder=a.hint;\n"
        "  if(a.max&&el.tagName==='INPUT'&&el.type==='range')el.max=a.max;\n"
        "  if(a.text_align)el.style.textAlign=a.text_align;\n"
        "  if(isStackChild&&a.gravity){\n"
        "    const g=a.gravity;el.style.inset='auto';\n"
        "    if(g.includes('fill')){el.style.inset='0';}\n"
        "    else{el.style.top=g.includes('top')?'0':g.includes('bottom')?'auto':'50%';\n"
        "         el.style.bottom=g.includes('bottom')?'0':'auto';\n"
        "         el.style.left=g.includes('start')?'0':g.includes('end')?'auto':'0';\n"
        "         el.style.right=g.includes('end')?'0':g.includes('start')?'auto':'0';}\n"
        "  }\n"
        "}\n");
    strbuf_push_cstr(html_out,
        "function renderTree(){\n"
        "  app.innerHTML='';views.clear();state.clear();\n"
        "  const stack=[app],clsMap={C:'cz-col',R:'cz-row',S:'cz-stack',V:'cz-scroll',H:'cz-hscroll',K:'cz-card',D:'cz-drawer'};\n"
        "  let lastEl=null;\n"
        "  for(const raw of CZ_SPEC.split('\\n')){\n"
        "    if(!raw)continue;const p=raw.split('|'),tag=p[0];\n"
        "    if(tag==='W'){meta={title:unesc(p[1]||''),dark:+p[2],tick:+p[3]||250,w:+p[4]||400,h:+p[5]||260};document.title=meta.title;lastEl=app;continue;}\n"
        "    if(tag==='A'){const a={};for(let i=1;i<p.length;i++){const eq=p[i].indexOf('=');if(eq>0)a[p[i].slice(0,eq)]=unesc(p[i].slice(eq+1));}applyAttrs(lastEl,a,lastEl&&lastEl.parentElement&&lastEl.parentElement.classList.contains('cz-stack'));continue;}\n"
        "    if(clsMap[tag]){const d=document.createElement('div');d.className=clsMap[tag];"
        "if(+p[1])d.style.padding=(+p[1])+'px';d.style.gap=(+p[2]||0)+'px';stack[stack.length-1].appendChild(d);stack.push(d);lastEl=d;continue;}\n"
        "    if(tag==='E'){if(stack.length>1)stack.pop();lastEl=stack[stack.length-1];continue;}\n"
        "    if(tag!=='L')continue;\n"
        "    const kind=+p[1],wid=+p[2],val=+p[3]||0,rgb='#'+(p[4]||'F8FAFC'),fsize=+p[5]||14,bold=+p[6]||0,text=unesc(p.slice(7).join('|'));\n"
        "    const st={kind,val,text};if(wid>=0)state.set(wid,st);\n"
        "    let el=null;\n"
        "    if(kind===3){el=document.createElement('div');el.className='cz-lbl';el.style.color=rgb;el.style.fontSize=fsize+'px';if(bold)el.style.fontWeight='700';el.textContent=text;}\n"
        "    else if(kind===4){el=document.createElement('button');el.className='cz-btn';el.textContent=text;el.onclick=()=>fire(wid,0,st.text);}\n"
        "    else if(kind===5){el=document.createElement('input');el.type='text';el.className='cz-inp';el.value=text;el.oninput=()=>{if(!updating)fire(wid,0,el.value);};}\n"
        "    else if(kind===6){el=document.createElement('label');el.className='cz-chk';const cb=document.createElement('input');cb.type='checkbox';cb.checked=val!==0;"
        "const sp=document.createElement('span');sp.textContent=text;cb.onchange=()=>{if(!updating)fire(wid,cb.checked?1:0,st.text);};el.append(cb,sp);el._cb=cb;el._sp=sp;}\n"
        "    else if(kind===7){el=document.createElement('div');el.className='cz-prog';const f=document.createElement('div');f.className='cz-prog-fill';f.style.width=Math.max(0,Math.min(100,val))+'%';el.appendChild(f);el._fill=f;}\n"
        "    else if(kind===8){el=document.createElement('input');el.type='range';el.min='0';el.max='100';el.className='cz-sld';el.value=String(val);el.oninput=()=>{if(!updating)fire(wid,+el.value,st.text);};}\n"
        "    else if(kind===9){el=document.createElement('textarea');el.className='cz-ta';el.value=text;el.oninput=()=>{if(!updating)fire(wid,0,el.value);};}\n"
        "    else if(kind===10){el=document.createElement('div');el.className='cz-tabs';rebuildTabs(el,wid,st);}\n"
        "    else if(kind===11){el=document.createElement('div');el.className='cz-list';rebuildList(el,wid,st);}\n"
        "    else if(kind===12){el=document.createElement('div');el.className='cz-tbl-wrap';rebuildTable(el,st);}\n"
        "    else if(kind===13){el=document.createElement('div');el.style.flex='1 1 auto';}\n"
        "    else if(kind===14){el=document.createElement('div');el.className='cz-div';}\n"
        "    else if(kind===15){el=document.createElement('select');el.className='cz-sel';text.split('\\n').forEach((it,i)=>{const o=document.createElement('option');o.value=i;o.textContent=it;if(i===val)o.selected=true;el.appendChild(o);});el.onchange=()=>{if(!updating)fire(wid,+el.value,st.text);};}\n"
        "    else if(kind===16){el=document.createElement('div');el.className='cz-surf';el.textContent='Video Surface';}\n"
        "    else if(kind===17){el=document.createElement('canvas');el.style.width='100%';el.style.height='8px';}\n"
        "    else if(kind===18){el=document.createElement('div');el.style.background='transparent';}\n"
        "    else if(kind===19){el=document.createElement('iframe');el.className='cz-web';el.src='about:blank';}\n"
        "    else if(kind===20){el=document.createElement('div');}\n"
        "  if(el){stack[stack.length-1].appendChild(el);if(wid>=0)views.set(wid,el);lastEl=el;}\n"
        "  }\n"
        "}\n");
    strbuf_push_cstr(html_out,
        "function rebuildTabs(el,wid,st){el.innerHTML='';st.text.split(/[|\\n]/).forEach((lbl,i)=>{const b=document.createElement('button');b.className='cz-tab'+(i===st.val?' active':'');b.textContent=lbl;b.onclick=()=>fire(wid,i,st.text);el.appendChild(b);});}\n"
        "function rebuildList(el,wid,st){el.innerHTML='';st.text.split(/[|\\n]/).forEach((lbl,i)=>{const r=document.createElement('div');r.className='cz-list-row'+(i===st.val?' active':'');r.textContent=lbl;r.onclick=()=>fire(wid,i,st.text);el.appendChild(r);});}\n"
        "function rebuildTable(el,st){el.innerHTML='';const t=document.createElement('table');t.className='cz-tbl';st.text.split('\\n').forEach((row,ri)=>{const tr=document.createElement('tr');row.split('|').forEach(cell=>{const c=document.createElement(ri===0?'th':'td');c.textContent=cell;tr.appendChild(c);});t.appendChild(tr);});el.appendChild(t);}\n"
        "function syncWidget(wid){\n"
        "  const st=state.get(wid),el=views.get(wid);if(!st||!el)return;\n"
        "  updating=true;\n"
        "  if(st.kind===3||st.kind===4)el.textContent=st.text;\n"
        "  else if(st.kind===5||st.kind===9){if(el.value!==st.text)el.value=st.text;}\n"
        "  else if(st.kind===6){el._cb.checked=st.val!==0;el._sp.textContent=st.text;}\n"
        "  else if(st.kind===7){el._fill.style.width=Math.max(0,Math.min(100,st.val))+'%';}\n"
        "  else if(st.kind===8){el.value=String(Math.max(0,Math.min(100,st.val)));}\n"
        "  else if(st.kind===10)rebuildTabs(el,wid,st);\n"
        "  else if(st.kind===11)rebuildList(el,wid,st);\n"
        "  else if(st.kind===12)rebuildTable(el,st);\n"
        "  updating=false;\n"
        "}\n"
        "function syncDirty(){if(!dirty.size)return;const ids=[...dirty];dirty.clear();ids.forEach(syncWidget);}\n"
        "function fire(wid,val,text){\n"
        "  const st=state.get(wid);if(st){st.val=val|0;if(typeof text==='string')st.text=text;dirty.add(wid);}\n"
        "  if(exp&&exp.cz_czi_event)exp.cz_czi_event(wid|0);\n"
        "  syncDirty();\n"
        "}\n"
        "const imports={cz_ui:{\n"
        "  set_text(wid,ptr,len){const st=state.get(wid|0);if(!st||!mem)return;st.text=dec.decode(new Uint8Array(mem.buffer,ptr>>>0,len>>>0));dirty.add(wid|0);},\n"
        "  get_text(wid,dst,cap){const st=state.get(wid|0);if(!st||!mem)return 0;const bytes=enc.encode(st.text);const n=Math.min(bytes.length,cap>>>0);new Uint8Array(mem.buffer,dst>>>0,n).set(bytes.subarray(0,n));return n;},\n"
        "  set_value(wid,val){const st=state.get(wid|0);if(!st)return;st.val=val|0;dirty.add(wid|0);},\n"
        "  get_value(wid){const st=state.get(wid|0);return st?(st.val|0):0;},\n"
        "  mark_dirty(wid){dirty.add(wid|0);}\n"
        "}};\n"
        "renderTree();\n"
        "fetch(CZ_WASM).then(r=>r.arrayBuffer()).then(b=>WebAssembly.instantiate(b,imports)).then(res=>{\n"
        "  exp=res.instance.exports;mem=exp.memory;\n"
        "  if(exp.cz_czi_load)exp.cz_czi_load();\n"
        "  syncDirty();\n"
        "  if(CZ_HAS_TIMER&&exp.cz_czi_tick&&meta.tick>=16)setInterval(()=>{exp.cz_czi_tick();syncDirty();},meta.tick);\n"
        "}).catch(err=>{const s=document.createElement('div');s.id='status';s.textContent='WASM load info: '+err;app.appendChild(s);});\n"
        "</script></body></html>\n"
    );
    return html_out->len > 0;
}

bool direct_emit_wasm32_czi_html(const IrModule *mod, const char *wasm_basename, StrBuf *html_out) {
    DirectUiLayout ul;
    bool ok = false;
    if (build_direct_ui_layout(mod, &ul)) {
        ok = build_czi_html_app(mod, &ul, wasm_basename, html_out);
    }
    free(ul.leaves);
    return ok;
}

