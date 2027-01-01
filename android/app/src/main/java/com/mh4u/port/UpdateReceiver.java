package com.mh4u.port;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.os.Build;
import android.util.Log;

/**
 * The in-app update's answers (Updater.install's session; not exported: only this app's own PendingIntent reaches it):
 *  - PENDING_USER_ACTION: Android's own screen that asks the player, opened (over UpdateActivity when it is up);
 *  - FAILURE / ABORTED: told to UpdateActivity, which says why and offers to try again;
 *  - SUCCESS: it comes to the new version (Android replaced this one, which closed): a notification "Updated to x: tap to
 *    open", when the player lets the app show them.
 * The same class in MHGU, MHXX, MH4U and MH3U for Android.
 */
public class UpdateReceiver extends BroadcastReceiver {
    private static final String TAG = "MH4U";

    @Override
    @SuppressWarnings("deprecation")
    public void onReceive(Context c, Intent intent) {
        if (!Updater.ACTION_STATUS.equals(intent.getAction())) return;
        int status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        String message = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
        Log.i(TAG, "updater: status " + status + (message != null ? " (" + message + ")" : ""));
        if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent ask = Build.VERSION.SDK_INT >= 33 ? intent.getParcelableExtra(Intent.EXTRA_INTENT, Intent.class)
                                                    : intent.getParcelableExtra(Intent.EXTRA_INTENT);
            if (ask == null) {
                UpdateActivity.installEnded(c, PackageInstaller.STATUS_FAILURE, "no confirmation screen");
                return;
            }
            UpdateActivity.askPlayer(c, ask);
            return;
        }
        if (status == PackageInstaller.STATUS_SUCCESS) {
            notifyUpdated(c);
            return;
        }
        UpdateActivity.installEnded(c, status, message);
    }

    /** The new version's first word: a notification that opens the game, if the player allows notifications. */
    private static void notifyUpdated(Context c) {
        try {
            NotificationManager nm = c.getSystemService(NotificationManager.class);
            if (nm == null || !nm.areNotificationsEnabled()) return;
            boolean es = Look.es();
            nm.createNotificationChannel(new NotificationChannel("updates", es ? "Actualizaciones" : "Updates",
                    NotificationManager.IMPORTANCE_DEFAULT));
            Intent open = c.getPackageManager().getLaunchIntentForPackage(c.getPackageName());
            if (open == null) return;
            PendingIntent tap = PendingIntent.getActivity(c, 0, open, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
            String v = Notices.version(c);
            Notification n = new Notification.Builder(c, "updates")
                    .setSmallIcon(c.getApplicationInfo().icon)
                    .setContentTitle(es ? "Actualizado a la " + v : "Updated to " + v)
                    .setContentText(es ? "Toca para abrir el juego." : "Tap to open the game.")
                    .setContentIntent(tap)
                    .setAutoCancel(true)
                    .build();
            nm.notify(0x75d, n);
        } catch (RuntimeException e) {
            Log.w(TAG, "updater: the notification: " + e);
        }
    }
}
