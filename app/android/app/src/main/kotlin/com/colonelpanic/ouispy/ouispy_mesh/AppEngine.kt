package com.colonelpanic.ouispy.ouispy_mesh

import android.Manifest
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteDatabaseCorruptException
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.Process
import android.os.StatFs
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import io.flutter.FlutterInjector
import io.flutter.embedding.engine.Beside
import io.flutter.embedding.engine.FlutterEngine
import io.flutter.embedding.engine.FlutterEngineCache
import io.flutter.embedding.engine.dart.DartExecutor
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import kotlin.concurrent.thread

/**
 * The app itself (its link to the board, the reconnects, the feed it records) runs in one Flutter engine, kept by the
 * process and not by its screen. Swiping the app away, or Android closing the screen, used to destroy the engine with it:
 * the Bluetooth plugin disconnects the board when it is let go, and nothing was left to reconnect, while LinkService kept
 * the process and its notification up (connected, by the look of it, till the app was opened again). Now only the screen
 * comes and goes (MainActivity); the engine carries on as long as the process does, and a screen opened again shows it as
 * it is. In a car it can start without one ([behind]).
 */
object AppEngine {
    private const val NAME = "ouispy" // the one engine, in FlutterEngineCache
    private const val WORD_MS = 60_000L
    private val main = Handler(Looper.getMainLooper())

    /** The app's screen, while there is one. */
    var screen: MainActivity? = null

    fun get(c: Context): FlutterEngine {
        val cache = FlutterEngineCache.getInstance()
        return cache.get(NAME) ?: FlutterEngine(c.applicationContext, Drawing.args(c)).also { cache.put(NAME, it) }
    }

    /** The app's own calls to Android answered: by a screen that opens, or before the app starts without one. */
    fun wire(c: Context, e: FlutterEngine) {
        val app = c.applicationContext
        appContext = app
        e.plugins.add(FilesPlugin()) // files a file manager reaches (public_files.dart)
        e.plugins.add(CardPlugin()) // a microSD card in a USB-C reader, for the map maker (sd_card.dart)
        e.plugins.add(PlutoUsbPlugin())
        CellNetworks.wire(app,e.dartExecutor.binaryMessenger)
        e.plugins.add(ApkInstaller()) // the in-app updater's checked APK to Android's installer (updater.dart)
        TalkAudio.attach(app, e.dartExecutor.binaryMessenger) // TALK's speaker and microphone (talk_audio.dart)
        AutoLink.wire(e.dartExecutor.binaryMessenger) // a car's own screen, through Android Auto (auto_desk.dart)
        MethodChannel(e.dartExecutor.binaryMessenger, "ouispy/perm").setMethodCallHandler { call, result -> answer(app, call, result) }
    }

    /**
     * In a car, with the driver in another app: the app goes on behind it, started there without a screen if it does not
     * run (Android ended it, or the radio's own cleaner did). Called while Android lets a service start: from what a plug
     * starts (UsbOpenActivity). The service first: it is what keeps the app running.
     */
    fun behind(c: Context) {
        val app = c.applicationContext
        if (running()) {
            try {
                LinkService.sync(app)
            } catch (_: Exception) {
            }
            return
        }
        LinkService.cable(app, CarTrip.name(app) ?: "Recon", false)
        start(app)
    }

    private fun running() = FlutterEngineCache.getInstance().get(NAME)?.dartExecutor?.isExecutingDart == true

    /** The app started with no screen, with LinkService up. Nothing heard of a Recon from it in a minute: it is not kept. */
    fun start(c: Context) {
        val app = c.applicationContext
        main.post { unseen(app) }
        main.removeCallbacks(noWord)
        main.postDelayed(noWord, WORD_MS)
        wordTo = app
    }

    /** The app started with its screen closed, if it does not run. */
    private fun unseen(app: Context) {
        if (running()) return
        val e = get(app)
        wire(app, e)
        e.lifecycleChannel.appIsPaused()
        e.navigationChannel.setInitialRoute("/")
        e.dartExecutor.executeDartEntrypoint(DartExecutor.DartEntrypoint.createDefault())
    }

