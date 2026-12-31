package com.colonelpanic.ouispy.ouispy_mesh

import android.content.ContentValues
import android.content.Context
import android.os.Build
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import java.io.File
import java.io.IOException

/**
 * Files where the user reaches them in a file manager, with no storage permission
 * (public_files.dart): Download/OUI-SPY Recon/<sub> through MediaStore on Android 10 and up
 * (a name already there is kept, the new one numbered); on Android 9 and older the app's
 * own folder on shared storage. The copy runs off the main thread.
 */
class FilesPlugin : FlutterPlugin, MethodChannel.MethodCallHandler {
    private var channel: MethodChannel? = null
    private var context: Context? = null
    private val main = Handler(Looper.getMainLooper())

    override fun onAttachedToEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        context = binding.applicationContext
        channel = MethodChannel(binding.binaryMessenger, "ouispy/files").also { it.setMethodCallHandler(this) }
    }

    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        channel?.setMethodCallHandler(null)
        channel = null
        context = null
    }

    override fun onMethodCall(call: MethodCall, result: MethodChannel.Result) {
        if (call.method != "saveDownload") return result.notImplemented()
        val ctx = context ?: return result.error("gone", "no context", null)
        val src = File(call.argument<String>("path") ?: "")
        val name = call.argument<String>("name") ?: src.name
        val sub = call.argument<String>("sub") ?: ""
        val mime = call.argument<String>("mime") ?: "application/octet-stream"
        Thread {
            try {
                val where = save(ctx, src, name, sub, mime)
                main.post { result.success(where) }
            } catch (e: Exception) {
                main.post { result.error("save", e.message, null) }
            }
        }.start()
    }

    private fun save(ctx: Context, src: File, name: String, sub: String, mime: String): String {
        if (!src.isFile) throw IOException("no file ${src.path}")
        val folder = "OUI-SPY Recon" + (if (sub.isEmpty()) "" else "/$sub")
        if (Build.VERSION.SDK_INT >= 29) {
            val rel = Environment.DIRECTORY_DOWNLOADS + "/" + folder
            val r = ctx.contentResolver
            val v = ContentValues().apply {
                put(MediaStore.MediaColumns.DISPLAY_NAME, name)
                put(MediaStore.MediaColumns.MIME_TYPE, mime)
                put(MediaStore.MediaColumns.RELATIVE_PATH, rel)
                put(MediaStore.MediaColumns.IS_PENDING, 1)
            }
            val uri = r.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v) ?: throw IOException("MediaStore refused $name")
            try {
                (r.openOutputStream(uri) ?: throw IOException("no stream for $name")).use { out ->
                    src.inputStream().use { it.copyTo(out) }
                }
                v.clear()
                v.put(MediaStore.MediaColumns.IS_PENDING, 0)
                r.update(uri, v, null, null)
            } catch (e: Exception) {
                r.delete(uri, null, null)
                throw e
            }
            return "$rel/$name"
        }
        val dir = File(ctx.getExternalFilesDir(null), folder)
        dir.mkdirs()
        val f = File(dir, name)
        src.copyTo(f, overwrite = true)
        return f.absolutePath
    }
}
