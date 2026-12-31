package com.colonelpanic.ouispy.ouispy_mesh

/**
 * CarTrip's rules, apart from Android: whether the driver left the app for another on this trip. The times are in
 * milliseconds since Android started, its sleep counted in; [slept] is how much of that was sleep.
 */
class TripRule {
    companion object {
        /** A Recon that comes back later than this is another trip's. */
        const val TRIP = 300_000L

        /**
         * The app left and the Recon gone less than this apart are one thing: the ignition went off, and the radio showed
         * its home screen with it. The driver did not leave the app then.
         */
        const val APART = 10_000L
    }

    /** When the driver left the app. 0: it is in front, or was when it ended. */
    var left = 0L

    /** When the Recon was last on the USB, and how much sleep there had been by then. */
    var there = 0L
    var slept = 0L

    private var board = 0 // the one that counts, by Android's number for it (another each time one is plugged in)
    private var fresh = 0
    private var freshAt = 0L

    private fun seen(now: Long, sleep: Long) {
        there = now
        slept = sleep
    }

    /** The app is left, the board [id] on the USB (0: none). Left already (closed, and its screen goes after that): since then. */
    fun leave(now: Long, sleep: Long, id: Int) {
        if (left == 0L) left = now
        fresh = 0
        board = id
        if (id != 0) seen(now, sleep)
    }

    /** Closed by hand: left for good on this trip, however soon something happens next. */
    fun close(now: Long, sleep: Long, id: Int) {
        leave(now, sleep, id)
        left = Math.min(left, now - APART)
    }

    fun back() {
        left = 0
    }

    /**
     * The board on the USB now, looked at every few seconds while the app is left. One just plugged in counts once it has
     * been there as long as [APART]: whether the app opens for it is asked a moment after it came.
     */
    fun look(now: Long, sleep: Long, id: Int) {
        when (id) {
            0 -> {
                board = 0
                fresh = 0
            }
            board -> seen(now, sleep)
            fresh -> if (now - freshAt >= APART) {
                board = id
                seen(now, sleep)
            }
            else -> {
                fresh = id
                freshAt = now
            }
        }
    }

    /** The Recon went, as the app saw it. */
    fun gone(now: Long, sleep: Long) {
        board = 0
        fresh = 0
        seen(now, sleep)
    }

    /** The driver left it, and not the ignition. */
    val chosen: Boolean get() = left != 0L && there != 0L && Math.abs(there - left) >= APART

    /**
     * A Recon just plugged in leaves what is in front alone. (Left while the Recon was away counts too, unless the radio
     * slept meanwhile: some show their home screen as they wake.)
     */
    fun stays(now: Long, sleep: Long): Boolean =
        chosen && now >= there && now >= left && now - there < TRIP && (there >= left || sleep - slept < 2_000)
}
