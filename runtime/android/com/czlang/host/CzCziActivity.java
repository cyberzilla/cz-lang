package com.czlang.host;

import android.app.Activity;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TableLayout;
import android.widget.TextView;

/**
 * Pure declarative .czi v2 Activity launcher (zero app-specific code).
 * Delegates all layout parsing, v2 containers, widgets, and styling to CzCziRenderer.
 */
public class CzCziActivity extends Activity {
    private boolean libLoaded = false;
    private boolean updating = false;
    private CzCziRenderer.Result ui;
    private int tickMs = 250;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable tickTask = new Runnable() {
        @Override public void run() {
            if (!libLoaded) return;
            czCziTick();
            syncDirty();
            if (tickMs >= 16) handler.postDelayed(this, tickMs);
        }
    };

    private native String czCziSpec();
    private native void czCziLoad();
    private native void czCziEvent(int wid, int val, String text);
    private native void czCziTick();
    private native String czCziGetText(int wid);
    private native int czCziGetVal(int wid);
    private native int czCziTakeDirty();

    private String resolveLibName() {
        try {
            ApplicationInfo ai = getPackageManager().getApplicationInfo(
                getPackageName(), PackageManager.GET_META_DATA);
            if (ai.metaData != null) {
                String n = ai.metaData.getString("cz.lib");
                if (n != null && !n.isEmpty()) return n;
            }
        } catch (Throwable ignored) {}
        return "czapp";
    }

