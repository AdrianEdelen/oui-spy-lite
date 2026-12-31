// Where the target is from a hunter's walk (fox_track.dart foxFix, on tri.dart's grid fit): synthetic
// walks round a transmitter at a known spot (made-up places), one reading a second at walking pace,
// RSSI = P0 - 10 n log10 r with 3 dB of noise, the GPS off by 2 m; the fit's model is the app's
// generic one (P0 -59 dBm, not the transmitter's -55). Each walk is drawn from several seeds.
//
// What it must do: a loop round the transmitter or an L past it lands within 6 m of it and is not
// rough; a loop off to one side within 20 m; a straight walk is rough, its ring round both sides
// of the walk; a short straight one rough too; and it says nothing at all when the walk cannot
// place it (too little walk, a signal that never changed, a small loop far from the target).
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fox_track.dart';
import 'package:ouispy_mesh/data/tri.dart';

const lat0 = 10.0, lon0 = 20.0;
final kx = 111320 * math.cos(lat0 * math.pi / 180), ky = 110540.0;
const generic = (p0: -59.0, p0Sd: 10.0, n: 2.7, sigma: 4.0);

double gauss(math.Random r) {
  final u = 1 - r.nextDouble(), v = r.nextDouble();
  return math.sqrt(-2 * math.log(u)) * math.cos(2 * math.pi * v);
}

/// A walk along [legs] (metres east and north of the transmitter's spot, unless [tx], [ty] put it
/// elsewhere), a second at a time at 1.3 m/s.
List<FoxPt> walk(List<(double, double)> legs, {int seed = 1, double tx = 0, double ty = 0, double p0 = -55, double sd = 3, double gps = 2, double t0 = 1000}) {
  final r = math.Random(seed);
  final out = <FoxPt>[];
  var t = t0;
  for (var k = 1; k < legs.length; k++) {
    final (ax, ay) = legs[k - 1];
    final (bx, by) = legs[k];
    final steps = (math.sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay)) / 1.3).ceil();
    for (var s = 0; s < steps; s++) {
      final x = ax + (bx - ax) * s / steps, y = ay + (by - ay) * s / steps;
      final d = math.max(1.0, math.sqrt((x - tx) * (x - tx) + (y - ty) * (y - ty)));
      final rssi = p0 - 27 * math.log(d) / math.ln10 + sd * gauss(r);
      out.add(FoxPt(ts: t, lat: lat0 + (y + gps * gauss(r)) / ky, lon: lon0 + (x + gps * gauss(r)) / kx, rssi: rssi, n: 4, acc: 4, gsrc: 'phone'));
      t += 1;
    }
  }
  return out;
}

/// How far (m) a fix is from the transmitter's spot (tx, ty).
double miss(FoxFix f, {double tx = 0, double ty = 0}) {
  final x = (f.lon - lon0) * kx - tx, y = (f.lat - lat0) * ky - ty;
  return math.sqrt(x * x + y * y);
}

