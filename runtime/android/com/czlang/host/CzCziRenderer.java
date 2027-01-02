package com.czlang.host;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.WebView;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Space;
import android.widget.Spinner;
import android.widget.TableLayout;
import android.widget.TableRow;
import android.widget.TextView;
import java.util.ArrayDeque;
import java.util.Deque;
import java.util.HashMap;
import java.util.Map;

/**
 * Universal .czi v2 layout renderer shared by CzCziActivity (pure .czi APKs)
 * and CzActivity (hybrid native apps like CzDM and czPlayer).
 * Zero app-specific logic, strings, or IDs.
 */
public final class CzCziRenderer {
    public static final int BG_DARK  = 0xFF0F172A;
    public static final int FG_DARK  = 0xFFF8FAFC;
    public static final int BTN_DARK = 0xFF1E293B;
    public static final int INP_DARK = 0xFF0B1120;
    public static final int BRD_DARK = 0xFF475569;

    public static final int BG_LIGHT  = 0xFFF8FAFC;
    public static final int FG_LIGHT  = 0xFF0F172A;
    public static final int BTN_LIGHT = 0xFFE2E8F0;
    public static final int INP_LIGHT = 0xFFFFFFFF;
    public static final int BRD_LIGHT = 0xFF94A3B8;

    public static final int ACCENT = 0xFF2563EB;

    public static final class WidgetRef {
        public int kind;
        public int wid;
        public int eid;
        public int val;
        public String text;
        public View view;
    }

    public interface Callbacks {
        void onClick(int wid, int eid, String text);
        void onTextChange(int wid, int eid, String text);
        void onCheck(int wid, int eid, boolean checked, String text);
        void onSeek(int wid, int eid, int progress, boolean fromUser, String text);
        void onSelect(int wid, int eid, int index, String text);
        SurfaceView createSurfaceView(int eventId);
        CzTouchFrame createTouchFrame(int eventId);
        void setupWebView(WebView wv, int eventId, String url);
        boolean isUpdating();
    }

    public static final class Result {
        public View root;
        public String title = "Cz App";
        public boolean dark = true;
        public int tickMs = 250;
        public boolean immersive = false;
        public boolean keepScreen = false;
        public int orientation = -1;
        public final Map<Integer, WidgetRef> byWid = new HashMap<>();
        public final Map<String, View> byName = new HashMap<>();
    }

