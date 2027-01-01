import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/exp_flags.dart';
import 'package:ouispy_mesh/data/gps_drift_filter.dart';
import 'package:ouispy_mesh/data/wardrive.dart';

const _baseLat = 37.7749;
const _baseLon = -122.4194;
const _mPerDegLat = 111195.0;

(double, double) _offset(double eastM, double northM) {
  final lat = _baseLat + northM / _mPerDegLat;
  final lon =
      _baseLon + eastM / (_mPerDegLat * math.cos(_baseLat * math.pi / 180));
  return (lat, lon);
}

GpsSample _sample(
  double t,
  double eastM,
  double northM, {
  double acc = 10.0,
  double? speed,
  double? speedAcc,
  double? heading,
}) {
  final (lat, lon) = _offset(eastM, northM);
  return GpsSample(
    lat: lat,
    lon: lon,
    t: t,
    acc: acc,
    speed: speed,
    speedAcc: speedAcc,
    heading: heading,
  );
}

void main() {
  group('GpsDriftFilter', () {
    test(
      'stationary indoor multipath bouncing stays pinned to anchor',
      () {
        final f = GpsDriftFilter();
        final first = f.filter(_sample(100, 0, 0, acc: 22, speed: 0.0));
        expect(first, isNotNull);
        expect(first!.state, GpsMotionState.anchored);
        expect(first.held, isFalse);

        final bounces = <(double, double, double, double?)>[
          (12, 8, 20, 0.0),
          (-18, 15, 28, null),
          (25, -20, 35, 0.0),
          (-30, -25, 42, null),
          (10, 38, 30, 0.0),
          (-5, 44, 45, null),
          (20, 12, 15, 0.2),
          (-14, -9, 18, 0.0),
        ];
        for (var i = 0; i < bounces.length; i++) {
          final (e, n, acc, spd) = bounces[i];
          final res = f.filter(_sample(101.0 + i, e, n, acc: acc, speed: spd));
          expect(res, isNotNull);
          expect(res!.state, GpsMotionState.anchored);
          expect(res.held, isTrue);
          expect(res.lat, first.lat);
          expect(res.lon, first.lon);
          expect(res.speed, 0.0);
          expect(res.heading, isNull);
        }
      },
    );

    test(
      'two-cluster Wi-Fi vs GNSS ping-pong never breaks out',
      () {
        final f = GpsDriftFilter();
        final first = f.filter(_sample(200, 0, 0, acc: 20, speed: 0.0))!;
        expect(first.state, GpsMotionState.anchored);

        for (var i = 1; i <= 20; i++) {
          final atB = i.isOdd;
          final spd = i == 5 || i == 11 ? 1.8 : 0.0;
          final res = f.filter(
            _sample(
              200.0 + i * 1.5,
              atB ? 35.0 : 0.0,
              0.0,
              acc: atB ? 18.0 : 20.0,
              speed: spd,
            ),
          );
          expect(res, isNotNull);
          expect(res!.state, GpsMotionState.anchored);
          expect(res.held, isTrue);
          expect(res.lat, first.lat);
          expect(res.lon, first.lon);
        }
      },
    );

    test(
      'indoor zero-speed multipath lobe hop stays anchored',
      () {
        final f = GpsDriftFilter();
        final first = f.filter(_sample(300, 0, 0, acc: 15, speed: 0.0))!;

        for (var i = 1; i <= 5; i++) {
          final res = f.filter(
            _sample(300.0 + i, 40.0, 0.0, acc: 15.0, speed: 0.0),
          );
          expect(res, isNotNull);
          expect(res!.state, GpsMotionState.anchored);
          expect(res.held, isTrue);
          expect(res.lat, first.lat);
          expect(res.lon, first.lon);
        }
      },
    );

    test(
      'speedAccuracy noise floor suppresses phantom velocity',
      () {
        final f = GpsDriftFilter();
        final first = f.filter(_sample(400, 0, 0, acc: 15, speed: 0.0))!;

        for (var i = 1; i <= 6; i++) {
          final res = f.filter(
            _sample(
              400.0 + i,
              12.0 + i * 2.0,
              0.0,
              acc: 12.0,
              speed: 1.6,
              speedAcc: 2.5,
            ),
          );
          expect(res, isNotNull);
          expect(res!.state, GpsMotionState.anchored);
          expect(res.held, isTrue);
          expect(res.lat, first.lat);
          expect(res.lon, first.lon);
        }
      },
    );

    test(
      'sharp accuracy refinement updates anchor without entering moving',
      () {
        final f = GpsDriftFilter();
        final first = f.filter(_sample(500, 0, 0, acc: 32, speed: 0.0))!;
        expect(first.state, GpsMotionState.anchored);

        final crisp = _sample(502, 18, 0, acc: 7, speed: 0.0);
        final res = f.filter(crisp)!;
        expect(res.state, GpsMotionState.anchored);
        expect(res.held, isFalse);
        expect(res.lat, crisp.lat);
        expect(res.lon, crisp.lon);
        expect(res.acc, 7.0);
      },
    );

    test(
      'walking breakout transitions after 3 coherent fixes over >= 1.5s',
      () {
        final f = GpsDriftFilter();
        f.filter(_sample(600, 0, 0, acc: 6, speed: 0.0));

        final r1 = f.filter(_sample(601, 5.5, 0, acc: 6, speed: 1.3))!;
        expect(r1.state, GpsMotionState.anchored);
        expect(r1.held, isTrue);

        final r2 = f.filter(_sample(602, 6.8, 0, acc: 6, speed: 1.3))!;
        expect(r2.state, GpsMotionState.anchored);
        expect(r2.held, isTrue);

        final r3 = f.filter(_sample(603, 8.1, 0, acc: 6, speed: 1.3))!;
        expect(r3.state, GpsMotionState.moving);
        expect(r3.held, isFalse);
      },
    );

    test(
      'crisp driving breakout enters moving immediately on fix #1',
      () {
        final f = GpsDriftFilter();
        f.filter(_sample(700, 0, 0, acc: 6, speed: 0.0));

        final drive = _sample(701, 7, 0, acc: 6, speed: 4.5, heading: 90);
        final res = f.filter(drive)!;
        expect(res.state, GpsMotionState.moving);
        expect(res.held, isFalse);
        expect(res.lat, drive.lat);
        expect(res.lon, drive.lon);
        expect(res.heading, 90);
      },
    );

    test(
      'moderate speed breakout transitions on fix #2',
      () {
        final f = GpsDriftFilter();
        f.filter(_sample(800, 0, 0, acc: 10, speed: 0.0));

        final r1 = f.filter(_sample(801, 9, 0, acc: 10, speed: 2.2))!;
        expect(r1.state, GpsMotionState.anchored);
        expect(r1.held, isTrue);

        final r2 = f.filter(_sample(802, 11.2, 0, acc: 10, speed: 2.2))!;
        expect(r2.state, GpsMotionState.moving);
        expect(r2.held, isFalse);
      },
    );

    test(
      'moving pass-through drops temporary coarse fix and rejects teleport',
      () {
        final f = GpsDriftFilter();
        final s0 = _sample(900, 0, 0, acc: 5, speed: 15.0, heading: 90);
        final r0 = f.filter(s0)!;
        expect(r0.state, GpsMotionState.moving);

        final s1 = _sample(901, 15, 0, acc: 5, speed: 15.0, heading: 90);
        final r1 = f.filter(s1)!;
        expect(r1.lat, s1.lat);
        expect(r1.lon, s1.lon);
        expect(r1.state, GpsMotionState.moving);

        // Temporary degraded overpass glitch (acc 45 > 35 within 8s of good fix).
        expect(f.filter(_sample(902, 30, 10, acc: 45, speed: 15.0)), isNull);

        // Extreme 500 m teleport in 1 s rejected by GpsGuard.
        expect(f.filter(_sample(903, 530, 0, acc: 8, speed: 15.0)), isNull);

        // Next valid driving point passes straight through.
        final s4 = _sample(904, 60, 0, acc: 5, speed: 15.0, heading: 90);
        final r4 = f.filter(s4)!;
        expect(r4.state, GpsMotionState.moving);
        expect(r4.lat, s4.lat);
        expect(r4.lon, s4.lon);
      },
    );

    test(
      'stopping from driving anchors on sharpest fix after 3s and holds bounces',
      () {
        final f = GpsDriftFilter();
        f.filter(_sample(1000, 0, 0, acc: 6, speed: 12.0));
        f.filter(_sample(1001, 12, 0, acc: 6, speed: 12.0));

        expect(
          f.filter(_sample(1002, 20, 0, acc: 10, speed: 0.2))!.state,
          GpsMotionState.moving,
        );
        final sharpest = _sample(1003, 20.5, 0, acc: 5, speed: 0.0);
        expect(f.filter(sharpest)!.state, GpsMotionState.moving);
        expect(
          f.filter(_sample(1004, 21.0, 0, acc: 12, speed: 0.0))!.state,
          GpsMotionState.moving,
        );

        final anchored = f.filter(_sample(1005, 22.0, 0, acc: 14, speed: 0.0))!;
        expect(anchored.state, GpsMotionState.anchored);
        expect(anchored.held, isTrue);
        expect(anchored.lat, sharpest.lat);
        expect(anchored.lon, sharpest.lon);

        // Subsequent indoor bounce stays pinned to sharpest stop fix.
        final bounce = f.filter(_sample(1006, 40.0, 15.0, acc: 25, speed: 0.0))!;
        expect(bounce.state, GpsMotionState.anchored);
        expect(bounce.held, isTrue);
        expect(bounce.lat, sharpest.lat);
        expect(bounce.lon, sharpest.lon);
      },
    );

    test(
      'long silence gap and backwards clock rollback reset cleanly',
      () {
        final f = GpsDriftFilter();
        f.filter(_sample(1100, 0, 0, acc: 10, speed: 0.0));

        // Exiting tunnel 500 m away after > 30s silence.
        final tunnelExit = _sample(1135, 500, 0, acc: 8, speed: 0.0);
        final rExit = f.filter(tunnelExit)!;
        expect(rExit.state, GpsMotionState.anchored);
        expect(rExit.held, isFalse);
        expect(rExit.lat, tunnelExit.lat);
        expect(rExit.lon, tunnelExit.lon);

        // Stale small rollback (< 60s) ignored.
        expect(f.filter(_sample(1120, 10, 0, acc: 8, speed: 0.0)), isNull);

        // Large clock rollback (> 60s) resets cleanly.
        final resetFix = _sample(500, 200, 100, acc: 8, speed: 0.0);
        final rReset = f.filter(resetFix)!;
        expect(rReset.held, isFalse);
        expect(rReset.lat, resetFix.lat);
        expect(rReset.lon, resetFix.lon);
      },
    );

    test(
      'genuine large zero-speed relocation updates anchor after 6s sustained',
      () {
        final f = GpsDriftFilter();
        f.filter(_sample(1200, 0, 0, acc: 10, speed: 0.0));

        // First two samples at 120 m away hold anchor.
        expect(
          f.filter(_sample(1201, 120, 0, acc: 8, speed: 0.0))!.held,
          isTrue,
        );
        expect(
          f.filter(_sample(1204, 120, 0, acc: 8, speed: 0.0))!.held,
          isTrue,
        );

        // Third coherent sample >= 5s after first candidate relocates anchor.
        final relocated = _sample(1207, 120, 0, acc: 8, speed: 0.0);
        final res = f.filter(relocated)!;
        expect(res.state, GpsMotionState.anchored);
        expect(res.held, isFalse);
        expect(res.lat, relocated.lat);
        expect(res.lon, relocated.lon);
      },
    );
  });

  group('shouldAppendTrailPoint', () {
    test('seeds first point only when accuracy <= 30m', () {
      expect(
        shouldAppendTrailPoint(
          lastLat: null,
          lastLon: null,
          lat: _baseLat,
          lon: _baseLon,
          acc: 30.0,
          state: GpsMotionState.anchored,
          held: false,
        ),
        isTrue,
      );
      expect(
        shouldAppendTrailPoint(
          lastLat: null,
          lastLon: null,
          lat: _baseLat,
          lon: _baseLon,
          acc: 31.0,
          state: GpsMotionState.anchored,
          held: false,
        ),
        isFalse,
      );
    });

    test('blocks anchored or held updates after seed', () {
      final (lat, lon) = _offset(40, 0);
      expect(
        shouldAppendTrailPoint(
          lastLat: _baseLat,
          lastLon: _baseLon,
          lat: lat,
          lon: lon,
          acc: 5.0,
          state: GpsMotionState.anchored,
          held: false,
        ),
        isFalse,
      );
      expect(
        shouldAppendTrailPoint(
          lastLat: _baseLat,
          lastLon: _baseLon,
          lat: lat,
          lon: lon,
          acc: 5.0,
          state: GpsMotionState.moving,
          held: true,
        ),
        isFalse,
      );
    });

    test('enforces step and accuracy gates while moving', () {
      final (lat4, lon4) = _offset(4, 0);
      final (lat6, lon6) = _offset(6, 0);
      final (lat28, lon28) = _offset(28, 0);
      final (lat32, lon32) = _offset(32, 0);

      // < 5m rejected.
      expect(
        shouldAppendTrailPoint(
          lastLat: _baseLat,
          lastLon: _baseLon,
          lat: lat4,
          lon: lon4,
          acc: 5.0,
          state: GpsMotionState.moving,
          held: false,
        ),
        isFalse,
      );
      // >= 5m and acc <= 25m accepted.
      expect(
        shouldAppendTrailPoint(
          lastLat: _baseLat,
          lastLon: _baseLon,
          lat: lat6,
          lon: lon6,
          acc: 25.0,
          state: GpsMotionState.moving,
          held: false,
        ),
        isTrue,
      );
      // acc > 35m rejected.
      expect(
        shouldAppendTrailPoint(
          lastLat: _baseLat,
          lastLon: _baseLon,
          lat: lat32,
          lon: lon32,
          acc: 36.0,
          state: GpsMotionState.moving,
          held: false,
        ),
        isFalse,
      );
      // 25 < acc <= 35 requires d >= acc.
      expect(
        shouldAppendTrailPoint(
          lastLat: _baseLat,
          lastLon: _baseLon,
          lat: lat28,
          lon: lon28,
          acc: 30.0,
          state: GpsMotionState.moving,
          held: false,
        ),
        isFalse,
      );
      expect(
        shouldAppendTrailPoint(
          lastLat: _baseLat,
          lastLon: _baseLon,
          lat: lat32,
          lon: lon32,
          acc: 30.0,
          state: GpsMotionState.moving,
          held: false,
        ),
        isTrue,
      );
    });
  });

  group('Wardrive dual-mode GPS drift integration', () {
    late Wardrive w;

    setUp(() {
      w = Wardrive(persist: false);
    });

    tearDown(() {
      w.cancelTimersForTest();
    });

    test('suppresses indoor drift in Experimental and stays unchanged in Stable', () async {
      expect(ExpFlags.gpsDriftFilter, isExperimentalBuild);
      await w.startSession(at: 1000.0);

      final (aLat, aLon) = _offset(0, 0);
      w.gotFixAt(WdFix(aLat, aLon, 20.0, 0.0), 1000.0);
      expect(w.trail.length, 1);

      // Indoor multipath bounces (15-40 m, mixed speed 0 and null, acc 18-35 m).
      final bounces = <(double, double, double, double?)>[
        (20, 0, 22, 0.0),
        (-15, 18, 28, null),
        (30, -12, 30, 0.0),
        (-25, -20, 35, null),
        (18, 22, 18, 0.0),
      ];
      for (var i = 0; i < bounces.length; i++) {
        final (e, n, acc, spd) = bounces[i];
        final (lat, lon) = _offset(e, n);
        w.gotFixAt(WdFix(lat, lon, acc, spd), 1001.0 + i);
      }

      if (isExperimentalBuild) {
        expect(w.trail.length, 1);
        expect(w.current!.metres, 0.0);
        expect(w.fix!.lat, aLat);
        expect(w.fix!.lon, aLon);

        // Depart driving/walking.
        final (d1Lat, d1Lon) = _offset(10, 0);
        final (d2Lat, d2Lon) = _offset(25, 0);
        w.gotFixAt(WdFix(d1Lat, d1Lon, 6.0, 5.0, 90.0), 1007.0);
        w.gotFixAt(WdFix(d2Lat, d2Lon, 6.0, 5.0, 90.0), 1008.0);
        expect(w.trail.length, greaterThan(1));
        expect(w.current!.metres!, greaterThan(15.0));
      } else {
        // Stable keeps legacy behavior: 20 m indoor bounce appends to trail and adds metres.
        expect(w.trail.length, greaterThan(1));
        expect(w.current!.metres!, greaterThan(15.0));
      }
    });
  });
}
