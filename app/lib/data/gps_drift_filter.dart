import 'dart:math' as math;

import 'gps_guard.dart';

/// Pure Haversine great-circle distance in metres (mean Earth radius 6,371,008.8 m).
double gpsDistM(double lat1, double lon1, double lat2, double lon2) {
  const r = 6371008.8, k = math.pi / 180;
  final sLat = math.sin((lat2 - lat1) * k / 2);
  final sLon = math.sin((lon2 - lon1) * k / 2);
  final a = sLat * sLat + math.cos(lat1 * k) * math.cos(lat2 * k) * sLon * sLon;
  return 2 * r * math.asin(math.min(1.0, math.sqrt(a)));
}

/// Motion regime tracked by [GpsDriftFilter].
enum GpsMotionState { anchored, moving }

/// One raw GPS fix handed to [GpsDriftFilter.filter].
class GpsSample {
  const GpsSample({
    required this.lat,
    required this.lon,
    required this.t,
    required this.acc,
    this.speed,
    this.speedAcc,
    this.heading,
  });

  final double lat;
  final double lon;
  final double t;
  final double acc;
  final double? speed;
  final double? speedAcc;
  final double? heading;
}

/// Output emitted by [GpsDriftFilter.filter].
class GpsFilterResult {
  const GpsFilterResult({
    required this.lat,
    required this.lon,
    required this.acc,
    this.speed,
    this.heading,
    required this.state,
    required this.held,
  });

  final double lat;
  final double lon;
  final double acc;
  final double? speed;
  final double? heading;
  final GpsMotionState state;
  final bool held;
}

/// Accuracy-aware stationary GPS drift filter.
///
/// While stationary (`anchored`), suppresses multipath bounces and Wi-Fi/GNSS
/// cluster ping-ponging by pinning output to an anchor until either a sharper
/// fix converges the anchor, crisp motion breaks out immediately, or coherent
/// candidate fixes confirm genuine departure or relocation.
///
/// While `moving`, passes raw fixes straight through with zero averaging lag
/// behind a temporary degraded-fix filter and [GpsGuard] teleport guard.
class GpsDriftFilter {
  static const double maxAcceptAccM = 60.0;
  static const double resetSilenceS = 30.0;
  static const double clockRollbackResetS = 60.0;
  static const double stillHoldS = 3.0;

  GpsMotionState _state = GpsMotionState.anchored;
  GpsSample? _anchor;
  GpsSample? _last;
  double? _lastT;
  double? _lastGoodT;
  double? _stillSince;
  GpsSample? _stillAnchor;
  int _stillCount = 0;
  bool _lastHeld = false;
  final _candidates = <GpsSample>[];
  GpsGuard _movingGuard = GpsGuard();

  GpsMotionState get state => _state;
  bool get lastHeld => _lastHeld;

  void reset() {
    _state = GpsMotionState.anchored;
    _anchor = null;
    _last = null;
    _lastT = null;
    _lastGoodT = null;
    _stillSince = null;
    _stillAnchor = null;
    _stillCount = 0;
    _lastHeld = false;
    _candidates.clear();
    _movingGuard = GpsGuard();
  }

  double? _effectiveSpeed(GpsSample s) {
    final speed = s.speed;
    if (speed == null || !speed.isFinite || speed < 0) return null;
    final speedAcc = s.speedAcc;
    if (speedAcc != null &&
        speedAcc.isFinite &&
        speedAcc > 0 &&
        speed < speedAcc * 0.8) {
      return 0.0;
    }
    return speed;
  }

  GpsFilterResult _holdAnchor(GpsSample anchor) {
    _lastHeld = true;
    return GpsFilterResult(
      lat: anchor.lat,
      lon: anchor.lon,
      acc: anchor.acc,
      speed: 0.0,
      heading: null,
      state: GpsMotionState.anchored,
      held: true,
    );
  }

  GpsFilterResult _enterMoving(GpsSample s, double effSpeed) {
    _state = GpsMotionState.moving;
    _anchor = null;
    _candidates.clear();
    _stillSince = null;
    _stillAnchor = null;
    _stillCount = 0;
    _last = s;
    _lastGoodT = s.t;
    _lastHeld = false;
    _movingGuard = GpsGuard()..take(s.lat, s.lon, s.t, s.acc, effSpeed);
    return GpsFilterResult(
      lat: s.lat,
      lon: s.lon,
      acc: s.acc,
      speed: effSpeed,
      heading: s.heading,
      state: GpsMotionState.moving,
      held: false,
    );
  }

