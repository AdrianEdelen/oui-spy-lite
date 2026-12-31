package com.colonelpanic.ouispy.ouispy_mesh

import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Rect
import android.util.Log
import android.view.Surface
import androidx.car.app.CarContext
import androidx.car.app.Screen
import androidx.car.app.SurfaceCallback
import androidx.car.app.SurfaceContainer
import androidx.car.app.model.Action
import androidx.car.app.model.ActionStrip
import androidx.car.app.model.CarIcon
import androidx.car.app.model.MessageTemplate
import androidx.car.app.model.Template
import androidx.car.app.navigation.model.NavigationTemplate
import io.flutter.embedding.engine.renderer.FlutterRenderer

/**
 * The whole app on the car's own screen, in its car layout: the one engine
 * draws on the surface the car gives instead of on the phone's, and the car's touches are its touches. One screen has the
 * app at a time: the phone's, opened meanwhile, says where it is and takes it back at a key (MainActivity.covered).
 */
internal class AutoWhole(private val car: CarContext) : SurfaceCallback {
    private var on: Surface? = null
    private var drawn: Surface? = null // the one the app draws on
    private val wait = AutoSurface(car)
    private var w = 0
    private var h = 0
    private var dpi = 0
    private var seen: Rect? = null
    private var left: Rect? = null // what another app's card covers of it, at each side
    private var atLeft = true // the car's BACK key: top left (Google's), or top right
    private var up = false // the app runs
    private var shown = false // the driver sees it, not another app
    private var phone = false // taken back by the phone

    val screen = object : Screen(car) {
        override fun onGetTemplate(): Template = if (phone) elsewhere() else if (AutoSurface.bare) AutoSurface.nothing() else whole()
    }

    private fun whole() = NavigationTemplate.Builder()
        .setActionStrip(ActionStrip.Builder().addAction(Action.Builder().setIcon(CarIcon.BACK).setOnClickListener { if (holds) AutoLink.say("leave", null) }.build()).build())
        .setMapActionStrip(ActionStrip.Builder().addAction(Action.PAN).build()) // (without it no finger's drag comes here)
        .setPanModeListener { }
        .build()

    private fun elsewhere() = MessageTemplate.Builder("The app is open on the phone")
        .setHeader(androidx.car.app.model.Header.Builder().setStartHeaderAction(Action.APP_ICON).setTitle("OUI SPY").build())
        .addAction(Action.Builder().setTitle("SHOW IT HERE").setOnClickListener { give(false) }.build())
        .build()

    // One input event per attachment or visibility change. Keep touch positions and page content out of logs.
    private var firstInput = true

    private fun trace(event: String) {
        Log.i(OuiSpyApp.TAG, "car #${System.identityHashCode(this)} $event up=$up shown=$shown phone=$phone holds=$holds valid=${on?.isValid}")
    }

    fun begin() {
        trace("begin")
        up = true
        take()
    }

    fun shows(v: Boolean) {
        shown = v
        firstInput = true
        trace("visibility")
        if (v) take() else free()
    }

    fun end() {
        trace("end")
        let()
        on?.release()
        on = null
        up = false
        if (live === this) live = null
        AppEngine.screen?.covered(false)
    }

    /** The app to the phone's screen ([v]), or back to the car's. */
    fun give(v: Boolean) {
        if (v == phone) return
        phone = v
        firstInput = true
        trace("handoff")
        if (v) {
            let()
            AppEngine.screen?.covered(false)
        } else take()
        screen.invalidate()
    }

    private fun take() {
        val s = on?.takeIf { it.isValid } ?: return
        if (!up || !shown || phone) return
        if (holds && s === drawn) {
            AppEngine.get(car).renderer.surfaceChanged(w, h)
            metrics()
            return corner()
        }
        if (holds) let()
        wait.whenFree(s) { draw(s) }
    }

    private fun draw(s: Surface) {
        live = this
        AppEngine.screen?.covered(true)
        val e = AppEngine.get(car)
        drawn = s
        e.renderer.startRenderingToSurface(s, false)
        e.renderer.surfaceChanged(w, h)
        metrics()
        holds = true
        firstInput = true
        trace("attached")
        e.lifecycleChannel.appIsResumed()
        corner()
        AutoLink.say("whole", true)
    }

    private fun corner() = AutoLink.say("corner", mapOf("left" to atLeft, "dots" to dpi.coerceIn(80, 640) / 160.0))