    private void applyInsets(final View target) {
        target.setOnApplyWindowInsetsListener((v, insets) -> {
            int l = 0, t = 0, r = 0, b = 0;
            if (Build.VERSION.SDK_INT >= 30) {
                android.graphics.Insets si = insets.getInsets(
                    WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                l = si.left; t = si.top; r = si.right; b = si.bottom;
            } else {
                l = insets.getSystemWindowInsetLeft();
                t = insets.getSystemWindowInsetTop();
                r = insets.getSystemWindowInsetRight();
                b = insets.getSystemWindowInsetBottom();
            }
            v.setPadding(l, t, r, b);
            return insets;
        });
    }

    private final CzCziRenderer.Callbacks rendererCb = new CzCziRenderer.Callbacks() {
        @Override public void onClick(int wid, int eid, String text) { fireEvent(wid, 0, text); }
        @Override public void onTextChange(int wid, int eid, String text) { fireEvent(wid, 0, text); }
        @Override public void onCheck(int wid, int eid, boolean checked, String text) { fireEvent(wid, checked ? 1 : 0, text); }
        @Override public void onSeek(int wid, int eid, int progress, boolean fromUser, String text) {
            if (fromUser) fireEvent(wid, progress, text);
        }
        @Override public void onSelect(int wid, int eid, int index, String text) { fireEvent(wid, index, text); }
        @Override public SurfaceView createSurfaceView(int eventId) { return new SurfaceView(CzCziActivity.this); }
        @Override public CzTouchFrame createTouchFrame(int eventId) { return new CzTouchFrame(CzCziActivity.this, eventId, null); }
        @Override public void setupWebView(WebView wv, int eventId, String url) {
            WebSettings ws = wv.getSettings();
            ws.setJavaScriptEnabled(true);
            ws.setDomStorageEnabled(true);
            wv.setWebChromeClient(new WebChromeClient());
            wv.setWebViewClient(new WebViewClient());
            if (url != null && !url.isEmpty()) wv.loadUrl(url);
        }
        @Override public boolean isUpdating() { return updating; }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        String lib = resolveLibName();
        try {
            System.loadLibrary(lib);
            libLoaded = true;
        } catch (Throwable err) {
            TextView tv = new TextView(this);
            tv.setText("Failed to load native library lib" + lib + ".so:\n" + err);
            tv.setTextColor(0xFFF8FAFC);
            tv.setBackgroundColor(CzCziRenderer.BG_DARK);
            int p = CzCziRenderer.dp(this, 20);
            tv.setPadding(p, CzCziRenderer.dp(this, 48), p, p);
            setContentView(tv);
            return;
        }

        try {
            String spec = czCziSpec();
            ui = CzCziRenderer.build(this, spec == null ? "" : spec, true, rendererCb);
            tickMs = ui.tickMs;
            setTitle(ui.title);
            if (!ui.immersive) applyInsets(ui.root);
            setContentView(ui.root);
            if (getWindow() != null) {
                int bg = ui.dark ? CzCziRenderer.BG_DARK : CzCziRenderer.BG_LIGHT;
                getWindow().setStatusBarColor(bg);
                getWindow().setNavigationBarColor(bg);
                if (Build.VERSION.SDK_INT >= 30) {
                    WindowInsetsController c = getWindow().getInsetsController();
                    if (c != null) {
                        int mask = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS
                            | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
                        c.setSystemBarsAppearance(ui.dark ? 0 : mask, mask);
                    }
                }
            }
            czCziLoad();
            syncDirty();
        } catch (Throwable err) {
            libLoaded = false;
            TextView tv = new TextView(this);
            tv.setText("Failed to initialize .czi UI:\n" + err);
            tv.setTextColor(0xFFEF4444);
            tv.setBackgroundColor(CzCziRenderer.BG_DARK);
            int p = CzCziRenderer.dp(this, 20);
            tv.setPadding(p, CzCziRenderer.dp(this, 48), p, p);
            setContentView(tv);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (libLoaded && tickMs >= 16) {
            handler.removeCallbacks(tickTask);
            handler.postDelayed(tickTask, tickMs);
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        handler.removeCallbacks(tickTask);
    }

    private void fireEvent(int wid, int val, String text) {
        if (!libLoaded || ui == null || wid < 0) return;
        CzCziRenderer.WidgetRef ref = ui.byWid.get(wid);
        if (ref != null) {
            ref.val = val;
            if (text != null) ref.text = text;
        }
        czCziEvent(wid, val, text == null ? "" : text);
        syncDirty();
    }

    private void syncDirty() {
        if (!libLoaded || ui == null) return;
        if (czCziTakeDirty() == 0) return;
        updating = true;
        try {
            for (CzCziRenderer.WidgetRef ref : ui.byWid.values()) {
                String nt = czCziGetText(ref.wid);
                int nv = czCziGetVal(ref.wid);
                if (nt == null) nt = "";
                boolean changedText = !nt.equals(ref.text);
                boolean changedVal = (nv != ref.val);
                if (!changedText && !changedVal) continue;
                ref.text = nt;
                ref.val = nv;
                if (ref.kind == 3 || ref.kind == 4) {
                    ((TextView) ref.view).setText(nt);
                } else if (ref.kind == 5 || ref.kind == 9) {
                    if (changedText) {
                        EditText et = (EditText) ref.view;
                        if (!et.getText().toString().equals(nt)) {
                            int pos = Math.min(et.getSelectionStart(), nt.length());
                            et.setText(nt);
                            et.setSelection(Math.max(0, pos));
                        }
                    }
                } else if (ref.kind == 6) {
                    CheckBox cb = (CheckBox) ref.view;
                    cb.setChecked(nv != 0);
                    cb.setText(nt);
                } else if (ref.kind == 7) {
                    ProgressBar pb = (ProgressBar) ref.view;
                    pb.setProgress(Math.max(0, Math.min(pb.getMax(), nv)));
                } else if (ref.kind == 8) {
                    SeekBar sb = (SeekBar) ref.view;
                    sb.setProgress(Math.max(0, Math.min(sb.getMax(), nv)));
                } else if (ref.kind == 10) {
                    CzCziRenderer.rebuildTabs(this, (LinearLayout) ref.view, ref, ui.dark, rendererCb);
                } else if (ref.kind == 11) {
                    CzCziRenderer.rebuildList(this, (LinearLayout) ref.view, ref, ui.dark, rendererCb);
                } else if (ref.kind == 12) {
                    CzCziRenderer.rebuildTable(this, (TableLayout) ref.view, ref, ui.dark);
                } else if (ref.kind == 15) {
                    Spinner sp = (Spinner) ref.view;
                    if (nv >= 0 && nv < sp.getCount()) sp.setSelection(nv);
                }
            }
        } finally {
            updating = false;
        }
    }
}
