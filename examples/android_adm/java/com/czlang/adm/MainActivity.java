package com.czlang.adm;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.text.TextUtils;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.DownloadListener;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Spinner;
import android.widget.ArrayAdapter;
import android.widget.TextView;
import android.widget.Toast;
import org.json.JSONArray;
import org.json.JSONObject;
import java.io.File;

/**
 * CzDM — ADM-inspired Android Download Manager powered by pure Cz-lang ARM64 engine (zero-NDK, zero-Gradle).
 * Features: multi-thread Range downloads (1-16T), crash-safe pause/resume, auto-resume/retry, queue concurrency,
 * real-time speed limiter, category auto-folders + filter/sort, scheduler, Wi-Fi only guard, dark/light theme,
 * clipboard & intent interception, foreground service, and built-in ADM-style WebView browser.
 */
public final class MainActivity extends Activity {
    private static final String[] CAT_LABELS = {"All", "Video", "Music", "Docs", "Archive", "APK", "Image", "Other"};
    private static final int[] CAT_VALUES = {-1, 1, 2, 3, 4, 5, 6, 0};
    private static final String[] SORT_LABELS = {"Date", "Name", "Size", "Progress"};
    private static final String[] STATE_NAMES = {"Pending", "Probing", "Downloading", "Paused", "Completed", "Failed", "Scheduled"};
    private static final int[] SPEED_PRESETS = {0, 256, 512, 1024, 2048, 5120};
    private static final String[] SPEED_LABELS = {"Unlimited", "256 KB/s", "512 KB/s", "1 MB/s", "2 MB/s", "5 MB/s"};
    private static final String[] SCHED_LABELS = {"Start Now", "In 1 min", "In 5 min", "In 15 min", "In 30 min", "In 1 hour"};
    private static final long[] SCHED_MS = {0, 60_000L, 300_000L, 900_000L, 1_800_000L, 3_600_000L};

    private static final String UA_MOBILE = "Mozilla/5.0 (Linux; Android 14; Mobile) AppleWebKit/537.36 Chrome/126.0 Mobile Safari/537.36 CzDM/1.0";
    private static final String UA_DESKTOP = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/126.0 Safari/537.36 CzDM/1.0";

    private Handler handler;
    private Runnable tickTask;
    private boolean darkTheme = true;
    private int activeTab = 0;       // 0=Queue, 1=Done, 2=Browser
    private int filterCat = -1;
    private int sortMode = 0;
    private boolean desktopUa = false;
    private boolean serviceRunning = false;
    private String baseDirPath;
    private String lastJson = "";

    private LinearLayout rootLayout;
    private LinearLayout headerLayout;
    private TextView speedBadge;
    private TextView tabQueue, tabDone, tabBrowser;
    private HorizontalScrollView chipScroll;
    private LinearLayout chipRow;
    private ScrollView listScroll;
    private LinearLayout listContainer;
    private LinearLayout browserPane;
    private EditText addrBar;
    private WebView webView;
    private Button uaBtn;
    private SharedPreferences prefs;

    // Theme colors
    private int cBg, cCard, cText, cSub, cAccent, cBorder, cBtnBg;

    private void applyPalette() {
        if (darkTheme) {
            cBg = 0xFF09090B; cCard = 0xFF18181B; cText = 0xFFF4F4F5;
            cSub = 0xFFA1A1AA; cAccent = 0xFF06B6D4; cBorder = 0xFF27272A; cBtnBg = 0xFF27272A;
        } else {
            cBg = 0xFFF1F5F9; cCard = 0xFFFFFFFF; cText = 0xFF0F172A;
            cSub = 0xFF475569; cAccent = 0xFF0284C7; cBorder = 0xFFCBD5E1; cBtnBg = 0xFFE2E8F0;
        }
    }