    /** The car shows something else: the phone's screen has the app, if one is open. */
    private fun free() {
        let()
        AppEngine.screen?.covered(false)
    }

    private fun let() {
        wait.no()
        if (!holds) return
        holds = false
        drawn = null
        val e = AppEngine.get(car)
        e.renderer.stopRenderingToSurface()
        e.lifecycleChannel.appIsPaused()
        AutoLink.say("whole", false)
    }

    private fun metrics() {
        val r = left
        AppEngine.get(car).renderer.setViewportMetrics(
            FlutterRenderer.ViewportMetrics().apply {
                devicePixelRatio = dpi.coerceIn(80, 640) / 160f
                width = w
                height = h
                minWidth = w
                maxWidth = w
                minHeight = h
                maxHeight = h
                if (r != null) {
                    viewPaddingLeft = r.left
                    viewPaddingTop = r.top
                    viewPaddingRight = r.right
                    viewPaddingBottom = r.bottom
                }
            },
        )
    }

    override fun onSurfaceAvailable(c: SurfaceContainer) {
        val s = c.surface ?: return
        val was = on
        if (c.width != w || c.height != h) left = null
        on = s
        firstInput = true
        trace("surface available")
        w = c.width
        h = c.height
        dpi = c.dpi
        area()
        take()
        if (was != null && was !== s) was.release()
    }

    override fun onSurfaceDestroyed(c: SurfaceContainer) {
        trace("surface destroyed")
        free()
        on?.release()
        on = null
        c.surface?.release()
    }

    override fun onVisibleAreaChanged(visibleArea: Rect) {
        seen = visibleArea
        if (area() && holds) {
            metrics()
            corner()
        }
        Log.i(OuiSpyApp.TAG, "car $w x $h at $dpi, free $visibleArea")
    }

    /** What of the surface is another's, at each side: the car's own keys come and go, and stand over the app in a corner it keeps free. */
    private fun area(): Boolean {
        val s = seen?.takeUnless { it.isEmpty || it.right > w || it.bottom > h } ?: return false
        val was = left
        val corner = atLeft
        val k = dp(KEYS)
        // at the left beside its keys, or at the right over or beside them (Google's: the first where the app has all of the
        // screen, the second in the larger part of a shared one)
        val shared = s.left > k || w - s.right > k
        if (shared || s.top in dp(40)..k) atLeft = false else if (s.left in dp(40)..k || (was != null && (was.left > 0 || was.right > 0))) atLeft = true
        // more than that is another app's card over a part of ours, a margin for looks before it; with its keys there too,
        // for a moment, as it was
        fun side(v: Int, was: Int?) = if (v <= k) 0 else (v - dp(12)).let { if (was != null && was > 0 && it - was in 0..k) was else it }
        val now = Rect(side(s.left, was?.left), side(s.top, was?.top), side(w - s.right, was?.right), side(h - s.bottom, was?.bottom))
        left = now
        return now != was || corner != atLeft
    }

    private fun dp(v: Int) = v * dpi.coerceIn(80, 640) / 160

    override fun onScroll(distanceX: Float, distanceY: Float) = finger("scroll", distanceX, distanceY)
    override fun onFling(velocityX: Float, velocityY: Float) = finger("fling", velocityX, velocityY)
    override fun onScale(focusX: Float, focusY: Float, scaleFactor: Float) = finger("scale", focusX, focusY, scaleFactor)
    override fun onClick(x: Float, y: Float) = finger("click", x, y)
    private fun finger(what: String, vararg v: Float) {
        if (firstInput) {
            firstInput = false
            trace("first $what")
        }
        if (holds) AutoLink.say("finger", mapOf("what" to what, "at" to DoubleArray(v.size) { v[it].toDouble() }))
    }

    companion object {
        /** The car's own keys over a map, at the most this tall and wide (dp). */
        private const val KEYS = 130

        /** The one whose car there is; and whether it has the app's picture now. */
        var live: AutoWhole? = null
            private set
        var holds = false
            private set

        private var made: Boolean? = null

        /** This build puts the whole app on the car's screen (build.gradle.kts: OUISPY_CAR_LISTS). */
        fun on(c: Context) = made ?: (c.packageManager.getApplicationInfo(c.packageName, PackageManager.GET_META_DATA).metaData?.getBoolean("ouispy.car.whole") == true).also { made = it }
    }
}