  GpsFilterResult? filter(GpsSample s) {
    // 1. Input sanity.
    if (!s.lat.isFinite ||
        !s.lon.isFinite ||
        !s.t.isFinite ||
        !s.acc.isFinite ||
        s.lat.abs() > 90 ||
        s.lon.abs() > 180 ||
        (s.lat == 0 && s.lon == 0) ||
        s.acc <= 0 ||
        s.acc > maxAcceptAccM) {
      return null;
    }

    // 2. Time ordering / gap reset.
    final lastT = _lastT;
    if (lastT != null) {
      if (s.t <= lastT) {
        if (lastT - s.t > clockRollbackResetS) {
          reset();
        } else {
          return null;
        }
      } else if (s.t - lastT > resetSilenceS) {
        reset();
      }
    }

    // 3. Effective speed (never assume null means moving).
    final effSpeed = _effectiveSpeed(s);

    // 4. First fix.
    if (_anchor == null && _last == null) {
      _lastT = s.t;
      if (effSpeed != null && effSpeed >= 1.5 && s.acc <= 20.0) {
        return _enterMoving(s, effSpeed);
      }
      _state = GpsMotionState.anchored;
      _anchor = s;
      _last = s;
      _lastHeld = false;
      return GpsFilterResult(
        lat: s.lat,
        lon: s.lon,
        acc: s.acc,
        speed: 0.0,
        heading: null,
        state: GpsMotionState.anchored,
        held: false,
      );
    }

    // 5. Anchored state.
    if (_state == GpsMotionState.anchored) {
      final anchor = _anchor!;
      final d = gpsDistM(anchor.lat, anchor.lon, s.lat, s.lon);
      _lastT = s.t;

      // 5a. Instant crisp driving breakout.
      if (effSpeed != null && effSpeed >= 4.0 && s.acc <= 12.0 && d >= 6.0) {
        return _enterMoving(s, effSpeed);
      }

      // 5b. Sharp accuracy refinement while anchored.
      if (s.acc <= 15.0 &&
          s.acc < anchor.acc * 0.65 &&
          d <= (anchor.acc + s.acc) * 1.2 &&
          (effSpeed == null || effSpeed < 1.5)) {
        _anchor = s;
        _last = s;
        _candidates.clear();
        _lastHeld = false;
        return GpsFilterResult(
          lat: s.lat,
          lon: s.lon,
          acc: s.acc,
          speed: 0.0,
          heading: null,
          state: GpsMotionState.anchored,
          held: false,
        );
      }

      // 5c. Candidate qualification.
      final combinedAcc = math.max(s.acc, anchor.acc);
      final pathA =
          effSpeed != null &&
          effSpeed >= 1.5 &&
          s.acc <= 20.0 &&
          d >= math.max(6.0, s.acc * 0.8);
      final pathB =
          effSpeed != null &&
          effSpeed >= 0.8 &&
          s.acc <= 15.0 &&
          d >= math.max(5.0, s.acc * 0.8);
      final explicitStill = effSpeed != null && effSpeed < 0.5;
      final pathC =
          s.acc <= 30.0 &&
          (explicitStill
              ? (d > math.max(60.0, combinedAcc * 2.5) ||
                    (s.acc <= 10.0 && d > math.max(15.0, combinedAcc * 1.5)))
              : d > math.max(25.0, combinedAcc * 2.0));
      if (!pathA && !pathB && !pathC) {
        _candidates.clear();
        return _holdAnchor(anchor);
      }

      // 5d. Candidate coherence check.
      if (_candidates.isNotEmpty) {
        final prev = _candidates.last;
        final gap = s.t - prev.t;
        final stepDist = gpsDistM(prev.lat, prev.lon, s.lat, s.lon);
        final maxStep = (effSpeed != null && effSpeed >= 0.8)
            ? math.max(
                15.0,
                math.min(s.acc, 20.0) +
                    math.max(effSpeed * 2.5, 10.0) * math.min(gap, 6.0),
              )
            : math.max(
                15.0,
                math.min(s.acc, 25.0) + 12.0 * math.min(gap, 6.0),
              );
        final reversing =
            (pathA || pathB) &&
            !pathC &&
            d <
                gpsDistM(
                      anchor.lat,
                      anchor.lon,
                      _candidates.first.lat,
                      _candidates.first.lon,
                    ) -
                    2.0;
        if (gap > 10.0 || stepDist > maxStep || reversing) {
          _candidates
            ..clear()
            ..add(s);
          return _holdAnchor(anchor);
        }
      }
      _candidates.add(s);
      if (_candidates.length > 10) _candidates.removeAt(0);

      // 5e. Candidate confirmation.
      final n = _candidates.length;
      final span = _candidates.last.t - _candidates.first.t;

      // Path A: moderate motion.
      if (pathA && n >= 2 && span >= 0.8) {
        final prev = _candidates[n - 2];
        if ((_effectiveSpeed(prev) ?? 0) >= 1.5 && prev.acc <= 20.0) {
          return _enterMoving(s, effSpeed);
        }
      }

      // Path B: walking.
      if (pathB && n >= 3 && span >= 1.5) {
        final c0 = _candidates[n - 3];
        final c1 = _candidates[n - 2];
        final c2 = _candidates[n - 1];
        final allWalk =
            (_effectiveSpeed(c0) ?? 0) >= 0.8 &&
            c0.acc <= 15.0 &&
            (_effectiveSpeed(c1) ?? 0) >= 0.8 &&
            c1.acc <= 15.0 &&
            (_effectiveSpeed(c2) ?? 0) >= 0.8 &&
            c2.acc <= 15.0;
        final progressed =
            d >= gpsDistM(anchor.lat, anchor.lon, c0.lat, c0.lon) + 1.0 ||
            d >= 8.0;
        if (allWalk && progressed) {
          return _enterMoving(s, effSpeed);
        }
      }

      // Path C: relocation.
      final needSpan = explicitStill ? 5.0 : 2.5;
      if (pathC && n >= 3 && span >= needSpan) {
        final netDist = gpsDistM(
          _candidates.first.lat,
          _candidates.first.lon,
          s.lat,
          s.lon,
        );
        final netSpeed = span > 0 ? netDist / span : 0.0;
        if (netSpeed >= 0.8 || (effSpeed != null && effSpeed >= 0.8)) {
          return _enterMoving(s, effSpeed ?? netSpeed);
        }
        _anchor = s;
        _last = s;
        _candidates.clear();
        _lastHeld = false;
        return GpsFilterResult(
          lat: s.lat,
          lon: s.lon,
          acc: s.acc,
          speed: 0.0,
          heading: null,
          state: GpsMotionState.anchored,
          held: false,
        );
      }

      return _holdAnchor(anchor);
    }

    // 6. Moving state.
    // 6a. Temporary degraded-fix skip while moving.
    final lastGoodT = _lastGoodT;
    if (s.acc > 35.0 && lastGoodT != null && (s.t - lastGoodT) < 8.0) {
      return null;
    }

    // 6b. Extreme teleport guard.
    if (!_movingGuard.take(s.lat, s.lon, s.t, s.acc, effSpeed)) {
      return null;
    }
    _lastT = s.t;

    // 6c. Stop detection (moving -> anchored).
    final prev = _last!;
    final dt = s.t - prev.t;
    final stepSpeed = dt > 0
        ? gpsDistM(prev.lat, prev.lon, s.lat, s.lon) / dt
        : 0.0;
    final stillRef = _stillAnchor ?? prev;
    final stillRadius = math.max(8.0, s.acc * 1.2);
    final looksStill =
        (effSpeed == null || effSpeed < 0.6) &&
        gpsDistM(stillRef.lat, stillRef.lon, s.lat, s.lon) <= stillRadius &&
        (effSpeed != null ? effSpeed < 0.5 : stepSpeed < 0.8);
    if (looksStill) {
      final stillSince = _stillSince;
      if (stillSince == null) {
        _stillSince = s.t;
        _stillAnchor = s;
        _stillCount = 1;
      } else {
        _stillCount++;
        if (s.acc < _stillAnchor!.acc) {
          _stillAnchor = s;
        }
        if (_stillCount >= 2 && (s.t - stillSince) >= stillHoldS) {
          _state = GpsMotionState.anchored;
          _anchor = _stillAnchor!;
          _last = _anchor;
          _stillSince = null;
          _stillAnchor = null;
          _stillCount = 0;
          _candidates.clear();
          return _holdAnchor(_anchor!);
        }
      }
    } else {
      _stillSince = null;
      _stillAnchor = null;
      _stillCount = 0;
    }

    // 6d. Active moving pass-through (zero lag).
    if (s.acc <= 20.0) _lastGoodT = s.t;
    _last = s;
    _lastHeld = false;
    return GpsFilterResult(
      lat: s.lat,
      lon: s.lon,
      acc: s.acc,
      speed: effSpeed,
      heading: s.heading,
      state: GpsMotionState.moving,
      held: false,
    );
  }
}

/// Gate deciding whether a fix should be appended as a permanent trail vertex.
bool shouldAppendTrailPoint({
  required double? lastLat,
  required double? lastLon,
  required double lat,
  required double lon,
  required double? acc,
  required GpsMotionState? state,
  required bool held,
}) {
  if (lastLat == null || lastLon == null) {
    return acc == null || acc <= 30.0;
  }
  if (held || state == GpsMotionState.anchored) {
    return false;
  }
  final d = gpsDistM(lastLat, lastLon, lat, lon);
  if (d < 5.0) {
    return false;
  }
  if (acc != null) {
    if (acc > 35.0) return false;
    if (acc > 25.0 && d < acc) return false;
  }
  return true;
}
