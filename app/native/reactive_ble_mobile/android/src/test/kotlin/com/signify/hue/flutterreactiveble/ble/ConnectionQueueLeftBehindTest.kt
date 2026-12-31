package com.signify.hue.flutterreactiveble.ble

import android.bluetooth.BluetoothDevice
import com.polidea.rxandroidble2.RxBleConnection
import com.polidea.rxandroidble2.RxBleDevice
import com.polidea.rxandroidble2.Timeout
import com.signify.hue.flutterreactiveble.utils.Duration
import io.reactivex.Observable
import io.reactivex.subjects.PublishSubject
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test
import java.lang.reflect.Proxy
import java.util.Collections
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

// OUI SPY: the connection queue never keeps a device whose connect is over (DeviceConnector
// leaveQueue, ConnectionQueue's lock), a background connect takes no place in it, and a connect's
// time limit counts its wait. With 5.5.0 as published, a connect let go mid-way kept its place, and
// once it was at the head no other device's connect reached Android again, nor was ever answered.
// Plain fakes, no mocks.
@DisplayName("Connection queue: no device left behind in it")
class ConnectionQueueLeftBehindTest {
    // A device whose connect is in the test's hands: what reached Android (each connect's
    // autoConnect flag), how often a connect was let go, and the link to answer it with.
    private class FakeDevice(private val mac: String) : RxBleDevice {
        val connects: MutableList<Boolean> = Collections.synchronizedList(mutableListOf())

        @Volatile var letGo = 0
        val link: PublishSubject<RxBleConnection> = PublishSubject.create()

        override fun observeConnectionStateChanges(): Observable<RxBleConnection.RxBleConnectionState> = Observable.never()

        override fun getConnectionState() = RxBleConnection.RxBleConnectionState.DISCONNECTED

        override fun establishConnection(autoConnect: Boolean): Observable<RxBleConnection> =
            Observable.defer {
                connects.add(autoConnect)
                link.doOnDispose { letGo++ }
            }

        override fun establishConnection(
            autoConnect: Boolean,
            timeout: Timeout,
        ) = establishConnection(autoConnect)

        override fun getName(): String? = null

        override fun getMacAddress() = mac

        override fun getBluetoothDevice(): BluetoothDevice = throw UnsupportedOperationException()
    }

    private fun linked(): RxBleConnection =
        Proxy.newProxyInstance(RxBleConnection::class.java.classLoader, arrayOf(RxBleConnection::class.java)) { _, _, _ -> null }
            as RxBleConnection

    private val updates: MutableList<ConnectionUpdate> = Collections.synchronizedList(mutableListOf())

    // the plugin's connectToDevice: the first look at the connection starts the connect
    private fun connect(
        d: FakeDevice,
        ms: Long,
        q: ConnectionQueue,
    ) = DeviceConnector(d, Duration(ms, TimeUnit.MILLISECONDS), { updates.add(it) }, q).also { it.connection.subscribe({}, {}) }

    @Test
    @DisplayName("A connect let go while Android was connecting leaves no place, and the next device connects")
    fun letGoMidConnect() {
        val q = ConnectionQueue()
        val board = FakeDevice("B")
        val radio = FakeDevice("R")
        connect(radio, 300, q).disconnectDevice("R")
        assertEquals(listOf<String>(), q.getCurrentQueue(), "queue")
        val c = connect(board, 300, q)
        Thread.sleep(600)
        assertEquals(1, board.connects.size, "the board's connect reached Android")
        assertTrue(c.connection.value != null, "and was answered within its limit")
    }

    @Test
    @DisplayName("A connect let go while it waited for its turn gives up its place")
    fun letGoWhileWaiting() {
        val q = ConnectionQueue()
        val radio = FakeDevice("R")
        val board = FakeDevice("B")
        val meter = FakeDevice("M")
        connect(radio, 5000, q)
        connect(board, 5000, q).disconnectDevice("B")
        assertEquals(listOf("R"), q.getCurrentQueue(), "queue while the radio connects")
        radio.link.onNext(linked())
        assertEquals(listOf<String>(), q.getCurrentQueue(), "queue once the radio is up")
        connect(meter, 5000, q)
        Thread.sleep(50)
        assertEquals(1, meter.connects.size, "a third device's connect reached Android")
    }

    @Test
    @DisplayName("A connect held behind another fails within its own limit and gives up its place")
    fun limitCountsTheWait() {
        val q = ConnectionQueue()
        val radio = FakeDevice("R")
        val board = FakeDevice("B")
        connect(radio, 60_000, q)
        val c = connect(board, 200, q)
        Thread.sleep(500)
        assertTrue(c.connection.value is EstablishConnectionFailure, "the board's connect failed")
        assertEquals(listOf("R"), q.getCurrentQueue(), "queue")
        assertTrue(updates.any { it is ConnectionUpdateError && it.deviceId == "B" }, "the app heard it")
        assertEquals(0, board.connects.size, "it never reached Android")
    }

    @Test
    @DisplayName("A background connect takes no place: another device connects while it waits")
    fun backgroundConnectTakesNoPlace() {
        val q = ConnectionQueue()
        val board = FakeDevice("B")
        val radio = FakeDevice("R")
        connect(board, 0, q)
        assertEquals(listOf(true), board.connects.toList(), "a background connect (autoConnect)")
        assertEquals(listOf<String>(), q.getCurrentQueue(), "queue")
        connect(radio, 5000, q)
        Thread.sleep(50)
        assertEquals(listOf(false), radio.connects.toList(), "the radio's connect reached Android")
    }

    @Test
    @DisplayName("Connects that start and end at once on many threads leave nothing behind")
    fun startsAndEndsOnManyThreads() {
        val q = ConnectionQueue()
        val threads = 8
        val go = CountDownLatch(1)
        val done = CountDownLatch(threads)
        repeat(threads) { t ->
            Thread {
                go.await()
                repeat(20_000) { i ->
                    q.addToQueue("T$t-$i")
                    q.removeFromQueue("T$t-$i")
                }
                done.countDown()
            }.start()
        }
        go.countDown()
        done.await()
        assertEquals(0, q.getCurrentQueue()!!.size, "left in the queue")
    }
}
