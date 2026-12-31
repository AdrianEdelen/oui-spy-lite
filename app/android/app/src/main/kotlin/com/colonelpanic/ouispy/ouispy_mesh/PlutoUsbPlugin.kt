package com.colonelpanic.ouispy.ouispy_mesh

import android.app.PendingIntent
import android.content.*
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.ParcelFileDescriptor
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.plugin.common.MethodChannel

/** Grant access only to the selected USB radio. The native RX worker owns the duplicated descriptor. */
class PlutoUsbPlugin : FlutterPlugin {
    private lateinit var context: Context
    private lateinit var manager: UsbManager
    private lateinit var channel: MethodChannel
    private val action get() = context.packageName + ".PLUTO_PERMISSION"
    private var pending: MethodChannel.Result? = null
    private var device: UsbDevice? = null
    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, intent: Intent) {
            if (intent.action != action) return
            val result = pending ?: return
            val d = device ?: return
            pending = null
            device = null
            open(d, result)
        }
    }
    private fun open(d: UsbDevice, result: MethodChannel.Result) {
        try {
            if (!manager.hasPermission(d)) {
                result.error("permission", "USB permission was denied or Pluto disconnected.", null)
                return
            }
            val connection = manager.openDevice(d) ?: error("Cannot open Pluto USB")
            val fd = try { ParcelFileDescriptor.fromFd(connection.fileDescriptor).detachFd() }
                     finally { connection.close() }
            result.success(fd)
        } catch (e: Exception) {
            result.error("usb", e.message, null)
        }
    }
    override fun onAttachedToEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        context = binding.applicationContext
        manager = context.getSystemService(Context.USB_SERVICE) as UsbManager
        val filter = IntentFilter(action)
        if (Build.VERSION.SDK_INT >= 33) context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
        else context.registerReceiver(receiver, filter)
        channel = MethodChannel(binding.binaryMessenger, "ouispy/pluto_usb")
        channel.setMethodCallHandler { call, result ->
            if (call.method == "inventory") {
                // UsbManager includes composite radios even if Android mounted their disk.
                result.success(manager.deviceList.values.map { usb ->
                    val interfaces = (0 until usb.interfaceCount).map { usb.getInterface(it) }
                    val iio = interfaces.any { intf ->
                        intf.interfaceClass == 2 && intf.interfaceSubclass == 0 &&
                        intf.interfaceProtocol == 0 && intf.alternateSetting == 0 &&
                        (0 until intf.endpointCount).map { intf.getEndpoint(it) }
                            .filter { it.type == 2 }.map { it.direction }.toSet().containsAll(listOf(0,128))
                    }
                    mapOf("vid" to usb.vendorId, "pid" to usb.productId, "id" to usb.deviceId,
                          "permission" to manager.hasPermission(usb), "iio" to iio, "storage" to interfaces.any { it.interfaceClass == 8 })
                })
                return@setMethodCallHandler
            }
            val d = manager.deviceList.values.firstOrNull { it.vendorId == 0x0456 && it.productId == 0xb673 }
            when {
                call.method != "open" -> result.notImplemented()
                pending != null -> result.error("busy", "USB permission pending", null)
                d == null -> result.error("missing", "No Pluto on Android USB. Check data cable and radio power.", null)
                manager.hasPermission(d) -> open(d, result)
                else -> {
                    pending = result
                    device = d
                    try {
                        val grant = PendingIntent.getBroadcast(context, 0, Intent(action).setPackage(context.packageName),
                            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
                        manager.requestPermission(d, grant)
                    } catch (e: Exception) {
                        pending = null
                        device = null
                        result.error("permission", e.message, null)
                    }
                }
            }
        }
    }
    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        context.unregisterReceiver(receiver)
        channel.setMethodCallHandler(null)
        pending?.error("closed", "USB session closed", null)
        pending = null
        device = null
    }
}
