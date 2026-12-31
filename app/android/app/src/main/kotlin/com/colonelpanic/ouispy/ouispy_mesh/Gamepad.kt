package com.colonelpanic.ouispy.ouispy_mesh

import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.EventChannel
import io.flutter.plugin.common.MethodChannel

/**
 * A game controller on the phone (USB or Bluetooth), for GAMES (games_view.dart): while [capture] is on, its buttons, sticks
 * and triggers come here, not to the app's screens, and go to Dart as one state ("ouispy/gamepad" events: the buttons as
 * usb_in_core.h's UPB() bits, then lx, ly, rx, ry -256..256 and lt, rt 0..256), which sends it on to the Recon (gp).
 * The car's screen too: under Android Auto the phone's screen is this activity's cover, so a controller on the phone
 * still lands here.
 */
object Gamepad {
    @Volatile var capture = false
    private var sink: EventChannel.EventSink? = null
    private var btn = 0
    private val axes = IntArray(6)
    private val hatBits = intArrayOf(0, 0)

    // usb_in_core.h: UP_SOUTH = 256 is bit 0
    private const val SOUTH = 0; private const val EAST = 1; private const val WEST = 2; private const val NORTH = 3
    private const val L1 = 4; private const val R1 = 5; private const val L2 = 6; private const val R2 = 7
    private const val SELECT = 8; private const val START = 9; private const val L3 = 10; private const val R3 = 11
    private const val HOME = 12; private const val UP = 13; private const val DOWN = 14; private const val LEFT = 15
    private const val RIGHT = 16

    fun wire(m: BinaryMessenger) {
        EventChannel(m, "ouispy/gamepad").setStreamHandler(object : EventChannel.StreamHandler {
            override fun onListen(a: Any?, s: EventChannel.EventSink?) { sink = s }
            override fun onCancel(a: Any?) { sink = null }
        })
        MethodChannel(m, "ouispy/gamepad_ctl").setMethodCallHandler { call, result ->
            when (call.method) {
                "capture" -> { capture = call.arguments == true; if (!capture) clear(); result.success(null) }
                "here" -> result.success(here())
                else -> result.notImplemented()
            }
        }
    }

    /** A controller is plugged in or paired now. */
    private fun here(): Boolean = InputDevice.getDeviceIds().any { id ->
        val s = InputDevice.getDevice(id)?.sources ?: 0
        s and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD || s and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK
    }

    private fun clear() {
        btn = 0
        axes.fill(0)
        hatBits.fill(0)
        send()
    }

    private fun send() {
        val s = sink ?: return
        s.success(listOf(btn or hatBits[0] or hatBits[1], axes[0], axes[1], axes[2], axes[3], axes[4], axes[5]))
    }

    private fun bit(code: Int): Int = when (code) {
        KeyEvent.KEYCODE_BUTTON_A -> SOUTH
        KeyEvent.KEYCODE_BUTTON_B -> EAST
        KeyEvent.KEYCODE_BUTTON_X -> WEST
        KeyEvent.KEYCODE_BUTTON_Y -> NORTH
        KeyEvent.KEYCODE_BUTTON_L1 -> L1
        KeyEvent.KEYCODE_BUTTON_R1 -> R1
        KeyEvent.KEYCODE_BUTTON_L2 -> L2
        KeyEvent.KEYCODE_BUTTON_R2 -> R2
        KeyEvent.KEYCODE_BUTTON_SELECT, KeyEvent.KEYCODE_BACK -> SELECT
        KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_MENU -> START
        KeyEvent.KEYCODE_BUTTON_THUMBL -> L3
        KeyEvent.KEYCODE_BUTTON_THUMBR -> R3
        KeyEvent.KEYCODE_BUTTON_MODE -> HOME
        KeyEvent.KEYCODE_DPAD_UP -> UP
        KeyEvent.KEYCODE_DPAD_DOWN -> DOWN
        KeyEvent.KEYCODE_DPAD_LEFT -> LEFT
        KeyEvent.KEYCODE_DPAD_RIGHT -> RIGHT
        else -> -1
    }

    private fun fromPad(src: Int): Boolean =
        src and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD ||
            src and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK ||
            src and InputDevice.SOURCE_DPAD == InputDevice.SOURCE_DPAD

    /** A key from a controller: true when it was taken (GAMES is open). */
    fun key(e: KeyEvent): Boolean {
        if (!capture || !fromPad(e.source)) return false
        val b = bit(e.keyCode)
        if (b < 0) return false
        if (e.repeatCount > 0) return true
        btn = if (e.action == KeyEvent.ACTION_DOWN) btn or (1 shl b) else btn and (1 shl b).inv()
        send()
        return true
    }

    private fun axis(e: MotionEvent, a: Int, dev: InputDevice): Float {
        val r = dev.getMotionRange(a, e.source) ?: return 0f
        val v = e.getAxisValue(a)
        return if (kotlin.math.abs(v) > r.flat) v else 0f
    }

    /** The sticks, triggers and hat: true when taken. */
    fun motion(e: MotionEvent): Boolean {
        if (!capture || e.source and InputDevice.SOURCE_JOYSTICK != InputDevice.SOURCE_JOYSTICK || e.action != MotionEvent.ACTION_MOVE) return false
        val dev = e.device ?: return false
        fun st(v: Float) = (v * 256).toInt().coerceIn(-256, 256)
        fun tr(v: Float) = (v * 256).toInt().coerceIn(0, 256)
        axes[0] = st(axis(e, MotionEvent.AXIS_X, dev))
        axes[1] = st(axis(e, MotionEvent.AXIS_Y, dev))
        axes[2] = st(axis(e, MotionEvent.AXIS_Z, dev))
        axes[3] = st(axis(e, MotionEvent.AXIS_RZ, dev))
        axes[4] = tr(maxOf(axis(e, MotionEvent.AXIS_LTRIGGER, dev), axis(e, MotionEvent.AXIS_BRAKE, dev)))
        axes[5] = tr(maxOf(axis(e, MotionEvent.AXIS_RTRIGGER, dev), axis(e, MotionEvent.AXIS_GAS, dev)))
        val hx = e.getAxisValue(MotionEvent.AXIS_HAT_X)
        val hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y)
        hatBits[0] = if (hx < -0.5f) 1 shl LEFT else if (hx > 0.5f) 1 shl RIGHT else 0
        hatBits[1] = if (hy < -0.5f) 1 shl UP else if (hy > 0.5f) 1 shl DOWN else 0
        send()
        return true
    }
}
