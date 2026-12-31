package com.colonelpanic.ouispy.ouispy_mesh

import android.text.SpannableString
import android.text.Spanned
import android.util.Log
import androidx.car.app.CarContext
import androidx.car.app.Screen
import androidx.car.app.model.Action
import androidx.car.app.model.ActionStrip
import androidx.car.app.model.CarColor
import androidx.car.app.model.CarIcon
import androidx.car.app.model.ForegroundCarColorSpan
import androidx.car.app.model.GridItem
import androidx.car.app.model.GridTemplate
import androidx.car.app.model.Header
import androidx.car.app.model.ItemList
import androidx.car.app.model.ListTemplate
import androidx.car.app.model.MessageTemplate
import androidx.car.app.model.Pane
import androidx.car.app.model.PaneTemplate
import androidx.car.app.model.Row
import androidx.car.app.model.Template
import androidx.car.app.model.Toggle
import androidx.car.app.navigation.model.MapController
import androidx.car.app.navigation.model.MapWithContentTemplate
import androidx.core.graphics.drawable.IconCompat
import androidx.lifecycle.DefaultLifecycleObserver
import androidx.lifecycle.LifecycleOwner

/**
 * A page beside the map on the car's screen, as the app last said it ([says]: auto_page.dart). Google's host draws it, in
 * the car's own style; the app has the words, the pictures and the colours.
 */
internal class AutoPage(car: CarContext, val id: String, gone: (AutoPage) -> Unit) : Screen(car) {
    init {
        lifecycle.addObserver(object : DefaultLifecycleObserver {
            override fun onDestroy(owner: LifecycleOwner) = gone(this@AutoPage)
        })
    }

    var says: Map<*, *>? = null
        set(v) {
            if (v == field) return
            field = v
            invalidate()
        }

    override fun onGetTemplate(): Template {
        if (AutoSurface.bare) return AutoSurface.nothing()
        val p = says
        return try {
            page(p)
        } catch (e: RuntimeException) {
            // (a page the library will not have must not end the app with the wardrive in it)
            Log.e(OuiSpyApp.TAG, "car page $id", e)
            page(null)
        }
    }

    private fun tap(of: String, on: Boolean? = null) = AutoLink.say("tap", mapOf("page" to id, "id" to of, "on" to on))

    /** [p]; not said yet: on its way. */
    private fun page(p: Map<*, *>?): Template {
        val head = Header.Builder().setStartHeaderAction(if (id == ROOT) Action.APP_ICON else Action.BACK).setTitle(p.text("title") ?: "OUI SPY")
        p.maps("end").forEach { head.addEndHeaderAction(key(it, ICON)) }
        val inner: Template = when (if (p == null || p["loading"] == true) "" else p["kind"]) {
            "list" -> ListTemplate.Builder().setHeader(head.build()).setSingleList(list(p!!, ::row)).apply { p.maps("keys").forEach { addAction(key(it, ICON)) } }.build()
            "grid" -> GridTemplate.Builder().setHeader(head.build()).setSingleList(list(p!!, ::cell)).build()
            "pane" -> PaneTemplate.Builder(
                Pane.Builder().apply {
                    p.maps("items").forEach { addRow(row(it)) }
                    p.maps("keys").forEach { addAction(key(it, ICON)) }
                    icon(p!!["icon"], GRID)?.let { setImage(it) }
                }.build(),
            ).setHeader(head.build()).build()
            "message" -> MessageTemplate.Builder(p.text("body") ?: " ").setHeader(head.build()).apply {
                p.maps("keys").forEach { addAction(key(it, ICON)) }
                icon(p!!["icon"], GRID)?.let { setIcon(it) }
            }.build()
            else -> ListTemplate.Builder().setHeader(head.build()).setLoading(true).build()
        }
        val all = MapWithContentTemplate.Builder().setContentTemplate(inner)
        p.maps("strip").ifEmpty { null }?.let { all.setActionStrip(strip(it)) }
        val map = MapController.Builder().setPanModeListener { AutoLink.say("pan", it) }
        p.maps("map").ifEmpty { null }?.let { map.setMapActionStrip(strip(it)) }
        return all.setMapController(map.build()).build()
    }

