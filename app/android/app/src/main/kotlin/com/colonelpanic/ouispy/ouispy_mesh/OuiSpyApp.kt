package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Application
import android.util.Log
import io.reactivex.exceptions.UndeliverableException
import io.reactivex.plugins.RxJavaPlugins
import java.io.File
import java.io.PrintWriter
import java.io.StringWriter

/**
 * The app's process, with two safety nets set before anything else runs.
 *
 * RxJava's global error handler: the Bluetooth plugin (flutter_reactive_ble, on RxAndroidBle)
 * reports a link that drops after the app has let go of it (the app gave up on a quiet link,
 * then the Recon disconnected) as an "undeliverable" error, and RxJava's default for those is
 * to throw it on the thread, which crashed the whole app whenever a link died at the wrong
 * moment. Nothing is waiting for such an error, so it is only logged.
 *
 * A crash note: whatever still crashes the app is written to last_crash.txt first, then
 * Android's own handler runs as before. The app picks the note up on its next start
 * (MainActivity "lastCrash") and sends its first lines to the board's USB console.
 */
class OuiSpyApp : Application() {
    override fun onCreate() {
        super.onCreate()
        RxJavaPlugins.setErrorHandler { e ->
            val cause = if (e is UndeliverableException && e.cause != null) e.cause else e
            Log.w(TAG, "a Bluetooth error after its link was let go (ignored): $cause")
        }
        val android = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { t, e ->
            try {
                val sw = StringWriter()
                e.printStackTrace(PrintWriter(sw))
                File(filesDir, CRASH_FILE).writeText("${System.currentTimeMillis()} thread ${t.name}\n$sw")
                Drawing.notIt()
            } catch (_: Throwable) {
            }
            android?.uncaughtException(t, e)
        }
    }

    companion object {
        const val TAG = "ouispy"
        const val CRASH_FILE = "last_crash.txt"
    }
}
