package com.colonelpanic.ouispy.ouispy_mesh

import android.app.Activity
import android.content.Intent
import android.os.Bundle

/**
 * What Android starts when a board is plugged in. It shows nothing of its own: it opens the app.
 */
class UsbOpenActivity : Activity() {
    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        startActivity(Intent(intent).setClass(this, MainActivity::class.java))
        finish()
    }
}
