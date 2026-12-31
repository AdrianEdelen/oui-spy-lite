package com.signify.hue.flutterreactiveble.ble

import androidx.annotation.VisibleForTesting
import com.polidea.rxandroidble2.RxBleConnection
import com.polidea.rxandroidble2.RxBleCustomOperation
import com.polidea.rxandroidble2.RxBleDevice
import com.signify.hue.flutterreactiveble.model.ConnectionState
import com.signify.hue.flutterreactiveble.model.toConnectionState
import com.signify.hue.flutterreactiveble.utils.Duration
import io.reactivex.Completable
import io.reactivex.Observable
import io.reactivex.Single
import io.reactivex.disposables.Disposable
import io.reactivex.functions.Function
import io.reactivex.subjects.BehaviorSubject
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

// OUI SPY (changed from 5.5.0): a connect gives up its place in the connection queue when it is let
// go before it finished, a background connect takes no place in it, and a connect's time limit
// counts its wait for its turn. See establishConnection and leaveQueue. A connector let go says so
// at once and says nothing about its device after that: see disconnectDevice.
internal class DeviceConnector(
    private val device: RxBleDevice,
    private val connectionTimeout: Duration,
    private val updateListeners: (update: ConnectionUpdate) -> Unit,
    private val connectionQueue: ConnectionQueue,
) {
    companion object {
        private const val minTimeMsBeforeDisconnectingIsAllowed = 200L
        private const val delayMsAfterClearingCache = 300L
    }

    private val connectDeviceSubject = BehaviorSubject.create<EstablishConnectionResult>()

    private var timestampEstablishConnection: Long = 0

    // this connector's connect holds a place in the connection queue (given up once: leaveQueue)
    private val queued = AtomicBoolean(false)

    @VisibleForTesting
    internal var connectionDisposable: Disposable? = null

    private val lazyConnection =
        lazy {
            connectionDisposable = establishConnection(device)
            connectDeviceSubject
        }

    private val currentConnection: EstablishConnectionResult?
        get() = if (lazyConnection.isInitialized()) connection.value else null

    internal val connection by lazyConnection

    // let go (disconnectDevice): from then on this connector tells the app nothing (tell)
    private val letGo = AtomicBoolean(false)

    private fun tell(update: ConnectionUpdate) {
        if (!letGo.get()) updateListeners(update)
    }

    // (the state followed is the device's, so a newer connect's to it as well: never past the let go)
    private val lazyStatusUpdates =
        lazy {
            device.observeConnectionStateChanges()
                .startWith(device.connectionState)
                .map<ConnectionUpdate> { ConnectionUpdateSuccess(device.macAddress, it.toConnectionState().code) }
                .onErrorReturn {
                    ConnectionUpdateError(
                        device.macAddress,
                        it.message
                            ?: "Unknown error",
                    )
                }
                .takeWhile { !letGo.get() }
                .subscribe {
                    updateListeners.invoke(it)
                }
        }

    private val connectionStatusUpdates by lazyStatusUpdates

    /**
     * The app lets this connect go. It hears DISCONNECTED at once, and nothing more about the
     * device from this connector after it; only the link itself waits out the delay below. In
     * 5.5.0 the DISCONNECTED waited with it, and a link that drops sets
     * timestampEstablishConnection too, so every drop went through the wait: a connect the app
     * asked for at once after a drop (a paired board's background connect) was already listening
     * when that DISCONNECTED came, 200 ms on, took it for its own end and was let go. Android was
     * asked for a background connect, told to drop it a moment later, and asked again a second
     * after that, at every drop.
     */
    internal fun disconnectDevice(deviceId: String) {
        if (letGo.compareAndSet(false, true)) {
            sendDisconnectedUpdate(deviceId)
            if (lazyStatusUpdates.isInitialized()) connectionStatusUpdates.dispose()
        }
        val diff = System.currentTimeMillis() - timestampEstablishConnection

        /*
        in order to prevent Android from ignoring disconnects we add a delay when we try to
        disconnect to quickly after establishing connection. https://issuetracker.google.com/issues/37121223
         */
        if (diff < DeviceConnector.Companion.minTimeMsBeforeDisconnectingIsAllowed) {
            Single.timer(DeviceConnector.Companion.minTimeMsBeforeDisconnectingIsAllowed - diff, TimeUnit.MILLISECONDS)
                .doFinally {
                    disposeSubscriptions()
                }.subscribe()
        } else {
            disposeSubscriptions()
        }
    }

    private fun sendDisconnectedUpdate(deviceId: String) {
        updateListeners(ConnectionUpdateSuccess(deviceId, ConnectionState.DISCONNECTED.code))
    }

    private fun disposeSubscriptions() {
        connectionDisposable?.dispose()
        connectDeviceSubject.onComplete()
        // (never started only to be stopped: its first word would be the device's state now)
        if (lazyStatusUpdates.isInitialized()) connectionStatusUpdates.dispose()
        leaveQueue(device.macAddress)
    }

    /**
     * This connector's place in the connection queue given up, once: when its connect is
     * established or fails (as in 5.5.0), and now also when the connector is let go before
     * either (a disconnect while the connect waited for its turn, or while Android was still
     * connecting). Such a connect kept its place for good: no other device's connect started
     * again once it was at the head (a connect waits for its turn with no end), until the app's
     * process was restarted. A phone that made no connect at all for half an hour after its
     * board's link dropped, with the app open, and linked at once from a fresh process, fits it.
     */
    private fun leaveQueue(deviceId: String) {
        if (queued.compareAndSet(true, false)) connectionQueue.removeFromQueue(deviceId)
    }

    private fun establishConnection(rxBleDevice: RxBleDevice): Disposable {
        val deviceId = rxBleDevice.macAddress

        val shouldNotTimeout = connectionTimeout.value <= 0L
        // No time limit is Android's background connect (autoConnect): it waits in the phone's
        // Bluetooth until the device is in range, hours if it must, so it takes no place in the
        // queue (RxAndroidBle lets go of its own queue at once for one too). At the head it held
        // every other device's connect back for as long as its device was away.
        val turn: Observable<List<String>> =
            if (shouldNotTimeout) {
                Observable.just(listOf(deviceId))
            } else {
                queued.set(true)
                connectionQueue.addToQueue(deviceId)
                waitUntilFirstOfQueue(deviceId)
            }
        tell(ConnectionUpdateSuccess(deviceId, ConnectionState.CONNECTING.code))

        return turn
            .switchMap { queue ->
                if (!queue.contains(deviceId)) {
                    Observable.just(
                        EstablishConnectionFailure(
                            deviceId,
                            "Device is not in queue",
                        ),
                    )
                } else {
                    connectDevice(rxBleDevice, shouldNotTimeout)
                        .map<EstablishConnectionResult> { EstablishedConnection(rxBleDevice.macAddress, it) }
                }
            }
            // the time limit counts the wait for its turn too (in 5.5.0 it started only once the
            // turn came, so a connect behind one that never ended waited with no end, and said
            // nothing): the caller hears a failure within the limit it asked for, whatever held it
            .compose {
                if (shouldNotTimeout) {
                    it
                } else {
                    it.timeout(
                        Observable.timer(connectionTimeout.value, connectionTimeout.unit),
                        Function<EstablishConnectionResult, Observable<Unit>> {
                            Observable.never<Unit>()
                        },
                    )
                }
            }
            .onErrorReturn { error ->
                EstablishConnectionFailure(
                    rxBleDevice.macAddress,
                    error.message ?: "Unknown error",
                )
            }
            .doOnNext {
                // Trigger side effect by calling the lazy initialization of this property so
                // listening to changes starts.
                connectionStatusUpdates
                timestampEstablishConnection = System.currentTimeMillis()
                leaveQueue(deviceId)
                if (it is EstablishConnectionFailure) {
                    tell(ConnectionUpdateError(deviceId, it.errorMessage))
                }
            }
            .doOnError {
                leaveQueue(deviceId)
                tell(
                    ConnectionUpdateError(
                        deviceId,
                        it.message
                            ?: "Unknown error",
                    ),
                )
            }
            // (a result after the let go, while the link waits out its delay, is no one's: the
            // plugin's connectToDevice would pass a failure on to the app, to a newer connect)
            .subscribe(
                { if (!letGo.get()) connectDeviceSubject.onNext(it) },
                { throwable -> if (!letGo.get()) connectDeviceSubject.onError(throwable) },
            )
    }

    // (its time limit is applied in establishConnection, around the wait for its turn as well)
    private fun connectDevice(
        rxBleDevice: RxBleDevice,
        shouldNotTimeout: Boolean,
    ): Observable<RxBleConnection> = rxBleDevice.establishConnection(shouldNotTimeout)

    internal fun clearGattCache(): Completable =
        currentConnection?.let { connection ->
            when (connection) {
                is EstablishedConnection -> clearGattCache(connection.rxConnection)
                is EstablishConnectionFailure -> Completable.error(Throwable(connection.errorMessage))
            }
        } ?: Completable.error(IllegalStateException("Connection is not established"))

    /**
     * Clear GATT attribute cache using an undocumented method `BluetoothGatt.refresh()`.
     *
     * May trigger the following warning in the system message log:
     *
     * https://android.googlesource.com/platform/frameworks/base/+/pie-release/config/hiddenapi-light-greylist.txt
     *
     *     Accessing hidden method Landroid/bluetooth/BluetoothGatt;->refresh()Z (light greylist, reflection)
     *
     * Known to work up to Android Q beta 2.
     */
    private fun clearGattCache(connection: RxBleConnection): Completable {
        val operation =
            RxBleCustomOperation<Unit> { bluetoothGatt, _, _ ->
                try {
                    val refreshMethod = bluetoothGatt.javaClass.getMethod("refresh")
                    val success = refreshMethod.invoke(bluetoothGatt) as Boolean
                    if (success) {
                        Observable.empty<Unit>()
                            .delay(DeviceConnector.Companion.delayMsAfterClearingCache, TimeUnit.MILLISECONDS)
                    } else {
                        val reason = "BluetoothGatt.refresh() returned false"
                        Observable.error(RuntimeException(reason))
                    }
                } catch (e: ReflectiveOperationException) {
                    Observable.error<Unit>(e)
                }
            }
        return connection.queue(operation).ignoreElements()
    }

    private fun waitUntilFirstOfQueue(deviceId: String) =
        connectionQueue.observeQueue()
            .filter { queue ->
                queue.firstOrNull() == deviceId || !queue.contains(deviceId)
            }
            .takeUntil { it.isEmpty() || it.first() == deviceId }

    /**
     * Reads the current RSSI value of the device
     */
    internal fun readRssi(): Single<Int> =
        currentConnection?.let { connection ->
            when (connection) {
                is EstablishedConnection -> connection.rxConnection.readRssi()
                is EstablishConnectionFailure -> Single.error(Throwable(connection.errorMessage))
            }
        } ?: Single.error(IllegalStateException("Connection is not established"))
}
