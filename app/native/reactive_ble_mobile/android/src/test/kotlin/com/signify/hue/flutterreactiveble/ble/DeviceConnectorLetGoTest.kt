package com.signify.hue.flutterreactiveble.ble

import android.bluetooth.BluetoothDevice
import com.polidea.rxandroidble2.RxBleConnection
import com.polidea.rxandroidble2.RxBleConnection.RxBleConnectionState
import com.polidea.rxandroidble2.RxBleDevice
import com.polidea.rxandroidble2.Timeout
import com.signify.hue.flutterreactiveble.model.ConnectionState
import com.signify.hue.flutterreactiveble.utils.Duration
import io.reactivex.Observable
import io.reactivex.subjects.PublishSubject
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test
import java.lang.reflect.Proxy
import java.util.Collections
import java.util.concurrent.TimeUnit

// OUI SPY: a connector the app lets go tells it DISCONNECTED at once, and nothing about the device
// after that (DeviceConnector.disconnectDevice). In 5.5.0 a connector let go within 200 ms of its
// connect being made or lost told the app DISCONNECTED 200 ms later, and passed the device's state
// on until then. A link that drops is let go that soon after, every time, so the connect the app
// asked for at once after a drop (a paired board's background connect) took that late
// DISCONNECTED for its own end and was let go too. Plain fakes, no mocks.
@DisplayName("A connector let go says so at once, and nothing more")
class DeviceConnectorLetGoTest {
    // One device: its connects, each with its own link to answer, and its state as RxAndroidBle
    // keeps it, one for the device whichever connect it comes from.
    private class FakeDevice : RxBleDevice {
        val links: MutableList<PublishSubject<RxBleConnection>> = Collections.synchronizedList(mutableListOf())

        @Volatile var linksLetGo = 0
        val state: PublishSubject<RxBleConnectionState> = PublishSubject.create()

        @Volatile var now = RxBleConnectionState.DISCONNECTED

        fun goes(s: RxBleConnectionState) {
            now = s
            state.onNext(s)
        }

        override fun observeConnectionStateChanges(): Observable<RxBleConnectionState> = state

        override fun getConnectionState() = now

        override fun establishConnection(autoConnect: Boolean): Observable<RxBleConnection> =
            Observable.defer {
                val link = PublishSubject.create<RxBleConnection>()
                links.add(link)
                link.doOnDispose { linksLetGo++ }
            }

        override fun establishConnection(
            autoConnect: Boolean,
            timeout: Timeout,
        ) = establishConnection(autoConnect)

        override fun getName(): String? = null

        override fun getMacAddress() = MAC

        override fun getBluetoothDevice(): BluetoothDevice = throw UnsupportedOperationException()
    }

    private companion object {
        const val MAC = "AA:BB:CC:DD:EE:FF"
        val DISCONNECTED = ConnectionUpdateSuccess(MAC, ConnectionState.DISCONNECTED.code)
    }

    private fun linked(): RxBleConnection =
        Proxy.newProxyInstance(RxBleConnection::class.java.classLoader, arrayOf(RxBleConnection::class.java)) { _, _, _ -> null }
            as RxBleConnection

    private fun heard(): MutableList<ConnectionUpdate> = Collections.synchronizedList(mutableListOf())

    // as the plugin's connectToDevice makes one: the first look at its connection starts the
    // connect, and what it tells the app goes to [app] (0 ms: a background connect)
    private fun connect(
        d: FakeDevice,
        ms: Long,
        app: MutableList<ConnectionUpdate>,
    ) = DeviceConnector(d, Duration(ms, TimeUnit.MILLISECONDS), { app.add(it) }, ConnectionQueue()).also {
        it.connection.subscribe({}, {})
    }

    // a link up, then lost as Android reports a supervision timeout (the board was switched off)
    private fun upThenLost(
        d: FakeDevice,
        link: Int,
    ) {
        d.goes(RxBleConnectionState.CONNECTED)
        d.links[link].onNext(linked())
        d.goes(RxBleConnectionState.DISCONNECTED)
        d.links[link].onError(RuntimeException("Disconnected from $MAC with status 8 (GATT_CONN_TIMEOUT)"))
    }

