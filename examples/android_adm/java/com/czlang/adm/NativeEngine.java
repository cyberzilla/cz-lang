package com.czlang.adm;

public final class NativeEngine {
    static {
        System.loadLibrary("czadm");
    }

    public static native int init(String baseDir);
    public static native void shutdown();
    public static native int addTask(String url, String customName, int threads, long schedMs);
    public static native int pauseTask(int taskId);
    public static native int resumeTask(int taskId);
    public static native int removeTask(int taskId, int deleteFile);
    public static native void pauseAll();
    public static native void resumeAll();
    public static native void setSettings(int maxConc, int defThreads, int speedLimitKbps, int wifiOnly, int autoResume);
    public static native void setNetworkState(int isOnline, int isWifi);
    public static native void tick(long nowEpochMs);
    public static native String getSnapshotJson(int filterCat, int sortMode);
    public static native String getEngineInfo();
}
