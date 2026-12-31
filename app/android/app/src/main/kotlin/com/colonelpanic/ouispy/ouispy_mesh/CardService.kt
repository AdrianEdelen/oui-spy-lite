package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Service
import android.content.Context
import android.content.Intent
import android.hardware.usb.UsbManager
import android.net.Uri
import android.os.Binder
import android.os.Environment
import android.os.IBinder
import android.os.Parcel
import android.os.ParcelFileDescriptor
import android.os.storage.StorageManager
import android.os.storage.StorageVolume
import android.provider.DocumentsContract
import android.provider.DocumentsContract.Document
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.StandardMethodCodec
import java.io.File
import java.io.FileDescriptor
import java.io.FileInputStream
import java.io.IOException
import java.io.RandomAccessFile
import java.nio.ByteBuffer

/**
 * The files on a microSD card, for CardPlugin, in a process of their own (AndroidManifest.xml: ":card").
 * When a card is pulled, Android ends every process that has a file open on it. That may be this one,
 * but not the app, and with it the link to the Recon: the app only hears that the card is gone.
 *
 * It does CardPlugin's calls one at a time, each with its answer as the app's channels write them:
 *
 * - info {uri}: what sd_card.dart is told of the folder picked
 * - ready, list, free, create, rename, delete, read {uri, ...}: the card's maps folder
 * - write, copy, flush, close {file, ...}: a file being written to it
 */
class CardService : Service() {
    private val files = HashMap<Int, ParcelFileDescriptor>()
    private var lastFile = 0

    private val desk = object : Binder() {
        override fun onTransact(code: Int, data: Parcel, reply: Parcel?, flags: Int): Boolean {
            if (code != CALL || reply == null) return super.onTransact(code, data, reply, flags)
            reply.writeByteArray(answer(data.createByteArray() ?: ByteArray(0)))
            return true
        }
    }

    override fun onBind(intent: Intent?): IBinder = desk

    // the app let go of it, or ended
    override fun onDestroy() {
        synchronized(files) {
            for (f in files.values) try { f.close() } catch (_: IOException) {}
            files.clear()
        }
        super.onDestroy()
    }

    private fun answer(b: ByteArray): ByteArray = synchronized(files) {
        val codec = StandardMethodCodec.INSTANCE
        val call = codec.decodeMethodCall(ByteBuffer.wrap(b))
        val tree = call.argument<String>("uri")?.let { Uri.parse(it) }
        bytes(
            try {
                codec.encodeSuccessEnvelope(listOf(act(call, tree))) // (its other end takes no bare nothing)
            } catch (e: Exception) {
                codec.encodeErrorEnvelope(why(this, tree, e), e.message, null)
            },
        )
    }

    private fun act(call: MethodCall, tree: Uri?): Any? {
        val r = contentResolver
        fun name(k: String = "name") = call.argument<String>(k) ?: throw IOException("no $k")
        fun num(k: String) = call.argument<Number>(k)?.toLong() ?: throw IOException("no $k")
        fun card() = tree ?: throw Gone()
        fun file() = files[num("file").toInt()]?.fileDescriptor ?: throw IOException("the file is not open any more")
        return when (call.method) {
            "info" -> info(card())
            "ready" -> {
                trial(maps(card(), true)!!) {}
                null
            }
            "list" -> (maps(card(), false)?.let { children(it) } ?: emptyList()).filter { !it.folder }.map { mapOf("name" to it.name, "size" to it.size) }
            "free" -> {
                var n: Long? = null
                trial(maps(card(), true)!!) { fd -> n = free(fd).first }
                n
            }
            "create" -> {
                val dir = maps(card(), true)!!
                find(dir, name())?.let { DocumentsContract.deleteDocument(r, it.uri) }
                val u = DocumentsContract.createDocument(r, dir, "application/octet-stream", name()) ?: throw IOException("${name()} was not made")
                files[++lastFile] = r.openFileDescriptor(u, "rw") ?: throw IOException("${name()} was not opened")
                lastFile
            }
            "rename" -> {
                val f = maps(card(), false)?.let { find(it, name("from")) } ?: throw Gone()
                val u = DocumentsContract.renameDocument(r, f.uri, name("to")) ?: throw IOException("${name("to")} was not named")
                // its new name onto the card too, not only on its way there: the card may be pulled right after
                r.openFileDescriptor(u, "rw")?.use { Os.fsync(it.fileDescriptor) }
                null
            }
            "delete" -> {
                maps(card(), false)?.let { find(it, name()) }?.let { DocumentsContract.deleteDocument(r, it.uri) }
                null
            }
            "read" -> {
                val f = maps(card(), false)?.let { find(it, name()) } ?: throw Gone()
                (r.openFileDescriptor(f.uri, "r") ?: throw Gone()).use { fd -> FileInputStream(fd.fileDescriptor).channel.let { c -> take(num("n").toInt()) { b, at -> c.read(b, num("at") + at) } } }
            }
            "write" -> {
                put(file(), ByteBuffer.wrap(call.argument<ByteArray>("bytes") ?: ByteArray(0)))
                null
            }
            "copy" -> {
                val n = num("n").toInt()
                val b = RandomAccessFile(name("path"), "r").use { f -> f.channel.let { c -> take(n) { b, at -> c.read(b, num("at") + at) } } }
                if (b.size != n) throw IOException("the map on this phone is cut short")
                put(file(), ByteBuffer.wrap(b))
                null
            }
            "flush" -> {
                Os.fsync(file())
                null
            }
            "close" -> {
                files.remove(num("file").toInt())?.close()
                null
            }
            else -> throw IOException("no ${call.method}")
        }
    }