    public static int dp(Activity act, int v) {
        return Math.round(TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP, v, act.getResources().getDisplayMetrics()));
    }

    public static GradientDrawable box(Activity act, int bg, int stroke, int bwDp, int radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(bg);
        if (radiusDp > 0) d.setCornerRadius(dp(act, radiusDp));
        if (stroke != 0 && bwDp > 0) d.setStroke(Math.max(1, dp(act, bwDp)), stroke);
        return d;
    }

    public static GradientDrawable scrimDrawable(boolean top) {
        int[] cols = top
            ? new int[]{0xD9000000, 0x80000000, 0x00000000}
            : new int[]{0x00000000, 0x8C000000, 0xE6000000};
        return new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, cols);
    }

    public static String unesc(String s) {
        if (s == null || s.indexOf('\\') < 0) return s == null ? "" : s;
        StringBuilder sb = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '\\' && i + 1 < s.length()) {
                char n = s.charAt(++i);
                if (n == 'p') sb.append('|');
                else if (n == 'n') sb.append('\n');
                else if (n == 'r') sb.append('\r');
                else sb.append(n);
            } else {
                sb.append(c);
            }
        }
        return sb.toString();
    }

    private static Map<String, String> parseAttrs(String line) {
        Map<String, String> m = new HashMap<>();
        String[] p = line.split("\\|", -1);
        for (int i = 1; i < p.length; i++) {
            int eq = p[i].indexOf('=');
            if (eq > 0) {
                m.put(p[i].substring(0, eq), unesc(p[i].substring(eq + 1)));
            }
        }
        return m;
    }

    public static Result build(Activity act, String spec, boolean wrapInScroll, Callbacks cb) {
        Result res = new Result();
        ViewGroup hostRoot;
        ScrollView outerScroll = null;
        if (wrapInScroll) {
            outerScroll = new ScrollView(act);
            outerScroll.setFillViewport(true);
            LinearLayout inner = new LinearLayout(act);
            inner.setOrientation(LinearLayout.VERTICAL);
            outerScroll.addView(inner, new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
            hostRoot = inner;
            res.root = outerScroll;
        } else {
            FrameLayout fl = new FrameLayout(act);
            hostRoot = fl;
            res.root = fl;
        }

        Deque<ViewGroup> stack = new ArrayDeque<>();
        Deque<Integer> gaps = new ArrayDeque<>();
        Deque<Character> kinds = new ArrayDeque<>();
        stack.push(hostRoot);
        gaps.push(dp(act, 8));
        kinds.push(wrapInScroll ? 'C' : 'S');

        String[] lines = (spec == null ? "" : spec).split("\n");
        for (int i = 0; i < lines.length; i++) {
            String line = lines[i];
            if (line.isEmpty()) continue;
            String[] p = line.split("\\|", -1);
            String tag = p[0];
            Map<String, String> attrs = null;
            if (i + 1 < lines.length && lines[i + 1].startsWith("A|")) {
                attrs = parseAttrs(lines[++i]);
            }

            if ("W".equals(tag)) {
                res.title = p.length > 1 ? unesc(p[1]) : "Cz App";
                res.dark = !(p.length > 2 && "0".equals(p[2]));
                if (p.length > 3) res.tickMs = parseInt(p[3], 250);
                int bg = res.dark ? BG_DARK : BG_LIGHT;
                if (attrs != null) {
                    if (attrs.containsKey("bg")) bg = parseArgb(attrs.get("bg"), bg);
                    if ("1".equals(attrs.get("immersive"))) res.immersive = true;
                    if ("1".equals(attrs.get("keep_screen"))) res.keepScreen = true;
                    if (attrs.containsKey("orientation")) res.orientation = parseOrient(attrs.get("orientation"));
                }
                if (outerScroll != null) outerScroll.setBackgroundColor(bg);
                hostRoot.setBackgroundColor(bg);
                continue;
            }

            if ("E".equals(tag)) {
                if (stack.size() > 1) {
                    stack.pop();
                    gaps.pop();
                    kinds.pop();
                }
                continue;
            }

            if (tag.length() == 1 && "CRSVHKD".indexOf(tag.charAt(0)) >= 0) {
                char ct = tag.charAt(0);
                int pad = p.length > 1 ? parseInt(p[1], 0) : 0;
                int gap = p.length > 2 ? parseInt(p[2], (ct == 'C' || ct == 'R') ? 8 : 0) : 0;
                ViewGroup vg;
                ViewGroup addTarget;
                if (ct == 'S') {
                    FrameLayout fl = new FrameLayout(act);
                    vg = fl; addTarget = fl;
                } else if (ct == 'V') {
                    ScrollView sv = new ScrollView(act);
                    if (attrs != null && "0".equals(attrs.get("scrollbar"))) sv.setVerticalScrollBarEnabled(false);
                    LinearLayout body = new LinearLayout(act);
                    body.setOrientation(LinearLayout.VERTICAL);
                    sv.addView(body, new ViewGroup.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
                    vg = sv; addTarget = body;
                } else if (ct == 'H') {
                    HorizontalScrollView hv = new HorizontalScrollView(act);
                    if (attrs != null && "0".equals(attrs.get("scrollbar"))) hv.setHorizontalScrollBarEnabled(false);
                    LinearLayout body = new LinearLayout(act);
                    body.setOrientation(LinearLayout.HORIZONTAL);
                    body.setGravity(Gravity.CENTER_VERTICAL);
                    hv.addView(body, new ViewGroup.LayoutParams(
                        ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT));
                    vg = hv; addTarget = body;
                } else {
                    LinearLayout ll = new LinearLayout(act);
                    ll.setOrientation(ct == 'R' ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
                    if (ct == 'R') ll.setGravity(Gravity.CENTER_VERTICAL);
                    if (ct == 'K') {
                        int cbg = res.dark ? BTN_DARK : BTN_LIGHT;
                        int cbr = res.dark ? BRD_DARK : BRD_LIGHT;
                        ll.setBackground(box(act, cbg, cbr, 1, 10));
                    } else if (ct == 'D') {
                        ll.setBackgroundColor(0xEE101318);
                        ll.setVisibility(View.GONE);
                    }
                    vg = ll; addTarget = ll;
                }
                applyCommonStyle(act, vg, addTarget, pad, attrs, res, cb, true, ct == 'D');
                registerRefs(res, vg, addTarget, ct, attrs);
                addChild(act, stack.peek(), kinds.peek(), gaps.peek(), vg, attrs, ct, wrapInScroll);
                stack.push(addTarget);
                gaps.push(dp(act, gap));
                kinds.push(ct == 'V' ? 'C' : (ct == 'H' ? 'R' : ct));
                continue;
            }

            if ("L".equals(tag) && p.length >= 8) {
                int kind = parseInt(p[1], 3);
                int wid = parseInt(p[2], -1);
                int flags = parseInt(p[3], 0);
                int rgb = parseRgb(p[4], res.dark ? FG_DARK : FG_LIGHT);
                int fsize = parseInt(p[5], 14);
                boolean bold = parseInt(p[6], 0) != 0;
                StringBuilder tb = new StringBuilder(p[7]);
                for (int k = 8; k < p.length; k++) tb.append('|').append(p[k]);
                String text = unesc(tb.toString());

                WidgetRef ref = new WidgetRef();
                ref.kind = kind;
                ref.wid = wid;
                ref.eid = (attrs != null && attrs.containsKey("eid")) ? parseInt(attrs.get("eid"), wid) : wid;
                ref.val = flags;
                ref.text = text;

                View v = createWidget(act, ref, rgb, fsize, bold, attrs, res.dark, cb);
                ref.view = v;
                applyCommonStyle(act, v, v, 0, attrs, res, cb, false, false);
                if (wid >= 0) res.byWid.put(wid, ref);
                if (attrs != null && attrs.containsKey("id")) res.byName.put(attrs.get("id"), v);
                addChild(act, stack.peek(), kinds.peek(), gaps.peek(), v, attrs, 'L', wrapInScroll);
            }
        }
        return res;
    }

    private static void registerRefs(Result res, View outer, View inner, char ct, Map<String, String> attrs) {
        if (attrs == null) return;
        int wid = attrs.containsKey("wid") ? parseInt(attrs.get("wid"), -1) : -1;
        int eid = attrs.containsKey("eid") ? parseInt(attrs.get("eid"), wid) : wid;
        if (wid >= 0) {
            WidgetRef ref = new WidgetRef();
            ref.kind = (ct == 'V' || ct == 'H') ? 2 : 1;
            ref.wid = wid;
            ref.eid = eid;
            ref.view = outer;
            res.byWid.put(wid, ref);
        }
        if (attrs.containsKey("id")) {
            String nm = attrs.get("id");
            res.byName.put(nm, outer);
            if (inner != outer) res.byName.put(nm + ":body", inner);
        }
    }

    private static void applyCommonStyle(Activity act, View v, View padTarget, int defPadDp,
                                         Map<String, String> a, Result res, Callbacks cb,
                                         boolean isContainer, boolean isDrawer) {
        int pl = dp(act, defPadDp), pt = pl, pr = pl, pb = pl;
        if (a != null) {
            if (a.containsKey("pad_h")) { pl = dp(act, parseInt(a.get("pad_h"), defPadDp)); pr = pl; }
            if (a.containsKey("pad_v")) { pt = dp(act, parseInt(a.get("pad_v"), defPadDp)); pb = pt; }
            if (a.containsKey("pad_l")) pl = dp(act, parseInt(a.get("pad_l"), 0));
            if (a.containsKey("pad_t")) pt = dp(act, parseInt(a.get("pad_t"), 0));
            if (a.containsKey("pad_r")) pr = dp(act, parseInt(a.get("pad_r"), 0));
            if (a.containsKey("pad_b")) pb = dp(act, parseInt(a.get("pad_b"), 0));
            if (a.containsKey("scrim")) {
                v.setBackground(scrimDrawable("top".equals(a.get("scrim"))));
            } else if (a.containsKey("bg") || a.containsKey("border") || a.containsKey("radius")) {
                int bg = a.containsKey("bg") ? parseArgb(a.get("bg"), Color.TRANSPARENT) : Color.TRANSPARENT;
                int br = a.containsKey("border") ? parseArgb(a.get("border"), 0) : 0;
                int bw = a.containsKey("bw") ? parseInt(a.get("bw"), br != 0 ? 1 : 0) : (br != 0 ? 1 : 0);
                int rad = a.containsKey("radius") ? parseInt(a.get("radius"), 0) : 0;
                if (rad == 0 && bw == 0) v.setBackgroundColor(bg);
                else v.setBackground(box(act, bg, br, bw, rad));
            }
            if (a.containsKey("alpha")) {
                try { v.setAlpha(Float.parseFloat(a.get("alpha"))); } catch (Throwable ignored) {}
            }
            if (a.containsKey("visible")) {
                v.setVisibility("0".equals(a.get("visible")) ? View.GONE : View.VISIBLE);
            } else if (isDrawer) {
                v.setVisibility(View.GONE);
            }
            if (a.containsKey("min_w")) {
                int mw = dp(act, parseInt(a.get("min_w"), 0));
                v.setMinimumWidth(mw);
                if (v instanceof TextView) ((TextView) v).setMinWidth(mw);
            }
            if (a.containsKey("min_h")) {
                int mh = dp(act, parseInt(a.get("min_h"), 0));
                v.setMinimumHeight(mh);
                if (v instanceof TextView) ((TextView) v).setMinHeight(mh);
            }
            if ("1".equals(a.get("clickable")) && isContainer) {
                final int wid = a.containsKey("wid") ? parseInt(a.get("wid"), -1) : -1;
                final int eid = a.containsKey("eid") ? parseInt(a.get("eid"), wid) : wid;
                v.setOnClickListener(view -> cb.onClick(wid, eid, ""));
            }
            if (a.containsKey("gravity") && (v instanceof LinearLayout)) {
                String g = a.get("gravity");
                if ("center_v".equals(g) || "center".equals(g)) {
                    ((LinearLayout) v).setGravity(parseGravity(g));
                }
            }
        }
        if (pl != 0 || pt != 0 || pr != 0 || pb != 0) {
            padTarget.setPadding(pl, pt, pr, pb);
        }
    }

    private static void addChild(Activity act, ViewGroup parent, char parentKind, int gapPx,
                                 View child, Map<String, String> a, char childKind, boolean legacyScroll) {
        int w = ViewGroup.LayoutParams.MATCH_PARENT;
        int h = ViewGroup.LayoutParams.WRAP_CONTENT;
        float flex = 0f;
        boolean hasExplicitW = false;
        boolean hasExplicitH = false;
        int grav = -1;
        int ml = 0, mt = 0, mr = 0, mb = 0;

        if (parentKind == 'R') {
            if (a == null || (!a.containsKey("w") && !a.containsKey("flex"))) {
                if (legacyScroll && childKind == 'L') flex = 1f;
                w = (flex > 0f) ? 0 : ViewGroup.LayoutParams.WRAP_CONTENT;
            }
        } else if (parentKind == 'S') {
            h = (childKind == 'S' || childKind == 'D') ? ViewGroup.LayoutParams.MATCH_PARENT : ViewGroup.LayoutParams.WRAP_CONTENT;
        }
        if (childKind == 'D') {
            w = dp(act, 280);
            h = ViewGroup.LayoutParams.MATCH_PARENT;
            grav = Gravity.END;
        }
        if (a != null) {
            if (a.containsKey("w")) { w = parseDim(act, a.get("w")); hasExplicitW = true; }
            if (a.containsKey("h")) { h = parseDim(act, a.get("h")); hasExplicitH = true; }
            if (a.containsKey("flex")) {
                try { flex = Float.parseFloat(a.get("flex")); } catch (Throwable ignored) {}
                if (flex > 0f) {
                    if (parentKind == 'R' && !hasExplicitW) w = 0;
                    else if (parentKind == 'C' && !hasExplicitH) h = 0;
                }
            }
            if (a.containsKey("gravity")) grav = parseGravity(a.get("gravity"));
            if (a.containsKey("margin")) { int mm = dp(act, parseInt(a.get("margin"), 0)); ml = mm; mt = mm; mr = mm; mb = mm; }
            if (a.containsKey("m_l")) ml = dp(act, parseInt(a.get("m_l"), 0));
            if (a.containsKey("m_t")) mt = dp(act, parseInt(a.get("m_t"), 0));
            if (a.containsKey("m_r")) mr = dp(act, parseInt(a.get("m_r"), 0));
            if (a.containsKey("m_b")) mb = dp(act, parseInt(a.get("m_b"), 0));
        }

        if (parent instanceof FrameLayout) {
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(w, h, grav >= 0 ? grav : Gravity.TOP | Gravity.START);
            lp.setMargins(ml, mt, mr, mb);
            parent.addView(child, lp);
        } else if (parent instanceof LinearLayout) {
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(w, h, flex);
            if (parentKind == 'R' && parent.getChildCount() > 0 && ml == 0) ml = gapPx;
            if (parentKind == 'C' && parent.getChildCount() > 0 && mt == 0) mt = gapPx;
            lp.setMargins(ml, mt, mr, mb);
            if (grav >= 0 && parentKind == 'C') lp.gravity = grav;
            parent.addView(child, lp);
        } else {
            parent.addView(child, new ViewGroup.LayoutParams(w, h));
        }
    }

    private static View createWidget(Activity act, final WidgetRef ref, int rgb, int fsize, boolean bold,
                                     Map<String, String> a, boolean dark, final Callbacks cb) {
        int fg = dark ? FG_DARK : FG_LIGHT;
        int btnBg = dark ? BTN_DARK : BTN_LIGHT;
        int inpBg = dark ? INP_DARK : INP_LIGHT;
        int brd = dark ? BRD_DARK : BRD_LIGHT;
        final String hint = (a != null && a.containsKey("hint")) ? a.get("hint") : "";

        switch (ref.kind) {
            case 4: { // button
                Button b = new Button(act);
                boolean allCaps = a != null && "1".equals(a.get("all_caps"));
                b.setAllCaps(allCaps);
                b.setText(ref.text);
                b.setTextColor(rgb);
                b.setTextSize(TypedValue.COMPLEX_UNIT_SP, Math.max(10, fsize));
                if (bold) b.setTypeface(null, Typeface.BOLD);
                b.setBackground(box(act, btnBg, brd, 1, 8));
                if (a == null || (!a.containsKey("min_h") && !a.containsKey("h"))) b.setMinimumHeight(dp(act, 36));
                if (a == null || (!a.containsKey("min_w") && !a.containsKey("w"))) b.setMinimumWidth(0);
                b.setMinWidth(0);
                b.setMinHeight(0);
                b.setGravity(Gravity.CENTER);
                b.setIncludeFontPadding(false);
                boolean fixedW = a != null && parseInt(a.get("w"), 0) > 0;
                boolean fixedH = a != null && parseInt(a.get("h"), 0) > 0;
                b.setPadding(dp(act, fixedW ? 0 : 10), dp(act, fixedH ? 0 : 4), dp(act, fixedW ? 0 : 10), dp(act, fixedH ? 0 : 4));
                b.setOnClickListener(v -> cb.onClick(ref.wid, ref.eid, ref.text));
                return b;
            }
            case 5: { // input
                EditText et = new EditText(act);
                et.setSingleLine(true);
                et.setText(ref.text);
                if (!hint.isEmpty()) et.setHint(hint);
                et.setTextColor(rgb);
                et.setHintTextColor(dark ? 0xFF94A3B8 : 0xFF64748B);
                et.setTextSize(TypedValue.COMPLEX_UNIT_SP, Math.max(11, fsize));
                et.setBackground(box(act, inpBg, brd, 1, 8));
                et.setPadding(dp(act, 10), dp(act, 6), dp(act, 10), dp(act, 6));
                if (a != null && a.containsKey("input_type")) et.setInputType(parseInputType(a.get("input_type")));
                et.addTextChangedListener(new SimpleWatcher() {
                    @Override public void afterTextChanged(Editable s) {
                        if (!cb.isUpdating()) cb.onTextChange(ref.wid, ref.eid, s.toString());
                    }
                });
                return et;
            }
            case 6: { // checkbox
                CheckBox cbv = new CheckBox(act);
                cbv.setText(ref.text);
                cbv.setTextColor(fg);
                cbv.setChecked(ref.val != 0);
                cbv.setOnCheckedChangeListener((bv, checked) -> {
                    if (!cb.isUpdating()) cb.onCheck(ref.wid, ref.eid, checked, ref.text);
                });
                return cbv;
            }
            case 7: { // progress
                ProgressBar pb = new ProgressBar(act, null, android.R.attr.progressBarStyleHorizontal);
                int max = (a != null && a.containsKey("max")) ? Math.max(1, parseInt(a.get("max"), 100)) : 100;
                pb.setMax(max);
                pb.setProgress(Math.max(0, Math.min(max, ref.val)));
                return pb;
            }
            case 8: { // slider / SeekBar
                SeekBar sb = new SeekBar(act);
                int max = (a != null && a.containsKey("max")) ? Math.max(1, parseInt(a.get("max"), 100)) : 100;
                sb.setMax(max);
                sb.setProgress(Math.max(0, Math.min(max, ref.val)));
                sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
                    @Override public void onProgressChanged(SeekBar s, int progress, boolean fromUser) {
                        if (fromUser && !cb.isUpdating()) cb.onSeek(ref.wid, ref.eid, progress, true, ref.text);
                    }
                    @Override public void onStartTrackingTouch(SeekBar s) {}
                    @Override public void onStopTrackingTouch(SeekBar s) {}
                });
                return sb;
            }
            case 9: { // textarea
                EditText ta = new EditText(act);
                ta.setSingleLine(false);
                ta.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
                ta.setMinLines(4);
                ta.setGravity(Gravity.TOP | Gravity.START);
                ta.setText(ref.text);
                if (!hint.isEmpty()) ta.setHint(hint);
                ta.setTextColor(rgb);
                ta.setBackground(box(act, inpBg, brd, 1, 8));
                ta.setPadding(dp(act, 10), dp(act, 8), dp(act, 10), dp(act, 8));
                ta.addTextChangedListener(new SimpleWatcher() {
                    @Override public void afterTextChanged(Editable s) {
                        if (!cb.isUpdating()) cb.onTextChange(ref.wid, ref.eid, s.toString());
                    }
                });
                return ta;
            }
            case 10: { // tab
                LinearLayout bar = new LinearLayout(act);
                bar.setOrientation(LinearLayout.HORIZONTAL);
                bar.setBackground(box(act, inpBg, brd, 1, 8));
                bar.setPadding(dp(act, 3), dp(act, 3), dp(act, 3), dp(act, 3));
                rebuildTabs(act, bar, ref, dark, cb);
                return bar;
            }
            case 11: { // list
                LinearLayout list = new LinearLayout(act);
                list.setOrientation(LinearLayout.VERTICAL);
                list.setBackground(box(act, inpBg, brd, 1, 6));
                rebuildList(act, list, ref, dark, cb);
                return list;
            }
            case 12: { // table
                TableLayout tl = new TableLayout(act);
                tl.setStretchAllColumns(true);
                tl.setBackground(box(act, inpBg, brd, 1, 6));
                rebuildTable(act, tl, ref, dark);
                return tl;
            }
            case 13: { // spacer
                return new Space(act);
            }
            case 14: { // divider
                View dv = new View(act);
                dv.setBackgroundColor(brd);
                return dv;
            }
            case 15: { // spinner
                Spinner sp = new Spinner(act);
                String[] items = ref.text.isEmpty() ? new String[0] : ref.text.split("\n");
                ArrayAdapter<String> ad = new ArrayAdapter<>(act, android.R.layout.simple_spinner_dropdown_item, items);
                sp.setAdapter(ad);
                if (ref.val >= 0 && ref.val < items.length) sp.setSelection(ref.val);
                sp.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
                    @Override public void onItemSelected(AdapterView<?> parent, View view, int pos, long id) {
                        if (!cb.isUpdating()) cb.onSelect(ref.wid, ref.eid, pos, ref.text);
                    }
                    @Override public void onNothingSelected(AdapterView<?> parent) {}
                });
                return sp;
            }
            case 16: { // surface
                return cb.createSurfaceView(ref.eid);
            }
            case 17: { // canvas
                return new CzCanvasView(act);
            }
            case 18: { // touch
                return cb.createTouchFrame(ref.eid);
            }
            case 19: { // webview
                WebView wv = new WebView(act);
                String url = (a != null && a.containsKey("url")) ? a.get("url") : "";
                cb.setupWebView(wv, ref.eid, url);
                return wv;
            }
            case 20: { // view
                return new View(act);
            }
            default: { // label (3)
                TextView tv = new TextView(act);
                tv.setText(ref.text);
                tv.setTextColor(rgb);
                tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, Math.max(9, fsize));
                if (bold) tv.setTypeface(null, Typeface.BOLD);
                if (a != null) {
                    if ("1".equals(a.get("single_line"))) tv.setSingleLine(true);
                    if (a.containsKey("ellipsize")) {
                        String el = a.get("ellipsize");
                        if ("mid".equals(el) || "middle".equals(el)) tv.setEllipsize(TextUtils.TruncateAt.MIDDLE);
                        else if ("start".equals(el)) tv.setEllipsize(TextUtils.TruncateAt.START);
                        else tv.setEllipsize(TextUtils.TruncateAt.END);
                    }
                    if (a.containsKey("text_align")) tv.setGravity(parseGravity(a.get("text_align")));
                    if ("1".equals(a.get("clickable"))) {
                        tv.setOnClickListener(v -> cb.onClick(ref.wid, ref.eid, ref.text));
                    }
                }
                return tv;
            }
        }
    }

    public static void rebuildTabs(Activity act, LinearLayout bar, final WidgetRef ref, boolean dark, final Callbacks cb) {
        bar.removeAllViews();
        int fg = dark ? FG_DARK : FG_LIGHT;
        String[] items = ref.text.split("[|\\n]");
        for (int i = 0; i < items.length; i++) {
            final int idx = i;
            Button b = new Button(act);
            b.setAllCaps(false);
            b.setText(items[i]);
            boolean active = (i == ref.val);
            b.setTextColor(active ? 0xFFFFFFFF : fg);
            b.setBackground(box(act, active ? ACCENT : Color.TRANSPARENT, 0, 0, 6));
            b.setOnClickListener(v -> cb.onSelect(ref.wid, ref.eid, idx, ref.text));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
            bar.addView(b, lp);
        }
    }

    public static void rebuildList(Activity act, LinearLayout list, final WidgetRef ref, boolean dark, final Callbacks cb) {
        list.removeAllViews();
        int fg = dark ? FG_DARK : FG_LIGHT;
        String[] items = ref.text.split("[|\\n]");
        for (int i = 0; i < items.length; i++) {
            final int idx = i;
            TextView tv = new TextView(act);
            tv.setText(items[i]);
            boolean active = (i == ref.val);
            tv.setTextColor(active ? 0xFFFFFFFF : fg);
            tv.setBackgroundColor(active ? ACCENT : Color.TRANSPARENT);
            tv.setPadding(dp(act, 10), dp(act, 8), dp(act, 10), dp(act, 8));
            tv.setOnClickListener(v -> cb.onSelect(ref.wid, ref.eid, idx, ref.text));
            list.addView(tv, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
    }

    public static void rebuildTable(Activity act, TableLayout tl, WidgetRef ref, boolean dark) {
        tl.removeAllViews();
        int fg = dark ? FG_DARK : FG_LIGHT;
        int hdrBg = dark ? BTN_DARK : BTN_LIGHT;
        String[] rows = ref.text.split("\n");
        for (int r = 0; r < rows.length; r++) {
            TableRow tr = new TableRow(act);
            if (r == 0) tr.setBackgroundColor(hdrBg);
            String[] cols = rows[r].split("\\|", -1);
            for (String cell : cols) {
                TextView tv = new TextView(act);
                tv.setText(cell);
                tv.setTextColor(fg);
                tv.setPadding(dp(act, 8), dp(act, 6), dp(act, 8), dp(act, 6));
                if (r == 0) tv.setTypeface(null, Typeface.BOLD);
                tr.addView(tv);
            }
            tl.addView(tr);
        }
    }

    private static int parseDim(Activity act, String s) {
        if ("match".equals(s) || "-1".equals(s)) return ViewGroup.LayoutParams.MATCH_PARENT;
        if ("wrap".equals(s) || "-2".equals(s)) return ViewGroup.LayoutParams.WRAP_CONTENT;
        int v = parseInt(s, -2);
        return v > 0 ? dp(act, v) : ViewGroup.LayoutParams.WRAP_CONTENT;
    }

    private static int parseGravity(String g) {
        if ("fill".equals(g)) return Gravity.FILL;
        if ("center".equals(g)) return Gravity.CENTER;
        if ("center_v".equals(g)) return Gravity.CENTER_VERTICAL;
        if ("center_h".equals(g)) return Gravity.CENTER_HORIZONTAL;
        if ("top".equals(g)) return Gravity.TOP;
        if ("bottom".equals(g)) return Gravity.BOTTOM;
        if ("start".equals(g)) return Gravity.START;
        if ("end".equals(g)) return Gravity.END;
        if ("top_center".equals(g)) return Gravity.TOP | Gravity.CENTER_HORIZONTAL;
        if ("bottom_end".equals(g)) return Gravity.BOTTOM | Gravity.END;
        if ("bottom_start".equals(g)) return Gravity.BOTTOM | Gravity.START;
        if ("bottom_center".equals(g)) return Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL;
        return Gravity.START | Gravity.TOP;
    }

    private static int parseInputType(String t) {
        if ("uri".equals(t)) return InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI;
        if ("number".equals(t)) return InputType.TYPE_CLASS_NUMBER;
        if ("password".equals(t)) return InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD;
        if ("num_pass".equals(t)) return InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_VARIATION_PASSWORD;
        return InputType.TYPE_CLASS_TEXT;
    }

    private static int parseOrient(String o) {
        if ("land".equals(o) || "landscape".equals(o)) return 1;
        if ("port".equals(o) || "portrait".equals(o)) return 2;
        if ("sensor_land".equals(o)) return 3;
        return 0;
    }

    private static int parseInt(String s, int def) {
        try { return Integer.parseInt(s.trim()); } catch (Throwable ignored) { return def; }
    }

    private static int parseRgb(String hex, int def) {
        try {
            long v = Long.parseLong(hex.trim(), 16);
            return hex.trim().length() == 8 ? (int) v : (0xFF000000 | (int) (v & 0xFFFFFFL));
        } catch (Throwable ignored) { return def; }
    }

    private static int parseArgb(String hex, int def) {
        return parseRgb(hex, def);
    }

    private abstract static class SimpleWatcher implements TextWatcher {
        @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
        @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
    }
}
