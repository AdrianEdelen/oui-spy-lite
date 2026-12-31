package com.colonelpanic.ouispy.ouispy_mesh

import android.opengl.EGL14
import android.opengl.EGLConfig
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Surface
import androidx.car.app.CarContext
import androidx.car.app.ScreenManager
import androidx.car.app.model.Action
import androidx.car.app.model.Header
import androidx.car.app.model.MessageTemplate
import androidx.car.app.model.Template

/**
 * The car's surface, waited for until nobody draws on it. The car keeps it when the app's process ends (an update, a fault)
 * and gives the same one to the next, sometimes before Android has taken it from the dead one: Flutter, told to draw on it
 * then, ends the app, each time anew. Google's never takes it from the dead one: a page without a map for a moment, and it
 * makes a new one. On the main thread.
 */
internal class AutoSurface(private val car: CarContext) {
    private val main = Handler(Looper.getMainLooper())

    fun whenFree(s: Surface, then: () -> Unit) {
        no()
        look(s, 0, then)
    }

    /** No longer wanted. */
    fun no() = main.removeCallbacksAndMessages(null)

    private fun look(s: Surface, n: Int, then: () -> Unit) {
        if (!s.isValid) return // (a new one is told of)
        if (free(s)) {
            if (n > 0) Log.i(OuiSpyApp.TAG, "car: its surface is free after $n looks")
            return then()
        }
        if (n == LOOKS) return blink()
        main.postDelayed({ look(s, n + 1, then) }, 100)
    }

    // (the car's answer is a surface gone and a new one come, which begins anew here)
    private fun blink() {
        val top = car.getCarService(ScreenManager::class.java).run { if (stackSize > 0) top else return }
        Log.i(OuiSpyApp.TAG, "car: its surface is still another process's: a new one")
        bare = true
        top.invalidate()
        Handler(Looper.getMainLooper()).postDelayed({
            bare = false
            car.getCarService(ScreenManager::class.java).run { if (stackSize > 0) this.top.invalidate() }
        }, 900)
    }

    companion object {
        private const val LOOKS = 8

        /** The page in front goes without its map now: [nothing] in its place. */
        var bare = false
            private set

        fun nothing(): Template = MessageTemplate.Builder("OUI SPY").setLoading(true).setHeader(Header.Builder().setStartHeaderAction(Action.APP_ICON).setTitle("OUI SPY").build()).build()
    }

    private fun free(s: Surface): Boolean {
        val d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
        val v = IntArray(2)
        if (!EGL14.eglInitialize(d, v, 0, v, 1)) return true // (nothing to ask)
        val c = arrayOfNulls<EGLConfig>(1)
        val n = IntArray(1)
        val want = intArrayOf(EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_NONE)
        if (!EGL14.eglChooseConfig(d, want, 0, c, 0, 1, n, 0) || n[0] == 0) return true
        val w = try {
            EGL14.eglCreateWindowSurface(d, c[0], s, intArrayOf(EGL14.EGL_NONE), 0)
        } catch (_: IllegalArgumentException) {
            null
        }
        if (w == null || w == EGL14.EGL_NO_SURFACE) {
            EGL14.eglGetError()
            return false
        }
        EGL14.eglDestroySurface(d, w)
        return true
    }
}
