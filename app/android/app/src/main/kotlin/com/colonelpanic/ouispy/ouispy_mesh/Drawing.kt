package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Activity
import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.content.Intent
import android.content.SharedPreferences
import android.graphics.Bitmap
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.Process
import android.provider.Settings
import android.system.OsConstants
import android.util.Log
import android.view.PixelCopy
import android.view.SurfaceView
import android.view.View
import android.view.ViewGroup
import kotlin.system.exitProcess

/**
 * How Flutter draws the app. From Android 10 on it has two ways, and takes the newer one. A car's radio has whatever
 * graphics its maker found, and on one that does not stand it the app would crash at every start or stay black, with no way
 * left to say so. So a start is watched (in a car each one, elsewhere a version's first): some in a row that crash, or a
 * picture that is black, and the app draws by the older way from then on (it starts anew for that). By hand: Settings >
 * Car > Simple drawing. All of it on the main thread; its rules are DrawRule's.
 */
object Drawing {
    private const val TAG = "ouispy"
    private const val LOOK_MS = 5_000L
    private const val LOOKS = 6
    private const val STANDS_MS = 20_000L
    private const val NOTHING_MS = 90_000L
    private val main = Handler(Looper.getMainLooper())
    private lateinit var kept: SharedPreferences
    private lateinit var rule: DrawRule
    private var onDisk = emptyList<Any>()
    private var boot = 0
    private var screen: Activity? = null
    private var shown = false
    private var fine = false
    private var looks = 0
    private var blacks = 0

    /** There is a choice: before Android 10 Flutter has the older way only. */
    private val both = Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q

    /** Before the engine is made: once in a process. */
    private fun ready(c: Context): Boolean {
        if (!both) return false
        if (this::rule.isInitialized) return true
        val app = c.applicationContext
        kept = app.getSharedPreferences("drawing", Context.MODE_PRIVATE)
        boot = Settings.Global.getInt(app.contentResolver, Settings.Global.BOOT_COUNT, 0)
        @Suppress("DEPRECATION")
        val r = DrawRule(app.packageManager.getPackageInfo(app.packageName, 0).versionCode)
        r.simple = kept.getBoolean("simple", false)
        r.stood = kept.getInt("stood", 0)
        r.open = kept.getInt("open", DrawRule.NONE)
        r.died = kept.getInt("died", 0)
        rule = r
        onDisk = now()
        val was = r.simple
        r.begins(boot, r.open == DrawRule.NONE || crashed(app, kept.getInt("pid", 0)))
        keep()
        if (r.simple) Log.i(TAG, "drawing by the older way" + if (was) "" else ": with the newer one it crashed at its start")
        return true
    }

    private fun now() = listOf<Any>(rule.simple, rule.stood, rule.open, rule.died)

    // (on the disk before anything is drawn: what comes next may end the process)
    private fun keep() {
        if (now() == onDisk) return
        onDisk = now()
        kept.edit().putBoolean("simple", rule.simple).putInt("stood", rule.stood).putInt("open", rule.open).putInt("died", rule.died)
            .putInt("pid", Process.myPid()).commit()
    }

