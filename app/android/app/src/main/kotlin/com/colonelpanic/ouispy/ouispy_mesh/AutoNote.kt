package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Notification
import android.app.PendingIntent
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import androidx.car.app.CarContext
import androidx.car.app.notification.CarAppExtender
import androidx.car.app.notification.CarNotificationManager
import androidx.car.app.notification.CarPendingIntent
import androidx.core.app.NotificationChannelCompat
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat

/**
 * An alert over whatever the car shows, another app's map too. On the phone, which has the app's own alert with its sound,
 * the same one is only a quiet line.
 */
internal object AutoNote {
    /** In what a tap on one brings (AutoSession.asked): the page it is about. */
    const val PAGE = "page"

    /** In what opens the app on the phone to be allowed something (MainActivity). */
    const val ALLOW = "allow"
    private val GREEN = 0xFF3DFF9A.toInt()
    private const val CHANNEL = "car_screen"
    private const val FIRST = 900
    private const val SLOTS = 4
    private const val STAYS_MS = 120_000L
    private const val ASK_CHANNEL = "car_ask"
    private const val ASK = 910
    private var next = 0

    /** While the app is on the car's screen (AutoService.place). */
    fun here(c: Context): Notification {
        channel(c)
        return NotificationCompat.Builder(c, CHANNEL)
            .setSmallIcon(R.drawable.ic_stat_moon)
            .setColor(GREEN)
            .setContentTitle("On the car's screen")
            .setContentText("With this phone's GPS")
            .setContentIntent(open(c))
            .setOngoing(true)
            .build()
    }

    /** What the app has not been allowed yet, on the phone: a tap opens the app, which asks. */
    fun ask(c: Context, lack: String) {
        val nm = NotificationManagerCompat.from(c)
        if (lack.isEmpty() || !nm.areNotificationsEnabled()) return
        nm.createNotificationChannel(NotificationChannelCompat.Builder(ASK_CHANNEL, NotificationManagerCompat.IMPORTANCE_HIGH).setName("Something to allow, for the car").setShowBadge(false).build())
        try {
            nm.notify(
                ASK,
                NotificationCompat.Builder(c, ASK_CHANNEL)
                    .setSmallIcon(R.drawable.ic_stat_moon)
                    .setColor(GREEN)
                    .setContentTitle("Allow $lack")
                    .setContentText("Tap to open the app: the car's screen needs it")
                    .setContentIntent(open(c))
                    .setAutoCancel(true)
                    .build(),
            )
        } catch (_: SecurityException) {
        }
    }

    fun asked(c: Context) = NotificationManagerCompat.from(c).cancel(ASK)

    private fun open(c: Context) = PendingIntent.getActivity(
        c, 1, Intent(c, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_NEW_TASK).putExtra(ALLOW, true),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
    )

    private fun channel(c: Context) = NotificationManagerCompat.from(c).createNotificationChannel(
        NotificationChannelCompat.Builder(CHANNEL, NotificationManagerCompat.IMPORTANCE_LOW).setName("On the car's screen").setShowBadge(false).build(),
    )

    fun post(c: CarContext, a: Map<*, *>) {
        val nm = CarNotificationManager.from(c)
        if (!nm.areNotificationsEnabled()) return
        channel(c)
        val id = FIRST + next
        next = (next + 1) % SLOTS // (a few at most: an older one goes for a newer)
        val title = a["title"] as? String ?: return
        val text = a["text"] as? String ?: ""
        val open = CarPendingIntent.getCarApp(
            c,
            id,
            Intent(Intent.ACTION_VIEW).setComponent(ComponentName(c, AutoService::class.java)).putExtra(PAGE, a["page"] as? String ?: ""),
            PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val car = CarAppExtender.Builder()
            .setContentTitle(title)
            .setContentText(text)
            .setImportance(NotificationManagerCompat.IMPORTANCE_HIGH)
            .setContentIntent(open)
        (a["icon"] as? Map<*, *>)?.let { AutoArt.of(c, it, 128) }?.let(car::setLargeIcon)
        nm.notify(
            id,
            NotificationCompat.Builder(c, CHANNEL)
                .setSmallIcon(R.drawable.ic_stat_moon)
                .setColor(GREEN)
                .setContentTitle(title)
                .setContentText(text)
                .setAutoCancel(true)
                .setTimeoutAfter(STAYS_MS)
                .extend(car.build()),
        )
    }

    fun clear(c: CarContext) = (0 until SLOTS).forEach { CarNotificationManager.from(c).cancel(FIRST + it) }
}
