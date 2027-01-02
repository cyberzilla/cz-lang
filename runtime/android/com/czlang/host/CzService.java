package com.czlang.host;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.os.Build;
import android.os.IBinder;

/**
 * Generic reusable foreground Service host for Cz-lang Android apps.
 * Contains zero app-specific logic; all title/text/channel values come from Cz via Intent extras.
 */
public final class CzService extends Service {
    public static final String EXTRA_CHANNEL = "cz_channel";
    public static final String EXTRA_TITLE   = "cz_title";
    public static final String EXTRA_TEXT    = "cz_text";
    public static final String EXTRA_ID      = "cz_id";

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String chId  = intent != null ? intent.getStringExtra(EXTRA_CHANNEL) : null;
        String title = intent != null ? intent.getStringExtra(EXTRA_TITLE)   : null;
        String text  = intent != null ? intent.getStringExtra(EXTRA_TEXT)    : null;
        int notifId  = intent != null ? intent.getIntExtra(EXTRA_ID, 1001)   : 1001;
        if (chId == null || chId.isEmpty()) chId = "cz_bg";
        if (title == null) title = "Running";
        if (text == null) text = "";

        if (Build.VERSION.SDK_INT >= 26) {
            NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (nm != null && nm.getNotificationChannel(chId) == null) {
                NotificationChannel ch = new NotificationChannel(chId, title, NotificationManager.IMPORTANCE_LOW);
                nm.createNotificationChannel(ch);
            }
        }
        Intent open = new Intent(this, CzActivity.class);
        open.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        int piFlags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= 23) piFlags |= PendingIntent.FLAG_IMMUTABLE;
        PendingIntent pi = PendingIntent.getActivity(this, 0, open, piFlags);

        Notification.Builder b = Build.VERSION.SDK_INT >= 26
            ? new Notification.Builder(this, chId)
            : new Notification.Builder(this);
        b.setContentTitle(title)
         .setContentText(text)
         .setSmallIcon(android.R.drawable.stat_sys_download)
         .setContentIntent(pi)
         .setOngoing(true);
        startForeground(notifId, b.build());
        return START_STICKY;
    }

    @Override
    public void onDestroy() {
        stopForeground(true);
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
