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

/** Holds the process in the foreground state while the game is left with other
 * players in its LAN session. Android 15 and later cut the network of an app
 * about five seconds after it left the screen, and every version moves it to
 * the slow cores; the other phones then drop the player. It ends with the
 * session, when the player comes back, or after ten minutes. */
public final class SessionService extends Service {
    private static final int LOOK_MS = 2000, LIMIT_MS = 600000;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private long started;

    static void start(Context context, String language) {
        try { context.startForegroundService(new Intent(context, SessionService.class).putExtra("language", language)); }
        catch (RuntimeException e) { android.util.Log.w("SplitSecondLifecycle", "session service refused: " + e); }
    }
    static void stop(Context context) { context.stopService(new Intent(context, SessionService.class)); }

    private final Runnable look = new Runnable() {
        @Override public void run() {
            if (GameActivity.nativeSession() && android.os.SystemClock.elapsedRealtime() - started < LIMIT_MS)
                handler.postDelayed(this, LOOK_MS);
            else stopSelf();
        }
    };

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String language = intent != null ? intent.getStringExtra("language") : null;
        NotificationManager manager = getSystemService(NotificationManager.class);
        manager.createNotificationChannel(new NotificationChannel("session",
            PortText.get(language, "LAN session", "Игра по сети"), NotificationManager.IMPORTANCE_LOW));
        PendingIntent back = PendingIntent.getActivity(this, 0, new Intent(this, GameActivity.class)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE);
        Notification notice = new Notification.Builder(this, "session")
            .setSmallIcon(android.R.drawable.ic_media_play).setContentTitle("Split/Second")
            .setContentText(PortText.get(language, "The LAN session goes on. Tap to return.", "Игра по сети продолжается. Нажмите, чтобы вернуться."))
            .setContentIntent(back).setOngoing(true).build();
        try {
            if (Build.VERSION.SDK_INT >= 29) startForeground(1, notice, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE);
            else startForeground(1, notice);
        } catch (RuntimeException e) {
            android.util.Log.w("SplitSecondLifecycle", "session service refused: " + e);
            stopSelf();
            return START_NOT_STICKY;
        }
        android.util.Log.i("SplitSecondLifecycle", "session service runs");
        started = android.os.SystemClock.elapsedRealtime();
        handler.removeCallbacks(look);
        handler.postDelayed(look, LOOK_MS);
        return START_NOT_STICKY;
    }
    @Override public void onDestroy() {
        handler.removeCallbacks(look);
        android.util.Log.i("SplitSecondLifecycle", "session service ended");
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent intent) { return null; }
}