    private int dp(int v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private GradientDrawable roundRect(int fill, int stroke, int radDp) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fill);
        gd.setCornerRadius(dp(radDp));
        if (stroke != 0) gd.setStroke(dp(1), stroke);
        return gd;
    }

    private static String fmtBytes(long b) {
        if (b < 0) return "?";
        if (b < 1024) return b + " B";
        if (b < 1024 * 1024) return String.format("%.1f KB", b / 1024.0);
        if (b < 1024L * 1024 * 1024) return String.format("%.2f MB", b / (1024.0 * 1024.0));
        return String.format("%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
    }

    private static String fmtEta(long s) {
        if (s < 0) return "--";
        if (s < 60) return s + "s";
        if (s < 3600) return (s / 60) + "m " + (s % 60) + "s";
        return (s / 3600) + "h " + ((s % 3600) / 60) + "m";
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        prefs = getSharedPreferences("czdm_ui", MODE_PRIVATE);
        darkTheme = prefs.getBoolean("dark", true);
        applyPalette();

        if (Build.VERSION.SDK_INT >= 33 && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS}, 42);
        }

        File dl = getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS);
        if (dl == null) dl = new File(getFilesDir(), "CzDM");
        File root = new File(dl, "CzDM");
        if (!root.exists()) root.mkdirs();
        baseDirPath = root.getAbsolutePath();
        NativeEngine.init(baseDirPath);
        updateNetworkState();

        buildUi();
        handleIncomingIntent(getIntent());

        handler = new Handler(Looper.getMainLooper());
        tickTask = new Runnable() {
            @Override
            public void run() {
                updateNetworkState();
                long now = System.currentTimeMillis();
                NativeEngine.tick(now);
                String json = NativeEngine.getSnapshotJson(filterCat, sortMode);
                if (!json.equals(lastJson)) {
                    lastJson = json;
                    refreshView(json);
                }
                handler.postDelayed(this, 450);
            }
        };
        handler.post(tickTask);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        handleIncomingIntent(intent);
    }

    private void handleIncomingIntent(Intent intent) {
        if (intent == null) return;
        String action = intent.getAction();
        String url = null;
        if (Intent.ACTION_VIEW.equals(action) && intent.getData() != null) {
            url = intent.getData().toString();
        } else if (Intent.ACTION_SEND.equals(action)) {
            String txt = intent.getStringExtra(Intent.EXTRA_TEXT);
            if (txt != null && (txt.startsWith("http://") || txt.startsWith("https://"))) url = txt.trim();
        }
        if (url != null) {
            showAddDialog(url);
        }
    }

    private void updateNetworkState() {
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
        NativeEngine.setNetworkState(online, wifi);
    }

    private void buildUi() {
        rootLayout = new LinearLayout(this);
        rootLayout.setOrientation(LinearLayout.VERTICAL);
        rootLayout.setBackgroundColor(cBg);

        // Header bar
        headerLayout = new LinearLayout(this);
        headerLayout.setOrientation(LinearLayout.HORIZONTAL);
        headerLayout.setGravity(Gravity.CENTER_VERTICAL);
        headerLayout.setPadding(dp(14), dp(12), dp(12), dp(10));
        headerLayout.setBackgroundColor(cCard);

        TextView title = new TextView(this);
        title.setText("CzDM");
        title.setTextColor(cText);
        title.setTextSize(20f);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        headerLayout.addView(title);

        speedBadge = new TextView(this);
        speedBadge.setText("↓ 0 B/s");
        speedBadge.setTextColor(cAccent);
        speedBadge.setTextSize(12f);
        speedBadge.setPadding(dp(10), dp(4), dp(10), dp(4));
        speedBadge.setBackground(roundRect(cBtnBg, 0, 12));
        LinearLayout.LayoutParams sblp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sblp.leftMargin = dp(10);
        headerLayout.addView(speedBadge, sblp);

        View spacer = new View(this);
        headerLayout.addView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));

        Button btnSort = makeIconBtn("Sort", v -> showSortDialog());
        Button btnAdd = makeAccentBtn("+", v -> showAddDialog(readClipboardUrl()));
        Button btnCfg = makeIconBtn("⚙", v -> showSettingsDialog());
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(36));
        blp.leftMargin = dp(6);
        headerLayout.addView(btnSort, blp);
        headerLayout.addView(btnCfg, blp);
        LinearLayout.LayoutParams alp = new LinearLayout.LayoutParams(dp(40), dp(36));
        alp.leftMargin = dp(6);
        headerLayout.addView(btnAdd, alp);
        rootLayout.addView(headerLayout);

        // Tabs: Queue | Done | Browser
        LinearLayout tabRow = new LinearLayout(this);
        tabRow.setOrientation(LinearLayout.HORIZONTAL);
        tabRow.setBackgroundColor(cCard);
        tabRow.setPadding(dp(8), 0, dp(8), dp(6));
        tabQueue = makeTab("Queue", 0);
        tabDone = makeTab("Done", 1);
        tabBrowser = makeTab("Browser", 2);
        tabRow.addView(tabQueue, new LinearLayout.LayoutParams(0, dp(38), 1f));
        tabRow.addView(tabDone, new LinearLayout.LayoutParams(0, dp(38), 1f));
        tabRow.addView(tabBrowser, new LinearLayout.LayoutParams(0, dp(38), 1f));
        rootLayout.addView(tabRow);

        // Category chips
        chipScroll = new HorizontalScrollView(this);
        chipScroll.setHorizontalScrollBarEnabled(false);
        chipRow = new LinearLayout(this);
        chipRow.setOrientation(LinearLayout.HORIZONTAL);
        chipRow.setPadding(dp(10), dp(8), dp(10), dp(6));
        chipScroll.addView(chipRow);
        rebuildChips();
        rootLayout.addView(chipScroll);

        // Download list container
        listScroll = new ScrollView(this);
        listContainer = new LinearLayout(this);
        listContainer.setOrientation(LinearLayout.VERTICAL);
        listContainer.setPadding(dp(10), dp(4), dp(10), dp(24));
        listScroll.addView(listContainer);
        rootLayout.addView(listScroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        // Built-in ADM Browser Pane
        buildBrowserPane();
        rootLayout.addView(browserPane, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        updateTabStyles();
        setContentView(rootLayout);
    }

    private void buildBrowserPane() {
        browserPane = new LinearLayout(this);
        browserPane.setOrientation(LinearLayout.VERTICAL);
        browserPane.setVisibility(View.GONE);

        LinearLayout nav = new LinearLayout(this);
        nav.setOrientation(LinearLayout.HORIZONTAL);
        nav.setGravity(Gravity.CENTER_VERTICAL);
        nav.setPadding(dp(6), dp(6), dp(6), dp(6));
        nav.setBackgroundColor(cCard);

        Button bBack = makeIconBtn("◀", v -> { if (webView.canGoBack()) webView.goBack(); });
        Button bFwd = makeIconBtn("▶", v -> { if (webView.canGoForward()) webView.goForward(); });
        addrBar = new EditText(this);
        addrBar.setSingleLine(true);
        addrBar.setTextSize(13f);
        addrBar.setTextColor(cText);
        addrBar.setHintTextColor(cSub);
        addrBar.setHint("https://...");
        addrBar.setBackground(roundRect(cBtnBg, 0, 8));
        addrBar.setPadding(dp(10), dp(6), dp(10), dp(6));
        addrBar.setText("https://advancedapp.kz");
        Button bGo = makeAccentBtn("Go", v -> loadBrowserUrl(addrBar.getText().toString()));
        uaBtn = makeIconBtn("Mob", v -> {
            desktopUa = !desktopUa;
            uaBtn.setText(desktopUa ? "Desk" : "Mob");
            webView.getSettings().setUserAgentString(desktopUa ? UA_DESKTOP : UA_MOBILE);
            webView.reload();
        });

        nav.addView(bBack, new LinearLayout.LayoutParams(dp(36), dp(36)));
        nav.addView(bFwd, new LinearLayout.LayoutParams(dp(36), dp(36)));
        LinearLayout.LayoutParams ablp = new LinearLayout.LayoutParams(0, dp(36), 1f);
        ablp.leftMargin = dp(4); ablp.rightMargin = dp(4);
        nav.addView(addrBar, ablp);
        nav.addView(bGo, new LinearLayout.LayoutParams(dp(44), dp(36)));
        LinearLayout.LayoutParams ualp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(36));
        ualp.leftMargin = dp(4);
        nav.addView(uaBtn, ualp);
        browserPane.addView(nav);

        webView = new WebView(this);
        WebSettings ws = webView.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        ws.setUserAgentString(UA_MOBILE);
        webView.setWebChromeClient(new WebChromeClient());
        webView.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageFinished(WebView view, String url) {
                addrBar.setText(url);
            }
        });
        webView.setDownloadListener(new DownloadListener() {
            @Override
            public void onDownloadStart(String url, String ua, String cd, String mime, long len) {
                Toast.makeText(MainActivity.this, "Intercepted download!", Toast.LENGTH_SHORT).show();
                showAddDialog(url);
            }
        });
        browserPane.addView(webView, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
    }

    private void loadBrowserUrl(String raw) {
        String u = raw.trim();
        if (!u.startsWith("http://") && !u.startsWith("https://")) u = "https://" + u;
        webView.loadUrl(u);
    }

    private TextView makeTab(String label, final int idx) {
        TextView tv = new TextView(this);
        tv.setText(label);
        tv.setGravity(Gravity.CENTER);
        tv.setTextSize(13f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setOnClickListener(v -> {
            activeTab = idx;
            updateTabStyles();
            if (idx == 2 && webView.getUrl() == null) loadBrowserUrl(addrBar.getText().toString());
            if (!lastJson.isEmpty()) refreshView(lastJson);
        });
        return tv;
    }

    private void updateTabStyles() {
        TextView[] tabs = {tabQueue, tabDone, tabBrowser};
        for (int i = 0; i < tabs.length; i++) {
            boolean sel = i == activeTab;
            tabs[i].setTextColor(sel ? cAccent : cSub);
            tabs[i].setBackground(sel ? roundRect(cBtnBg, cAccent, 10) : null);
        }
        chipScroll.setVisibility(activeTab == 2 ? View.GONE : View.VISIBLE);
        listScroll.setVisibility(activeTab == 2 ? View.GONE : View.VISIBLE);
        browserPane.setVisibility(activeTab == 2 ? View.VISIBLE : View.GONE);
    }

    private void rebuildChips() {
        chipRow.removeAllViews();
        for (int i = 0; i < CAT_LABELS.length; i++) {
            final int cv = CAT_VALUES[i];
            boolean sel = cv == filterCat;
            TextView tv = new TextView(this);
            tv.setText(CAT_LABELS[i]);
            tv.setTextSize(12f);
            tv.setTextColor(sel ? 0xFFFFFFFF : cSub);
            tv.setPadding(dp(12), dp(6), dp(12), dp(6));
            tv.setBackground(roundRect(sel ? cAccent : cCard, sel ? 0 : cBorder, 14));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(6);
            tv.setOnClickListener(v -> {
                filterCat = cv;
                rebuildChips();
                lastJson = "";
            });
            chipRow.addView(tv, lp);
        }
    }

    private Button makeIconBtn(String txt, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(txt);
        b.setAllCaps(false);
        b.setTextSize(12f);
        b.setTextColor(cText);
        b.setPadding(dp(10), 0, dp(10), 0);
        b.setBackground(roundRect(cBtnBg, 0, 8));
        b.setOnClickListener(l);
        return b;
    }

    private Button makeAccentBtn(String txt, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(txt);
        b.setAllCaps(false);
        b.setTextSize(15f);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setTextColor(0xFFFFFFFF);
        b.setPadding(dp(10), 0, dp(10), 0);
        b.setBackground(roundRect(cAccent, 0, 8));
        b.setOnClickListener(l);
        return b;
    }

    private String readClipboardUrl() {
        try {
            ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            if (cm != null && cm.hasPrimaryClip()) {
                ClipData cd = cm.getPrimaryClip();
                if (cd != null && cd.getItemCount() > 0) {
                    CharSequence cs = cd.getItemAt(0).coerceToText(this);
                    if (cs != null) {
                        String s = cs.toString().trim();
                        if (s.startsWith("http://") || s.startsWith("https://")) return s;
                    }
                }
            }
        } catch (Exception ignored) {}
        return "";
    }

    private void syncForegroundService(int active, long speed) {
        if (active > 0) {
            Intent svc = new Intent(this, DownloadService.class);
            svc.putExtra(DownloadService.EXTRA_TEXT, active + " active  •  " + fmtBytes(speed) + "/s");
            if (Build.VERSION.SDK_INT >= 26) startForegroundService(svc);
            else startService(svc);
            serviceRunning = true;
        } else if (serviceRunning) {
            stopService(new Intent(this, DownloadService.class));
            serviceRunning = false;
        }
    }

    private void refreshView(String json) {
        if (activeTab == 2) return;
        try {
            JSONObject root = new JSONObject(json);
            long aggSpd = root.optLong("speed", 0);
            int active = root.optInt("active", 0);
            speedBadge.setText("↓ " + fmtBytes(aggSpd) + "/s");
            syncForegroundService(active, aggSpd);

            JSONArray tasks = root.optJSONArray("tasks");
            listContainer.removeAllViews();
            int shown = 0;
            if (tasks != null) {
                for (int i = 0; i < tasks.length(); i++) {
                    JSONObject t = tasks.getJSONObject(i);
                    int st = t.optInt("state", 0);
                    boolean isDone = st == 4;
                    if (activeTab == 0 && isDone) continue;
                    if (activeTab == 1 && !isDone) continue;
                    listContainer.addView(buildTaskCard(t));
                    shown++;
                }
            }
            if (shown == 0) {
                TextView empty = new TextView(this);
                empty.setText(activeTab == 0
                    ? "Queue is empty.\nTap + to add a download or open Browser tab."
                    : "No completed downloads yet.");
                empty.setTextColor(cSub);
                empty.setTextSize(14f);
                empty.setGravity(Gravity.CENTER);
                empty.setPadding(dp(24), dp(48), dp(24), dp(24));
                listContainer.addView(empty);
            }
        } catch (Exception ignored) {}
    }

    private View buildTaskCard(JSONObject t) {
        int id = t.optInt("id");
        String name = t.optString("name", "file");
        String url = t.optString("url", "");
        String err = t.optString("err", "");
        String path = t.optString("path", "");
        int cat = t.optInt("cat", 0);
        int st = t.optInt("state", 0);
        long total = t.optLong("total", -1);
        long done = t.optLong("done", 0);
        long spd = t.optLong("speed", 0);
        long eta = t.optLong("eta", -1);
        int threads = t.optInt("threads", 1);
        int ranges = t.optInt("ranges", 0);
        JSONArray segs = t.optJSONArray("segs");

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(roundRect(cCard, cBorder, 12));
        card.setPadding(dp(12), dp(10), dp(12), dp(10));
        LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        clp.bottomMargin = dp(8);
        card.setLayoutParams(clp);

        // Top row: filename + thread badge
        LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.setGravity(Gravity.CENTER_VERTICAL);
        TextView tvName = new TextView(this);
        tvName.setText(name);
        tvName.setTextColor(cText);
        tvName.setTextSize(14f);
        tvName.setTypeface(Typeface.DEFAULT_BOLD);
        tvName.setSingleLine(true);
        tvName.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        top.addView(tvName, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        String catName = (cat >= 1 && cat <= 6) ? CAT_LABELS[cat] : "Other";
        TextView badge = new TextView(this);
        badge.setText(catName + " • " + threads + "T" + (ranges == 1 ? "" : " (1x)"));
        badge.setTextColor(cAccent);
        badge.setTextSize(10f);
        badge.setPadding(dp(6), dp(2), dp(6), dp(2));
        badge.setBackground(roundRect(cBtnBg, 0, 6));
        top.addView(badge);
        card.addView(top);

        // Multi-thread segment progress bar!
        SegmentBarView bar = new SegmentBarView(this);
        bar.setData(segs, st, total, done, darkTheme);
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(8));
        barLp.topMargin = dp(8); barLp.bottomMargin = dp(6);
        card.addView(bar, barLp);

        // Metrics row
        String pctStr = total > 0 ? String.format("%.1f%%", Math.min(100.0, (done * 100.0) / total)) : "";
        String stLabel = (st >= 0 && st < STATE_NAMES.length) ? STATE_NAMES[st] : "?";
        String meta = fmtBytes(done) + " / " + fmtBytes(total) + (pctStr.isEmpty() ? "" : " (" + pctStr + ")") + "  •  " + stLabel;
        if (st == 2) meta += "  •  " + fmtBytes(spd) + "/s  •  ETA " + fmtEta(eta);
        else if (st == 5 && !err.isEmpty()) meta += "  •  " + err;
        TextView tvMeta = new TextView(this);
        tvMeta.setText(meta);
        tvMeta.setTextColor(st == 5 ? 0xFFEF4444 : cSub);
        tvMeta.setTextSize(11f);
        card.addView(tvMeta);

        // Action buttons
        LinearLayout acts = new LinearLayout(this);
        acts.setOrientation(LinearLayout.HORIZONTAL);
        acts.setPadding(0, dp(8), 0, 0);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(32));
        blp.rightMargin = dp(6);

        if (st == 2 || st == 1 || st == 0 || st == 6) {
            acts.addView(makeIconBtn("Pause", v -> { NativeEngine.pauseTask(id); lastJson = ""; }), blp);
        } else if (st == 3 || st == 5) {
            acts.addView(makeIconBtn(st == 5 ? "Retry" : "Resume", v -> { NativeEngine.resumeTask(id); lastJson = ""; }), blp);
        } else if (st == 4) {
            acts.addView(makeIconBtn("Path", v -> new AlertDialog.Builder(this)
                .setTitle(name)
                .setMessage("Saved to:\n" + path + "\n\nURL:\n" + url)
                .setPositiveButton("OK", null).show()), blp);
        }
        acts.addView(makeIconBtn("Delete", v -> new AlertDialog.Builder(this)
            .setTitle("Remove \"" + name + "\"?")
            .setPositiveButton("Remove + File", (d, w) -> { NativeEngine.removeTask(id, 1); lastJson = ""; })
            .setNeutralButton("List Only", (d, w) -> { NativeEngine.removeTask(id, 0); lastJson = ""; })
            .setNegativeButton("Cancel", null)
            .show()), blp);
        card.addView(acts);
        return card;
    }

    private void showSortDialog() {
        new AlertDialog.Builder(this)
            .setTitle("Sort downloads by")
            .setSingleChoiceItems(SORT_LABELS, sortMode, (d, which) -> {
                sortMode = which; lastJson = ""; d.dismiss();
            }).show();
    }

    private void showAddDialog(String prefillUrl) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(18), dp(12), dp(18), dp(6));

        EditText etUrl = new EditText(this);
        etUrl.setHint("https://example.com/file.zip");
        etUrl.setInputType(InputType.TYPE_TEXT_VARIATION_URI);
        if (prefillUrl != null && !prefillUrl.isEmpty()) etUrl.setText(prefillUrl);
        box.addView(etUrl);

        EditText etName = new EditText(this);
        etName.setHint("Filename (optional, auto-detected)");
        box.addView(etName);

        TextView tvTh = new TextView(this);
        int defTh = 8;
        try { defTh = new JSONObject(lastJson).optInt("def_threads", 8); } catch (Exception ignored) {}
        tvTh.setText("Threads: " + defTh);
        tvTh.setPadding(0, dp(10), 0, dp(2));
        box.addView(tvTh);

        SeekBar sb = new SeekBar(this);
        sb.setMax(15);
        sb.setProgress(Math.max(0, defTh - 1));
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean u) { tvTh.setText("Threads: " + (p + 1)); }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        });
        box.addView(sb);

        TextView tvSc = new TextView(this);
        tvSc.setText("Schedule:");
        tvSc.setPadding(0, dp(10), 0, dp(2));
        box.addView(tvSc);

        Spinner spSched = new Spinner(this);
        spSched.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_spinner_dropdown_item, SCHED_LABELS));
        box.addView(spSched);

        new AlertDialog.Builder(this)
            .setTitle("Add Download")
            .setView(box)
            .setPositiveButton("Start", (d, w) -> {
                String u = etUrl.getText().toString().trim();
                String nm = etName.getText().toString().trim();
                int threads = sb.getProgress() + 1;
                long sched = SCHED_MS[spSched.getSelectedItemPosition()];
                long schedAt = sched > 0 ? System.currentTimeMillis() + sched : 0;
                int id = NativeEngine.addTask(u, nm.isEmpty() ? null : nm, threads, schedAt);
                if (id <= 0) {
                    Toast.makeText(this, "Invalid URL (use http:// or https://)", Toast.LENGTH_SHORT).show();
                } else {
                    activeTab = 0; updateTabStyles(); lastJson = "";
                    Toast.makeText(this, "Added #" + id + " (" + threads + "T)", Toast.LENGTH_SHORT).show();
                }
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private void showSettingsDialog() {
        int maxConc = 3, defTh = 8, spdLim = 0, wifiOnly = 0, autoRes = 1;
        try {
            JSONObject r = new JSONObject(lastJson);
            maxConc = r.optInt("max_conc", 3);
            defTh = r.optInt("def_threads", 8);
            spdLim = r.optInt("speed_limit", 0);
            wifiOnly = r.optInt("wifi_only", 0);
            autoRes = r.optInt("auto_resume", 1);
        } catch (Exception ignored) {}

        ScrollView sv = new ScrollView(this);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(18), dp(12), dp(18), dp(6));

        TextView tvMc = new TextView(this);
        tvMc.setText("Max simultaneous downloads: " + maxConc);
        box.addView(tvMc);
        SeekBar sbMc = new SeekBar(this);
        sbMc.setMax(4); sbMc.setProgress(Math.max(0, maxConc - 1));
        sbMc.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean u) { tvMc.setText("Max simultaneous downloads: " + (p + 1)); }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        });
        box.addView(sbMc);

        TextView tvDt = new TextView(this);
        tvDt.setText("Default threads per file: " + defTh);
        tvDt.setPadding(0, dp(8), 0, 0);
        box.addView(tvDt);
        SeekBar sbDt = new SeekBar(this);
        sbDt.setMax(15); sbDt.setProgress(Math.max(0, defTh - 1));
        sbDt.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean u) { tvDt.setText("Default threads per file: " + (p + 1)); }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {}
        });
        box.addView(sbDt);

        TextView tvSl = new TextView(this);
        tvSl.setText("Speed limit:");
        tvSl.setPadding(0, dp(8), 0, 0);
        box.addView(tvSl);
        Spinner spSl = new Spinner(this);
        spSl.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_spinner_dropdown_item, SPEED_LABELS));
        int selIdx = 0;
        for (int i = 0; i < SPEED_PRESETS.length; i++) if (SPEED_PRESETS[i] == spdLim) selIdx = i;
        spSl.setSelection(selIdx);
        box.addView(spSl);

        CheckBox cbWifi = new CheckBox(this);
        cbWifi.setText("Wi-Fi only"); cbWifi.setChecked(wifiOnly != 0);
        box.addView(cbWifi);

        CheckBox cbAuto = new CheckBox(this);
        cbAuto.setText("Auto-resume on error / reconnect"); cbAuto.setChecked(autoRes != 0);
        box.addView(cbAuto);

        CheckBox cbDark = new CheckBox(this);
        cbDark.setText("Dark theme"); cbDark.setChecked(darkTheme);
        box.addView(cbDark);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setPadding(0, dp(8), 0, dp(4));
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(0, dp(36), 1f);
        rlp.rightMargin = dp(6);
        row.addView(makeIconBtn("Pause All", v -> { NativeEngine.pauseAll(); lastJson = ""; }), rlp);
        row.addView(makeIconBtn("Resume All", v -> { NativeEngine.resumeAll(); lastJson = ""; }), new LinearLayout.LayoutParams(0, dp(36), 1f));
        box.addView(row);

        TextView about = new TextView(this);
        about.setText("\n" + NativeEngine.getEngineInfo());
        about.setTextSize(11f);
        about.setTextColor(0xFF94A3B8);
        box.addView(about);

        sv.addView(box);
        new AlertDialog.Builder(this)
            .setTitle("Settings & Queue")
            .setView(sv)
            .setPositiveButton("Save", (d, w) -> {
                NativeEngine.setSettings(
                    sbMc.getProgress() + 1,
                    sbDt.getProgress() + 1,
                    SPEED_PRESETS[spSl.getSelectedItemPosition()],
                    cbWifi.isChecked() ? 1 : 0,
                    cbAuto.isChecked() ? 1 : 0
                );
                boolean newDark = cbDark.isChecked();
                if (newDark != darkTheme) {
                    darkTheme = newDark;
                    prefs.edit().putBoolean("dark", darkTheme).apply();
                    applyPalette();
                    buildUi();
                }
                lastJson = "";
            })
            .setNegativeButton("Close", null)
            .show();
    }

    @Override
    protected void onDestroy() {
        if (handler != null && tickTask != null) handler.removeCallbacks(tickTask);
        if (!serviceRunning) NativeEngine.shutdown();
        super.onDestroy();
    }
}