    private fun put(fd: FileDescriptor, b: ByteBuffer) {
        while (b.hasRemaining()) Os.write(fd, b)
    }

    // up to [n] bytes, by a reader of a place in a file; fewer at its end
    private fun take(n: Int, read: (ByteBuffer, Int) -> Int): ByteArray {
        val b = ByteBuffer.allocate(n)
        while (b.hasRemaining()) if (read(b, b.position()) <= 0) break
        return b.array().copyOf(b.position())
    }

    // ------------------------------------------------------------ the folder

    private fun children(dir: Uri): List<Doc> {
        val u = DocumentsContract.buildChildDocumentsUriUsingTree(dir, DocumentsContract.getDocumentId(dir))
        val c = contentResolver.query(u, COLUMNS, null, null, null) ?: throw Gone()
        return c.use { val l = ArrayList<Doc>(); while (it.moveToNext()) l.add(row(dir, it)); l }
    }

    private fun find(dir: Uri, name: String) = children(dir).firstOrNull { it.name.equals(name, ignoreCase = true) }

    /** The card's maps folder: the one picked, when it is that; else the one on it, made when [make]. */
    private fun maps(tree: Uri, make: Boolean): Uri? {
        val top = top(this, tree) ?: throw Gone()
        if (top.name.equals("maps", ignoreCase = true)) return top.uri
        find(top.uri, "maps")?.let { if (it.folder) return it.uri }
        if (!make) return null
        return DocumentsContract.createDocument(contentResolver, top.uri, Document.MIME_TYPE_DIR, "maps") ?: throw IOException("the maps folder was not made")
    }

    // a small file made in [dir] and taken away again: it shows the card can be written, and its
    // descriptor says what an app may not ask of the card itself
    private fun trial(dir: Uri, look: (FileDescriptor) -> Unit) {
        val r = contentResolver
        find(dir, TRIAL)?.let { DocumentsContract.deleteDocument(r, it.uri) }
        val u = DocumentsContract.createDocument(r, dir, "application/octet-stream", TRIAL) ?: throw IOException("the card took no file")
        try {
            (r.openFileDescriptor(u, "rw") ?: throw Gone()).use {
                put(it.fileDescriptor, ByteBuffer.wrap(byteArrayOf(0)))
                look(it.fileDescriptor)
            }
        } finally {
            DocumentsContract.deleteDocument(r, u)
        }
    }

    private fun free(fd: FileDescriptor): Pair<Long, Long> {
        val s = Os.fstatvfs(fd)
        return Pair(s.f_bavail * s.f_frsize, s.f_blocks * s.f_frsize)
    }

    /** What sd_card.dart is told of a picked folder; nothing when its card is out. */
    private fun info(tree: Uri): Map<String, Any?>? {
        val top = top(this, tree) ?: return null
        val volume = volume(tree)
        val phone = onPhone(tree)
        val v = volumes(this).firstOrNull { it.uuid?.equals(volume, ignoreCase = true) == true }
        val ro = v?.state == Environment.MEDIA_MOUNTED_READ_ONLY
        val m = HashMap<String, Any?>()
        m["uri"] = tree.toString()
        m["path"] = path(tree)
        m["phone"] = phone
        m["name"] = if (phone) top.name else v?.getDescription(this) ?: top.name
        m["readOnly"] = ro
        m["usb"] = !phone && getSystemService(UsbManager::class.java)?.let { UsbCard.readers(it).isNotEmpty() } == true
        if (!ro) try {
            trial(top.uri) { fd ->
                val (f, t) = free(fd)
                m["free"] = f
                m["total"] = t
                m["fs"] = format(volume, fd)
            }
        } catch (e: Exception) {
            // Android opens a locked card as any other, and only the writing tells. What else stands in the
            // way is said when the map is written to it.
            if (why(this, tree, e) == "locked") m["readOnly"] = true
        }
        return m
    }

