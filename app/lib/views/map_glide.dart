// A position that moves smoothly between GPS fixes instead of jumping: every map's "you"
// dot and its follow camera ride it.
//
// Fixes do not arrive evenly. The phone's own GPS is about once a second, but the Recon's
// reaches the phone over Bluetooth and comes in bursts after a stall, and the source can
// switch between the two. Gliding from fix to fix (the old way) stopped dead at each fix
// and then lurched to catch up with a burst: smooth for a while, then a jump.
//
// So this is dead reckoning: the dot heads for where you are now, worked out from the
// last fix plus your speed and heading (from the fixes themselves) for the time since it,
// up to [maxAheadS]. Each frame it closes a share of the gap to that point ([tauS] time
// constant), so a new fix, a burst of them, or a source switch blends in over a fraction of
// a second instead of jumping. Standing still (under [stillMps]) it settles on the fix and
// the ticker stops. Sub-metre jitter is ignored; a jump of kilometres snaps.
//
// How far it may run ahead follows how often fixes really come: the Recon's GPS line is
// every second or two, and a dot that ran out of look-ahead before the next fix stopped,
// then lurched. So [maxAheadS] is half again the usual gap between fixes, 1.5 to 4 s.
//
// Speed and heading measured by the GPS itself (the phone's Position.speed / .heading, the
// Recon's RMC "spd" / "crs") are used when a fix has them: they are Doppler, true at the
// moment of the fix, where working them out from two fixes lags a second behind every turn
// and every change of speed. Two fixes' headings give the rate of turn too, so between fixes
// the dot follows the curve of a bend instead of running straight off it. And the dot rides
// the target rather than chasing it: it moves as the target moves, and only the error (a new
// fix landing somewhere else) closes over [tauS], so at a steady speed it is not [tauS]
// behind you. Nor is it behind by a fix's age: one that took half a second to get here says
// where you were then, and the dot rides from there (ageS).
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter/widgets.dart';
import 'package:geolocator/geolocator.dart';
import 'package:latlong2/latlong.dart';

import '../data/model.dart' show distM;
import '../data/steady.dart';

/// The phone's GPS as fast and as live as it goes, for a dot that moves in real time: on
/// Android the fused provider at its fastest (it gives each GPS fix the moment it has it,
/// with Doppler speed and heading), on iOS navigation mode with auto-pause off (a car at a
/// light does not stop the fixes). Foreground only: the app has no background location.
LocationSettings liveLocation({int distanceFilter = 0}) {
  switch (defaultTargetPlatform) {
    case TargetPlatform.android:
      return AndroidSettings(
          accuracy: LocationAccuracy.bestForNavigation, distanceFilter: distanceFilter, intervalDuration: const Duration(milliseconds: 100));
    case TargetPlatform.iOS:
      return AppleSettings(
          accuracy: LocationAccuracy.bestForNavigation,
          distanceFilter: distanceFilter,
          activityType: ActivityType.otherNavigation,
          pauseLocationUpdatesAutomatically: false,
          allowBackgroundLocationUpdates: false);
    default:
      return LocationSettings(accuracy: LocationAccuracy.bestForNavigation, distanceFilter: distanceFilter);
  }
}

/// The GPS's own speed (m/s) and heading (degrees) in a fix, null where it has none.
/// Android says a heading of 0 with an accuracy of 0 when it has none: that is no heading, not north
/// (taken as north, the run-on pushed every place north while moving slowly or turning).
(double?, double?) fixMotion(Position p) => (
  p.speed.isFinite && p.speed >= 0 ? p.speed : null,
  p.heading.isFinite && p.heading >= 0 && p.speed > 0 && !(p.heading == 0 && !(p.headingAccuracy > 0)) ? p.heading : null,
);

class MapGlide extends ChangeNotifier {
  MapGlide(TickerProvider vsync, {this.now = _wallMs}) {
    _ticker = vsync.createTicker(_tick);
  }

  static int _wallMs() => debugNow?.call() ?? timeNow().millisecondsSinceEpoch;
  final int Function() now;

  /// The clock of every glide made without one of its own (tests: a map's glide on the test's
  /// frames, not the wall's).
  @visibleForTesting
  static int Function()? debugNow;
  late final Ticker _ticker;

  static const jitterM = 0.5, snapM = 2000.0;

  /// How far ahead of the last fix the dot may run (seconds of travel) with no new one:
  /// half again the usual gap between fixes, so it is still moving when the next one comes.
  double get maxAheadS => (_gapS * 1.5).clamp(minAheadS, maxAheadCapS);
  static const minAheadS = 1.5, maxAheadCapS = 4.0;