    /**
     * The process [pid] of the app ended by a fault of its own, not by the radio or its driver. From Android 11 on the
     * system knows; what it does not say counts as one.
     */
    private fun crashed(c: Context, pid: Int): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R || pid == 0) return true
        val end = try {
            c.getSystemService(ActivityManager::class.java)?.getHistoricalProcessExitReasons(c.packageName, pid, 1)?.firstOrNull()
        } catch (_: Exception) {
            null
        } ?: return true
        return when (end.reason) {
            ApplicationExitInfo.REASON_CRASH_NATIVE, ApplicationExitInfo.REASON_ANR, ApplicationExitInfo.REASON_EXIT_SELF, ApplicationExitInfo.REASON_UNKNOWN -> true
            ApplicationExitInfo.REASON_SIGNALED -> end.status != OsConstants.SIGKILL
            else -> false
        }
    }

    /** What the engine is made with. */
    fun args(c: Context): Array<String>? = if (ready(c) && rule.simple) arrayOf("--enable-impeller=false") else null

    /** The older way is in use; null: this Android has no other. */
    fun simple(c: Context): Boolean? = if (ready(c)) rule.simple else null

    /** The app's screen is in front. */
    fun front(a: Activity) {
        screen = a
        watch()
    }

    /** It is not, or is covered by a question of Android's. */
    fun away(a: Activity) {
        if (screen !== a) return
        screen = null
        unwatch()
        notIt()
    }

    /** Flutter's first picture is on it. */
    fun shown() {
        shown = true
        watch()
    }

    /** Car mode was switched on: the map is drawn from now on, and this version may never have drawn it here. */
    fun car(c: Context) {
        if (!ready(c) || rule.simple) return
        rule.afresh()
        keep()
        fine = false
        looks = 0
        watch()
    }

    /** What ends the process now was no drawing (OuiSpyApp's crash note; on whatever thread it was). */
    fun notIt() {
        if (!this::rule.isInitialized) return
        rule.away()
        keep()
    }

    private fun watch() {
        val a = screen ?: return
        unwatch()
        if (!ready(a) || !rule.watched(CarTrip.on(a))) return
        rule.front(boot, CarTrip.on(a))
        keep()
        if (!shown) {
            main.postDelayed(nothing, NOTHING_MS)
            return
        }
        if (!fine) main.postDelayed(look, LOOK_MS)
        main.postDelayed(stands, STANDS_MS)
    }

    private fun unwatch() {
        main.removeCallbacks(nothing)
        main.removeCallbacks(look)
        main.removeCallbacks(stands)
    }

    private val nothing = Runnable { give("nothing is drawn") }

    private val stands: Runnable = Runnable {
        rule.stands(fine)
        keep()
        if (!fine) main.postDelayed(stands, LOOK_MS) // (its picture is still to be looked at)
    }

    // the picture as it is on the app's own surface, made small: black all over, twice?
    private val look: Runnable = Runnable {
        val v = screen?.window?.decorView?.let(::surface)
        if (v == null || v.width == 0 || v.height == 0 || !v.holder.surface.isValid) return@Runnable again()
        val b = Bitmap.createBitmap(320, (320L * v.height / v.width).toInt().coerceIn(40, 960), Bitmap.Config.ARGB_8888)
        try {
            PixelCopy.request(v, b, { how -> if (how == PixelCopy.SUCCESS) seen(b) else again() }, main)
        } catch (_: IllegalArgumentException) { // (its surface went meanwhile)
            again()
        }
    }

    private fun again() {
        if (screen == null) return
        if (++looks < LOOKS) main.postDelayed(look, LOOK_MS) else fine = true // (there is no looking at it here)
    }

    private fun seen(b: Bitmap) {
        val px = IntArray(b.width * b.height)
        b.getPixels(px, 0, b.width, 0, 0, b.width, b.height)
        b.recycle()
        if (screen == null) return
        if (!black(px)) {
            fine = true
            return
        }
        if (++blacks < 2) again() else give("the picture is black")
    }

    private fun give(why: String) {
        val a = screen ?: return
        Log.w(TAG, "$why: drawing by the older way from now on")
        older(a, true)
    }

    /** By the older way, or by the newer one again: kept, and the app starts anew. */
    fun older(a: Activity, on: Boolean) {
        if (!ready(a)) return
        screen = null
        unwatch()
        rule.older(on)
        keep()
        // Flutter takes one way for as long as the process lives
        a.startActivity(Intent(a, AgainActivity::class.java).putExtra(AgainActivity.PID, Process.myPid()))
    }

    private fun surface(v: View): SurfaceView? {
        if (v is SurfaceView) return v
        if (v is ViewGroup) for (i in 0 until v.childCount) surface(v.getChildAt(i))?.let { return it }
        return null
    }

    /** No pixel brighter than the darkest ground a page has. */
    fun black(px: IntArray) = px.all { (it shr 16 and 255) < 28 && (it shr 8 and 255) < 28 && (it and 255) < 28 }
}

/** In a process of its own: ends the app's, opens it again, and is gone. It shows nothing. */
class AgainActivity : Activity() {
    override fun onCreate(b: Bundle?) {
        super.onCreate(b)
        val pid = intent.getIntExtra(PID, 0)
        if (pid > 0) Process.killProcess(pid)
        packageManager.getLaunchIntentForPackage(packageName)?.let { startActivity(it) }
        finish()
        exitProcess(0)
    }

    companion object {
        const val PID = "pid"
    }
}
