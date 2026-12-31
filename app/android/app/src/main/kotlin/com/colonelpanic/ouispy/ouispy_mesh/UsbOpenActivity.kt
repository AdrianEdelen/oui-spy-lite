package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Activity
import android.content.Intent
import android.os.Bundle

/**
 * What Android starts when a board is plugged in. It shows nothing of its own: it opens the app. But in a car, with
 * the driver gone to another app on this trip (CarTrip), it does not bring the app in front of that: the app runs behind
 * it, started there if Android ended it meanwhile, and finds the port by itself (usb_link.dart).
 */
class UsbOpenActivity : Activity() {
    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        if (CarTrip.stays(this)) AppEngine.behind(this) else startActivity(Intent(intent).setClass(this, MainActivity::class.java))
        finish()
    }
}