    // How the card is formatted, from the phone's table of what is mounted where, if it shows the card.
    // Else by what FAT cannot do: hold a file of 4 GB, so the system knows no place in one past that.
    private fun format(volume: String, fd: FileDescriptor): String {
        val type = try {
            File("/proc/self/mounts").readLines().map { it.split(' ') }
                .firstOrNull { it.size > 2 && it[1].endsWith("/$volume") && it[2] !in OVERLAYS }?.get(2)
        } catch (_: Exception) {
            null
        } ?: ""
        if (type != "" && type != "sdfat") return type // (sdfat: Samsung's one for both)
        val fat = try {
            Os.lseek(fd, 1L shl 32, OsConstants.SEEK_SET)
            false
        } catch (e: ErrnoException) {
            e.errno == OsConstants.EINVAL
        }
        return if (fat) "vfat" else if (type == "sdfat") "exfat" else ""
    }

    class Gone : IOException("the card is not there")

    class Doc(val uri: Uri, val name: String, val size: Long, val folder: Boolean)

    companion object {
        const val CALL = IBinder.FIRST_CALL_TRANSACTION
        private const val TRIAL = "ouispy-try.tmp" // (never the name of a map being written: sd_card.dart)
        private val COLUMNS = arrayOf(Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_SIZE, Document.COLUMN_MIME_TYPE)
        private val OVERLAYS = setOf("fuse", "sdcardfs", "tmpfs", "esdfs")

        /** What a codec wrote, to its end. */
        fun bytes(b: ByteBuffer): ByteArray {
            b.flip()
            return ByteArray(b.remaining()).also { b.get(it) }
        }

        fun volumes(ctx: Context): List<StorageVolume> = ctx.getSystemService(StorageManager::class.java)?.storageVolumes ?: emptyList()

        // a document's id: "1A2B-3C4D:" the card, "1A2B-3C4D:maps" a folder on it, "primary:..." the phone
        private fun volume(tree: Uri) = DocumentsContract.getTreeDocumentId(tree).substringBefore(':')

        /** Where on its card the folder picked is: "" the card itself. */
        fun path(tree: Uri) = DocumentsContract.getTreeDocumentId(tree).substringAfter(':', "").trim('/')

        /** On the phone itself, where a folder is only a folder. */
        fun onPhone(tree: Uri) = volume(tree).let { it == "primary" || it == "home" }

        /** Whether a Recon finds what goes in the folder picked: it looks in the one named maps, at the top. */
        fun fits(tree: Uri) = onPhone(tree) || path(tree).let { it.isEmpty() || it.equals("maps", ignoreCase = true) }

        /** The folder picked; nothing when its card is out. */
        fun top(ctx: Context, tree: Uri): Doc? = try {
            val u = DocumentsContract.buildDocumentUriUsingTree(tree, DocumentsContract.getTreeDocumentId(tree))
            ctx.contentResolver.query(u, COLUMNS, null, null, null)?.use { if (it.moveToFirst()) row(u, it) else null }
        } catch (_: Exception) {
            null
        }

        private fun row(tree: Uri, c: android.database.Cursor) = Doc(
            DocumentsContract.buildDocumentUriUsingTree(tree, c.getString(0)),
            c.getString(1) ?: "",
            if (c.isNull(2)) 0 else c.getLong(2),
            c.getString(3) == Document.MIME_TYPE_DIR,
        )

        /** An error's code, one the app knows: full, gone, locked, denied, other. */
        fun why(ctx: Context, tree: Uri?, e: Exception): String {
            var c: Throwable? = e
            while (c != null) {
                if (c is ErrnoException) when (c.errno) {
                    OsConstants.ENOSPC, OsConstants.EDQUOT -> return "full"
                    OsConstants.EROFS -> return "locked"
                    OsConstants.EIO, OsConstants.ENODEV, OsConstants.ENXIO, OsConstants.EBADF -> return "gone"
                    OsConstants.EACCES, OsConstants.EPERM -> return "denied"
                }
                if (c is Gone) return "gone"
                c = c.cause
            }
            // Android's documents tell it in words only
            val said = "${e.message}"
            return when {
                said.contains("ENOSPC") || said.contains("No space left") -> "full"
                said.contains("EROFS") || said.contains("Read-only") -> "locked"
                tree != null && top(ctx, tree) == null -> "gone"
                e is SecurityException -> "denied"
                else -> "other"
            }
        }
    }
}