  /// The usual time between fixes (seconds), from their arrivals; a burst counts once.
  double _gapS = 1.0;

  /// How quickly the dot closes on where it should be (seconds, time constant).
  static const tauS = 0.35;

  /// Slower than this (m/s) counts as standing still: no running ahead.
  static const stillMps = 0.8;

  /// Where to draw it now (null until the first fix).
  LatLng? pos;

  LatLng? _fix; // the last fix
  int _fixMs = 0; // when it came
  double _ageS = 0; // how old it was then
  static const maxAgeS = 2.5;
  LatLng? _velFrom; // the fix the speed was last measured from
  int _velFromMs = 0;
  double _vLat = 0, _vLon = 0; // degrees per second (from fixes)
  // from the GPS itself: speed (m/s, NaN when not given), heading (deg) and turn rate (deg/s)
  double _mps = double.nan, _crs = 0, _turn = 0;
  int _crsMs = 0;
  LatLng? _lastTarget;
  Duration? _lastFrame;
  int? _frameMs; // the clock at the last frame drawn

  bool get _measured => !_mps.isNaN;
  bool get moving => _measured ? _mps > 0 : _vLat != 0 || _vLon != 0;

  /// A new fix; [mps] and [crs] (degrees clockwise from north) when the GPS measured them
  /// (negative or null: not known); [ageS] how long ago the GPS took it.
  void to(LatLng? p, {double? mps, double? crs, double ageS = 0}) {
    if (p == null) return;
    final ms = now();
    final age = ageS.isFinite ? ageS.clamp(0.0, maxAgeS) : 0.0, atMs = ms - (age * 1000).round(); // when it was taken
    final cur = pos;
    if (cur == null) {
      jump(p);
      _came(ms, age);
      _velFromMs = atMs;
      return;
    }
    final last = _fix ?? cur;
    if (distM(last.latitude, last.longitude, p.latitude, p.longitude) < jitterM && !moving && !_ticker.isActive) return;
    if (distM(cur.latitude, cur.longitude, p.latitude, p.longitude) > snapM) {
      jump(p);
      _came(ms, age);
      _velFromMs = atMs;
      return;
    }
    // speed and heading from fixes at least half a second apart: a burst of fixes that
    // arrive together says nothing about speed, only where you are
    final from = _velFrom;
    final dtS = (atMs - _velFromMs) / 1000;
    if (dtS >= 0.5 && dtS <= 5) _gapS = _gapS * 0.7 + dtS * 0.3;
    if (from != null && dtS >= 0.5) {
      if (dtS > 5) {
        _vLat = _vLon = 0;
      } else {
        final vLat = (p.latitude - from.latitude) / dtS, vLon = (p.longitude - from.longitude) / dtS;
        final mps = distM(from.latitude, from.longitude, p.latitude, p.longitude) / dtS;
        if (mps < stillMps) {
          _vLat = _vLon = 0;
        } else if (moving) {
          _vLat = _vLat * 0.4 + vLat * 0.6;
          _vLon = _vLon * 0.4 + vLon * 0.6;
        } else {
          _vLat = vLat;
          _vLon = vLon;
        }
      }
      _velFrom = p;
      _velFromMs = atMs;
    }
    _motion(mps, crs, atMs);
    _fix = p;
    _came(ms, age);
    // the next frame rides on at the new speed from where this fix puts you at the last frame
    // drawn (a little before the fix): a whole frame's ride, where riding on from the fix itself
    // lost the part of a frame before it came, a hitch at each fix
    _lastTarget = _targetAt(_ticker.isActive && _frameMs != null ? _frameMs! : ms);
    if (!_ticker.isActive) {
      _lastFrame = null;
      _ticker.start();
    }
  }

  void _came(int ms, double age) {
    _fixMs = ms;
    _ageS = age;
  }

  /// The GPS's own speed and heading with this fix, and the rate of turn from the last one.
  void _motion(double? mps, double? crs, int ms) {
    if (mps == null || !mps.isFinite || mps < 0) {
      _mps = double.nan;
      _turn = 0;
      return;
    }
    if (mps < stillMps || crs == null || !crs.isFinite || crs < 0) {
      _mps = mps < stillMps ? 0 : double.nan; // still, or moving with no heading: from fixes
      _turn = 0;
      return;
    }
    final dtS = (ms - _crsMs) / 1000;
    if (_measured && _mps > 0 && dtS >= 0.3 && dtS <= 3) {
      final d = ((crs - _crs + 540) % 360) - 180; // the short way round
      final w = (d / dtS).clamp(-60.0, 60.0); // deg/s: a tight corner at speed is ~30
      _turn = mps > 2 ? _turn * 0.3 + w * 0.7 : 0;
    } else {
      _turn = 0;
    }
    _mps = mps;
    _crs = crs % 360;
    _crsMs = ms;
  }

