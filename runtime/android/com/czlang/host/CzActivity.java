package com.czlang.host;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.PictureInPictureParams;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ContentUris;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Insets;
import android.graphics.RenderEffect;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.media.AudioManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.provider.MediaStore;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.util.Log;
import android.util.Rational;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.webkit.DownloadListener;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;

/**
 * Generic reusable Android Activity shim for pure Cz-lang applications (std/android_ui.cz).
 * Contains ZERO app-specific UI, strings, colors, or business logic.
 * Native library name is read dynamically from manifest meta-data "cz.lib" (default: "czapp").
 */
public final class CzActivity extends Activity {
    public static final int EVT_CLICK        = 1;
    public static final int EVT_SEEK         = 2;
    public static final int EVT_CHECK        = 3;
    public static final int EVT_DIALOG_POS   = 4;
    public static final int EVT_DIALOG_NEU   = 5;
    public static final int EVT_DIALOG_NEG   = 6;
    public static final int EVT_SINGLE_ITEM  = 7;
    public static final int EVT_WEB_FINISHED = 8;
    public static final int EVT_WEB_DOWNLOAD = 9;

    private static final String TAG = "CzHost";
    private static final String TRACE_PREFS = "cz_host_trace";
    private static final String KEY_BOOT_STAGE = "boot_stage";
    private static final String KEY_LAST_ERR = "last_err";
    private static final String EXTRA_SKIP_CRASH_UI = "cz_skip_crash_ui";
    private static boolean libLoaded = false;
    private Handler handler;
    private Runnable timerRun;
    private int timerMs = 0;
    private SharedPreferences prefs;
    private SharedPreferences tracePrefs;
    private View rootContentView;
    private boolean insetPadEnabled = true;
    private boolean backCbEnabled = false;
    private boolean resultCbEnabled = false;
    private boolean lifecycleCbEnabled = false;
    private boolean crashed = false;
    private boolean bootFinished = false;
    private int lastTimerIntervalMs = 0;
    private long lastNetPollMs = 0L;
    private int cachedNetFlags = 0;
    private int safeL = 0, safeT = 0, safeR = 0, safeB = 0;
    private CzCziRenderer.Result cziUi;
    private boolean cziUpdating = false;

    private native String czCziSpec();
    private native void czOnCreate(CzActivity self, String baseDir, String intentUrl);
    private native void czOnIntent(String intentUrl);
    private native void czOnEvent(int kind, int id, int arg1, String text);
    private native void czOnTick(long nowMs, int online, int wifi);
    private native void czOnDestroy();
    private native void czOnSurface(int id, int kind, Surface surface, int width, int height);
    private native void czOnTouch(int id, int action, float x0, float y0, float x1, float y1, int count, int vw, int vh);
    private native void czOnActivityResult(int reqCode, int ok, String uriStr, String name, long sizeBytes);
    private native boolean czOnBack();
    private native void czOnPause();
    private native void czOnResume();

    public void markStage(String stage) {
        String s = (stage != null && !stage.isEmpty()) ? stage : "unknown";
        Log.i(TAG, "stage=" + s);
        if (tracePrefs != null) {
            if (bootFinished) tracePrefs.edit().putString(KEY_BOOT_STAGE, s).apply();
            else tracePrefs.edit().putString(KEY_BOOT_STAGE, s).commit();
        }
    }

