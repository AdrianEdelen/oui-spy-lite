// Wardriving goes on with the app in the background (Android). While a wardrive records or a
// wardriver reports, the app's foreground service runs (LinkService, with the location type,
// so the phone's GPS keeps coming with the screen off or the app minimized) and the GPS is
// followed live, so every find is placed where it was heard and the track is kept.
import 'dart:async';
import 'dart:io' show Platform;

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';

import 'wardrive.dart';

class WdKeep {
  WdKeep._();
  static final I = WdKeep._();
  static const _ch = MethodChannel('ouispy/perm');

  Wardrive? _w;
  Timer? _tick;
  AppLifecycleListener? _life;
  bool _on = false;

  /// Wardriving is going on: a wardrive records, or a wardriver reported in the last minute.
  static bool wanted(Wardrive w) => w.running || w.hearing;

  /// Follows [w] for as long as the app runs (Android).
  void watch(Wardrive w) {
    if (_w != null || !Platform.isAndroid) return;
    _w = w;
    w.addListener(_check);
    _tick = Timer.periodic(const Duration(seconds: 10), (_) => _check());
    // back in front: asked again from the foreground, where Android lets the service take the
    // location type it may have been refused when it started in the background
    _life = AppLifecycleListener(
      onResume: () {
        if (_on) _send(true);
      },
    );
    _check();
  }

  void _check() {
    final w = _w;
    if (w == null) return;
    final want = wanted(w);
    if (want == _on) return;
    _on = want;
    unawaited(w.watchGps(want));
    _send(want);
  }

  void _send(bool on) {
    if (!Platform.isAndroid) return;
    unawaited(_ch.invokeMethod<bool>('keepWd', {'on': on}).then((_) {}, onError: (_) {}));
  }

  /// (Tests.) Lets go of the wardrive followed.
  void stop() {
    _w?.removeListener(_check);
    _tick?.cancel();
    _life?.dispose();
    _w = null;
    _tick = null;
    _life = null;
    _on = false;
  }
}
