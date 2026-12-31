package com.colonelpanic.ouispy.ouispy_mesh

import android.Manifest
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.SystemClock

/**
 * Keeps the app running while it is linked to a board (Bluetooth or USB) or wardriving, so
 * Android does not freeze it in the background: the link and its feed (detections, drones,
 * wardrive, the Recon's GPS) carry on, and coming back finds it still connected. Its
 * notification says so.
 *
 * With location allowed it is also a location service: the phone's GPS keeps coming with the
 * screen off or the app minimized, so a wardrive goes on placing what it hears and keeping its
 * track. Android lets a service take the location type only while the app is on screen, so it
 * asks for it each time it is started from there, and never gives up a type it has.
 *
 * In a car Android starts it again should it end the app (CarTrip): the app goes on behind what the
 * driver looks at.
 */
class LinkService : Service() {
    companion object {
        /** Its notification's channel: no badge on the app's icon (the dot is for alerts and messages). */
        private const val LINK_CHANNEL = "board_link"

        /** Why it runs: linked to a board (its name), wardriving. Neither: it stops. */
        @Volatile var link: String? = null
        @Volatile var wardriving = false

        /**
         * In a car: the Recon on its USB, by name (car_screen.dart). It stays so for the few minutes in which one that went
         * ([away]) and comes back is the same trip's.
         */
        @Volatile private var cable: String? = null
        @Volatile private var away = false

        fun cable(ctx: Context, name: String?, gone: Boolean) {
            if (!gone) cable = name
            away = gone && cable != null
            again(ctx)
        }

        private val wanted: Boolean get() = link != null || cable != null || wardriving

        /** The one that runs, and the starts asked for that have not come to it yet (all of it on the main thread). */
        private var live: LinkService? = null
        private var asked = 0
        private var askedAt = 0L

        /** Starts it (again: the notification and its types brought up to date) or stops it. */
        fun sync(ctx: Context) {
            val i = Intent(ctx, LinkService::class.java)
            if (!wanted) {
                // one asked for has to be in the foreground before it may go, or Android ends the app: it goes by itself then
                if (asked == 0 || SystemClock.uptimeMillis() - askedAt > 10_000) ctx.stopService(i)
                return
            }
            try {
                if (Build.VERSION.SDK_INT >= 26) ctx.startForegroundService(i) else ctx.startService(i)
                asked++
                askedAt = SystemClock.uptimeMillis()
            } catch (e: Exception) {
                (live ?: throw e).show() // (not allowed now, from behind another app: what runs says what is so)
            }
        }

        /** The same where nobody asks how it went. */
        fun again(ctx: Context) {
            try {
                sync(ctx)
            } catch (_: Exception) {
            }
        }
    }

    /** The foreground types it runs with now (0: not in the foreground yet). */
    private var types = 0

    override fun onBind(intent: Intent?): IBinder? = null

    private fun locationOk(): Boolean =
        checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED ||
            checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED

    override fun onCreate() {
        super.onCreate()
        live = this
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (asked > 0) asked--
        val ended = intent == null // Android ended the app, and starts this again
        if (ended && cable == null && CarTrip.stays(this) && CarTrip.here(this)) cable = CarTrip.name(this) ?: "Recon"
        if (ended && !wanted) {
            stopSelf() // (it was in front: the Recon has itself plugged in again, and that opens it)
            return START_NOT_STICKY
        }
        show()
        if (!wanted) {
            if (asked == 0) stopSelf()
            return START_NOT_STICKY
        }
        if (ended && types != 0) AppEngine.start(this)
        return if (cable != null && CarTrip.on(this)) START_STICKY else START_NOT_STICKY
    }

    /** Swiped away: the app runs on, and a Recon plugged in again on this trip does not put it in front. */
    override fun onTaskRemoved(rootIntent: Intent?) {
        CarTrip.closed(this)
        super.onTaskRemoved(rootIntent)
    }

    /** In the foreground, with the types it may have now and the words that are so. */
    private fun show() {
        val nm = getSystemService(NotificationManager::class.java)
        if (Build.VERSION.SDK_INT >= 26) {
            // the link's notification stays while a board is linked: no dot on the app's icon for
            // it, so the dot means an alert or a message. A channel keeps its badge setting once
            // made: a new one, and the first one ("link") gone.
            nm.createNotificationChannel(
                NotificationChannel(LINK_CHANNEL, "Board link", NotificationManager.IMPORTANCE_LOW).apply { setShowBadge(false) },
            )
            try {
                nm.deleteNotificationChannel("link")
            } catch (e: Exception) {
            }
        }
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
            PendingIntent.FLAG_IMMUTABLE,
        )
        val name = link ?: if (away) null else cable
        val title = when {
            wardriving && name != null -> "Wardriving with $name"
            wardriving -> "Wardriving"
            name == null && away -> "$cable is unplugged"
            else -> "Linked to ${name ?: "your board"}"
        }
        val text = if (wardriving) "GPS and the feed keep going while the app is in the background"
        else if (name == null && away) "Goes on by itself when it is back"
        else "Keeps the feed coming while the app is in the background"
        val b = if (Build.VERSION.SDK_INT >= 26) Notification.Builder(this, LINK_CHANNEL) else Notification.Builder(this)
        val n = b.setSmallIcon(R.drawable.ic_stat_moon) // the app icon's moon
            .setColor(0xFF3DFF9A.toInt()) // in its green (C.green) in the shade
            .setContentTitle(title)
            .setContentText(text)
            .setContentIntent(open)
            .setOngoing(true)
            .build()
        if (Build.VERSION.SDK_INT < 29) {
            startForeground(8, n)
            types = 1
            return
        }
        val cd = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
        val loc = ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION
        val want = cd or (if (locationOk()) loc else 0) or types
        if (types != 0 && want == types) {
            nm.notify(8, n) // already running with every type it wants: the words only
            return
        }
        try {
            startForeground(8, n, want)
            types = want
        } catch (e: Exception) {
            // location refused (started from the background): what it had, or the link alone
            try {
                if (types != 0) {
                    nm.notify(8, n)
                } else {
                    startForeground(8, n, cd)
                    types = cd
                }
            } catch (e2: Exception) {
                stopSelf() // not allowed now (no Bluetooth permission, started from the background)
            }
        }
    }

    override fun onDestroy() {
        types = 0
        if (live === this) live = null
        super.onDestroy()
    }
}