    @Test
    @DisplayName("A link lost and let go a moment later: DISCONNECTED at once, nothing 200 ms on")
    fun lostThenLetGo() {
        val d = FakeDevice()
        val app = heard()
        val c = connect(d, 0, app)
        upThenLost(d, 0)
        assertTrue(app.any { it is ConnectionUpdateError }, "the app heard the drop")
        val mark = app.size
        c.disconnectDevice(MAC)
        assertEquals(listOf(DISCONNECTED), app.drop(mark), "told at once")
        Thread.sleep(400)
        assertEquals(mark + 1, app.size, "and nothing after: ${app.drop(mark)}")
    }

    @Test
    @DisplayName("The connect asked for at once after a drop hears no DISCONNECTED but its own")
    fun nextConnectAfterDrop() {
        val d = FakeDevice()
        val app = heard() // one stream to the app for every connector, as in the plugin
        val old = connect(d, 0, app)
        upThenLost(d, 0)
        old.disconnectDevice(MAC)
        val mark = app.size
        val next = connect(d, 0, app) // the paired board's background connect, asked for again at once
        d.goes(RxBleConnectionState.CONNECTING)
        Thread.sleep(400) // past the old connector's 200 ms
        assertTrue(app.drop(mark).none { it == DISCONNECTED }, "no DISCONNECTED once the next connect began: ${app.drop(mark)}")
        assertEquals(0, d.linksLetGo, "and its link was never let go")
        d.goes(RxBleConnectionState.CONNECTED)
        d.links[1].onNext(linked()) // the board back on, advertising
        assertTrue(next.connection.value is EstablishedConnection, "the next connect is up")
    }

    @Test
    @DisplayName("A connector let go passes on nothing of a newer connect's state")
    fun newerConnectStateNotPassedOn() {
        val d = FakeDevice()
        val mine = heard()
        val theirs = heard()
        val old = connect(d, 0, mine)
        upThenLost(d, 0)
        old.disconnectDevice(MAC)
        val mark = mine.size
        val next = connect(d, 6000, theirs)
        d.goes(RxBleConnectionState.CONNECTING)
        d.goes(RxBleConnectionState.CONNECTED)
        d.links[1].onNext(linked())
        d.goes(RxBleConnectionState.DISCONNECTED)
        d.links[1].onError(RuntimeException("Disconnected from $MAC with status 19"))
        Thread.sleep(400)
        assertEquals(listOf<ConnectionUpdate>(), mine.drop(mark), "the old connector said nothing more")
        assertTrue(theirs.any { it is ConnectionUpdateError }, "the newer connect told its own story")
        next.disconnectDevice(MAC)
    }

    @Test
    @DisplayName("Let go just after it came up: told at once, the link itself let go 200 ms on")
    fun letGoJustAfterUp() {
        val d = FakeDevice()
        val app = heard()
        val c = connect(d, 6000, app)
        d.goes(RxBleConnectionState.CONNECTED)
        d.links[0].onNext(linked())
        c.disconnectDevice(MAC)
        assertEquals(DISCONNECTED, app.last(), "told at once")
        assertEquals(0, d.linksLetGo, "Android's disconnect waits out its 200 ms (a disconnect too soon is ignored)")
        Thread.sleep(400)
        assertEquals(1, d.linksLetGo, "then the link goes")
    }

    @Test
    @DisplayName("A link that fails while it waits out the 200 ms reaches no one")
    fun failureInTheWait() {
        val d = FakeDevice()
        val app = heard()
        val c = connect(d, 6000, app)
        val results: MutableList<EstablishConnectionResult> = Collections.synchronizedList(mutableListOf())
        c.connection.subscribe({ results.add(it) }, {})
        d.goes(RxBleConnectionState.CONNECTED)
        d.links[0].onNext(linked())
        c.disconnectDevice(MAC)
        val mark = app.size
        d.goes(RxBleConnectionState.DISCONNECTED)
        d.links[0].onError(RuntimeException("Disconnected from $MAC with status 8 (GATT_CONN_TIMEOUT)"))
        Thread.sleep(400)
        assertEquals(listOf<ConnectionUpdate>(), app.drop(mark), "nothing reached the app")
        assertTrue(
            results.none { it is EstablishConnectionFailure },
            "no failure handed on (the plugin's connectToDevice passes one to the app): $results",
        )
    }
}
