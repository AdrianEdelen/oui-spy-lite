package com.colonelpanic.ouispy.ouispy_mesh

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.RectF
import android.graphics.Typeface
import android.util.LruCache
import io.flutter.FlutterInjector
import org.json.JSONArray

/**
 * The app's icons and creatures as pictures for the car's own lists and keys, which take no font and nothing of Flutter's:
 * drawn from the same files the app draws them from, in the colour the page asks for, each once.
 */
internal object AutoArt {
    private val drawn = LruCache<String, Bitmap>(160)
    private val fonts = HashMap<String, Typeface?>()

    /** [m]: a sign of a font ("g" its code, "f" its family) or a picture ("a"), in the colour "c", [size] pixels across. */
    fun of(c: Context, m: Map<*, *>, size: Int): Bitmap? {
        val of = "${m["g"]}|${m["f"]}|${m["a"]}|${m["c"]}|$size"
        return drawn.get(of) ?: (if (m["a"] != null) picture(c, m, size) else sign(c, m, size))?.also { drawn.put(of, it) }
    }

    private fun sign(c: Context, m: Map<*, *>, size: Int): Bitmap? {
        val font = font(c, m["f"] as? String ?: return null) ?: return null
        val p = Paint(Paint.ANTI_ALIAS_FLAG or Paint.SUBPIXEL_TEXT_FLAG).apply {
            typeface = font
            textSize = size.toFloat()
            textAlign = Paint.Align.CENTER
            color = colour(m)
        }
        val b = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        Canvas(b).drawText(String(Character.toChars((m["g"] as Number).toInt())), size / 2f, size / 2f - (p.ascent() + p.descent()) / 2, p)
        return b
    }

    private fun picture(c: Context, m: Map<*, *>, size: Int): Bitmap? {
        val from = try {
            c.assets.open(FlutterInjector.instance().flutterLoader().getLookupKeyForAsset(m["a"] as String)).use(BitmapFactory::decodeStream)
        } catch (_: java.io.IOException) {
            null
        } ?: return null
        val k = size * 0.94f / maxOf(from.width, from.height)
        val w = from.width * k
        val h = from.height * k
        val b = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        val p = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG).apply { colorFilter = PorterDuffColorFilter(colour(m), PorterDuff.Mode.SRC_IN) }
        Canvas(b).drawBitmap(from, null, RectF((size - w) / 2, (size - h) / 2, (size + w) / 2, (size + h) / 2), p)
        return b
    }

    private fun colour(m: Map<*, *>) = (m["c"] as? Number)?.toInt() ?: 0xFFFFFFFF.toInt()

    /** The font of [family] as the app was built with it (FontManifest.json; only the signs the app uses are in it). */
    private fun font(c: Context, family: String): Typeface? = fonts.getOrPut(family) {
        val to = FlutterInjector.instance().flutterLoader()
        val all = JSONArray(c.assets.open(to.getLookupKeyForAsset("FontManifest.json")).bufferedReader().use { it.readText() })
        (0 until all.length()).map(all::getJSONObject).firstOrNull { it.getString("family") == family }
            ?.let { Typeface.createFromAsset(c.assets, to.getLookupKeyForAsset(it.getJSONArray("fonts").getJSONObject(0).getString("asset"))) }
    }
}
