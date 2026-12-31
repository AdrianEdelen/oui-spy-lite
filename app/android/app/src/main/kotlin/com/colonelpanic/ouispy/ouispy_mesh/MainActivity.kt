package com.colonelpanic.ouispy.ouispy_mesh

import android.Manifest
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.os.PowerManager
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import androidx.lifecycle.Lifecycle
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.android.FlutterView
import io.flutter.embedding.android.RenderMode
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel

/** The app's screen. The app itself is the process's, and runs on without it (AppEngine.kt). */
class MainActivity : FlutterActivity() {
    override fun provideFlutterEngine(context: Context): FlutterEngine = AppEngine.get(context)

    override fun shouldDestroyEngineWithHost(): Boolean = false

    /** The car's screen has the app's picture: what this one does is none of its business then. */
    override fun shouldDispatchAppLifecycleState(): Boolean = !AutoWhole.holds

    // A new phone activity must not briefly attach its FlutterView and then detach it.
    // Detaching would stop the renderer that is already drawing on the car surface.
    // covered(false) attaches the view when the phone actually takes over.
    private var startsCovered = false
    override fun attachToEngineAutomatically(): Boolean = !startsCovered

    // Surface mode blocks the first Android draw until Flutter renders on the phone.
    // This activity initially shows only a native cover while Flutter renders in the car.
    override fun getRenderMode(): RenderMode = if (startsCovered) RenderMode.texture else super.getRenderMode()

    private var cover: View? = null

    /**
     * The app is on the car's screen ([v]): this one lets go of it, says so, and has a key to take it back (AutoWhole). Else
     * it draws here again.
     */
    fun covered(v: Boolean) {
        val app = findViewById<FlutterView>(FLUTTER_VIEW_ID) ?: return
        if (v == (cover != null)) return
        if (v) {
            if (app.isAttachedToFlutterEngine) app.detachFromFlutterEngine()
            cover = AutoCover.make(this) { AutoWhole.live?.give(true) }.also { addContentView(it, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)) }
        } else {
            (cover?.parent as? ViewGroup)?.removeView(cover)
            cover = null
            val e = AppEngine.get(this)
            app.attachToFlutterEngine(e)
            if (lifecycle.currentState.isAtLeast(Lifecycle.State.RESUMED)) e.lifecycleChannel.appIsResumed()
        }
    }

    private var atak: AtakBridge? = null
    private var blePending: MethodChannel.Result? = null
    private var micPending: MethodChannel.Result? = null

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        AppEngine.screen = this
        AppEngine.wire(this, flutterEngine)
        Gamepad.wire(flutterEngine.dartExecutor.binaryMessenger)
        atak = AtakBridge(applicationContext, MethodChannel(flutterEngine.dartExecutor.binaryMessenger, "ouispy/atak"))
    }

    // GAMES (Gamepad.kt): a controller's buttons and sticks go to the Recon while it is open, not to the app's screens
    override fun dispatchKeyEvent(event: KeyEvent): Boolean = Gamepad.key(event) || super.dispatchKeyEvent(event)

    override fun dispatchGenericMotionEvent(ev: MotionEvent): Boolean = Gamepad.motion(ev) || super.dispatchGenericMotionEvent(ev)

    // the permissions a person is asked for: one question at a time (a second answers no)
    fun askBle(result: MethodChannel.Result) {
        if (blePending != null) return result.success(false)
        blePending = result
        requestPermissions(AppEngine.blePerms, BLE_REQ)
    }

    /** Opened from the car's screen's notification: what it lacks asked for at once (AutoService.ask). */
    private fun forCar(i: Intent?) {
        if (i?.getBooleanExtra(AutoNote.ALLOW, false) != true) return
        i.removeExtra(AutoNote.ALLOW)
        requestPermissions(AutoSession.needs, CAR_REQ)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        startsCovered = AutoWhole.holds
        super.onCreate(savedInstanceState)
        if (startsCovered) covered(true)
        forCar(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        forCar(intent)
    }

    fun askMic(result: MethodChannel.Result) {
        if (micPending != null) return result.success(false)
        micPending = result
        requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), MIC_REQ)
    }

    private fun answered() {
        blePending?.success(AppEngine.bleGranted(this))
        blePending = null
    }

    private fun answeredMic() {
        micPending?.success(AppEngine.micGranted(this))
        micPending = null
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == BLE_REQ) answered()
        if (requestCode == MIC_REQ) answeredMic()
    }

    fun awake(on: Boolean) {
        val keep = WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
        if (on) window.addFlags(keep) else window.clearFlags(keep)
    }

    // gone behind another app (a screen that only went dark is no other app)
    override fun onStop() {
        super.onStop()
        AutoWhole.live?.give(false) // (put away: the car has it again)
        if ((getSystemService(POWER_SERVICE) as? PowerManager)?.isInteractive != false) CarTrip.left(this)
    }

    override fun onResume() {
        super.onResume()
        Drawing.front(this)
        AutoLink.allowed() // (said yes to here, in a question or in Android's settings)
    }

    override fun onPause() {
        super.onPause()
        Drawing.away(this)
    }

    override fun onFlutterUiDisplayed() {
        super.onFlutterUiDisplayed()
        Drawing.shown()
    }

    override fun onStart() {
        super.onStart()
        CarTrip.back(this)
        // in a car: what Android refused the service while the app was behind another one, it may have now
        if (CarTrip.on(this)) LinkService.again(this)
    }

    override fun onDestroy() {
        answered()
        answeredMic()
        if (AppEngine.screen === this) AppEngine.screen = null
        atak?.dispose()
        atak = null
        super.onDestroy()
    }

    companion object {
        private const val BLE_REQ = 4711
        private const val MIC_REQ = 4712
        private const val CAR_REQ = 4713
    }
}
