package com.colonelpanic.ouispy.ouispy_mesh

import android.content.Context
import android.content.SharedPreferences
import android.hardware.usb.UsbManager
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.provider.Settings

/**
 * In a car: whether the driver left the app for another (the navigation, say) on this trip. Then a Recon that is plugged
 * in again (a plug that lost its hold for a moment, the Recon starting anew) leaves alone what is in front, and the app
 * goes on behind it; on the next trip it opens in front again (UsbOpenActivity). Kept on the disk: Android, or the radio's
 * own cleaner, may end the app while it is behind, and then it starts again there (AppEngine.behind). Only with car mode
 * on: a phone opens the app for a board plugged in, as ever. All of it on the main thread; its rules are TripRule's.
 */
object CarTrip {
    private const val BEAT_MS = 3_000L
    private const val KEEP_MS = 60_000L
    private val main = Handler(Looper.getMainLooper())
    private val rule = TripRule()
    private lateinit var app: Context
    private lateinit var kept: SharedPreferences
    private var boot = 0
    private var keptAt = 0L
    private var keptLeft = false
    private var mode = false
    private var recon: String? = null

    private fun now() = SystemClock.elapsedRealtime()
    private fun slept() = SystemClock.elapsedRealtime() - SystemClock.uptimeMillis()

    private fun ready(c: Context) {
        if (this::app.isInitialized) return
        app = c.applicationContext
        kept = app.getSharedPreferences("car_trip", Context.MODE_PRIVATE)
        boot = Settings.Global.getInt(app.contentResolver, Settings.Global.BOOT_COUNT, 0)
        mode = kept.getBoolean("on", false)
        recon = kept.getString("name", null)
        if (kept.getInt("boot", -1) == boot) {
            rule.left = kept.getLong("left", 0)
            rule.there = kept.getLong("there", 0)
            rule.slept = kept.getLong("slept", 0)
        }
        keptLeft = rule.left != 0L
        if (mode && rule.left != 0L) beats()
    }

    private fun keep() {
        keptAt = now()
        keptLeft = rule.left != 0L
        kept.edit().putBoolean("on", mode).putString("name", recon).putInt("boot", boot)
            .putLong("left", rule.left).putLong("there", rule.there).putLong("slept", rule.slept).apply()
    }

    /** The board on the USB, by Android's number for it. 0: none. */
    private fun board(): Int = try {
        (app.getSystemService(Context.USB_SERVICE) as? UsbManager)?.deviceList?.values?.firstOrNull { it.vendorId == 0x303A }?.deviceId ?: 0
    } catch (_: Exception) {
        0
    }

    private val beat = object : Runnable {
        override fun run() {
            rule.look(now(), slept(), board())
            if (rule.chosen && (!keptLeft || now() - keptAt >= KEEP_MS)) keep()
            main.postDelayed(this, BEAT_MS)
        }
    }

    private fun beats() {
        main.removeCallbacks(beat)
        main.postDelayed(beat, BEAT_MS)
    }

    /** Car mode is on, as the app last said. */
    fun on(c: Context): Boolean {
        ready(c)
        return mode
    }

    /** The Recon's name, as it was last linked. */
    fun name(c: Context): String? {
        ready(c)
        return recon
    }

    fun here(c: Context): Boolean {
        ready(c)
        return board() != 0
    }

    /** Car mode switched, or told at the app's start. */
    fun mode(c: Context, on: Boolean) {
        ready(c)
        if (on == mode) return
        mode = on
        if (!on) {
            main.removeCallbacks(beat)
            rule.back()
        }
        keep()
    }

    /** The Recon on the USB by name, or [gone] from it: the app's word (car_screen.dart). */
    fun cable(c: Context, name: String?, gone: Boolean) {
        ready(c)
        if (gone) rule.gone(now(), slept())
        if (name != null && name != recon) recon = name
        else if (!gone || rule.left == 0L) return
        keep()
    }

    /** The app went behind another one. */
    fun left(c: Context) {
        ready(c)
        if (!mode) return
        rule.leave(now(), slept(), board())
        if (rule.chosen) keep()
        beats()
    }

    /** Closed by hand, with the Recon on: not to come back in front by itself on this trip. */
    fun closed(c: Context) {
        ready(c)
        if (!mode) return
        rule.close(now(), slept(), board())
        keep()
        beats()
    }

    /** The app is in front. */
    fun back(c: Context) {
        ready(c)
        main.removeCallbacks(beat)
        rule.back()
        if (keptLeft) keep()
    }

    /** A Recon just plugged in leaves what is in front alone. */
    fun stays(c: Context): Boolean {
        ready(c)
        return mode && rule.stays(now(), slept())
    }
}
