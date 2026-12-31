package com.colonelpanic.ouispy.ouispy_mesh

import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import io.flutter.plugin.common.MethodChannel

/**
 * The phone side of the ATAK connector (lib/data/atak.dart): which ATAK is installed, and the
 * foreground service that keeps the CoT going to it while the app is in the background. The
 * markers go to ATAK as plain CoT over UDP (its own input on this phone, or multicast), which
 * any ATAK reads, the Play Store's included.
 *
 * No receiver: the OUI-SPY ATAK plugin and its broadcasts went on 2026-11-25. Its CMD receiver
 * had to be open to every app (the plugin ran inside ATAK), and any app could send a hello and
 * then mute the alerts; the plugin was not signed by TAK.gov, so it never loaded in ATAK from
 * the Play Store anyway.
 */
class AtakBridge(private val ctx: Context, private val ch: MethodChannel) {
    companion object {
        val ATAK_PACKAGES = listOf("com.atakmap.app.civ", "com.atakmap.app.mil", "com.atakmap.app")
        private var current: MethodChannel? = null
    }

    init {
        current = ch
        ch.setMethodCallHandler { call, result ->
            when (call.method) {
                "probe" -> result.success(mapOf("atak" to ATAK_PACKAGES.filter { installed(it) }))
                "service" -> {
                    val on = call.argument<Boolean>("on") == true
                    val i = Intent(ctx, AtakService::class.java)
                    try {
                        if (on) {
                            if (Build.VERSION.SDK_INT >= 26) ctx.startForegroundService(i) else ctx.startService(i)
                        } else {
                            ctx.stopService(i)
                        }
                        result.success(true)
                    } catch (e: Exception) {
                        result.error("service", e.message, null)
                    }
                }
                else -> result.notImplemented()
            }
        }
    }

    private fun installed(p: String): Boolean = try {
        ctx.packageManager.getPackageInfo(p, 0)
        true
    } catch (e: PackageManager.NameNotFoundException) {
        false
    }

    fun dispose() {
        ch.setMethodCallHandler(null)
        if (current !== ch) return // a newer activity has taken over
        current = null
        // the activity is gone, so nothing feeds ATAK any more
        try {
            ctx.stopService(Intent(ctx, AtakService::class.java))
        } catch (_: Exception) {
        }
    }
}