    private fun list(p: Map<*, *>, of: (Map<*, *>) -> androidx.car.app.model.Item): ItemList {
        val b = ItemList.Builder()
        p.maps("items").forEach { b.addItem(of(it)) }
        p.text("empty")?.let { b.setNoItemsMessage(it) }
        return b.build()
    }

    private fun row(i: Map<*, *>): Row {
        val b = Row.Builder().setTitle(i.text("title") ?: " ").setEnabled(i["off"] != true)
        (i["lines"] as? List<*>)?.forEach { l -> line(l as Map<*, *>)?.let { b.addText(it) } }
        icon(i["icon"], ICON)?.let { b.setImage(it, Row.IMAGE_TYPE_SMALL) }
        val of = i["id"] as String
        (i["on"] as? Boolean)?.let { on -> b.setToggle(Toggle.Builder { tap(of, it) }.setChecked(on).build()) }
        if (i["tap"] == true) b.setOnClickListener { tap(of) }
        if (i["more"] == true) b.setBrowsable(true)
        return b.build()
    }

    private fun cell(i: Map<*, *>): GridItem {
        val b = GridItem.Builder().setTitle(i.text("title") ?: " ")
        (i["lines"] as? List<*>)?.firstOrNull()?.let { l -> line(l as Map<*, *>)?.let { b.setText(it) } }
        b.setImage(icon(i["icon"], GRID) ?: CarIcon.APP_ICON, GridItem.IMAGE_TYPE_LARGE)
        val of = i["id"] as String
        if (i["tap"] == true) b.setOnClickListener { tap(of) }
        return b.build()
    }

    /** Words, in their colour. */
    private fun line(l: Map<*, *>): CharSequence? {
        val t = l.text("t") ?: return null
        val c = (l["c"] as? Number)?.toInt() ?: return t
        return SpannableString(t).apply { setSpan(ForegroundCarColorSpan.create(CarColor.createCustom(c, c)), 0, length, Spanned.SPAN_INCLUSIVE_EXCLUSIVE) }
    }

    private fun strip(l: List<Map<*, *>>) = ActionStrip.Builder().apply { l.forEach { addAction(key(it, ICON)) } }.build()

    private fun key(k: Map<*, *>, size: Int): Action {
        val of = k["id"] as String
        if (of == "pan") return Action.Builder(Action.PAN).apply { icon(k["icon"], size)?.let { setIcon(it) } }.build()
        val b = Action.Builder().setOnClickListener { tap(of) }.setEnabled(k["off"] != true)
        k.text("title")?.let { b.setTitle(it) }
        icon(k["icon"], size)?.let { b.setIcon(it) }
        if (k["main"] == true) b.setFlags(Action.FLAG_PRIMARY)
        (k["fill"] as? Number)?.toInt()?.let { b.setBackgroundColor(CarColor.createCustom(it, it)) }
        return b.build()
    }

    private fun icon(i: Any?, size: Int): CarIcon? {
        val m = i as? Map<*, *> ?: return null
        val pic = AutoArt.of(carContext, m, size) ?: return null
        val b = CarIcon.Builder(IconCompat.createWithBitmap(pic))
        (m["c"] as? Number)?.toInt()?.let { b.setTint(CarColor.createCustom(it, it)) }
        return b.build()
    }

    companion object {
        /** The page at the bottom: the drive. */
        const val ROOT = "drive"

        /** How large a key's or a row's picture is drawn, and a grid's (the car makes them smaller as it needs). */
        private const val ICON = 96
        private const val GRID = 160

        private fun Map<*, *>?.text(k: String): String? = (this?.get(k) as? String)?.ifEmpty { null }
        private fun Map<*, *>?.maps(k: String): List<Map<*, *>> = (this?.get(k) as? List<*>)?.map { it as Map<*, *> } ?: emptyList()
    }
}
