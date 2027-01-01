package com.colonelpanic.ouispy.ouispy_mesh

import android.content.Context
import android.content.Intent
import android.content.pm.PackageInfo
import android.content.pm.PackageManager
import android.content.pm.SigningInfo
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.core.content.FileProvider
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import java.io.File
import java.security.MessageDigest

/**
 * The in-app updater's installer (lib/data/updater.dart). The app downloads an update itself
 * and checks it against the release's signed manifest (its size and sha256) before it comes
 * here. Here the APK is looked at once more before Android's installer is opened with it:
 *  - it must be the app it says it is (its package name);
 *  - an update of this app must be signed with this app's key, or a key this one rotated to.
 *    Android demands that of an update as well; checked here first, a wrong one is refused with
 *    a reason and never reaches an installer.
 * It replaces the ota_update plugin, which downloaded and installed by itself and could be
 * driven past its own checksum (a security review, 2026-11-25).
 *
 * install(path): null once the installer is open; "permission" while this app may not install
 * apps (Android's setting for that is opened); else why it was refused. Only ever this app,
 * signed with this app's key: what the call asks is not taken (the TAK plugin, the one other
 * package it once installed, went on 2026-11-25).
 */
class ApkInstaller : FlutterPlugin, MethodChannel.MethodCallHandler {
    companion object {
        const val STORE = "com.android.vending"
    }

    private var channel: MethodChannel? = null
    private var context: Context? = null

    override fun onAttachedToEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        context = binding.applicationContext
        channel = MethodChannel(binding.binaryMessenger, "ouispy/apk").also { it.setMethodCallHandler(this) }
    }

    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        channel?.setMethodCallHandler(null)
        channel = null
        context = null
    }

    override fun onMethodCall(call: MethodCall, result: MethodChannel.Result) {
        // exp-only: ExpFlags.inAppUpdater queries installed versionCode and supported ABIs
        if (call.method == "info") {
            val ctx = context ?: return result.success(null)
            val pi = installedInfo(ctx.packageManager, ctx.packageName)
            return result.success(
                mapOf(
                    "packageName" to ctx.packageName,
                    "versionName" to (pi?.versionName ?: ""),
                    "versionCode" to pi?.longVersionCode,
                    "supportedAbis" to Build.SUPPORTED_ABIS.toList(),
                ),
            )
        }
        if (call.method != "install" && call.method != "car") return result.notImplemented()
        val ctx = context ?: return result.success("the app is not ready")
        result.success(
            try {
                val apk = if (call.method == "car") self(ctx) ?: return result.success("this app is split in parts: no one file to install again")
                else File(call.argument<String>("path") ?: "")
                install(ctx, apk, ctx.packageName, sameSigner = true)
            } catch (e: Exception) {
                "the installer could not be opened (${e.javaClass.simpleName})"
            },
        )
    }

    /** ADD TO CAR: this app's own installed file, copied where updates are kept, to be installed over
     *  itself through Android's installer (so it carries the mark Android Auto looks for, below). */
    private fun self(ctx: Context): File? {
        val ai = ctx.applicationInfo
        if (!ai.splitSourceDirs.isNullOrEmpty()) return null
        val dir = File(ctx.filesDir, "updates").apply { mkdirs() }
        val out = File(dir, "car.apk")
        File(ai.sourceDir).copyTo(out, overwrite = true)
        return out
    }

    private fun install(ctx: Context, apk: File, pkg: String, sameSigner: Boolean): String? {
        val files = File(ctx.filesDir, "updates").canonicalPath
        if (!apk.isFile || !apk.canonicalPath.startsWith("$files/")) return "the download is not where the app keeps its updates"
        val pm = ctx.packageManager
        val info = archiveInfo(pm, apk.path) ?: return "it is not an Android app"
        if (info.packageName != pkg) return "it is ${info.packageName}, not $pkg"
        if (sameSigner) {
            val mine = certs(installedInfo(pm, ctx.packageName)?.signingInfo, history = false)
            val theirs = certs(info.signingInfo, history = true)
            // known on both sides and not one of ours: refused (where Android gives no signer
            // for the file, its installer still refuses a key that is not this app's)
            if (mine.isNotEmpty() && theirs.isNotEmpty() && mine.none { it in theirs }) return "it is not signed with this app's key"
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && !pm.canRequestPackageInstalls()) {
            ctx.startActivity(
                Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${ctx.packageName}"))
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
            )
            return "permission"
        }
        val uri = FileProvider.getUriForFile(ctx, "${ctx.packageName}.apk_files", apk)
        // Android Auto lists an app built on the Car App Library only when Google's own installer
        // (com.google.android.packageinstaller) did the install AND the install names the Play Store
        // as installer; Unknown sources never covers such apps. Opening the installer with these
        // two extras gives both, every update, with no store and no cable (CarFacts reads it back).
        @Suppress("DEPRECATION")
        ctx.startActivity(
            Intent(Intent.ACTION_INSTALL_PACKAGE)
                .setDataAndType(uri, "application/vnd.android.package-archive")
                .putExtra(Intent.EXTRA_INSTALLER_PACKAGE_NAME, STORE)
                .putExtra(Intent.EXTRA_NOT_UNKNOWN_SOURCE, true)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK),
        )
        return null
    }

    @Suppress("DEPRECATION")
    private fun archiveInfo(pm: PackageManager, path: String): PackageInfo? =
        if (Build.VERSION.SDK_INT >= 33) pm.getPackageArchiveInfo(path, PackageManager.PackageInfoFlags.of(PackageManager.GET_SIGNING_CERTIFICATES.toLong()))
        else pm.getPackageArchiveInfo(path, PackageManager.GET_SIGNING_CERTIFICATES)

    @Suppress("DEPRECATION")
    private fun installedInfo(pm: PackageManager, pkg: String): PackageInfo? = try {
        if (Build.VERSION.SDK_INT >= 33) pm.getPackageInfo(pkg, PackageManager.PackageInfoFlags.of(PackageManager.GET_SIGNING_CERTIFICATES.toLong()))
        else pm.getPackageInfo(pkg, PackageManager.GET_SIGNING_CERTIFICATES)
    } catch (e: PackageManager.NameNotFoundException) {
        null
    }

    /** The SHA-256 of each signing certificate: the current ones, or with [history] every one a
     *  rotated key carries the proof of (oldest first, the current last). */
    private fun certs(si: SigningInfo?, history: Boolean): Set<String> {
        if (si == null) return emptySet()
        val list = when {
            si.hasMultipleSigners() -> si.apkContentsSigners
            history -> si.signingCertificateHistory
            else -> si.signingCertificateHistory?.takeLast(1)?.toTypedArray()
        } ?: return emptySet()
        return list.map { sig -> MessageDigest.getInstance("SHA-256").digest(sig.toByteArray()).joinToString("") { "%02x".format(it) } }.toSet()
    }
}

/** The file provider the installer opens a checked update through (files/updates/ only:
 *  res/xml/filepaths.xml). A class of its own, so it never clashes with a library's. */
class ApkFileProvider : FileProvider()