    /** The app for a car's own screen (AutoService), the phone in a pocket. */
    fun forCar(c: Context) = unseen(c.applicationContext)

    /** An engine beside the app's, which runs: [name] of [library] in it. */
    fun beside(library: String, name: String): FlutterEngine? {
        val first = FlutterEngineCache.getInstance().get(NAME)?.takeIf { it.dartExecutor.isExecutingDart } ?: return null
        val code = FlutterInjector.instance().flutterLoader().findAppBundlePath()
        return Beside.spawn(first, appContext ?: return null, DartExecutor.DartEntrypoint(code, library, name))
    }

    private var appContext: Context? = null
    private var wordTo: Context? = null
    private val noWord = Runnable { wordTo?.let { LinkService.cable(it, null, false) } }

    // Android 12+ asks for "Nearby devices" (Bluetooth scan + connect) at runtime; older
    // versions scan for Bluetooth under location. flutter_reactive_ble asks for neither.
    val blePerms: Array<String> =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
        else
            arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)

    fun bleGranted(c: Context) = blePerms.all { c.checkSelfPermission(it) == PackageManager.PERMISSION_GRANTED }

    // TALK's microphone (TalkAudio.kt): asked for the first time the phone's microphone talks
    fun micGranted(c: Context) = c.checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED

    private fun answer(app: Context, call: MethodCall, result: MethodChannel.Result) {
        when (call.method) {
            "ble" -> if (bleGranted(app)) result.success(true) else screen?.askBle(result) ?: result.success(false)
            "bleGranted" -> result.success(bleGranted(app))
            "mic" -> if (micGranted(app)) result.success(true) else screen?.askMic(result) ?: result.success(false)
            "micGranted" -> result.success(micGranted(app))
            // a board's pairing as Android keeps it: whether there is one, and dropping it
            // (a Recon that forgot this phone refuses the old keys until the phone forgets too)
            "bleBonded" -> result.success(bonded(app, call.argument<String>("id")) != null)
            "bleUnbond" -> result.success(unbond(app, call.argument<String>("id")))
            // the app's last crash, written by OuiSpyApp; handed over once, then gone
            "lastCrash" -> result.success(takeCrash(app))
            // stay running while linked to a board (LinkService): Android does not freeze the
            // app in the background, so the link and its feed carry on
            "keep" -> {
                LinkService.link = if (call.argument<Boolean>("on") == true) (call.argument<String>("name") ?: "your board") else null
                result.success(kept(app))
            }
            // stay running while wardriving (a wardrive recording, or a wardriver reporting),
            // over Bluetooth or USB, with the phone's GPS (wd_keep.dart)
            "keepWd" -> {
                LinkService.wardriving = call.argument<Boolean>("on") == true
                result.success(kept(app))
            }
            // a car's radio, or a phone: what this device says of itself (car_screen.dart)
            "car" -> result.success(CarFacts.of(app))
            "openAutoSettings" -> result.success(CarFacts.openAutoSettings(app))
            // how much the storage the app keeps its things on has free (macdb.dart DiskSpare)
            "room" -> result.success(StatFs(app.filesDir.path).availableBytes)
            // what SQLite says of the database in a file, read to its end (macdb.dart DbCopy)
            "dbCheck" -> dbCheck(call.arguments as String, result)
            // car mode switched, and at the app's start (car_screen.dart)
            "carMode" -> {
                val was = CarTrip.on(app)
                CarTrip.mode(app, call.argument<Boolean>("on") == true)
                if (CarTrip.on(app) && !was) Drawing.car(app)
                result.success(null)
            }
            // the car's own home screen, the app left running behind it
            "carHome" -> {
                screen?.startActivity(Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                result.success(null)
            }
            // the Recon on a car's USB, there, away for a moment or gone (car_screen.dart)
            "carCable" -> {
                main.removeCallbacks(noWord)
                val name = call.argument<String>("name")
                val away = call.argument<Boolean>("away") == true
                CarTrip.cable(app, name, away)
                LinkService.cable(app, name, away)
                result.success(null)
            }
            // how Flutter draws the app, switched by hand: the app starts anew (Drawing.kt)
            "simpleDrawing" -> {
                screen?.let { Drawing.older(it, call.arguments == true) }
                result.success(null)
            }
            // the screen kept awake while the car layout is on view
            "carAwake" -> {
                screen?.awake(call.argument<Boolean>("on") == true)
                result.success(null)
            }
            // the boards on this device's USB, and whether the app may open each already: nobody is
            // asked (usb_link.dart usbBoardsNow)
            "usbBoards" -> {
                val usb = app.getSystemService(Context.USB_SERVICE) as? UsbManager
                result.success(usb?.deviceList?.values?.filter { it.vendorId == 0x303A }?.associate { it.deviceId to usb.hasPermission(it) })
            }
            // a buzz of [ms] at strength [amp] 1..255 (the hunt's closer = stronger and longer)
            "vibrate" -> {
                val ms = ((call.argument<Int>("ms") ?: 40)).coerceIn(5, 1000).toLong()
                val amp = ((call.argument<Int>("amp") ?: 255)).coerceIn(1, 255)
                result.success(vibrate(app, ms, amp))
            }
            else -> result.notImplemented()
        }
    }

    private fun kept(app: Context): Boolean = try {
        LinkService.sync(app)
        true
    } catch (e: Exception) {
        false
    }

    /**
     * The check of a whole database takes seconds, and sqflite does everything on one thread: here it has its own, behind
     * whatever else the radio does. The file is only read, and not deleted if it is broken (what Android does by itself).
     */
    private fun dbCheck(path: String, result: MethodChannel.Result) {
        thread(name = "dbCheck") {
            Process.setThreadPriority(Process.THREAD_PRIORITY_BACKGROUND)
            val says = ArrayList<String>()
            val failed = try {
                SQLiteDatabase.openDatabase(path, null, SQLiteDatabase.OPEN_READONLY) {}.use { db ->
                    db.rawQuery("PRAGMA quick_check(20)", null).use { while (it.moveToNext()) says.add(it.getString(0)) }
                }
                null
            } catch (e: SQLiteDatabaseCorruptException) {
                says.add(e.toString())
                null
            } catch (e: Exception) {
                e.toString()
            }
            main.post { if (failed == null) result.success(says) else result.error("dbCheck", failed, null) }
        }
    }

    private fun bonded(app: Context, id: String?): BluetoothDevice? {
        if (id.isNullOrEmpty() || !bleGranted(app)) return null
        val ad = (app.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager)?.adapter ?: return null
        return try {
            ad.bondedDevices?.firstOrNull { it.address.equals(id, ignoreCase = true) }
        } catch (_: SecurityException) {
            null
        }
    }

    // removeBond is hidden API, but the stable way to forget one device without sending
    // the person to Bluetooth settings; false when it isn't there (then they forget it there)
    private fun unbond(app: Context, id: String?): Boolean {
        val d = bonded(app, id) ?: return false
        return try {
            d.javaClass.getMethod("removeBond").invoke(d) as? Boolean ?: false
        } catch (_: Exception) {
            false
        }
    }

    private fun takeCrash(app: Context): String? {
        val f = java.io.File(app.filesDir, OuiSpyApp.CRASH_FILE)
        if (!f.exists()) return null
        return try {
            f.readText().also { f.delete() }
        } catch (_: Exception) {
            null
        }
    }

    private fun vibrate(app: Context, ms: Long, amp: Int): Boolean {
        val v: Vibrator? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            (app.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager)?.defaultVibrator
        else
            @Suppress("DEPRECATION") (app.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator)
        if (v == null || !v.hasVibrator()) return false
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val a = if (v.hasAmplitudeControl()) amp else VibrationEffect.DEFAULT_AMPLITUDE
            v.vibrate(VibrationEffect.createOneShot(ms, a))
        } else {
            @Suppress("DEPRECATION") v.vibrate(ms)
        }
        return true
    }
}
