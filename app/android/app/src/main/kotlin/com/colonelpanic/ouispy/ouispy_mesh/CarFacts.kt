package com.colonelpanic.ouispy.ouispy_mesh

import android.app.UiModeManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.hardware.display.DisplayManager
import android.os.BatteryManager
import android.os.Build
import android.view.Display

/**
 * What this device says of itself, for the app to know a car's radio from a phone (car_screen.dart
 * CarFacts): one of those goes by the CAR MODE of the Recon plugged into it, too.
 */
object CarFacts {
    /** The Android an API level is: radios are sold with a newer name written over it. */
    private fun real(sdk: Int) = when (sdk) {
        28 -> "9"
        29 -> "10"
        30 -> "11"
        31, 32 -> "12"
        in 33..36 -> "${sdk - 20}"
        else -> Build.VERSION.RELEASE
    }

    /** Android Auto owns the launcher. Ask it to open its own settings, without guessing an activity name. */
    fun openAutoSettings(c: Context): Boolean {
        val intent = Intent(Intent.ACTION_APPLICATION_PREFERENCES)
            .setPackage("com.google.android.projection.gearhead")
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        return try {
            c.startActivity(intent)
            true
        } catch (_: android.content.ActivityNotFoundException) {
            false
        } catch (_: SecurityException) {
            false
        }
    }

    // PackageManager can confirm the service is available locally. Only the host knows
    // whether it will put the app in the launcher.
    private fun serviceAvailable(c: Context): Boolean {
        val intent = Intent("androidx.car.app.CarAppService").setPackage(c.packageName)
        return c.packageManager.queryIntentServices(intent, 0).any {
            it.serviceInfo.exported && it.serviceInfo.name == AutoService::class.java.name
        }
    }

    /** Android Auto is enabled on this phone. */
    private fun auto(c: Context) = try {
        c.packageManager.getApplicationInfo("com.google.android.projection.gearhead", 0).enabled
    } catch (_: PackageManager.NameNotFoundException) {
        false
    }

    /** Who installed this app: Android Auto lists an app from outside its store only when the store's name is on it
     * (and Unknown sources is on in its developer settings). An update the app installs itself takes the name off;
     * ADD TO CAR on the phone puts it back (ApkInstaller). */
    private fun installer(c: Context): String? = try {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) c.packageManager.getInstallSourceInfo(c.packageName).installingPackageName
        else @Suppress("DEPRECATION") c.packageManager.getInstallerPackageName(c.packageName)
    } catch (_: Exception) {
        null
    }

    /** Which app did the install (Android 11 on): Android Auto trusts the installer's name only when this is
     *  Google's own installer (com.google.android.packageinstaller), never adb's com.android.shell. */
    private fun initiating(c: Context): String? = try {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) c.packageManager.getInstallSourceInfo(c.packageName).initiatingPackageName else null
    } catch (_: Exception) {
        null
    }

    fun of(c: Context): Map<String, Any?> {
        val pm = c.packageManager
        val tv = (c.getSystemService(Context.UI_MODE_SERVICE) as? UiModeManager)?.currentModeType == Configuration.UI_MODE_TYPE_TELEVISION
        val power = c.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        // the panel as it is built in, however the picture is turned now
        val panel = (c.getSystemService(Context.DISPLAY_SERVICE) as? DisplayManager)?.getDisplay(Display.DEFAULT_DISPLAY)?.mode
        return mapOf(
            "automotive" to pm.hasSystemFeature(PackageManager.FEATURE_AUTOMOTIVE),
            "tv" to (tv || pm.hasSystemFeature(PackageManager.FEATURE_LEANBACK)),
            "touch" to pm.hasSystemFeature(PackageManager.FEATURE_TOUCHSCREEN),
            "battery" to (power?.getBooleanExtra(BatteryManager.EXTRA_PRESENT, true) ?: true),
            "power" to ((power?.getIntExtra(BatteryManager.EXTRA_PLUGGED, 1) ?: 1) != 0),
            "wide" to (panel != null && panel.physicalWidth > panel.physicalHeight),
            "auto" to auto(c),
            "carService" to serviceAvailable(c),
            "installer" to installer(c),
            "initiating" to initiating(c),
            // Flutter's older way of drawing is in use; none: this Android has no other (Drawing.kt)
            "simple" to Drawing.simple(c),
            // the Android it really runs (its own settings may name a newer one), its screen and its chip
            "says" to listOfNotNull(
                "Android ${real(Build.VERSION.SDK_INT)}",
                panel?.let { "${it.physicalWidth} x ${it.physicalHeight}" },
                Build.SUPPORTED_ABIS.firstOrNull(),
            ).joinToString(", "),
        )
    }
}