  /// The way you travel now (degrees clockwise from north) while going at least [minMps]: the
  /// GPS's own course run on round the bend it is turning, else the way the fixes run. Null
  /// slower (standing, creeping: a course at a crawl is mostly noise) and before any fix.
  double? courseNow({double minMps = stillMps}) {
    final f = _fix;
    if (f == null) return null;
    if (_measured) {
      if (_mps <= 0 || _mps < minMps) return null;
      final ahead = math.min(math.max(0.0, (now() - _fixMs) / 1000) + _ageS, maxAheadS);
      return (_crs + _turn * ahead) % 360;
    }
    const mPerDeg = 111195.0;
    final north = _vLat * mPerDeg, east = _vLon * mPerDeg * math.cos(f.latitude * math.pi / 180);
    if (math.sqrt(north * north + east * east) < math.max(minMps, 1e-6)) return null;
    return (math.atan2(east, north) * 180 / math.pi) % 360;
  }

  /// Where it should be now: the last fix, run ahead at the current speed (along the bend
  /// when turning).
  LatLng _target() => _targetAt(now());

  /// Where it should be at [atMs]: before the fix (a frame drawn just before it came, a quarter
  /// of a second at most), run back along the same line.
  LatLng _targetAt(int atMs) {
    final f = _fix!;
    final ahead = math.min(math.max(-0.25, (atMs - _fixMs) / 1000) + _ageS, maxAheadS);
    if (!_measured) return LatLng(f.latitude + _vLat * ahead, f.longitude + _vLon * ahead);
    if (_mps == 0) return f;
    // the heading halfway through the time ahead: the chord of the arc, close enough at these turns
    final h = (_crs + _turn * ahead / 2) * math.pi / 180, d = _mps * ahead;
    const mPerDeg = 111195.0;
    return LatLng(f.latitude + d * math.cos(h) / mPerDeg,
        f.longitude + d * math.sin(h) / (mPerDeg * math.cos(f.latitude * math.pi / 180)));
  }

  /// Forget the position (a lock let go): the next fix starts it afresh.
  void reset() {
    if (_ticker.isActive) _ticker.stop();
    pos = _fix = _velFrom = null;
    _vLat = _vLon = 0;
    _fixMs = _velFromMs = 0;
    _ageS = 0;
    _gapS = 1.0;
    _mps = double.nan;
    _turn = 0;
    _lastTarget = null;
    _frameMs = null;
  }

  /// Straight there, no glide.
  void jump(LatLng p) {
    if (_ticker.isActive) _ticker.stop();
    pos = _fix = _velFrom = p;
    _vLat = _vLon = 0;
    _mps = double.nan;
    _turn = 0;
    _lastTarget = null;
    _frameMs = null;
    notifyListeners();
  }

  void _tick(Duration e) {
    final cur = pos, f = _fix;
    if (cur == null || f == null) return;
    final prev = _lastFrame;
    _lastFrame = e;
    _frameMs = now();
    if (prev == null) return; // the first frame only sets the clock
    final dtS = ((e - prev).inMicroseconds / 1e6).clamp(0.0, 0.1);
    final t = _target();
    // ride the target: move as far as it moved since the last frame, then close a share of
    // what is left (a new fix's correction) over tauS
    final lt = _lastTarget;
    _lastTarget = t;
    final rideLat = lt == null ? 0.0 : t.latitude - lt.latitude, rideLon = lt == null ? 0.0 : t.longitude - lt.longitude;
    final k = 1 - math.exp(-dtS / tauS);
    final bLat = cur.latitude + rideLat, bLon = cur.longitude + rideLon;
    final next = LatLng(bLat + (t.latitude - bLat) * k, bLon + (t.longitude - bLon) * k);
    final left = distM(next.latitude, next.longitude, t.latitude, t.longitude);
    final runningAhead = moving && now() - _fixMs < maxAheadS * 1000;
    if (!runningAhead && left < 0.05) {
      pos = t;
      _ticker.stop();
    } else {
      pos = next;
    }
    notifyListeners();
  }

  @override
  void dispose() {
    _ticker.dispose();
    super.dispose();
  }
}
