package com.colonelpanic.ouispy.ouispy_mesh

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.content.res.Configuration
import android.net.Uri
import android.os.Build
import android.os.Process
import android.util.Log
import androidx.car.app.AppManager
import androidx.car.app.CarAppService
import androidx.car.app.CarContext
import androidx.car.app.HostInfo
import androidx.car.app.Screen
import androidx.car.app.ScreenManager
import androidx.car.app.Session
import androidx.car.app.SessionInfo
import androidx.car.app.constraints.ConstraintManager
import androidx.car.app.model.MessageTemplate
import androidx.car.app.model.Template
import androidx.car.app.validation.HostValidator
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner
import java.security.MessageDigest
import java.util.Locale

/**
 * The app on a car's own screen through Android Auto, with the phone in a pocket: Google's library for it draws the lists
 * and the keys, and gives the app the whole screen behind them for its map (AutoMap.kt). What stands there is the app's
 * to say (AutoLink.kt); it is started for it if it does not run.
 */
class AutoService : CarAppService() {
    override fun createHostValidator(): HostValidator = AutoHost.validator(this)

    override fun onCreateSession(sessionInfo: SessionInfo): Session =
        if (hostInfo?.let { AutoHost.poses(this, it) } == true) Stranger() else AutoSession(this)

    /**
     * The phone's place, with the phone in a pocket: Android gives it to an app only while its own screen is open, or to a
     * foreground service begun when it may have it. LinkService, begun by the app from behind, may not; this one the car
     * itself holds, and it may. [on] as long as the app is on the car's screen.
     */
    fun place(on: Boolean) {
        if (Build.VERSION.SDK_INT < 29) return // (LinkService does for both)
        if (!on) return stopForeground(STOP_FOREGROUND_REMOVE)
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) return
        try {
            startForeground(NOTE, AutoNote.here(this), ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION)
        } catch (e: RuntimeException) {
            Log.w(OuiSpyApp.TAG, "car place", e) // (not here: the Recon's own GPS, or the app opened on the phone)
        }
    }

    private companion object {
        const val NOTE = 9
    }
}

/** One time on the car's screen, from the car's plug (or its Wi-Fi) till it is pulled, or the app is closed there. */
internal class AutoSession(private val by: AutoService) : Session(), DefaultLifecycleObserver {
    private val stack = ArrayList<AutoPage>()
    private var mine = false // what comes and goes on the stack now is the app's doing, not the driver's BACK
    private var backs = 0
    lateinit var map: AutoMap
        private set
    private val whole = if (AutoWhole.on(by)) lazy { AutoWhole(carContext) } else null // the whole app, not its map and lists

    override fun onCreateScreen(intent: Intent): Screen {
        map = AutoMap(carContext)
        lifecycle.addObserver(this)
        carContext.getCarService(AppManager::class.java).setSurfaceCallback(whole?.value ?: map)
        val first = whole?.value?.screen ?: page(AutoPage.ROOT).also(stack::add)
        by.place(true)
        AutoLink.begin(this)
        AppEngine.forCar(carContext)
        asked(intent)
        return first
    }

    private fun page(id: String) = AutoPage(carContext, id) { p ->
        if (!mine && stack.remove(p)) AutoLink.say("back", mapOf("id" to p.id, "backs" to ++backs))
    }

    /** The car and what it lets an app show, told to the app; then the map. */
    fun here() {
        val lim = carContext.getCarService(ConstraintManager::class.java)
        AutoLink.say(
            "here",
            mapOf(
                "backs" to backs,
                "api" to carContext.carAppApiLevel,
                "list" to lim.getContentLimit(ConstraintManager.CONTENT_LIMIT_TYPE_LIST),
                "grid" to lim.getContentLimit(ConstraintManager.CONTENT_LIMIT_TYPE_GRID),
                "pane" to lim.getContentLimit(ConstraintManager.CONTENT_LIMIT_TYPE_PANE),
                "fresh" to (carContext.carAppApiLevel >= 6 && lim.isAppDrivenRefreshEnabled),
                "dark" to carContext.isDarkMode,
                "lack" to lack(),
                "whole" to (whole != null),
                "shown" to lifecycle.currentState.isAtLeast(androidx.lifecycle.Lifecycle.State.STARTED),
            ),
        )
        wanted?.let { AutoLink.say("asked", it) }
        wanted = null
        whole?.value?.run {
            begin()
            if (lack().isNotEmpty()) ask()
        } ?: map.begin()
    }

    /** The pages as the app has them now, the first at the bottom. */
    fun show(a: Map<*, *>) {
        if (whole != null || (a["backs"] as? Int) != backs) return // worked out before the last BACK was known: the next is on its way
        val want = (a["pages"] as List<*>).map { it as Map<*, *> }
        val sm = carContext.getCarService(ScreenManager::class.java)
        var same = 0
        while (same < stack.size && same < want.size && stack[same].id == want[same]["id"]) same++
        mine = true
        try {
            while (stack.size > maxOf(same, 1)) {
                stack.removeAt(stack.size - 1)
                sm.pop()
            }
            for (i in 0 until same) stack[i].says = want[i]
            for (w in want.drop(same)) page(w["id"] as String).let {
                it.says = w
                stack.add(it)
                sm.push(it)
            }
        } finally {
            mine = false
        }
    }

