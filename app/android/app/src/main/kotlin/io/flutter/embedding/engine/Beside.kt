package io.flutter.embedding.engine

import android.content.Context
import io.flutter.embedding.engine.dart.DartExecutor
import io.flutter.plugin.platform.PlatformViewsController

/**
 * A second engine beside one that runs ([spawn][FlutterEngine.spawn], which only this package may call; a FlutterEngineGroup
 * would have to make the first one too): it shares the first one's code, threads and graphics, so it costs little and its
 * Dart may send the first one's any object. No plugin is put in it: the Bluetooth one lets the board go with its engine.
 */
internal object Beside {
    fun spawn(first: FlutterEngine, c: Context, entry: DartExecutor.DartEntrypoint): FlutterEngine =
        first.spawn(c, entry, null, null, PlatformViewsController(), false, false)
}
