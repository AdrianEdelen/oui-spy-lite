package com.signify.hue.flutterreactiveble.ble

import androidx.annotation.VisibleForTesting
import io.reactivex.subjects.BehaviorSubject

// OUI SPY (changed from 5.5.0): the queue is changed under a lock. A connect that finished (on
// RxAndroidBle's threads) and one that started (on the main thread) at the same moment could each
// read the old list and write their own, and the removal lost that way left its device in the
// queue for good. clear() is new.
internal class ConnectionQueue {
    private val queueSubject = BehaviorSubject.createDefault(listOf<String>())

    fun observeQueue() = queueSubject

    @Synchronized
    fun addToQueue(deviceId: String) {
        if (queueSubject.value?.find { it == deviceId } == null) {
            queueSubject.value?.let { currentQueue ->
                val newQueue = currentQueue.toMutableList()
                newQueue.add(deviceId)
                queueSubject.onNext(newQueue)
            }
        }
    }

    @VisibleForTesting
    internal fun getCurrentQueue() = queueSubject.value

    @Synchronized
    fun removeFromQueue(deviceId: String) {
        queueSubject.value?.let { currentQueue ->
            val newQueue = currentQueue.toMutableList()
            newQueue.remove(deviceId)
            queueSubject.onNext(newQueue)
        }
    }

    /** Empty: the client starts afresh, and every connector that queued went with the old one. */
    @Synchronized
    fun clear() {
        queueSubject.onNext(listOf())
    }
}
