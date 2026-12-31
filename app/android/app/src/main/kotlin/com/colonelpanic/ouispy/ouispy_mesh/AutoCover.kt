package com.colonelpanic.ouispy.ouispy_mesh

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView

/** What the phone's screen says while the car's has the app (AutoWhole), and its key to take it back. */
internal object AutoCover {
    private val BG = 0xFF07090C.toInt()
    private val GREEN = 0xFF3DFF9A.toInt()

    fun make(c: Context, back: () -> Unit): View {
        val d = c.resources.displayMetrics.density
        fun dp(v: Int) = (v * d).toInt()
        fun words(t: String, size: Float, color: Int) = TextView(c).apply {
            text = t
            textSize = size
            setTextColor(color)
            typeface = Typeface.DEFAULT_BOLD
            gravity = Gravity.CENTER
        }
        return LinearLayout(c).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setBackgroundColor(BG)
            isClickable = true
            setPadding(dp(24), dp(24), dp(24), dp(24))
            addView(words("On the car's screen", 24f, Color.WHITE))
            addView(
                words("USE IT HERE", 18f, GREEN).apply {
                    setPadding(dp(28), dp(18), dp(28), dp(18))
                    background = GradientDrawable().apply {
                        cornerRadius = dp(8).toFloat()
                        setStroke(dp(2), GREEN)
                    }
                    setOnClickListener { back() }
                },
                LinearLayout.LayoutParams(LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(28) },
            )
        }
    }
}
