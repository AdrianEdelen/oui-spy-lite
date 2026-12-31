// The map's pictures that could not be had, asked for again while they are on the map. A car's radio is on the
// internet only some time after it has started (the phone's hotspot; with no date yet, no https is good
// either): what its map had asked for by then stayed black, or blurred (a wider picture kept from another day,
// enlarged), until it was driven off. While nothing is heard from the internet one alone finds out, every few
// seconds; the rest are asked for as soon as something comes.
import 'dart:async';

import 'package:flutter_map/flutter_map.dart';

import 'tiles.dart';

/// A tile shown by a wider picture, its own still to be had.
abstract interface class TileWide {
  /// Asks for its own, and shows it: true once there is nothing more to ask for (it came, or there is none).
  Future<bool> ask();
}

class TilesAgain {
  TilesAgain({bool Function()? silent}) : _silent = silent ?? (() => TileCache.I.silent);
  static final I = TilesAgain();

  final bool Function() _silent;
  // still to ask for, and all on the map that had trouble (two layers' tiles of one place are equal)
  final _left = Set<TileImage>.identity(), _on = Set<TileImage>.identity();
  final _wide = Set<TileWide>.identity(), _asked = Set<TileWide>.identity(); // (blurred; of them, asked now)
  Timer? _next;
  Duration _wait = first;
  final _heard = Stopwatch();

  static const first = Duration(seconds: 3);

  /// The longest between two goes: with no internet, and with a server that answers but has trouble.
  static const lone = Duration(seconds: 8), most = Duration(minutes: 1);

  /// [t] could not be had.
  void failed(TileImage t) {
    if (t.cancelLoading.isCompleted) return;
    _follow();
    if (_on.add(t)) {
      if (_left.isEmpty) _wait = first; // trouble anew: soon again
      unawaited(t.cancelLoading.future.then((_) => _gone(t)));
    }
    _left.add(t);
    _next ??= Timer(_wait, _ask);
  }

  /// [t] is shown by a wider picture for now.
  void wide(TileWide t) {
    _follow();
    if (_left.isEmpty && _wide.isEmpty) _wait = first;
    _wide.add(t);
    _next ??= Timer(_wait, _ask);
  }

  /// [t] is off the map: whether it was still shown by a wider picture.
  bool gone(TileWide t) {
    final was = _wide.remove(t);
    _rest();
    return was;
  }

  void _follow() {
    if (identical(this, I)) TileCache.I.onHeard = heard;
  }

  /// [t] is off the map.
  void _gone(TileImage t) {
    _on.remove(t);
    _left.remove(t);
    _rest();
  }

  void _rest() {
    if (_left.isNotEmpty || _wide.isNotEmpty) return;
    _next?.cancel();
    _next = null;
  }

  /// Something came from the internet after nothing had.
  void heard() {
    if (_left.isEmpty && _wide.isEmpty) return;
    // (one server of two silent: each answer of the other would ask for all of them at once, over and over)
    if (_heard.isRunning && _heard.elapsed < first) return;
    _heard
      ..reset()
      ..start();
    _next?.cancel();
    _wait = first;
    _ask();
  }

  void _ask() {
    _next = null;
    _left.removeWhere((t) => !t.loadError); // had after all
    if (_left.isEmpty && _wide.isEmpty) return;
    final none = _silent();
    final now = none ? [..._left.take(1)] : [..._left], blurred = [for (final t in _wide) if (!_asked.contains(t)) t];
    _left.removeAll(now);
    final w = _wait * 1.5, top = none ? lone : most;
    _wait = w < top ? w : top;
    for (final t in now) {
      t.load(); // (one that fails again is back by [failed], behind the others)
    }
    for (final t in none ? blurred.take(now.isEmpty ? 1 : 0) : blurred) {
      unawaited(_sharpen(t));
    }
    if (_left.isNotEmpty || _wide.isNotEmpty) _next ??= Timer(_wait, _ask);
  }

  Future<void> _sharpen(TileWide t) async {
    _asked.add(t);
    final done = await t.ask();
    _asked.remove(t);
    if (!_wide.remove(t)) return;
    if (!done) _wide.add(t); // (behind the others)
    _rest();
  }
}
