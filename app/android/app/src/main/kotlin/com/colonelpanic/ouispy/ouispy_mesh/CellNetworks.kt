package com.colonelpanic.ouispy.ouispy_mesh

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.SystemClock
import android.telephony.CellInfo
import android.telephony.CellInfoLte
import android.telephony.TelephonyManager
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel

/** Foreground Cell screen only. No subscriber identifiers or network requests. */
object CellNetworks {
    private var lastRequest = -60000L

    // Run on the channel's serial background queue. Fall back to the recent
    // modem cache if Android throttles refreshes or the callback is delayed.
    private fun recent(tm: TelephonyManager): List<CellInfo> {
        val now = SystemClock.elapsedRealtime()
        if (Build.VERSION.SDK_INT >= 29 && now-lastRequest >= 15000) {
            lastRequest = now
            val done = java.util.concurrent.CompletableFuture<List<CellInfo>>()
            try {
                tm.requestCellInfoUpdate({ task -> task.run() }, object: TelephonyManager.CellInfoCallback() {
                    override fun onCellInfo(rows: MutableList<CellInfo>) { done.complete(rows) }
                    override fun onError(code: Int, detail: Throwable?) { done.complete(emptyList()) }
                })
                val result = done.get(1800,java.util.concurrent.TimeUnit.MILLISECONDS)
                if (result.isNotEmpty()) return result
            } catch (_: java.util.concurrent.TimeoutException) {
            } catch (_: UnsupportedOperationException) {
            } catch (_: IllegalStateException) {
            }
        }
        return tm.allCellInfo.orEmpty()
    }

    fun wire(context: Context, messenger: BinaryMessenger) {
        val queue = messenger.makeBackgroundTaskQueue()
        MethodChannel(messenger, "ouispy/lte", io.flutter.plugin.common.StandardMethodCodec.INSTANCE, queue)
            .setMethodCallHandler { call, result ->
                if (call.method != "read") {
                    result.notImplemented()
                    return@setMethodCallHandler
                }
                if (context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
                    result.error("location", "Precise location is required for Android cell details", null)
                    return@setMethodCallHandler
                }
                try {
                    val tm = context.getSystemService(TelephonyManager::class.java)
                    val cells = tm?.let { recent(it) }.orEmpty()
                    val now = SystemClock.elapsedRealtime()
                    result.success(cells.filterIsInstance<CellInfoLte>().mapNotNull { row ->
                        val stamp = if (Build.VERSION.SDK_INT >= 30) row.timestampMillis else row.timeStamp / 1000000L
                        val age = now - stamp
                        if (stamp <= 0 || age !in 0L..30000L) return@mapNotNull null
                        val id = row.cellIdentity
                        val s = row.cellSignalStrength
                        fun number(n: Int) = n.takeUnless { it == CellInfo.UNAVAILABLE }
                        mapOf(
                            "age" to age, "registered" to row.isRegistered,
                            "name" to (id.operatorAlphaLong?.toString()?.takeIf { it.isNotBlank() }
                                ?: id.operatorAlphaShort?.toString()),
                            "mcc" to id.mccString, "mnc" to id.mncString,
                            "eci" to number(id.ci), "tac" to number(id.tac),
                            "pci" to number(id.pci), "earfcn" to number(id.earfcn),
                            "bw" to number(id.bandwidth),
                            "bands" to if (Build.VERSION.SDK_INT >= 30) id.bands.toList() else emptyList<Int>(),
                            "other" to if (Build.VERSION.SDK_INT >= 30) id.additionalPlmns.toList() else emptyList<String>(),
                            "rsrp" to number(s.rsrp), "rsrq" to number(s.rsrq),
                            "rssi" to if (Build.VERSION.SDK_INT >= 29) number(s.rssi) else null,
                            "snr" to number(s.rssnr), "cqi" to number(s.cqi),
                            "ta" to number(s.timingAdvance)
                        )
                    })
                } catch (_: RuntimeException) {
                    result.error("unavailable","Android cell information unavailable",null)
                }
            }
    }
}
