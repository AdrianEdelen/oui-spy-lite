package com.colonelpanic.ouispy.ouispy_mesh

import androidx.car.app.CarToast
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel

/**
 * Between the app and the car's screen (AutoService): the app says what stands there (auto_desk.dart), and is told what the
 * driver touched. All of it on the main thread, as the car's library and Flutter both want it.
 */
internal object AutoLink {
    private var by: BinaryMessenger? = null
    private var ch: MethodChannel? = null

    /** The app has started, and knows of the car's screen. */
    var ready = false
        private set
    private var live: AutoSession? = null

    fun wire(m: BinaryMessenger) {
        if (m === by) return // (the app's own screen opens, and the app runs already)
        by = m
        ready = false
        ch = MethodChannel(m, "ouispy/auto").apply { setMethodCallHandler(::answer) }
    }

    fun begin(s: AutoSession) {
        live = s
        if (ready) s.here()
    }

    fun end(s: AutoSession) {
        if (live !== s) return
        live = null
        say("gone")
    }

    fun allowed() {
        live?.allowed()
    }

    fun say(what: String, a: Any? = null) {
        if (ready) ch?.invokeMethod(what, a)
    }

    private fun answer(call: MethodCall, result: MethodChannel.Result) {
        val s = live
        when (call.method) {
            "ready" -> {
                ready = true
                s?.here()
            }
            "show" -> s?.show(call.arguments as Map<*, *>)
            "toast" -> s?.let { CarToast.makeText(it.carContext, call.arguments as String, CarToast.LENGTH_SHORT).show() }
            "note" -> s?.let { AutoNote.post(it.carContext, call.arguments as Map<*, *>) }
            "unnote" -> s?.let { AutoNote.clear(it.carContext) }
            "go" -> return result.success(s?.go(call.argument<Double>("lat")!!, call.argument<Double>("lon")!!) == true)
            "ask" -> s?.ask()
            else -> return result.notImplemented()
        }
        result.success(null)
    }
}
