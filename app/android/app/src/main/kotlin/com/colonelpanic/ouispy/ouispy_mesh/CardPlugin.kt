package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Activity
import android.app.PendingIntent
import android.content.ActivityNotFoundException
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.ServiceConnection
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Parcel
import android.os.RemoteException
import android.os.StatFs
import android.os.storage.StorageVolume
import android.provider.DocumentsContract
import android.view.WindowManager
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.embedding.engine.plugins.activity.ActivityAware
import io.flutter.embedding.engine.plugins.activity.ActivityPluginBinding
import io.flutter.plugin.common.FlutterException
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import io.flutter.plugin.common.PluginRegistry
import io.flutter.plugin.common.StandardMethodCodec
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

/**
 * A microSD card in a USB-C reader, for the map maker (lib/data/sd_card.dart AndroidCards), channel
 * ouispy/cards. An app reaches a card only through Android's own folder picker: once the card is picked
 * there the app keeps the right to it, and goes through Android's documents to its maps folder.
 *
 * - kept {fresh}: the card picked before, while it is in. To be asked again and again: it writes nothing
 *   to a card that was in the last time, unless [fresh]. pick: the picker, opened at the card when one is in.
 *   Both answer {uri, name, path (the folder picked on it), phone (on the phone itself), fs, free,
 *   total, readOnly, usb (a USB card reader is plugged in)}, or nothing.
 *   A folder on a card where a Recon does not look for maps is answered {uri, path, phone}, and not kept.
 * - slot: before one is picked, the card in the phone's own slot: "maps" with a maps folder on it, "bare"
 *   with none; nothing when there is no such card, or Android lets it be picked whole
 * - room {path}: bytes free on the phone itself; awake {on}: the screen kept on while a map is made
 * - usbOpen: the card in it taken from Android, to be formatted (UsbCard), once the person lets the app at
 *   the reader: {name, sectors, locked}. usbRead {at, n}, usbWrite {at, bytes}, usbZero {at, n}: its
 *   sectors. usbClose: given back, and Android finds it again.
 * - all the others, which are for the card's files, go to CardService: one call after another, off the
 *   main thread
 *
 * An error's code is one the app knows: full, gone, locked, denied, other.
 */
class CardPlugin : FlutterPlugin, ActivityAware, MethodChannel.MethodCallHandler, PluginRegistry.ActivityResultListener {
    private var channel: MethodChannel? = null
    private var context: Context? = null
    private var screen: ActivityPluginBinding? = null
    private var picking: MethodChannel.Result? = null
    private var awake = false
    private val main = Handler(Looper.getMainLooper())
    private val work = Executors.newSingleThreadExecutor()