    private void showDiagScreen(String title, String body, boolean offerRetry) {
        crashed = true;
        stopTimer();
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setBackgroundColor(0xFF0B0F14);
        int pad = dp(16);
        col.setPadding(pad, pad, pad, pad);

        TextView tvTitle = new TextView(this);
        tvTitle.setText(title);
        tvTitle.setTextColor(0xFFEF4444);
        tvTitle.setTextSize(17f);
        tvTitle.setTypeface(null, Typeface.BOLD);
        col.addView(tvTitle);

        if (offerRetry) {
            Button btn = new Button(this);
            btn.setText("Retry Launch");
            btn.setAllCaps(false);
            btn.setOnClickListener(v -> {
                if (tracePrefs != null) {
                    tracePrefs.edit().putString(KEY_BOOT_STAGE, "ok").remove(KEY_LAST_ERR).commit();
                }
                Intent ri = new Intent(this, CzActivity.class);
                ri.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
                ri.putExtra(EXTRA_SKIP_CRASH_UI, true);
                startActivity(ri);
                finish();
            });
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            blp.topMargin = dp(10);
            blp.bottomMargin = dp(10);
            col.addView(btn, blp);
        }

        ScrollView sv = new ScrollView(this);
        TextView tvBody = new TextView(this);
        tvBody.setText(body);
        tvBody.setTextColor(0xFFF8FAFC);
        tvBody.setTextSize(12f);
        tvBody.setTypeface(Typeface.MONOSPACE);
        tvBody.setTextIsSelectable(true);
        sv.addView(tvBody);
        LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f);
        col.addView(sv, slp);
        insetPadEnabled = true;
        setContentView(col);
    }

    private void handleFatal(String where, Throwable t) {
        String trace = where + "\n\n" + Log.getStackTraceString(t);
        Log.e(TAG, trace);
        if (tracePrefs != null) {
            tracePrefs.edit().putString(KEY_LAST_ERR, trace).putString(KEY_BOOT_STAGE, "java_err:" + where).commit();
        }
        runOnUiThread(() -> showDiagScreen("CzHost Error (" + where + ")", trace, true));
    }

    private Bundle getMetaData() {
        try {
            ActivityInfo ai = getPackageManager().getActivityInfo(getComponentName(), PackageManager.GET_META_DATA);
            return ai.metaData;
        } catch (Exception ignored) {
            return null;
        }
    }

    private void ensureLib() {
        if (libLoaded) return;
        String lib = "czapp";
        Bundle md = getMetaData();
        if (md != null) {
            String preload = md.getString("cz.preload");
            if (preload != null && !preload.isEmpty()) {
                String[] parts = preload.split(",");
                for (String p : parts) {
                    String name = p.trim();
                    if (!name.isEmpty()) {
                        markStage("preload:" + name);
                        System.loadLibrary(name);
                    }
                }
            }
            String v = md.getString("cz.lib");
            if (v != null && !v.isEmpty()) lib = v;
        }
        markStage("loadLibrary:" + lib);
        System.loadLibrary(lib);
        libLoaded = true;
    }

    private String extractIntentUrl(Intent intent) {
        if (intent == null) return "";
        String a = intent.getAction();
        if (Intent.ACTION_VIEW.equals(a) && intent.getData() != null) return intent.getData().toString();
        if (Intent.ACTION_SEND.equals(a)) {
            String t = intent.getStringExtra(Intent.EXTRA_TEXT);
            if (t != null && (t.startsWith("http://") || t.startsWith("https://"))) return t.trim();
        }
        return "";
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        tracePrefs = getSharedPreferences(TRACE_PREFS, MODE_PRIVATE);
        boolean skipCrashUi = getIntent() != null && getIntent().getBooleanExtra(EXTRA_SKIP_CRASH_UI, false);
        String prevStage = tracePrefs.getString(KEY_BOOT_STAGE, "ok");
        if (!skipCrashUi && !"ok".equals(prevStage)) {
            String prevErr = tracePrefs.getString(KEY_LAST_ERR, "");
            String msg = "Previous launch did not finish onCreate.\nLast stage: " + prevStage
                + "\nABI: " + (Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "?")
                + " | Android API: " + Build.VERSION.SDK_INT
                + (prevErr.isEmpty() ? "\n\n(Native crash / SIGSEGV or SIGABRT during stage above)" : "\n\n" + prevErr);
            Log.w(TAG, msg);
            showDiagScreen("Previous Launch Crashed", msg, true);
            return;
        }
        try {
            markStage("onCreate:start");
            ensureLib();
            prefs = getSharedPreferences("cz_prefs", MODE_PRIVATE);
            Bundle md = getMetaData();
            boolean reqNotif = (md == null) || md.getBoolean("cz.req_notif", true);
            if (reqNotif && Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
                requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 42);
            }
            File dl = getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS);
            if (dl == null) dl = new File(getFilesDir(), "files");
            if (!dl.exists()) dl.mkdirs();
            handler = new Handler(Looper.getMainLooper());
            markStage("czOnCreate:enter");
            czOnCreate(this, dl.getAbsolutePath(), extractIntentUrl(getIntent()));
            bootFinished = true;
            tracePrefs.edit().putString(KEY_BOOT_STAGE, "ok").remove(KEY_LAST_ERR).commit();
            Log.i(TAG, "stage=ok");
        } catch (Throwable t) {
            handleFatal("onCreate", t);
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (crashed) return;
        String u = extractIntentUrl(intent);
        if (!u.isEmpty()) {
            try { czOnIntent(u); } catch (Throwable t) { handleFatal("onNewIntent", t); }
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (handler != null && timerRun != null) handler.removeCallbacks(timerRun);
        if (!crashed && libLoaded && lifecycleCbEnabled) {
            try { czOnPause(); } catch (Throwable t) { Log.e(TAG, "onPause", t); }
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (!crashed && libLoaded && lifecycleCbEnabled) {
            try { czOnResume(); } catch (Throwable t) { Log.e(TAG, "onResume", t); }
        }
        if (!crashed && libLoaded && lastTimerIntervalMs > 0) {
            if (handler != null && timerRun != null) {
                handler.removeCallbacks(timerRun);
                handler.postDelayed(timerRun, lastTimerIntervalMs);
            }
        }
    }

    @Override
    protected void onDestroy() {
        stopTimer();
        if (!crashed && libLoaded) {
            try { czOnDestroy(); } catch (Throwable t) { Log.e(TAG, "onDestroy", t); }
        }
        super.onDestroy();
    }

    // Apply system-bar / notch / IME safe-area insets automatically for edge-to-edge (API 35/36+)
    @Override
    public void setContentView(View view) {
        rootContentView = view;
        if (Build.VERSION.SDK_INT >= 20 && view != null) {
            view.setFitsSystemWindows(true);
            view.setOnApplyWindowInsetsListener((v, insets) -> {
                int l, t, r, b;
                if (Build.VERSION.SDK_INT >= 30) {
                    Insets vis = insets.getInsets(
                        WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime()
                    );
                    Insets full = insets.getInsetsIgnoringVisibility(
                        WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout()
                    );
                    if (full.left > 0 || full.top > 0 || full.right > 0 || full.bottom > 0) {
                        safeL = full.left; safeT = full.top; safeR = full.right; safeB = full.bottom;
                    }
                    l = vis.left; t = vis.top; r = vis.right; b = vis.bottom;
                } else {
                    l = insets.getSystemWindowInsetLeft();
                    t = insets.getSystemWindowInsetTop();
                    r = insets.getSystemWindowInsetRight();
                    b = insets.getSystemWindowInsetBottom();
                    if (l > 0 || t > 0 || r > 0 || b > 0) {
                        safeL = l; safeT = t; safeR = r; safeB = b;
                    }
                }
                if (!insetPadEnabled) {
                    v.setPadding(0, 0, 0, 0);
                    return insets;
                }
                v.setPadding(l, t, r, b);
                return insets;
            });
        }
        super.setContentView(view);
        if (Build.VERSION.SDK_INT >= 20 && view != null) {
            view.requestApplyInsets();
        }
    }

    @Override
    public void onConfigurationChanged(android.content.res.Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (Build.VERSION.SDK_INT >= 20 && rootContentView != null) {
            rootContentView.requestApplyInsets();
        }
    }

    @Override
    public void onBackPressed() {
        if (!crashed && backCbEnabled) {
            try { if (czOnBack()) return; } catch (Throwable t) { handleFatal("onBackPressed", t); return; }
        }
        super.onBackPressed();
    }

    @Override
    protected void onActivityResult(int reqCode, int resultCode, Intent data) {
        super.onActivityResult(reqCode, resultCode, data);
        if (!resultCbEnabled) return;
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            czOnActivityResult(reqCode, 0, "", "", 0L);
            return;
        }
        Uri uri = data.getData();
        try {
            int takeFlags = data.getFlags() & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            if (takeFlags != 0) getContentResolver().takePersistableUriPermission(uri, takeFlags);
        } catch (Exception ignored) {}
        String name = uri.getLastPathSegment() != null ? uri.getLastPathSegment() : "";
        long size = 0L;
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int ni = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                int si = c.getColumnIndex(OpenableColumns.SIZE);
                if (ni >= 0 && !c.isNull(ni)) name = c.getString(ni);
                if (si >= 0 && !c.isNull(si)) size = c.getLong(si);
            }
        } catch (Exception ignored) {}
        czOnActivityResult(reqCode, 1, uri.toString(), name, size);
    }

    @Override
    public void onRequestPermissionsResult(int reqCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(reqCode, permissions, grantResults);
        if (resultCbEnabled && reqCode == 99) {
            boolean ok = grantResults != null && grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED;
            czOnActivityResult(99, ok ? 1 : 0, "", "", 0L);
        }
    }

    // ---- Generic OS & listener helpers invoked by std/android_ui.cz via JNI ----

    public int dp(int v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    public GradientDrawable makeRoundBg(int fill, int stroke, int radDp) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fill);
        gd.setCornerRadius(dp(radDp));
        if (stroke != 0) gd.setStroke(dp(1), stroke);
        return gd;
    }

    public void attachClick(View v, final int id) {
        v.setOnClickListener(view -> {
            if (crashed) return;
            try { czOnEvent(EVT_CLICK, id, 0, ""); } catch (Throwable t) { handleFatal("onClick", t); }
        });
    }

    public void attachSeek(SeekBar sb, final int id) {
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean u) {
                if (crashed || !u) return;
                try { czOnEvent(EVT_SEEK, id, p, ""); } catch (Throwable t) { handleFatal("onSeek", t); }
            }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        });
    }

    public void attachCheck(CheckBox cb, final int id) {
        cb.setOnCheckedChangeListener((CompoundButton b, boolean c) -> {
            if (crashed) return;
            try { czOnEvent(EVT_CHECK, id, c ? 1 : 0, ""); } catch (Throwable t) { handleFatal("onCheck", t); }
        });
    }

    public void setSpinnerItems(Spinner sp, String joinedNewline, int selected) {
        String[] items = joinedNewline != null ? joinedNewline.split("\n") : new String[0];
        ArrayAdapter<String> ad = new ArrayAdapter<>(this, android.R.layout.simple_spinner_dropdown_item, items);
        sp.setAdapter(ad);
        if (selected >= 0 && selected < items.length) sp.setSelection(selected);
    }

    public void setupWebView(WebView wv, final int id, String ua) {
        WebSettings ws = wv.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        if (ua != null && !ua.isEmpty()) ws.setUserAgentString(ua);
        wv.setWebChromeClient(new WebChromeClient());
        wv.setWebViewClient(new WebViewClient() {
            @Override public void onPageFinished(WebView view, String url) {
                if (crashed) return;
                try { czOnEvent(EVT_WEB_FINISHED, id, 0, url != null ? url : ""); }
                catch (Throwable t) { Log.e(TAG, "webFinished", t); }
            }
            @Override public void onReceivedError(WebView view, int errCode, String desc, String failUrl) {
                Log.w(TAG, "WebView error " + errCode + ": " + desc + " (" + failUrl + ")");
            }
        });
        wv.setDownloadListener((url, userAgent, cd, mime, len) -> {
            if (crashed) return;
            try { czOnEvent(EVT_WEB_DOWNLOAD, id, 0, url != null ? url : ""); }
            catch (Throwable t) { Log.e(TAG, "webDownload", t); }
        });
    }

    public void setWebUa(WebView wv, String ua) {
        wv.getSettings().setUserAgentString(ua);
    }

    public void showToast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    public void showAlert(final int dlgId, String title, String msg, View body,
                          String posText, String neuText, String negText) {
        AlertDialog.Builder b = new AlertDialog.Builder(this);
        if (title != null && !title.isEmpty()) b.setTitle(title);
        if (msg != null && !msg.isEmpty()) b.setMessage(msg);
        if (body != null) b.setView(body);
        if (posText != null && !posText.isEmpty()) {
            b.setPositiveButton(posText, (d, w) -> czOnEvent(EVT_DIALOG_POS, dlgId, 0, ""));
        }
        if (neuText != null && !neuText.isEmpty()) {
            b.setNeutralButton(neuText, (d, w) -> czOnEvent(EVT_DIALOG_NEU, dlgId, 0, ""));
        }
        if (negText != null && !negText.isEmpty()) {
            b.setNegativeButton(negText, (d, w) -> czOnEvent(EVT_DIALOG_NEG, dlgId, 0, ""));
        }
        b.show();
    }

    public void showSingleChoice(final int dlgId, String title, String joinedNewline, int checked) {
        String[] items = joinedNewline != null ? joinedNewline.split("\n") : new String[0];
        new AlertDialog.Builder(this)
            .setTitle(title)
            .setSingleChoiceItems(items, checked, (d, which) -> {
                czOnEvent(EVT_SINGLE_ITEM, dlgId, which, "");
                d.dismiss();
            })
            .show();
    }

    public void startTimer(int intervalMs) {
        stopTimer();
        timerMs = intervalMs > 50 ? intervalMs : 50;
        lastTimerIntervalMs = timerMs;
        timerRun = new Runnable() {
            @Override public void run() {
                if (crashed) return;
                long now = System.currentTimeMillis();
                if (now - lastNetPollMs >= 2000L || lastNetPollMs == 0L) {
                    lastNetPollMs = now;
                    cachedNetFlags = getNetworkFlags();
                }
                int nf = cachedNetFlags;
                try { czOnTick(now, nf & 1, (nf >> 1) & 1); }
                catch (Throwable t) { handleFatal("onTick", t); return; }
                if (handler != null && timerMs > 0) handler.postDelayed(this, timerMs);
            }
        };
        handler.post(timerRun);
    }

    public void stopTimer() {
        timerMs = 0;
        lastTimerIntervalMs = 0;
        if (handler != null && timerRun != null) {
            handler.removeCallbacks(timerRun);
            timerRun = null;
        }
    }

    public void enableLifecycleCallbacks(boolean on) {
        lifecycleCbEnabled = on;
    }

    public View loadNativeCzi() {
        try {
            String spec = czCziSpec();
            return loadCziSpec(spec == null ? "" : spec);
        } catch (Throwable t) {
            handleFatal("loadNativeCzi", t);
            return null;
        }
    }

    public View loadCziSpec(String spec) {
        CzCziRenderer.Callbacks cb = new CzCziRenderer.Callbacks() {
            @Override public void onClick(int wid, int eid, String text) {
                if (crashed) return;
                try { czOnEvent(EVT_CLICK, eid, 0, text != null ? text : ""); }
                catch (Throwable t) { handleFatal("cziClick", t); }
            }
            @Override public void onTextChange(int wid, int eid, String text) {}
            @Override public void onCheck(int wid, int eid, boolean checked, String text) {
                if (crashed) return;
                try { czOnEvent(EVT_CHECK, eid, checked ? 1 : 0, text != null ? text : ""); }
                catch (Throwable t) { handleFatal("cziCheck", t); }
            }
            @Override public void onSeek(int wid, int eid, int progress, boolean fromUser, String text) {
                if (crashed || !fromUser) return;
                try { czOnEvent(EVT_SEEK, eid, progress, text != null ? text : ""); }
                catch (Throwable t) { handleFatal("cziSeek", t); }
            }
            @Override public void onSelect(int wid, int eid, int index, String text) {
                if (crashed) return;
                try { czOnEvent(EVT_SINGLE_ITEM, eid, index, text != null ? text : ""); }
                catch (Throwable t) { handleFatal("cziSelect", t); }
            }
            @Override public SurfaceView createSurfaceView(int eventId) {
                return CzActivity.this.createSurfaceView(eventId);
            }
            @Override public CzTouchFrame createTouchFrame(int eventId) {
                return CzActivity.this.createTouchFrame(eventId);
            }
            @Override public void setupWebView(WebView wv, int eventId, String url) {
                CzActivity.this.setupWebView(wv, eventId, "");
                if (url != null && !url.isEmpty()) wv.loadUrl(url);
            }
            @Override public boolean isUpdating() { return cziUpdating; }
        };
        cziUi = CzCziRenderer.build(this, spec, false, cb);
        setTitle(cziUi.title);
        if (cziUi.keepScreen) setKeepScreenOn(true);
        if (cziUi.immersive) setImmersive(true);
        if (cziUi.orientation >= 0) setOrientation(cziUi.orientation);
        setContentView(cziUi.root);
        return cziUi.root;
    }

    public View cziView(String id) {
        return (cziUi != null && id != null) ? cziUi.byName.get(id) : null;
    }

    public void setViewVisCached(View v, boolean vis) {
        if (v == null) return;
        int want = vis ? View.VISIBLE : View.GONE;
        if (v.getVisibility() != want) v.setVisibility(want);
    }

    public void setViewInsetsPad(View v, int baseLDp, int baseTDp, int baseRDp, int baseBDp,
                                 boolean useL, boolean useT, boolean useR, boolean useB) {
        if (v == null) return;
        int l = dp(baseLDp) + (useL ? safeL : 0);
        int t = dp(baseTDp) + (useT ? safeT : 0);
        int r = dp(baseRDp) + (useR ? safeR : 0);
        int b = dp(baseBDp) + (useB ? safeB : 0);
        if (v.getPaddingLeft() != l || v.getPaddingTop() != t ||
            v.getPaddingRight() != r || v.getPaddingBottom() != b) {
            v.setPadding(l, t, r, b);
        }
    }

    public void setSeekProgress(SeekBar sb, int progress) {
        if (sb != null && sb.getProgress() != progress) sb.setProgress(progress);
    }

    public void startFgService(String channelId, String title, String text, int notifId) {
        Intent svc = new Intent(this, CzService.class);
        svc.putExtra(CzService.EXTRA_CHANNEL, channelId);
        svc.putExtra(CzService.EXTRA_TITLE, title);
        svc.putExtra(CzService.EXTRA_TEXT, text);
        svc.putExtra(CzService.EXTRA_ID, notifId);
        if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc);
        else startService(svc);
    }

    public void stopFgService() {
        stopService(new Intent(this, CzService.class));
    }

    public void updateFgServiceNotif(String channelId, String title, String text, int notifId) {
        try {
            android.app.NotificationManager nm = (android.app.NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (nm == null) return;
            String chId = (channelId != null && !channelId.isEmpty()) ? channelId : "cz_bg";
            if (Build.VERSION.SDK_INT >= 26 && nm.getNotificationChannel(chId) == null) {
                android.app.NotificationChannel ch = new android.app.NotificationChannel(
                    chId, title != null ? title : "Running", android.app.NotificationManager.IMPORTANCE_LOW);
                nm.createNotificationChannel(ch);
            }
            Intent open = new Intent(this, CzActivity.class);
            open.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
            int piFlags = android.app.PendingIntent.FLAG_UPDATE_CURRENT;
            if (Build.VERSION.SDK_INT >= 23) piFlags |= android.app.PendingIntent.FLAG_IMMUTABLE;
            android.app.PendingIntent pi = android.app.PendingIntent.getActivity(this, 0, open, piFlags);
            android.app.Notification.Builder b = Build.VERSION.SDK_INT >= 26
                ? new android.app.Notification.Builder(this, chId)
                : new android.app.Notification.Builder(this);
            b.setContentTitle(title != null ? title : "Running")
             .setContentText(text != null ? text : "")
             .setSmallIcon(android.R.drawable.stat_sys_download)
             .setContentIntent(pi)
             .setOngoing(true);
            nm.notify(notifId, b.build());
        } catch (Throwable ignored) {}
    }

    public int getNetworkFlags() {
        int online = 0, wifi = 0;
        try {
            ConnectivityManager cm = (ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE);
            if (cm != null && Build.VERSION.SDK_INT >= 23) {
                Network n = cm.getActiveNetwork();
                NetworkCapabilities nc = n != null ? cm.getNetworkCapabilities(n) : null;
                if (nc != null && nc.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)) {
                    online = 1;
                    if (nc.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) || nc.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) {
                        wifi = 1;
                    }
                }
            } else {
                online = 1; wifi = 1;
            }
        } catch (Exception ignored) {
            online = 1; wifi = 1;
        }
        return online | (wifi << 1);
    }

    public String readClipboard() {
        try {
            ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            if (cm != null && cm.hasPrimaryClip()) {
                ClipData cd = cm.getPrimaryClip();
                if (cd != null && cd.getItemCount() > 0) {
                    CharSequence cs = cd.getItemAt(0).coerceToText(this);
                    if (cs != null) return cs.toString().trim();
                }
            }
        } catch (Exception ignored) {}
        return "";
    }

    public boolean prefGetBool(String key, boolean def) {
        return prefs != null ? prefs.getBoolean(key, def) : def;
    }

    public void prefSetBool(String key, boolean val) {
        if (prefs != null) prefs.edit().putBoolean(key, val).apply();
    }

    public int prefGetInt(String key, int def) {
        return prefs != null ? prefs.getInt(key, def) : def;
    }

    public void prefSetInt(String key, int val) {
        if (prefs != null) prefs.edit().putInt(key, val).apply();
    }

    public String prefGetStr(String key, String def) {
        return prefs != null ? prefs.getString(key, def) : def;
    }

    public void prefSetStr(String key, String val) {
        if (prefs != null) prefs.edit().putString(key, val).apply();
    }

    // ---- Generic Media, Surface, Touch, Display, Document & Asset Helpers ----

    public Context getAppCtx() {
        return getApplicationContext();
    }

    public void enableBackCallback(boolean on) {
        backCbEnabled = on;
    }

    public FrameLayout createFrame() {
        return new FrameLayout(this);
    }

    public void addFrameChild(FrameLayout parent, View child, int w, int h, int grav) {
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(w, h, grav);
        parent.addView(child, lp);
    }

    public SurfaceView createSurfaceView(final int id) {
        SurfaceView sv = new SurfaceView(this);
        sv.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder h) {
                if (crashed) return;
                try { czOnSurface(id, 1, h.getSurface(), sv.getWidth(), sv.getHeight()); }
                catch (Throwable t) { handleFatal("surfaceCreated", t); }
            }
            @Override public void surfaceChanged(SurfaceHolder h, int fmt, int w, int ht) {
                if (crashed) return;
                try { czOnSurface(id, 2, h.getSurface(), w, ht); }
                catch (Throwable t) { handleFatal("surfaceChanged", t); }
            }
            @Override public void surfaceDestroyed(SurfaceHolder h) {
                if (crashed) return;
                try { czOnSurface(id, 3, null, 0, 0); }
                catch (Throwable t) { handleFatal("surfaceDestroyed", t); }
            }
        });
        return sv;
    }

    public CzTouchFrame createTouchFrame(final int id) {
        return new CzTouchFrame(this, id, (tid, act, x0, y0, x1, y1, cnt, vw, vh) -> {
            if (crashed) return;
            try { czOnTouch(tid, act, x0, y0, x1, y1, cnt, vw, vh); }
            catch (Throwable t) { handleFatal("onTouch", t); }
        });
    }

    public void setViewAlpha(View v, float alpha) {
        if (v != null) v.setAlpha(alpha);
    }

    public boolean setViewBlur(View v, float radiusPx) {
        if (v == null || Build.VERSION.SDK_INT < 31) return false;
        try {
            if (radiusPx <= 0.5f) v.setRenderEffect(null);
            else v.setRenderEffect(RenderEffect.createBlurEffect(radiusPx, radiusPx, Shader.TileMode.CLAMP));
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    public void setKeepScreenOn(boolean on) {
        if (on) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    public void setOrientation(int mode) {
        int o = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
        if (mode == 1) o = ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE;
        else if (mode == 2) o = ActivityInfo.SCREEN_ORIENTATION_PORTRAIT;
        else if (mode == 3) o = ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
        setRequestedOrientation(o);
    }

    public void setImmersive(boolean on) {
        insetPadEnabled = !on;
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController ctl = getWindow().getInsetsController();
            if (ctl != null) {
                if (on) {
                    ctl.hide(WindowInsets.Type.systemBars());
                    ctl.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                } else {
                    ctl.show(WindowInsets.Type.systemBars());
                }
            }
        } else {
            int fl = on
                ? (View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY)
                : View.SYSTEM_UI_FLAG_VISIBLE;
            getWindow().getDecorView().setSystemUiVisibility(fl);
        }
        if (rootContentView != null) {
            if (on) rootContentView.setPadding(0, 0, 0, 0);
            rootContentView.requestApplyInsets();
        }
    }

    public int getScreenBrightnessPermille() {
        float b = getWindow().getAttributes().screenBrightness;
        if (b < 0f) {
            try {
                int sys = Settings.System.getInt(getContentResolver(), Settings.System.SCREEN_BRIGHTNESS);
                return Math.max(10, Math.min(1000, (sys * 1000) / 255));
            } catch (Exception ignored) {
                return 500;
            }
        }
        return Math.max(10, Math.min(1000, Math.round(b * 1000f)));
    }

    public void setScreenBrightnessPermille(int permille) {
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.screenBrightness = permille < 0 ? WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
            : Math.max(0.01f, Math.min(1.0f, permille / 1000f));
        getWindow().setAttributes(lp);
    }

    public int getMediaVolume() {
        AudioManager am = (AudioManager) getSystemService(AUDIO_SERVICE);
        return am != null ? am.getStreamVolume(AudioManager.STREAM_MUSIC) : 0;
    }

    public int getMediaMaxVolume() {
        AudioManager am = (AudioManager) getSystemService(AUDIO_SERVICE);
        return am != null ? Math.max(1, am.getStreamMaxVolume(AudioManager.STREAM_MUSIC)) : 15;
    }

    public void setMediaVolume(int vol) {
        AudioManager am = (AudioManager) getSystemService(AUDIO_SERVICE);
        if (am != null) {
            int max = am.getStreamMaxVolume(AudioManager.STREAM_MUSIC);
            am.setStreamVolume(AudioManager.STREAM_MUSIC, Math.max(0, Math.min(max, vol)), 0);
        }
    }

    public boolean enterPip(int w, int h) {
        if (Build.VERSION.SDK_INT < 26) return false;
        try {
            int rw = w > 0 ? w : 16;
            int rh = h > 0 ? h : 9;
            if (rw * 100 > rh * 239) { rw = 239; rh = 100; }
            else if (rh * 100 > rw * 239) { rw = 100; rh = 239; }
            PictureInPictureParams params = new PictureInPictureParams.Builder()
                .setAspectRatio(new Rational(rw, rh))
                .build();
            return enterPictureInPictureMode(params);
        } catch (Throwable ignored) {
            return false;
        }
    }

    public void pickDocument(int reqCode, String mime) {
        resultCbEnabled = true;
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(mime != null && !mime.isEmpty() ? mime : "*/*");
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        try { startActivityForResult(i, reqCode); } catch (Exception ignored) {}
    }

    public void createDocument(int reqCode, String mime, String defaultName) {
        resultCbEnabled = true;
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType(mime != null && !mime.isEmpty() ? mime : "application/octet-stream");
        if (defaultName != null && !defaultName.isEmpty()) i.putExtra(Intent.EXTRA_TITLE, defaultName);
        try { startActivityForResult(i, reqCode); } catch (Exception ignored) {}
    }

    public int openContentFd(String uriStr, String mode) {
        try {
            Uri uri = Uri.parse(uriStr);
            ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, mode != null && !mode.isEmpty() ? mode : "r");
            return pfd != null ? pfd.detachFd() : -1;
        } catch (Exception ignored) {
            return -1;
        }
    }

    public boolean hasMediaPermission() {
        if (Build.VERSION.SDK_INT >= 33) {
            return checkSelfPermission(Manifest.permission.READ_MEDIA_VIDEO) == PackageManager.PERMISSION_GRANTED;
        }
        return checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED;
    }

    public void requestMediaPermission() {
        resultCbEnabled = true;
        if (Build.VERSION.SDK_INT >= 33) {
            requestPermissions(new String[]{Manifest.permission.READ_MEDIA_VIDEO}, 99);
        } else {
            requestPermissions(new String[]{Manifest.permission.READ_EXTERNAL_STORAGE}, 99);
        }
    }

    public boolean hasAllFilesAccess() {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return hasMediaPermission();
    }

    public void openAllFilesSettings() {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName()));
                startActivity(i);
            } catch (Exception ignored) {
                try { startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); } catch (Exception ignored2) {}
            }
        }
    }

    public String queryMediaVideos() {
        if (!hasMediaPermission() && !hasAllFilesAccess()) return "";
        StringBuilder sb = new StringBuilder(4096);
        Uri col = Build.VERSION.SDK_INT >= 29
            ? MediaStore.Video.Media.getContentUri(MediaStore.VOLUME_EXTERNAL)
            : MediaStore.Video.Media.EXTERNAL_CONTENT_URI;
        String[] proj = new String[]{
            MediaStore.Video.Media._ID,
            MediaStore.Video.Media.DISPLAY_NAME,
            MediaStore.Video.Media.DATA,
            MediaStore.Video.Media.SIZE,
            MediaStore.Video.Media.DURATION,
            MediaStore.Video.Media.WIDTH,
            MediaStore.Video.Media.HEIGHT,
            MediaStore.Video.Media.DATE_MODIFIED,
            MediaStore.Video.Media.BUCKET_DISPLAY_NAME
        };
        try (Cursor c = getContentResolver().query(col, proj, MediaStore.Video.Media.SIZE + " > 0", null,
                MediaStore.Video.Media.DATE_MODIFIED + " DESC")) {
            if (c == null) return "";
            int cId = c.getColumnIndex(MediaStore.Video.Media._ID);
            int cNm = c.getColumnIndex(MediaStore.Video.Media.DISPLAY_NAME);
            int cDt = c.getColumnIndex(MediaStore.Video.Media.DATA);
            int cSz = c.getColumnIndex(MediaStore.Video.Media.SIZE);
            int cDu = c.getColumnIndex(MediaStore.Video.Media.DURATION);
            int cW  = c.getColumnIndex(MediaStore.Video.Media.WIDTH);
            int cH  = c.getColumnIndex(MediaStore.Video.Media.HEIGHT);
            int cMd = c.getColumnIndex(MediaStore.Video.Media.DATE_MODIFIED);
            int cBk = c.getColumnIndex(MediaStore.Video.Media.BUCKET_DISPLAY_NAME);
            int rows = 0;
            while (c.moveToNext() && rows < 256) {
                long id = cId >= 0 ? c.getLong(cId) : 0L;
                long sz = cSz >= 0 ? c.getLong(cSz) : 0L;
                if (sz <= 0L) continue;
                String nm = (cNm >= 0 && !c.isNull(cNm)) ? c.getString(cNm) : "";
                String path = (cDt >= 0 && !c.isNull(cDt)) ? c.getString(cDt) : "";
                long dur = cDu >= 0 ? c.getLong(cDu) : 0L;
                int w = cW >= 0 ? c.getInt(cW) : 0;
                int h = cH >= 0 ? c.getInt(cH) : 0;
                long md = cMd >= 0 ? c.getLong(cMd) : 0L;
                String bk = (cBk >= 0 && !c.isNull(cBk)) ? c.getString(cBk) : "Storage";
                Uri u = ContentUris.withAppendedId(col, id);
                sb.append(u.toString().replace('\t', ' ').replace('\n', ' ')).append('\t')
                  .append(path.replace('\t', ' ').replace('\n', ' ')).append('\t')
                  .append(nm.replace('\t', ' ').replace('\n', ' ')).append('\t')
                  .append(sz).append('\t').append(dur).append('\t')
                  .append(w).append('\t').append(h).append('\t')
                  .append(md).append('\t')
                  .append(bk.replace('\t', ' ').replace('\n', ' ')).append('\n');
                rows++;
            }
        } catch (Throwable ignored) {}
        return sb.toString();
    }

    public boolean extractAsset(String assetName, String dstPath) {
        try {
            File out = new File(dstPath);
            if (out.exists() && out.length() > 0) return true;
            File p = out.getParentFile();
            if (p != null && !p.exists()) p.mkdirs();
            try (InputStream is = getAssets().open(assetName);
                 FileOutputStream fos = new FileOutputStream(out)) {
                byte[] buf = new byte[8192];
                int n;
                while ((n = is.read(buf)) > 0) fos.write(buf, 0, n);
            }
            return true;
        } catch (Exception ignored) {
            return false;
        }
    }

    public String getInternalFilesDir() {
        return getFilesDir().getAbsolutePath();
    }
}
