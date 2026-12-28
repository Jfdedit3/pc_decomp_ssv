package org.splitsecond.port;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;

/** Keeps the task-removal callback alive for the native game, including offline
 * play. LAN traffic also continues while its task is in the background. */
public final class SessionService extends Service {
    private static final java.util.concurrent.atomic.AtomicBoolean closing = new java.util.concurrent.atomic.AtomicBoolean();

    /** A started service receives onTaskRemoved for offline games as well. */
    static void watch(Context context, String language) {
        try { context.startForegroundService(new Intent(context, SessionService.class).putExtra("language", language)); }
        catch (RuntimeException error) { android.util.Log.w("SplitSecondLifecycle", "task watcher refused", error); }
    }

    static void closeTask(Context context) {
        if (!closing.compareAndSet(false, true)) return;
        android.util.Log.i("SplitSecondLifecycle", "task removed: clean close");
        // The native fallback is scheduled before disk bookkeeping.
        Handler deadline = new Handler(Looper.getMainLooper());
        deadline.postDelayed(() -> GameActivity.nativeClose(true), 1500);
        GameActivity.nativeClose(false);
        try { org.splitsecond.port.launcher.Launch.closed(context, "splitsecond"); }
        catch (RuntimeException error) { android.util.Log.w("SplitSecondLifecycle", "exit record", error); }
    }

    static void start(Context context, String language) {
        try { context.startForegroundService(new Intent(context, SessionService.class).putExtra("language", language)); }
        catch (RuntimeException e) { android.util.Log.w("SplitSecondLifecycle", "session service refused: " + e); }
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String language = intent != null ? intent.getStringExtra("language") : null;
        NotificationManager manager = getSystemService(NotificationManager.class);
        manager.createNotificationChannel(new NotificationChannel("session",
            PortText.get(language, "Game session", "Игровой сеанс"), NotificationManager.IMPORTANCE_LOW));
        PendingIntent back = PendingIntent.getActivity(this, 0, new Intent(this, GameActivity.class)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE);
        Notification notice = new Notification.Builder(this, "session")
            .setSmallIcon(android.R.drawable.ic_media_play).setContentTitle("Split/Second")
            .setContentText(PortText.get(language, "The game is running. Tap to return.", "Игра запущена. Нажмите, чтобы вернуться."))
            .setContentIntent(back).setOngoing(true).build();
        try {
            if (Build.VERSION.SDK_INT >= 34) startForeground(1, notice, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
            else if (Build.VERSION.SDK_INT >= 29) startForeground(1, notice, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
            else startForeground(1, notice);
        } catch (RuntimeException e) {
            android.util.Log.w("SplitSecondLifecycle", "session service refused: " + e);
            stopSelf();
            return START_NOT_STICKY;
        }
        android.util.Log.i("SplitSecondLifecycle", "session service runs");
        return START_NOT_STICKY;
    }
    @Override public void onTaskRemoved(Intent rootIntent) {
        closeTask(this);
        stopForeground(STOP_FOREGROUND_REMOVE);
        stopSelf();
        super.onTaskRemoved(rootIntent);
    }
    @Override public void onDestroy() {
        android.util.Log.i("SplitSecondLifecycle", "session service ended");
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent intent) { return null; }
}