    override fun onAttachedToEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        context = binding.applicationContext
        channel = MethodChannel(binding.binaryMessenger, "ouispy/cards").also { it.setMethodCallHandler(this) }
    }

    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        channel?.setMethodCallHandler(null)
        channel = null
        context = null
        val ctx = binding.applicationContext
        work.execute {
            letGo(ctx)
            usb?.close()
            usb = null
        }
        work.shutdown()
    }

    override fun onAttachedToActivity(binding: ActivityPluginBinding) {
        screen = binding
        binding.addActivityResultListener(this)
        keepOn()
    }

    override fun onDetachedFromActivity() {
        screen?.removeActivityResultListener(this)
        screen = null
    }

    override fun onReattachedToActivityForConfigChanges(binding: ActivityPluginBinding) = onAttachedToActivity(binding)

    override fun onDetachedFromActivityForConfigChanges() = onDetachedFromActivity()

    private fun keepOn() {
        val w = screen?.activity?.window ?: return
        if (awake) w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON) else w.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
    }

    override fun onMethodCall(call: MethodCall, result: MethodChannel.Result) {
        val ctx = context ?: return result.error("other", "no context", null)
        when (call.method) {
            "pick" -> pick(ctx, result)
            "awake" -> {
                awake = call.argument<Boolean>("on") == true
                keepOn()
                result.success(null)
            }
            "room" -> off(ctx, result) { StatFs(call.argument<String>("path")!!).availableBytes }
            "kept" -> off(ctx, result) {
                val u = prefs(ctx).getString("card", null)?.let { Uri.parse(it) }
                if (u != null && ctx.contentResolver.persistedUriPermissions.any { it.uri == u && it.isWritePermission } && CardService.top(ctx, u) != null) {
                    if (call.argument<Boolean>("fresh") == true) stale = true
                    said?.takeIf { it.first == u && (!stale || open > 0) }?.second ?: info(ctx, u)
                } else {
                    said = null
                    null
                }
            }
            "slot" -> off(ctx, result) { ownSlot(ctx)?.let { if (mapsOn(it)) "maps" else "bare" } }
            "usbOpen" -> openUsb(ctx, result)
            "usbRead" -> off(ctx, result) { theUsb().read(at(call), call.argument<Int>("n")!!) }
            "usbWrite" -> off(ctx, result) {
                theUsb().write(at(call), call.argument<ByteArray>("bytes")!!)
                null
            }
            "usbZero" -> off(ctx, result) {
                theUsb().zero(at(call), call.argument<Int>("n")!!)
                null
            }
            "usbClose" -> off(ctx, result) {
                usb?.close()
                usb = null
                null
            }
            else -> off(ctx, result) { ask(ctx, call) }
        }
    }

    // on the worker; the answer, or why there is none, back on the main thread
    private fun off(ctx: Context, result: MethodChannel.Result, body: () -> Any?) = work.execute {
        try {
            val r = body()
            main.post { result.success(r) }
        } catch (e: FlutterException) { // CardService's
            main.post { result.error(e.code, e.message, null) }
        } catch (e: UsbCard.Fail) {
            main.post { result.error(e.code, e.message, null) }
        } catch (e: Exception) {
            val code = CardService.why(ctx, card, e)
            main.post { result.error(code, e.message, null) }
        }
    }

    private fun prefs(ctx: Context) = ctx.getSharedPreferences("cards", Context.MODE_PRIVATE)

    // ------------------------------------------------------------ the process with the card's files

    private class Link : ServiceConnection {
        val came = CountDownLatch(1)

        @Volatile
        var desk: IBinder? = null

        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            desk = service
            came.countDown()
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            desk = null
        }
    }

    // on the worker only: the link, the card its last call was for, and how many files it has open
    private var link: Link? = null
    private var card: Uri? = null
    private var open = 0
    private val idle = Runnable { context?.let { c -> work.execute { if (open == 0) letGo(c) } } }

    // What was said of the card, for as long as it stays in and the app writes nothing to it: the page
    // asks every other second whether it is in, and what it has free is found by trying it.
    private var said: Pair<Uri, Any?>? = null
    private var stale = false

    private fun info(ctx: Context, tree: Uri): Any? {
        val m = ask(ctx, MethodCall("info", mapOf("uri" to tree.toString())))
        said = Pair(tree, m)
        stale = false
        return m
    }

    private fun ask(ctx: Context, call: MethodCall): Any? {
        call.argument<String>("uri")?.let { card = Uri.parse(it) }
        if (link?.desk?.isBinderAlive != true) letGo(ctx) // its process ended, and the file it wrote with it
        if (call.argument<Any>("file") != null && open == 0) return if (call.method == "close") null else throw ended(ctx)
        main.removeCallbacks(idle)
        val q = Parcel.obtain()
        val a = Parcel.obtain()
        try {
            q.writeByteArray(CardService.bytes(StandardMethodCodec.INSTANCE.encodeMethodCall(call)))
            desk(ctx).transact(CardService.CALL, q, a, 0)
            val r = StandardMethodCodec.INSTANCE.decodeEnvelope(ByteBuffer.wrap(a.createByteArray() ?: ByteArray(0))) as List<*>
            if (call.method == "create") open++
            if (call.method == "close") open--
            if (call.method == "create" || call.method == "close" || call.method == "delete") stale = true
            return r[0]
        } catch (_: RemoteException) {
            letGo(ctx)
            throw ended(ctx)
        } finally {
            q.recycle()
            a.recycle()
            main.postDelayed(idle, 15_000)
        }
    }

    // Why its process ended in the middle of something: Android ends it when the card is pulled.
    private fun ended(ctx: Context): IOException {
        val tree = card
        for (i in 1..10) {
            if (tree != null && CardService.top(ctx, tree) == null) return CardService.Gone()
            Thread.sleep(200)
        }
        return IOException("Android ended the writing")
    }

    private fun desk(ctx: Context): IBinder {
        link?.desk?.let { return it }
        letGo(ctx)
        val l = Link()
        link = l
        if (ctx.bindService(Intent(ctx, CardService::class.java), l, Context.BIND_AUTO_CREATE)) l.came.await(10, TimeUnit.SECONDS)
        return l.desk ?: throw IOException("Android did not start what writes the card")
    }

    private fun letGo(ctx: Context) {
        link?.let { ctx.unbindService(it) }
        link = null
        open = 0
    }

    // ------------------------------------------------------------ the card in a USB reader, to format

    // on the worker only
    private var usb: UsbCard? = null

    private fun theUsb() = usb ?: throw UsbCard.Fail("gone", "the card reader is not open")

    private fun at(call: MethodCall) = call.argument<Number>("at")!!.toLong()

    private fun openUsb(ctx: Context, result: MethodChannel.Result) {
        val m = ctx.getSystemService(UsbManager::class.java)
        val on = if (m == null) emptyList() else UsbCard.readers(m)
        if (m == null || on.isEmpty()) return result.error("gone", if (inNow(ctx) == null) "no card reader is plugged in" else "a phone cannot format the card in its own slot. A Recon can, and so can this app with the card in a USB-C reader", null)
        if (on.size > 1) return result.error("other", "two card readers are plugged in: leave the one with the card to format", null)
        val d = on[0]
        if (m.hasPermission(d)) return openUsb(ctx, m, d, result)
        // Android asks, once for as long as the reader stays plugged in
        val hears = object : BroadcastReceiver() {
            override fun onReceive(c: Context?, i: Intent?) {
                ctx.unregisterReceiver(this)
                if (m.hasPermission(d)) openUsb(ctx, m, d, result) else result.error("denied", "the app was not let at the card reader", null)
            }
        }
        val what = IntentFilter(USB_RIGHT)
        if (Build.VERSION.SDK_INT >= 33) ctx.registerReceiver(hears, what, Context.RECEIVER_NOT_EXPORTED) else ctx.registerReceiver(hears, what)
        val back = Intent(USB_RIGHT).setPackage(ctx.packageName) // (Android writes its answer into it)
        m.requestPermission(d, PendingIntent.getBroadcast(ctx, 0, back, if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0))
    }

    private fun openUsb(ctx: Context, m: UsbManager, d: UsbDevice, result: MethodChannel.Result) = off(ctx, result) {
        letGo(ctx) // the files on it
        stale = true
        usb?.close()
        usb = null
        val c = UsbCard.open(m, d)
        usb = c
        mapOf("name" to c.name, "sectors" to c.sectors, "locked" to c.locked)
    }

    // ------------------------------------------------------------ the picker

    private fun inNow(ctx: Context) = CardService.volumes(ctx).firstOrNull { it.isRemovable && !it.isPrimary && it.state == Environment.MEDIA_MOUNTED }

    // The card in the phone's own slot, as far as can be told: one that is in, with no USB reader plugged
    // in. From Android 11 on no app gets such a card whole, only a folder on it.
    private fun ownSlot(ctx: Context): StorageVolume? {
        if (Build.VERSION.SDK_INT < 30) return null
        val m = ctx.getSystemService(UsbManager::class.java)
        return if (m != null && UsbCard.readers(m).isNotEmpty()) null else inNow(ctx)
    }

    private fun mapsOn(card: StorageVolume) = Build.VERSION.SDK_INT >= 30 && card.directory?.let { File(it, "maps").isDirectory } == true

    private fun pick(ctx: Context, result: MethodChannel.Result) {
        val act = screen?.activity ?: return result.error("other", "the app is not in front", null)
        if (picking != null) return result.success(null) // open already
        val card = inNow(ctx)
        val i = if (card != null && Build.VERSION.SDK_INT >= 29) card.createOpenDocumentTreeIntent() else Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
        // (in the phone's own slot, straight at the folder that can be picked, when it is there)
        ownSlot(ctx)?.let { if (mapsOn(it)) i.putExtra(DocumentsContract.EXTRA_INITIAL_URI, DocumentsContract.buildDocumentUri(STORAGE, "${it.uuid}:maps")) }
        i.addFlags(RIGHTS or Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
        i.putExtra(Intent.EXTRA_LOCAL_ONLY, true)
        picking = result
        try {
            act.startActivityForResult(i, REQUEST)
        } catch (_: ActivityNotFoundException) {
            picking = null
            result.error("other", "this phone has no folder picker", null)
        }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?): Boolean {
        if (requestCode != REQUEST) return false
        val result = picking ?: return true
        picking = null
        val tree = data?.data
        val ctx = context
        if (resultCode != Activity.RESULT_OK || tree == null || ctx == null) {
            result.success(null)
            return true
        }
        off(ctx, result) {
            card = tree
            if (tree.authority != STORAGE) throw IOException("that is not a card, nor a folder on this phone")
            // not kept, and nothing written there: the app says which one to pick, and the card before it stays
            if (!CardService.fits(tree)) return@off mapOf("uri" to tree.toString(), "path" to CardService.path(tree), "phone" to false)
            val r = ctx.contentResolver
            r.takePersistableUriPermission(tree, RIGHTS)
            // one card at a time: the right to the one before it is given back
            val before = prefs(ctx).getString("card", null)
            if (before != null && before != tree.toString()) try {
                r.releasePersistableUriPermission(Uri.parse(before), RIGHTS)
            } catch (_: SecurityException) {
            }
            prefs(ctx).edit().putString("card", tree.toString()).apply()
            info(ctx, tree) ?: throw CardService.Gone()
        }
        return true
    }

    companion object {
        private const val REQUEST = 4713
        private const val USB_RIGHT = "com.colonelpanic.ouispy.USB_CARD"
        private const val STORAGE = "com.android.externalstorage.documents"
        private const val RIGHTS = Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION
    }
}
