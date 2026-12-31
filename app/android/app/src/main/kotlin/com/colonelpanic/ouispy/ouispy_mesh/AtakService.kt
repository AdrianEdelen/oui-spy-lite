package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder

/**
 * Keeps the app running while ATAK is in front, so the board on USB or Bluetooth keeps
 * feeding the map. Only runs while the ATAK connector is on; its notification says so.
 */
class AtakService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val nm = getSystemService(NotificationManager::class.java)
        if (Build.VERSION.SDK_INT >= 26) {
            // its notification stays while ATAK is fed: no dot on the app's icon for it, so the dot
            // means an alert or a message. A channel keeps its badge setting once made: a new one,
            // and the first one ("atak") gone.
            nm.createNotificationChannel(
                NotificationChannel("atak_feed", "ATAK connector", NotificationManager.IMPORTANCE_LOW).apply { setShowBadge(false) },
            )
            try {
                nm.deleteNotificationChannel("atak")
            } catch (e: Exception) {
            }
        }
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
            PendingIntent.FLAG_IMMUTABLE,
        )
        val b = if (Build.VERSION.SDK_INT >= 26) Notification.Builder(this, "atak_feed") else Notification.Builder(this)
        val n = b.setSmallIcon(R.drawable.ic_stat_moon) // the app icon's moon
            .setColor(0xFF3DFF9A.toInt()) // in its green (C.green) in the shade
            .setContentTitle("Sending to ATAK")
            .setContentText("The mesh on ATAK's map, on this phone only")
            .setContentIntent(open)
            .setOngoing(true)
            .build()
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(7, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        } else {
            startForeground(7, n)
        }
        return START_NOT_STICKY
    }
}