void main() {
  test('a loop round the transmitter lands within 6 m of it, not rough', () {
    for (var seed = 1; seed <= 6; seed++) {
      final e = foxFix(walk([(-40, -30), (40, -30), (40, 30), (-40, 30), (-40, -30)], seed: seed), generic);
      final f = e.fix!;
      expect(miss(f), lessThan(6), reason: 'seed $seed');
      expect(f.rough, isFalse, reason: 'seed $seed: ${f.why}');
      expect(f.err, inInclusiveRange(foxMinErrM, foxRoughM));
      expect(e.cells, greaterThan(20));
      // the loudest spot: on the loop's sides nearest it (30 m off), not its far corners (50 m)
      final p = e.peak!;
      final px = (p.lon - lon0) * kx, py = (p.lat - lat0) * ky;
      expect(math.sqrt(px * px + py * py), lessThan(42), reason: 'seed $seed');
    }
  });

  test('an L past it, and a zigzag across it, within 6 m', () {
    for (var seed = 1; seed <= 6; seed++) {
      for (final legs in [
        [(-60.0, -20.0), (30.0, -20.0), (30.0, 50.0)],
        [(-50.0, -40.0), (-20.0, 30.0), (10.0, -40.0), (40.0, 30.0)],
      ]) {
        final f = foxFix(walk(legs, seed: seed), generic).fix!;
        expect(miss(f), lessThan(6), reason: 'seed $seed $legs');
        expect(f.rough, isFalse, reason: 'seed $seed $legs: ${f.why}');
      }
    }
  });

  test('a loop off to one side, 40 m and more from it, within 20 m', () {
    for (var seed = 1; seed <= 6; seed++) {
      final f = foxFix(walk([(30, 30), (90, 30), (90, 90), (30, 90), (30, 30)], seed: seed), generic).fix!;
      expect(miss(f), lessThan(20), reason: 'seed $seed');
    }
  });

  test('a short straight walk is rough: too short, too straight to say which side', () {
    var rough = 0;
    for (var seed = 1; seed <= 10; seed++) {
      // 30 m along a path, the transmitter 8 m off it
      final e = foxFix(walk([(-15, -8), (15, -8)], seed: seed), generic);
      final f = e.fix;
      if (f == null) {
        expect(e.why, isNotEmpty, reason: 'seed $seed: no fix, and why');
        continue;
      }
      expect(f.rough, isTrue, reason: 'seed $seed');
      expect(f.why, contains(FoxWhy.short), reason: 'seed $seed');
      rough++;
    }
    expect(rough, greaterThanOrEqualTo(8), reason: 'a rough fix, not none, most of the time');
  });

  test('a long straight walk past it: rough, centred on the walk, the ring round both sides', () {
    for (var seed = 1; seed <= 6; seed++) {
      final f = foxFix(walk([(-80, -20), (80, -20)], seed: seed), generic).fix!;
      expect(f.rough, isTrue, reason: 'seed $seed');
      expect(f.why, contains(FoxWhy.straight));
      final y = (f.lat - lat0) * ky;
      expect(y, closeTo(-20, 4), reason: 'seed $seed: on the line of the walk, not one side picked by the noise');
      expect(f.err, greaterThan(miss(f)), reason: 'seed $seed: its ring reaches the transmitter, on whichever side');
      expect(miss(f), lessThan(28), reason: 'seed $seed: along the walk, where it passed closest');
    }
  });

  test('nothing at all where the walk cannot place it', () {
    // too little walk
    final few = foxFix(walk([(-3, -3), (3, -3)]), generic);
    expect(few.fix, isNull);
    expect(few.why, {FoxWhy.few});
    expect(foxFix(const [], generic).fix, isNull);
    // a signal that never changed
    final flat = [for (final p in walk([(-40, -30), (40, -30), (40, 30), (-40, 30), (-40, -30)])) FoxPt(ts: p.ts, lat: p.lat, lon: p.lon, rssi: -70.0 + p.ts % 2, n: 4)];
    final f = foxFix(flat, generic);
    expect(f.fix, isNull);
    expect(f.why, {FoxWhy.flat});
    expect(f.peak, isNotNull, reason: 'where it was loudest is still said');
    for (var seed = 1; seed <= 6; seed++) {
      // a small loop 110 m and more from it: which way, not how far
      final far = foxFix(walk([(80, 80), (100, 80), (100, 100), (80, 100), (80, 80)], seed: seed, p0: -40), generic);
      expect(far.fix, isNull, reason: 'seed $seed: ${far.fix?.err}');
      expect(far.why.intersection({FoxWhy.beyond, FoxWhy.flat, FoxWhy.loose}), isNotEmpty);
      // walking straight toward it and stopping 250 m short: never a sure fix
      final toward = foxFix(walk([(0, -400), (0, -250)], seed: seed, p0: -35), (p0: -40.0, p0Sd: 10.0, n: 2.7, sigma: 4.0));
      expect(toward.fix == null || toward.fix!.rough, isTrue, reason: 'seed $seed');
    }
  });

  test('only the last half hour and the well placed seconds count', () {
    final loop = walk([(-40, -30), (40, -30), (40, 30), (-40, 30), (-40, -30)], t0: 10000);
    // an hour before: a walk round somewhere else, and seconds placed to 80 m
    final old = walk([(400, 400), (480, 400), (480, 460), (400, 460), (400, 400)], tx: 440, ty: 430, t0: 10000 - foxWindowS - 3600);
    final coarse = [for (final p in walk([(-200, 0), (200, 0)], seed: 9, t0: 10000 + 400)) FoxPt(ts: p.ts, lat: p.lat, lon: p.lon, rssi: p.rssi + 25, n: 4, acc: 80)];
    final all = [...old, ...loop, ...coarse]..sort((a, b) => a.ts.compareTo(b.ts));
    final e = foxFix(all, generic, now: loop.last.ts + 30);
    expect(miss(e.fix!), lessThan(6));
    expect(e.seconds, loop.length, reason: 'the hour before and the coarse seconds left out');
  });

  test("the grid fit tri.dart's mesh and the walk share", () {
    // three nodes 40 m apart round a transmitter, their readings exact
    double at(double x, double y) => -59 - 27 * math.log(math.sqrt((x - 12) * (x - 12) + (y - 9) * (y - 9))) / math.ln10;
    final g = TriGrid.fit(
      [(x: 0.0, y: 0.0, rssi: at(0, 0), k: 5), (x: 40.0, y: 0.0, rssi: at(40, 0), k: 5), (x: 0.0, y: 40.0, rssi: at(0, 40), k: 5)],
      p0: -59,
      p0Sd: 1.5,
      n: 2.7,
      sigma: 4,
    );
    final (x, y) = g.near();
    expect(math.sqrt((x - 12) * (x - 12) + (y - 9) * (y - 9)), lessThan(2.5));
    final (mx, my) = g.mean();
    expect(math.sqrt((mx - 12) * (mx - 12) + (my - 9) * (my - 9)), lessThan(12));
    expect(g.radius68(x, y), greaterThan(0));
    expect(g.edge(), lessThan(0.15), reason: 'not leaning on the grid\'s edge');
  });
}