    /** What the app needs and Android has not been told it may have, in words; "" nothing. */
    private fun lack() = listOfNotNull(
        "Bluetooth".takeIf { !AppEngine.bleGranted(carContext) },
        "location".takeIf { carContext.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED },
    ).joinToString(" and ")

    /**
     * Asked for on the phone: Android shows no question on a car's screen. A phone that lets no app open one from behind
     * has a notification instead, which opens the app.
     */
    fun ask() {
        try {
            carContext.requestPermissions(needs.toList()) { _, _ -> allowed() }
        } catch (e: RuntimeException) {
            Log.w(OuiSpyApp.TAG, "car ask", e)
        }
        AutoNote.ask(carContext, lack())
    }

    /** Allowed on the phone, however that was done there: on with it. */
    fun allowed() {
        if (lack().isNotEmpty()) return
        by.place(true)
        AutoNote.asked(carContext)
        AutoLink.say("allowed", "")
    }

    /** The car's navigation taken there; false: nothing in it took it. */
    fun go(lat: Double, lon: Double): Boolean = try {
        carContext.startCarApp(Intent(CarContext.ACTION_NAVIGATE, Uri.parse(String.format(Locale.ROOT, "geo:%.6f,%.6f", lat, lon))))
        true
    } catch (e: RuntimeException) {
        Log.w(OuiSpyApp.TAG, "car go", e)
        false
    }

    companion object {
        val needs = (AppEngine.blePerms.toList() + Manifest.permission.ACCESS_FINE_LOCATION + Manifest.permission.ACCESS_COARSE_LOCATION).distinct().toTypedArray()
    }

    private var wanted: String? = null

    /** A notification of ours tapped: what it is about. */
    private fun asked(i: Intent) {
        val page = i.getStringExtra(AutoNote.PAGE) ?: return
        if (AutoLink.ready) AutoLink.say("asked", page) else wanted = page
    }

    override fun onNewIntent(intent: Intent) = asked(intent)

    override fun onCarConfigurationChanged(newConfiguration: Configuration) {
        AutoLink.say("dark", carContext.isDarkMode)
        map.dark()
    }

    override fun onStart(owner: LifecycleOwner) = shows(true)
    override fun onStop(owner: LifecycleOwner) = shows(false)
    private fun shows(v: Boolean) {
        AutoLink.say("shown", v)
        whole?.value?.shows(v)
    }

    override fun onDestroy(owner: LifecycleOwner) {
        if (whole != null) AutoLink.say("whole", false)
        stack.clear() // (its pages go with it: no BACK)
        AutoLink.end(this)
        AutoNote.asked(carContext)
        by.place(false)
        map.end()
        whole?.value?.end()
    }
}

/** Who may have the app on its screen. */
internal object AutoHost {
    /** Our own stand-in for a car, to try the app with on a computer (tool/auto_host): signed as the app is, or it is not let in. */
    private const val STAND_IN = "com.colonelpanic.autohost"

    private fun debuggable(c: Context) = c.applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0

    fun validator(c: Context): HostValidator {
        if (debuggable(c)) return HostValidator.ALLOW_ALL_HOSTS_VALIDATOR
        val b = HostValidator.Builder(c).addAllowedHosts(androidx.car.app.R.array.hosts_allowlist_sample)
        own(c)?.let { b.addAllowedHost(STAND_IN, it) }
        return b.build()
    }

    private fun own(c: Context): String? = try {
        val by = c.packageManager.getPackageInfo(c.packageName, PackageManager.GET_SIGNING_CERTIFICATES).signingInfo
        by?.signingCertificateHistory?.lastOrNull()?.toByteArray()
            ?.let { MessageDigest.getInstance("SHA-256").digest(it).joinToString("") { b -> "%02x".format(b) } }
    } catch (_: PackageManager.NameNotFoundException) {
        null
    }

    /**
     * An app that passes for a car and is none. The library lets in whoever holds Android Automotive's own permission; on a
     * phone nobody defines that one, so any app could, give it to itself, and be shown where the driver is: there only
     * Google's own, by name and signature, is the car.
     */
    fun poses(c: Context, h: HostInfo): Boolean {
        if (debuggable(c) || h.uid == Process.SYSTEM_UID || h.uid == Process.myUid()) return false
        val pm = c.packageManager
        val known = validator(c).allowedHosts[h.packageName].orEmpty()
        if (known.any { pm.hasSigningCertificate(h.packageName, bytes(it), PackageManager.CERT_INPUT_SHA256) }) return false
        return try {
            val by = pm.getPermissionInfo(HostValidator.TEMPLATE_RENDERER_PERMISSION, 0).packageName
            by != "android" && pm.getApplicationInfo(by, 0).flags and ApplicationInfo.FLAG_SYSTEM == 0
        } catch (_: PackageManager.NameNotFoundException) {
            true
        }
    }

    private fun bytes(hex: String) = ByteArray(hex.length / 2) { hex.substring(it * 2, it * 2 + 2).toInt(16).toByte() }
}

/** What such an app is shown: nothing of ours. */
private class Stranger : Session() {
    override fun onCreateScreen(intent: Intent): Screen = object : Screen(carContext) {
        override fun onGetTemplate(): Template = MessageTemplate.Builder("Not a car").build()
    }
}
