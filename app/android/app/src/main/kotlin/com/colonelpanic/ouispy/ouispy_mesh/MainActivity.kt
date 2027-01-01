package com.colonelpanic.ouispy.ouispy_mesh

import android.content.Context
import io.flutter.embedding.android.FlutterActivity
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.plugin.common.MethodChannel

/** The app's screen. The app itself is the process's, and runs on without it (AppEngine.kt). */
class MainActivity : FlutterActivity() {
    override fun provideFlutterEngine(context: Context): FlutterEngine = AppEngine.get(context)

    override fun shouldDestroyEngineWithHost(): Boolean = false

    private var blePending: MethodChannel.Result? = null

    override fun configureFlutterEngine(flutterEngine: FlutterEngine) {
        super.configureFlutterEngine(flutterEngine)
        AppEngine.screen = this
        AppEngine.wire(this, flutterEngine)
    }

    // the permissions a person is asked for: one question at a time (a second answers no)
    fun askBle(result: MethodChannel.Result) {
        if (blePending != null) return result.success(false)
        blePending = result
        requestPermissions(AppEngine.blePerms, BLE_REQ)
    }

    private fun answered() {
        blePending?.success(AppEngine.bleGranted(this))
        blePending = null
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == BLE_REQ) answered()
    }

    override fun onDestroy() {
        answered()
        if (AppEngine.screen === this) AppEngine.screen = null
        super.onDestroy()
    }

    companion object {
        private const val BLE_REQ = 4711
    }
}
