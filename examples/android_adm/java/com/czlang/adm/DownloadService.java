package com.czlang.adm;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.os.Build;
import android.os.IBinder;

/**
 * Foreground service keeping CzDM native pthreads alive in the background
 * with a live notification showing active download count and aggregate speed.
 */
public final class DownloadService extends Service {
    public static final String CHANNEL_ID = "czdm_downloads";
    public static final int NOTIF_ID = 1001;
    public static final String EXTRA_TEXT = "text";

    private void ensureChannel() {
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationManager nm = (NotificationManager) getSystemService(NOTIFICATION_SERVICE);
            if (nm != null && nm.getNotificationChannel(CHANNEL_ID) == null) {
                NotificationChannel ch = new NotificationChannel(CHANNEL_ID, "CzDM Downloads", NotificationManager.IMPORTANCE_LOW);
                ch.setDescription("Active multi-thread downloads");
                nm.createNotificationChannel(ch);
            }
        }
    }

    private Notification buildNotif(String text) {
        Intent open = new Intent(this, MainActivity.class);
        open.setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        int flags = PendingIntent.FLAG_UPDATE_CURRENT;
        if (Build.VERSION.SDK_INT >= 23) flags |= PendingIntent.FLAG_IMMUTABLE;
        PendingIntent pi = PendingIntent.getActivity(this, 0, open, flags);

        Notification.Builder b = Build.VERSION.SDK_INT >= 26
            ? new Notification.Builder(this, CHANNEL_ID)
            : new Notification.Builder(this);
        b.setContentTitle("CzDM Download Manager")
         .setContentText(text != null ? text : "Downloading in background...")
         .setSmallIcon(android.R.drawable.stat_sys_download)
         .setContentIntent(pi)
         .setOngoing(true);
        return b.build();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        ensureChannel();
        String text = intent != null ? intent.getStringExtra(EXTRA_TEXT) : "Running...";
        startForeground(NOTIF_ID, buildNotif(text));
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
