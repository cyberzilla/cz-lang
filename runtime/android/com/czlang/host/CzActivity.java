package com.czlang.host;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.graphics.Insets;
import android.graphics.drawable.GradientDrawable;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.View;
import android.view.WindowInsets;
import android.webkit.DownloadListener;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.ArrayAdapter;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.Toast;
import java.io.File;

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

    private static boolean libLoaded = false;
    private Handler handler;
    private Runnable timerRun;
    private int timerMs = 0;
    private SharedPreferences prefs;

    private native void czOnCreate(CzActivity self, String baseDir, String intentUrl);
    private native void czOnIntent(String intentUrl);
    private native void czOnEvent(int kind, int id, int arg1, String text);
    private native void czOnTick(long nowMs, int online, int wifi);
    private native void czOnDestroy();

    private void ensureLib() {
        if (libLoaded) return;
        String lib = "czapp";
        try {
            ActivityInfo ai = getPackageManager().getActivityInfo(getComponentName(), PackageManager.GET_META_DATA);
            if (ai.metaData != null) {
                String v = ai.metaData.getString("cz.lib");
                if (v != null && !v.isEmpty()) lib = v;
            }
        } catch (Exception ignored) {}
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
        ensureLib();
        prefs = getSharedPreferences("cz_prefs", MODE_PRIVATE);
        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 42);
        }
        File dl = getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS);
        if (dl == null) dl = new File(getFilesDir(), "files");
        if (!dl.exists()) dl.mkdirs();
        handler = new Handler(Looper.getMainLooper());
        czOnCreate(this, dl.getAbsolutePath(), extractIntentUrl(getIntent()));
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        String u = extractIntentUrl(intent);
        if (!u.isEmpty()) czOnIntent(u);
    }

    @Override
    protected void onDestroy() {
        stopTimer();
        czOnDestroy();
        super.onDestroy();
    }

    // Apply system-bar / notch / IME safe-area insets automatically for edge-to-edge (API 35/36+)
    @Override
    public void setContentView(View view) {
        if (Build.VERSION.SDK_INT >= 20 && view != null) {
            view.setFitsSystemWindows(true);
            view.setOnApplyWindowInsetsListener((v, insets) -> {
                int l, t, r, b;
                if (Build.VERSION.SDK_INT >= 30) {
                    Insets ins = insets.getInsets(
                        WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime()
                    );
                    l = ins.left; t = ins.top; r = ins.right; b = ins.bottom;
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
        super.setContentView(view);
        if (Build.VERSION.SDK_INT >= 20 && view != null) {
            view.requestApplyInsets();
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
        v.setOnClickListener(view -> czOnEvent(EVT_CLICK, id, 0, ""));
    }

    public void attachSeek(SeekBar sb, final int id) {
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean u) { czOnEvent(EVT_SEEK, id, p, ""); }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        });
    }

    public void attachCheck(CheckBox cb, final int id) {
        cb.setOnCheckedChangeListener((CompoundButton b, boolean c) -> czOnEvent(EVT_CHECK, id, c ? 1 : 0, ""));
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
                czOnEvent(EVT_WEB_FINISHED, id, 0, url != null ? url : "");
            }
        });
        wv.setDownloadListener((url, userAgent, cd, mime, len) ->
            czOnEvent(EVT_WEB_DOWNLOAD, id, 0, url != null ? url : ""));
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
        timerRun = new Runnable() {
            @Override public void run() {
                int nf = getNetworkFlags();
                czOnTick(System.currentTimeMillis(), nf & 1, (nf >> 1) & 1);
                if (handler != null && timerMs > 0) handler.postDelayed(this, timerMs);
            }
        };
        handler.post(timerRun);
    }

    public void stopTimer() {
        timerMs = 0;
        if (handler != null && timerRun != null) {
            handler.removeCallbacks(timerRun);
            timerRun = null;
        }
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
}
