package com.colonelpanic.ouispy.ouispy_mesh

import android.graphics.Rect
import android.view.Surface
import androidx.car.app.CarContext
import androidx.car.app.SurfaceCallback
import androidx.car.app.SurfaceContainer
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.embedding.engine.renderer.FlutterRenderer
import io.flutter.plugin.common.MethodChannel

/**
 * The app's own map behind the car's lists and keys: drawn by a second engine beside the app's (Beside), straight on the
 * surface the car gives, whatever its size and how fine its dots are. Android's engine has one picture to draw, and the
 * phone's screen has the app's. What is on it is auto_map.dart's, fed by the app; the car's touches come here.
 */
internal class AutoMap(private val car: CarContext) : SurfaceCallback {
    private var e: FlutterEngine? = null
    private var ch: MethodChannel? = null
    private var up = false

    private var on: Surface? = null
    private var drawn: Surface? = null // the one the map is drawn on
    private val wait = AutoSurface(car)
    private var w = 0
    private var h = 0
    private var dpi = 0
    private var seen: Rect? = null
    private var sure: Rect? = null

    /** The app runs: the map's engine is made beside its own. */
    fun begin() {
        if (e != null) return
        val made = AppEngine.beside("package:ouispy_mesh/auto/auto_map.dart", "autoMap") ?: return
        e = made
        ch = MethodChannel(made.dartExecutor.binaryMessenger, "ouispy/automap").apply {
            setMethodCallHandler { call, result ->
                if (call.method != "ready") return@setMethodCallHandler result.notImplemented()
                up = true
                result.success(null)
                area()
                dark()
            }
        }
        draw()
    }

    fun end() {
        stop()
        ch?.setMethodCallHandler(null)
        ch = null
        up = false
        e?.destroy()
        e = null
    }

    private fun say(what: String, a: Any?) {
        if (up) ch?.invokeMethod(what, a)
    }

    private fun draw() {
        val s = on ?: return
        if (e == null) return
        if (s === drawn) return size()
        if (drawn != null) e?.renderer?.stopRenderingToSurface()
        drawn = null
        wait.whenFree(s) {
            drawn = s
            e?.renderer?.startRenderingToSurface(s, false)
            size()
        }
    }

    private fun size() {
        val e = e ?: return
        e.renderer.surfaceChanged(w, h)
        e.renderer.setViewportMetrics(
            FlutterRenderer.ViewportMetrics().apply {
                devicePixelRatio = dpi.coerceIn(80, 640) / 160f
                width = w
                height = h
                minWidth = w
                maxWidth = w
                minHeight = h
                maxHeight = h
            },
        )
        e.lifecycleChannel.appIsResumed()
        area()
    }

    private fun stop() {
        wait.no()
        val s = on ?: return
        on = null
        drawn = null
        e?.lifecycleChannel?.appIsPaused()
        e?.renderer?.stopRenderingToSurface()
        s.release()
    }

    // (the same one may come again, another size of it, or a new one in its place)
    override fun onSurfaceAvailable(c: SurfaceContainer) {
        val s = c.surface ?: return
        val was = on
        on = s
        w = c.width
        h = c.height
        dpi = c.dpi
        draw()
        if (was != null && was !== s) was.release()
    }

    override fun onSurfaceDestroyed(c: SurfaceContainer) {
        stop()
        c.surface?.release()
    }

    override fun onVisibleAreaChanged(visibleArea: Rect) {
        seen = visibleArea
        area()
    }

    override fun onStableAreaChanged(stableArea: Rect) {
        sure = stableArea
        area()
    }

    /** What of the map no list or key lies over: now, and whatever the car brings up. */
    private fun area() = say("area", mapOf("w" to w, "h" to h, "seen" to ints(seen), "sure" to ints(sure)))
    private fun ints(r: Rect?) = r?.takeUnless { it.isEmpty }?.let { intArrayOf(it.left, it.top, it.right, it.bottom) }

    fun dark() = say("dark", car.isDarkMode)

    override fun onScroll(distanceX: Float, distanceY: Float) = say("scroll", floats(distanceX, distanceY))
    override fun onFling(velocityX: Float, velocityY: Float) = say("fling", floats(velocityX, velocityY))
    override fun onScale(focusX: Float, focusY: Float, scaleFactor: Float) = say("scale", floats(focusX, focusY, scaleFactor))
    override fun onClick(x: Float, y: Float) = say("click", floats(x, y))
    private fun floats(vararg v: Float) = DoubleArray(v.size) { v[it].toDouble() }
}
