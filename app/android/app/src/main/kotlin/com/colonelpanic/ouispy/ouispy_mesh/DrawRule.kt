package com.colonelpanic.ouispy.ouispy_mesh

/**
 * Drawing's rules, apart from Android: whether Flutter draws the app by its older way, and whether a start of the app's
 * [version] is watched for that.
 */
class DrawRule(private val version: Int) {
    companion object {
        const val NONE = -1
    }

    /** The older way: the newer one was found not to work here, or it is so by hand. It stays until it is switched off. */
    var simple = false

    /** The version the newer way has stood with. */
    var stood = 0

    /** The boot a watched start is in that has not stood yet ([NONE]: there is none), and how many in a row ended in that. */
    var open = NONE
    var died = 0

    /** In a car every start is watched, elsewhere until one has stood. */
    fun watched(car: Boolean) = !simple && (car || stood != version)

    /**
     * A process begins, in [boot], nothing drawn yet. The one before it ended while its start was watched: it crashed
     * ([crashed]: for all that is known of it), unless that was in another boot (the ignition went off). Two in a row are
     * enough; where this version has stood before it takes three: Android 10 does not say what it was, and some radios end
     * what is in front as the ignition goes off and start nothing anew.
     */
    fun begins(boot: Int, crashed: Boolean = true) {
        if (open == boot && crashed && !simple && ++died >= if (stood == version) 3 else 2) simple = true
        open = NONE
    }

    /** The app comes in front, to be drawn. */
    fun front(boot: Int, car: Boolean) {
        if (watched(car)) open = boot
    }

    /** It goes from there, or what ended it was no drawing. */
    fun away() {
        open = NONE
    }

    /** It has been in front for a while; [seen]: and what is drawn is not black. */
    fun stands(seen: Boolean) {
        away()
        died = 0
        if (seen) stood = version
    }

    /** The older way from now on, by hand or because the newer one draws nothing; or the newer one again, watched anew. */
    fun older(on: Boolean) {
        simple = on
        afresh()
    }

    /** What is drawn from now on this version has not stood with yet. */
    fun afresh() {
        stood = 0
        died = 0
        away()
    }
}
