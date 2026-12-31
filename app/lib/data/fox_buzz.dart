// The hunt's pulse, felt: FIND IT's and the foxhunt map's strip's alike. One device's signal sets
// the beat (the Tab5's curve: 1400 ms apart at -95 dBm down to 90 ms at -35), and each beat buzzes
// the phone, a light tick far off and a full-strength buzz on top of it. Android has the vibrator
// itself (its length and strength, through the app's own channel); an iPhone only its haptic taps,
// one a beat as strong as the beat (AppDelegate.swift, the same channel); a computer has nothing to
// vibrate, so it buzzes nothing.
import 'dart:async';

import 'package:flutter/services.dart';

import 'desk.dart' show deskBuild;

/// How close a reading puts the hunter: 0 at -95 dBm (far off) to 1 at -35 (on top of it).
double foxNear(num dbm) => ((dbm + 95) / 60).clamp(0.0, 1.0).toDouble();

/// The time between beats for a signal of [dbm] (null: nothing heard, 2 s): 1400 ms apart far off,
/// 90 ms on top of it, the curve squared so it speeds up most in the last few metres, where it
/// matters.
Duration foxBeatEvery(num? dbm) {
  if (dbm == null) return const Duration(milliseconds: 2000);
  final f = foxNear(dbm);
  return Duration(milliseconds: (1400 - (f * f) * 1310).round());
}

/// A beat's buzz for a signal of [dbm]: how long (ms) and how strong (the vibrator's amplitude,
/// 1 to 255): a light 25 ms tick far off, a full-strength 90 ms buzz on top of it.
({int ms, int amp}) foxBuzzOf(num dbm) {
  final f = foxNear(dbm);
  return (ms: (25 + f * 65).round(), amp: (60 + f * 195).round());
}

const _vib = MethodChannel('ouispy/perm');

/// One beat's buzz for [dbm] ([foxBuzzOf]): the vibrator on Android; on an iPhone, which gives an
/// app no vibrator, a haptic tap of the beat's strength. Nothing on a computer.
void foxBuzz(num dbm) {
  if (deskBuild) return;
  final b = foxBuzzOf(dbm);
  _vib.invokeMethod('vibrate', {'ms': b.ms, 'amp': b.amp}).catchError((_) {
    HapticFeedback.heavyImpact(); // no channel to answer: the strongest tap there is
    return null;
  });
}

/// The beat: one each [foxBeatEvery] of the signal [dbm] gives as it goes, [onBeat] with that
/// signal at each (none while nothing is heard: the beat waits 2 s and looks again).
class FoxPulse {
  FoxPulse(this.dbm, this.onBeat);
  final num? Function() dbm;
  final void Function(num dbm) onBeat;
  Timer? _t;

  /// Beating now.
  bool get on => _t != null;

  void start() {
    if (_t != null) return;
    _next();
  }

  void stop() {
    _t?.cancel();
    _t = null;
  }

  void _next() {
    _t = Timer(foxBeatEvery(dbm()), () {
      if (_t == null) return;
      final r = dbm();
      if (r != null) onBeat(r);
      if (_t != null) _next();
    });
  }
}
