package com.colonelpanic.ouispy.ouispy_mesh

import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.hardware.usb.UsbInterface
import android.hardware.usb.UsbManager
import java.io.Closeable
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * The card in a USB card reader, sector by sector, for CardPlugin. Android has nothing an app could ask to
 * format a card, so while it does that the app talks to the reader itself: SCSI commands, sent the way
 * every reader and USB stick takes them ("bulk only": the command, its data, how it went). Android has to
 * let go of the card for it, and finds it again, as if just put in, after close().
 */
class UsbCard private constructor(
    private val manager: UsbManager,
    private val device: UsbDevice,
    private val conn: UsbDeviceConnection,
    private val port: UsbInterface,
) : Closeable {
    private val into = end(port, UsbConstants.USB_DIR_OUT)!!
    private val from = end(port, UsbConstants.USB_DIR_IN)!!
    private var tag = 0
    private var slot = 0 // of a reader with several
    private val nothing = ByteArray(BLOCK)

    /** Sectors on the card, 512 bytes each. */
    var sectors = 0L
        private set

    /** The little switch on its adapter is on. */
    var locked = false
        private set

    /** What the reader calls itself, if it does. */
    val name: String? get() = device.productName?.trim()?.ifEmpty { null }

    /** Something to say about it: a code the app knows (full, gone, locked, denied, other), and why. */
    class Fail(val code: String, why: String) : IOException(why)

    // what a reader says when it did not do it
    private class No(val key: Int, val more: Int) : IOException("the card reader said no ($key/$more)")

    fun read(at: Long, n: Int): ByteArray {
        val b = ByteArray(n * SECTOR)
        blocks(at, n) { s, i, c -> command(place(0x28, s, c), b, i, c * SECTOR, true) }
        return b
    }

    fun write(at: Long, b: ByteArray) = blocks(at, b.size / SECTOR) { s, i, c -> command(place(0x2A, s, c), b, i, c * SECTOR, false) }

    fun zero(at: Long, n: Int) = blocks(at, n) { s, _, c -> command(place(0x2A, s, c), nothing, 0, c * SECTOR, false) }

    override fun close() {
        try {
            command(place(0x35, 0, 0), null, 0, 0, false) // what is still on its way, onto the card
        } catch (_: IOException) {
        }
        conn.releaseInterface(port) // (and Android's own driver takes it again)
        conn.close()
    }

    // as many sectors at a time as fit in one block
    private fun blocks(at: Long, n: Int, each: (Long, Int, Int) -> Unit) {
        if (at < 0 || at + n > sectors) throw Fail("other", "past the end of the card")
        var done = 0
        while (done < n) {
            val c = minOf(n - done, BLOCK / SECTOR)
            said { each(at + done, done * SECTOR, c) }
            done += c
        }
    }

    private fun place(what: Int, at: Long, n: Int): ByteArray =
        ByteBuffer.allocate(10).put(what.toByte()).put(0).putInt(at.toInt()).put(0).putShort(n.toShort()).put(0).array()

    // a reader's no, as the app has it
    private fun <T> said(what: () -> T): T = try {
        what()
    } catch (e: No) {
        throw when {
            e.key == 7 -> Fail("locked", "the card is locked")
            e.key == 2 || e.key == 6 -> Fail("gone", "the card is not there")
            e.key == 3 || e.key == 4 -> Fail("other", "the card is worn out")
            else -> Fail("other", e.message ?: "")
        }
    }

    // ------------------------------------------------------------ the reader

    // which slot has a card in it, and what card that is
    private fun start() {
        conn.setInterface(port) // (a fast reader may have been talked to in another way until now)
        val b = ByteArray(1)
        val last = if (conn.controlTransfer(0xA1, 0xFE, 0, port.id, b, 1, WAIT) == 1) b[0].toInt() and 15 else 0
        var found = -1
        var fixed = false
        for (s in 0..last) {
            slot = s
            val who = ByteArray(36)
            try {
                command(byteArrayOf(0x12, 0, 0, 0, 36, 0), who, 0, 36, true)
                if (who[0].toInt() != 0 || !ready()) continue
            } catch (_: No) {
                continue
            }
            if (who[1].toInt() and 0x80 == 0) { // its medium does not come out: a drive
                fixed = true
                continue
            }
            if (found >= 0) throw Fail("other", "there are two cards in the reader: take out the one to keep")
            found = s
        }
        if (found < 0) throw if (fixed) Fail("other", "that is a drive, not a card") else Fail("gone", "there is no card in the reader")
        slot = found
        said {
            val size = ByteArray(8)
            command(byteArrayOf(0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0), size, 0, 8, true)
            val s = ByteBuffer.wrap(size)
            sectors = (s.int.toLong() and 0xFFFFFFFFL) + 1
            if (s.int != SECTOR) throw Fail("other", "the app cannot format a card in this reader")
        }
        locked = try {
            val how = ByteArray(192)
            command(byteArrayOf(0x1A, 0, 0x3F, 0, 192.toByte(), 0), how, 0, how.size, true)
            how[2].toInt() and 0x80 != 0
        } catch (_: No) {
            false // (it does not say: the first write does)
        }
    }

    // whether a card is in; one just put in, or just let go by Android, takes a moment
    private fun ready(): Boolean {
        for (i in 1..20) {
            try {
                command(ByteArray(6), null, 0, 0, false)
                return true
            } catch (e: No) {
                if (e.key == 2 && e.more == 0x3A) return false // nothing in this slot
                Thread.sleep(if (e.key == 6) 20 else 200)
            }
        }
        return false
    }

    /** One command: what it is, its data out of or into [data], and how it went. */
    private fun command(what: ByteArray, data: ByteArray?, at: Int, n: Int, reads: Boolean) {
        val c = ByteBuffer.allocate(31).order(ByteOrder.LITTLE_ENDIAN)
        c.putInt(0x43425355).putInt(++tag).putInt(n).put(if (reads) 0x80.toByte() else 0).put(slot.toByte()).put(what.size.toByte()).put(what)
        if (conn.bulkTransfer(into, c.array(), 31, WAIT) != 31) throw lost()
        var done = 0
        while (done < n) {
            val k = conn.bulkTransfer(if (reads) from else into, data, at + done, n - done, WAIT)
            if (k < 0) { // it takes or gives no more of it: the next answer says why
                conn.setInterface(port)
                break
            }
            done += k
            if (reads && k % from.maxPacketSize != 0) break // that was all it had to say
        }
        val how = ByteArray(13)
        var k = conn.bulkTransfer(from, how, 13, WAIT)
        if (k < 0) {
            conn.setInterface(port)
            k = conn.bulkTransfer(from, how, 13, WAIT)
        }
        val h = ByteBuffer.wrap(how).order(ByteOrder.LITTLE_ENDIAN)
        if (k != 13 || h.int != 0x53425355 || h.int != tag) throw lost()
        h.int
        when (h.get().toInt()) {
            0 -> return
            1 -> throw sense(what)
            else -> throw lost()
        }
    }

    private fun sense(after: ByteArray): IOException {
        if (after[0].toInt() == 3) return lost()
        val b = ByteArray(18)
        command(byteArrayOf(3, 0, 0, 0, 18, 0), b, 0, 18, true)
        return No(b[2].toInt() and 15, b[12].toInt() and 255)
    }

    // it does not answer as it should: started over, for the one after this
    private fun lost(): IOException {
        for (i in 1..8) { // (Android takes a moment to see that it was pulled out)
            if (manager.deviceList.values.none { it.deviceName == device.deviceName }) return Fail("gone", "the card reader was pulled out")
            Thread.sleep(150)
        }
        conn.controlTransfer(0x21, 0xFF, 0, port.id, null, 0, WAIT)
        conn.setInterface(port)
        return Fail("other", "the card reader stopped answering")
    }

    companion object {
        private const val SECTOR = 512
        private const val BLOCK = 65536
        private const val WAIT = 20_000

        private fun end(i: UsbInterface, way: Int): UsbEndpoint? =
            (0 until i.endpointCount).map { i.getEndpoint(it) }.firstOrNull { it.type == UsbConstants.USB_ENDPOINT_XFER_BULK && it.direction == way }

        // a disk (8), by SCSI commands (6), the bulk-only way (0x50)
        private fun port(d: UsbDevice): UsbInterface? = (0 until d.interfaceCount).map { d.getInterface(it) }.firstOrNull {
            it.interfaceClass == UsbConstants.USB_CLASS_MASS_STORAGE && it.interfaceSubclass == 6 && it.interfaceProtocol == 0x50 &&
                end(it, UsbConstants.USB_DIR_IN) != null && end(it, UsbConstants.USB_DIR_OUT) != null
        }

        /** The card readers that are plugged in. */
        fun readers(m: UsbManager): List<UsbDevice> = m.deviceList.values.filter { port(it) != null }

        /** The card in [d], which the app has been given the right to. Takes it from Android. */
        fun open(m: UsbManager, d: UsbDevice): UsbCard {
            val i = port(d) ?: throw Fail("gone", "that is no card reader")
            val c = m.openDevice(d) ?: throw Fail("other", "the card reader did not open")
            if (!c.claimInterface(i, true)) {
                c.close()
                throw Fail("other", "Android did not let go of the card")
            }
            val card = UsbCard(m, d, c, i)
            try {
                card.start()
            } catch (e: Exception) {
                c.releaseInterface(i)
                c.close()
                throw e
            }
            return card
        }
    }
}
