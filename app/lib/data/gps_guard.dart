import 'dart:math' as math;
import 'package:geolocator/geolocator.dart';

typedef _Sample = ({
  double lat,
  double lon,
  double t,
  double acc,
  double? speed,
});

/// Reject isolated jumps before they affect a camera, trail, or a receiver's
/// learned offset. A real relocation after signal loss needs independent fixes.
class GpsGuard {
  _Sample? _accepted, _candidate;
  bool take(double lat, double lon, double t, double? accuracy, double? speed) {
    final acc = accuracy ?? 20;
    if (!lat.isFinite ||
        !lon.isFinite ||
        !t.isFinite ||
        !acc.isFinite ||
        lat.abs() > 90 ||
        lon.abs() > 180 ||
        lat == 0 && lon == 0 ||
        acc <= 0 ||
        acc > 60) {
      return false;
    }
    final old = _accepted;
    final sample = (lat: lat, lon: lon, t: t, acc: acc, speed: speed);
    if (old != null) {
      final dt = t - old.t;
      if (dt <= 0) return false;
      if (dt > 0) {
        final distance = Geolocator.distanceBetween(lat, lon, old.lat, old.lon);
        final uncertainty = (acc + old.acc).clamp(12.0, 45.0);
        final limit = old.speed == null || speed == null
            ? 65.0
            : (math.max(speed, old.speed!) + 10).clamp(14.0, 75.0);
        final suspicious =
            distance > uncertainty + limit * math.min(dt, 6) ||
            dt >= 3 && acc > 30 && distance > uncertainty;
        if (suspicious) {
          final c = _candidate;
          if (acc > 30) return false;
          if (c == null ||
              t - c.t > 4 ||
              t < c.t ||
              Geolocator.distanceBetween(lat, lon, c.lat, c.lon) >
                  30 + 65 * (t - c.t)) {
            _candidate = sample;
            return false;
          }
          if (t - c.t < .6) return false;
        }
      }
    }
    _candidate = null;
    _accepted = sample;
    return true;
  }
}
