// Your dot moves smoothly between fixes: it keeps going at your speed instead of stopping at
// each fix, a burst of late fixes blends in instead of jumping, and standing still it
// settles on the fix.
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/model.dart' show distM;
import 'package:ouispy_mesh/views/map_glide.dart';

const _m = 1 / 111195; // about a metre of latitude, in degrees

void main() {
  testWidgets('driving: the dot never stops between fixes and keeps close behind', (tester) async {
    var ms = 0;
    final g = MapGlide(const TestVSync(), now: () => ms);
    const lon = -82.5;
    var lat = 35.6;
    g.to(LatLng(lat, lon));
    final seen = <double>[];
    // 10 m/s north, one fix a second, for 8 s; 50 ms frames
    for (var s = 1; s <= 8; s++) {
      for (var f = 0; f < 20; f++) {
        ms += 50;
        await tester.pump(const Duration(milliseconds: 50));
        seen.add(g.pos!.latitude);
      }
      lat += 10 * _m;
      g.to(LatLng(lat, lon));
    }
    // after it has the speed (the first 2 s), every frame moves it forward: no stop-and-wait
    for (var i = 41; i < seen.length; i++) {
      expect(seen[i] > seen[i - 1], isTrue, reason: 'frame $i stood still or went back');
    }
    // and it stays within a few metres of the newest fix
    expect(distM(g.pos!.latitude, lon, lat, lon), lessThan(6));
    g.dispose();
  });

  testWidgets('the Recon\'s GPS every 2 s: the dot still never stops between fixes', (tester) async {
    var ms = 0;
    final g = MapGlide(const TestVSync(), now: () => ms);
    const lon = -82.5;
    var lat = 35.6;
    g.to(LatLng(lat, lon));
    final seen = <double>[];
    // 15 m/s north, one fix every 2 s (GPS line over Bluetooth), for 20 s; 50 ms frames
    for (var s = 1; s <= 10; s++) {
      for (var f = 0; f < 40; f++) {
        ms += 50;
        await tester.pump(const Duration(milliseconds: 50));
        seen.add(g.pos!.latitude);
      }
      lat += 30 * _m;
      g.to(LatLng(lat, lon));
    }
    expect(g.maxAheadS, greaterThan(2.5));
    // once it has learnt the gap (the first 8 s), no frame stands still
    for (var i = 161; i < seen.length; i++) {
      expect(seen[i] > seen[i - 1], isTrue, reason: 'frame $i stood still or went back');
    }
    // and no frame lurches: 15 m/s is 0.75 m a frame
    var worst = 0.0;
    for (var i = 161; i < seen.length; i++) {
      final d = (seen[i] - seen[i - 1]) / _m;
      if (d > worst) worst = d;
    }
    expect(worst, lessThan(2.5), reason: 'a frame stepped ${worst.toStringAsFixed(1)} m');
    g.dispose();
  });

  testWidgets('with the GPS\'s own speed and heading it stays on you, round a bend too', (tester) async {
    var ms = 0;
    final g = MapGlide(const TestVSync(), now: () => ms);
    // 15 m/s round a 150 m radius bend (5.7 deg/s), one fix a second with speed and heading
    const r = 150.0, v = 15.0, lat0 = 35.6, lon0 = -82.5;
    final mPerLon = 111195 * math.cos(lat0 * math.pi / 180);
    LatLng at(double t) {
      final a = v * t / r; // radians round the circle, clockwise from north
      return LatLng(lat0 + r * (math.cos(a) - 1) / -111195 * -1, lon0 + r * math.sin(a) / mPerLon);
    }

    double crsAt(double t) => (90 + v * t / r * 180 / math.pi) % 360;
    g.to(at(0), mps: v, crs: crsAt(0));
    var worstLag = 0.0, worstStep = 0.0;
    LatLng? prev;
    for (var s = 1; s <= 20; s++) {
      for (var f = 0; f < 20; f++) {
        ms += 50;
        await tester.pump(const Duration(milliseconds: 50));
        final t = ms / 1000, p = g.pos!;
        if (s > 3) {
          final lag = distM(p.latitude, p.longitude, at(t).latitude, at(t).longitude);
          if (lag > worstLag) worstLag = lag;
          final step = distM(p.latitude, p.longitude, prev!.latitude, prev.longitude);
          if (step > worstStep) worstStep = step;
        }
        prev = p;
      }
      g.to(at(s.toDouble()), mps: v, crs: crsAt(s.toDouble()));
    }
    // within a couple of metres of the truth at every frame, and no frame steps much more than
    // the 0.75 m that 15 m/s covers in 50 ms
    expect(worstLag, lessThan(2.5), reason: 'it was ${worstLag.toStringAsFixed(1)} m off');
    expect(worstStep, lessThan(1.2), reason: 'a frame stepped ${worstStep.toStringAsFixed(2)} m');
    g.dispose();
  });

  testWidgets('a burst of late fixes blends in: no big step in any one frame', (tester) async {
    var ms = 0;
    final g = MapGlide(const TestVSync(), now: () => ms);
    const lon = -82.5;
    var lat = 35.6;
    g.to(LatLng(lat, lon));
    for (var s = 0; s < 4; s++) {
      ms += 1000;
      await tester.pump(const Duration(seconds: 1));
      lat += 10 * _m;
      g.to(LatLng(lat, lon));
    }
    // a 3 s Bluetooth stall, then three fixes at once
    for (var f = 0; f < 60; f++) {
      ms += 50;
      await tester.pump(const Duration(milliseconds: 50));
    }
    for (var k = 0; k < 3; k++) {
      lat += 10 * _m;
      g.to(LatLng(lat, lon));
    }
    var prev = g.pos!.latitude, worst = 0.0;
    for (var f = 0; f < 30; f++) {
      ms += 50;
      await tester.pump(const Duration(milliseconds: 50));
      final d = (g.pos!.latitude - prev) / _m;
      if (d > worst) worst = d;
      prev = g.pos!.latitude;
    }
    expect(worst, lessThan(4), reason: 'a frame stepped ${worst.toStringAsFixed(1)} m');
    g.dispose();
  });

  testWidgets('standing still it settles exactly on the fix and stops', (tester) async {
    var ms = 0;
    final g = MapGlide(const TestVSync(), now: () => ms);
    const a = LatLng(40.0, -75.0), b = LatLng(40.0 + 3 * _m, -75.0);
    g.to(a);
    expect(g.pos, a);
    ms = 1000;
    g.to(b); // 3 m in a second: walking pace, then nothing more
    for (var f = 0; f < 80; f++) {
      ms += 50;
      await tester.pump(const Duration(milliseconds: 50));
    }
    expect(distM(g.pos!.latitude, g.pos!.longitude, b.latitude, b.longitude), lessThan(4.5));
    ms += 6000;
    g.to(b); // the same fix again, 6 s on: standing
    for (var f = 0; f < 80; f++) {
      ms += 50;
      await tester.pump(const Duration(milliseconds: 50));
    }
    expect(g.pos, b);
    g.dispose();
  });

  testWidgets('jitter under half a metre is ignored, kilometres snap', (tester) async {
    var ms = 0;
    final g = MapGlide(const TestVSync(), now: () => ms);
    const a = LatLng(40.0, -75.0);
    g.to(a);
    ms = 1000;
    g.to(const LatLng(40.000002, -75.0)); // ~0.2 m
    await tester.pump(const Duration(milliseconds: 500));
    expect(g.pos, a);
    ms = 2000;
    const far = LatLng(40.1, -75.0); // ~11 km
    g.to(far);
    expect(g.pos, far);
    g.dispose();
  });
}
